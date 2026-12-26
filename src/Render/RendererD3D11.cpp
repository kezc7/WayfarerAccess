// SPDX-License-Identifier: GPL-3.0-or-later
#include "WayfarerAccess/RendererD3D11.hpp"
#include "WayfarerAccess/BitmapFont.hpp"

#include <d3dcompiler.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace WayfarerAccess::Render
{
	namespace
	{
		const char* kPostHLSL = R"(
Texture2D<float4> srcTex : register(t0);
SamplerState      srcSamp : register(s0);

cbuffer PostCB : register(b0)
{
    float4 visionParams; // mode(0..4), strength, enableFlash(0/1), kneeLuma
    float4 flashParams;  // damping, 0, 0, 0
};

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID)
{
    float2 pos = float2((vid == 2) ? 3.0 : -1.0, (vid == 1) ? -3.0 : 1.0);
    VSOut o;
    o.pos = float4(pos, 0.0, 1.0);
    o.uv  = float2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);
    return o;
}

float3 ApplyDaltonize(float3 rgb, int mode, float strength)
{
    // Linearized LMS transform for Protanopia / Deuteranopia / Tritanopia error-shifting
    float L = dot(rgb, float3(17.8824, 43.5161, 4.11935));
    float M = dot(rgb, float3(3.45565, 27.1554, 3.86714));
    float S = dot(rgb, float3(0.0299566, 0.184309, 1.46709));

    float Lp = L, Mp = M, Sp = S;
    if (mode == 1) // Protanopia
    {
        Lp = 2.02344 * M - 2.52581 * S;
    }
    else if (mode == 2) // Deuteranopia
    {
        Mp = 0.494207 * L + 1.24827 * S;
    }
    else if (mode == 3) // Tritanopia
    {
        Sp = -0.395913 * L + 0.801109 * M;
    }

    float3 sim;
    sim.r = 0.0809444479 * Lp - 0.130504409 * Mp + 0.116721066 * Sp;
    sim.g = -0.0102485335 * Lp + 0.0540193266 * Mp - 0.113614708 * Sp;
    sim.b = -0.000365296938 * Lp - 0.00412161469 * Mp + 0.693511405 * Sp;

    float3 err = rgb - sim;
    float3 corr;
    if (mode == 3) // shift blue/yellow error into red & green
    {
        corr = float3(err.b * 0.65, err.b * 0.65, 0.0);
    }
    else // shift red/green error into green/blue luminance-separated channels
    {
        corr = float3(0.0, 0.7 * err.r + err.g * 0.3, 0.7 * err.r + err.g * 0.7);
    }
    return saturate(lerp(rgb, rgb + corr, saturate(strength)));
}

float3 ApplyHighContrast(float3 rgb, float strength)
{
    // Lift dark shadows slightly + S-curve contrast for low-vision clarity
    float3 lifted = pow(saturate(rgb), 0.84);
    float3 curved = saturate((lifted - 0.5) * (1.0 + 0.42 * strength) + 0.5);
    return lerp(rgb, curved, saturate(strength));
}

float4 PSMain(VSOut i) : SV_Target
{
    float4 tex = srcTex.Sample(srcSamp, i.uv);
    float3 col = tex.rgb;

    int mode = (int)round(visionParams.x);
    float strength = visionParams.y;
    if (mode == 1 || mode == 2 || mode == 3)
    {
        col = ApplyDaltonize(col, mode, strength);
    }
    else if (mode == 4)
    {
        col = ApplyHighContrast(col, strength);
    }

    // Photosensitivity soft-knee flash limiter (Rec.709 luminance)
    if (visionParams.z > 0.5)
    {
        float knee = visionParams.w;
        float damp = flashParams.x;
        float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
        if (luma > knee && luma > 1e-4)
        {
            float excess = luma - knee;
            float newLuma = knee + excess / (1.0 + damp * excess);
            col = saturate(col * (newLuma / luma));
        }
    }

    return float4(col, tex.a);
}
)";

		const char* kVectorHLSL = R"(
cbuffer VecCB : register(b0)
{
    float4 invViewport;
};

struct VSIn
{
    float2 pos : POSITION;
    float4 col : COLOR;
};

struct VSOut
{
    float4 pos : SV_Position;
    float4 col : COLOR;
};

VSOut VSMain(VSIn i)
{
    VSOut o;
    o.pos = float4(i.pos.x * invViewport.x - 1.0, i.pos.y * invViewport.y + 1.0, 0.0, 1.0);
    o.col = i.col;
    return o;
}

float4 PSMain(VSOut i) : SV_Target
{
    return i.col;
}
)";

		struct D3D11StateGuard
		{
			ID3D11DeviceContext*      ctx = nullptr;
			ID3D11RenderTargetView*   rtv = nullptr;
			ID3D11DepthStencilView*   dsv = nullptr;
			UINT                      numViewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
			D3D11_VIEWPORT            viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			UINT                      numScissors = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
			D3D11_RECT                scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			ID3D11RasterizerState*    rs = nullptr;
			ID3D11BlendState*         bs = nullptr;
			FLOAT                     blendFactor[4]{};
			UINT                      sampleMask = 0;
			ID3D11DepthStencilState*  dss = nullptr;
			UINT                      stencilRef = 0;
			D3D11_PRIMITIVE_TOPOLOGY  topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
			ID3D11InputLayout*        layout = nullptr;
			ID3D11Buffer*             vb = nullptr;
			UINT                      vbStride = 0;
			UINT                      vbOffset = 0;
			ID3D11VertexShader*       vs = nullptr;
			ID3D11PixelShader*        ps = nullptr;
			ID3D11GeometryShader*     gs = nullptr;
			ID3D11HullShader*         hs = nullptr;
			ID3D11DomainShader*       ds = nullptr;
			ID3D11Buffer*             vsCB = nullptr;
			ID3D11Buffer*             psCB = nullptr;
			ID3D11ShaderResourceView* psSRV = nullptr;
			ID3D11SamplerState*       psSamp = nullptr;

			explicit D3D11StateGuard(ID3D11DeviceContext* c) : ctx(c)
			{
				ctx->OMGetRenderTargets(1, &rtv, &dsv);
				ctx->RSGetViewports(&numViewports, viewports);
				ctx->RSGetScissorRects(&numScissors, scissors);
				ctx->RSGetState(&rs);
				ctx->OMGetBlendState(&bs, blendFactor, &sampleMask);
				ctx->OMGetDepthStencilState(&dss, &stencilRef);
				ctx->IAGetPrimitiveTopology(&topo);
				ctx->IAGetInputLayout(&layout);
				ctx->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				ctx->VSGetShader(&vs, nullptr, nullptr);
				ctx->PSGetShader(&ps, nullptr, nullptr);
				ctx->GSGetShader(&gs, nullptr, nullptr);
				ctx->HSGetShader(&hs, nullptr, nullptr);
				ctx->DSGetShader(&ds, nullptr, nullptr);
				ctx->VSGetConstantBuffers(0, 1, &vsCB);
				ctx->PSGetConstantBuffers(0, 1, &psCB);
				ctx->PSGetShaderResources(0, 1, &psSRV);
				ctx->PSGetSamplers(0, 1, &psSamp);
			}

			~D3D11StateGuard()
			{
				ctx->OMSetRenderTargets(1, &rtv, dsv);
				ctx->RSSetViewports(numViewports, viewports);
				ctx->RSSetScissorRects(numScissors, scissors);
				ctx->RSSetState(rs);
				ctx->OMSetBlendState(bs, blendFactor, sampleMask);
				ctx->OMSetDepthStencilState(dss, stencilRef);
				ctx->IASetPrimitiveTopology(topo);
				ctx->IASetInputLayout(layout);
				ctx->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				ctx->VSSetShader(vs, nullptr, 0);
				ctx->PSSetShader(ps, nullptr, 0);
				ctx->GSSetShader(gs, nullptr, 0);
				ctx->HSSetShader(hs, nullptr, 0);
				ctx->DSSetShader(ds, nullptr, 0);
				ctx->VSSetConstantBuffers(0, 1, &vsCB);
				ctx->PSSetConstantBuffers(0, 1, &psCB);
				ctx->PSSetShaderResources(0, 1, &psSRV);
				ctx->PSSetSamplers(0, 1, &psSamp);

				auto release = [](auto*& p) {
					if (p) {
						p->Release();
						p = nullptr;
					}
				};
				release(rtv);
				release(dsv);
				release(rs);
				release(bs);
				release(dss);
				release(layout);
				release(vb);
				release(vs);
				release(ps);
				release(gs);
				release(hs);
				release(ds);
				release(vsCB);
				release(psCB);
				release(psSRV);
				release(psSamp);
			}
		};

		[[nodiscard]] bool CompileBlob(const char* src, const char* entry, const char* target, ID3DBlob** outBlob, std::string& err)
		{
			Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
			const HRESULT hr = ::D3DCompile(
				src, std::strlen(src), nullptr, nullptr, nullptr,
				entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
				outBlob, errBlob.GetAddressOf());
			if (FAILED(hr)) {
				if (errBlob) {
					err.assign(static_cast<const char*>(errBlob->GetBufferPointer()), errBlob->GetBufferSize());
				} else {
					err = "D3DCompile failed for " + std::string(entry);
				}
				return false;
			}
			return true;
		}

		struct RgbColor
		{
			float r;
			float g;
			float b;
		};

		[[nodiscard]] RgbColor CategoryAccent(CaptionCategory cat) noexcept
		{
			switch (cat) {
			case CaptionCategory::Danger:
				return { 0.96f, 0.36f, 0.25f };
			case CaptionCategory::Dragon:
				return { 0.98f, 0.72f, 0.22f };
			case CaptionCategory::Alert:
				return { 0.98f, 0.88f, 0.30f };
			case CaptionCategory::Stealth:
				return { 0.56f, 0.68f, 0.98f };
			case CaptionCategory::World:
				return { 0.48f, 0.82f, 0.94f };
			case CaptionCategory::Item:
				return { 0.58f, 0.86f, 0.58f };
			case CaptionCategory::System:
				return { 0.92f, 0.88f, 0.78f };
			}
			return { 0.92f, 0.88f, 0.78f };
		}
	}

	bool RendererD3D11::Initialize(ID3D11Device* device, ID3D11DeviceContext* context)
	{
		if (initialized_) {
			return true;
		}
		if (!device || !context) {
			lastError_ = "Null D3D11 device or context.";
			return false;
		}
		if (!CompileShaders(device) || !CreateStates(device) || !CreateBuffers(device)) {
			Shutdown();
			return false;
		}
		vertices_.reserve(kMaxVertices);
		initialized_ = true;
		lastError_.clear();
		return true;
	}

	void RendererD3D11::Shutdown()
	{
		initialized_ = false;
		postVS_.Reset();
		postPS_.Reset();
		linearClamp_.Reset();
		postCB_.Reset();
		copyTex_.Reset();
		copySRV_.Reset();
		copyW_ = 0;
		copyH_ = 0;
		copyFmt_ = DXGI_FORMAT_UNKNOWN;
		vecVS_.Reset();
		vecPS_.Reset();
		vecLayout_.Reset();
		vecCB_.Reset();
		vecVB_.Reset();
		blendAlpha_.Reset();
		blendOpaque_.Reset();
		rasterState_.Reset();
		depthOff_.Reset();
		vertices_.clear();
	}

	void RendererD3D11::OnResizeBegin()
	{
		copySRV_.Reset();
		copyTex_.Reset();
		copyW_ = 0;
		copyH_ = 0;
		copyFmt_ = DXGI_FORMAT_UNKNOWN;
	}

	bool RendererD3D11::CompileShaders(ID3D11Device* device)
	{
		Microsoft::WRL::ComPtr<ID3DBlob> blob;

		if (!CompileBlob(kPostHLSL, "VSMain", "vs_5_0", blob.ReleaseAndGetAddressOf(), lastError_) ||
		    FAILED(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, postVS_.GetAddressOf()))) {
			return false;
		}
		if (!CompileBlob(kPostHLSL, "PSMain", "ps_5_0", blob.ReleaseAndGetAddressOf(), lastError_) ||
		    FAILED(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, postPS_.GetAddressOf()))) {
			return false;
		}

		if (!CompileBlob(kVectorHLSL, "VSMain", "vs_5_0", blob.ReleaseAndGetAddressOf(), lastError_) ||
		    FAILED(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, vecVS_.GetAddressOf()))) {
			return false;
		}
		static constexpr D3D11_INPUT_ELEMENT_DESC kLayout[2] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 }
		};
		if (FAILED(device->CreateInputLayout(kLayout, 2, blob->GetBufferPointer(), blob->GetBufferSize(), vecLayout_.GetAddressOf()))) {
			lastError_ = "CreateInputLayout failed.";
			return false;
		}
		if (!CompileBlob(kVectorHLSL, "PSMain", "ps_5_0", blob.ReleaseAndGetAddressOf(), lastError_) ||
		    FAILED(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, vecPS_.GetAddressOf()))) {
			return false;
		}
		return true;
	}

	bool RendererD3D11::CreateStates(ID3D11Device* device)
	{
		D3D11_SAMPLER_DESC sd{};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		if (FAILED(device->CreateSamplerState(&sd, linearClamp_.GetAddressOf()))) {
			lastError_ = "CreateSamplerState failed.";
			return false;
		}

		D3D11_BLEND_DESC bd{};
		bd.RenderTarget[0].BlendEnable = TRUE;
		bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
		bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
		bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if (FAILED(device->CreateBlendState(&bd, blendAlpha_.GetAddressOf()))) {
			lastError_ = "CreateBlendState(alpha) failed.";
			return false;
		}

		D3D11_BLEND_DESC bo{};
		bo.RenderTarget[0].BlendEnable = FALSE;
		bo.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		if (FAILED(device->CreateBlendState(&bo, blendOpaque_.GetAddressOf()))) {
			lastError_ = "CreateBlendState(opaque) failed.";
			return false;
		}

		D3D11_RASTERIZER_DESC rd{};
		rd.FillMode = D3D11_FILL_SOLID;
		rd.CullMode = D3D11_CULL_NONE;
		rd.DepthClipEnable = TRUE;
		if (FAILED(device->CreateRasterizerState(&rd, rasterState_.GetAddressOf()))) {
			lastError_ = "CreateRasterizerState failed.";
			return false;
		}

		D3D11_DEPTH_STENCIL_DESC dd{};
		dd.DepthEnable = FALSE;
		dd.StencilEnable = FALSE;
		if (FAILED(device->CreateDepthStencilState(&dd, depthOff_.GetAddressOf()))) {
			lastError_ = "CreateDepthStencilState failed.";
			return false;
		}
		return true;
	}

	bool RendererD3D11::CreateBuffers(ID3D11Device* device)
	{
		D3D11_BUFFER_DESC cbd{};
		cbd.Usage = D3D11_USAGE_DYNAMIC;
		cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

		cbd.ByteWidth = sizeof(PostCB);
		if (FAILED(device->CreateBuffer(&cbd, nullptr, postCB_.GetAddressOf()))) {
			lastError_ = "CreateBuffer(postCB) failed.";
			return false;
		}
		cbd.ByteWidth = sizeof(VectorCB);
		if (FAILED(device->CreateBuffer(&cbd, nullptr, vecCB_.GetAddressOf()))) {
			lastError_ = "CreateBuffer(vecCB) failed.";
			return false;
		}

		D3D11_BUFFER_DESC vbd{};
		vbd.ByteWidth = static_cast<UINT>(kMaxVertices * sizeof(Vertex2D));
		vbd.Usage = D3D11_USAGE_DYNAMIC;
		vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(device->CreateBuffer(&vbd, nullptr, vecVB_.GetAddressOf()))) {
			lastError_ = "CreateBuffer(vecVB) failed.";
			return false;
		}
		return true;
	}

	bool RendererD3D11::EnsureCopyTexture(ID3D11Device* device, ID3D11Texture2D* backBufferTex)
	{
		if (!backBufferTex) {
			return false;
		}
		D3D11_TEXTURE2D_DESC desc{};
		backBufferTex->GetDesc(&desc);
		if (copyTex_ && copySRV_ && copyW_ == desc.Width && copyH_ == desc.Height && copyFmt_ == desc.Format) {
			return true;
		}
		copySRV_.Reset();
		copyTex_.Reset();

		D3D11_TEXTURE2D_DESC copyDesc{};
		copyDesc.Width = desc.Width;
		copyDesc.Height = desc.Height;
		copyDesc.MipLevels = 1;
		copyDesc.ArraySize = 1;
		copyDesc.Format = desc.Format;
		copyDesc.SampleDesc.Count = 1;
		copyDesc.Usage = D3D11_USAGE_DEFAULT;
		copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

		if (FAILED(device->CreateTexture2D(&copyDesc, nullptr, copyTex_.GetAddressOf()))) {
			return false;
		}
		if (FAILED(device->CreateShaderResourceView(copyTex_.Get(), nullptr, copySRV_.GetAddressOf()))) {
			copyTex_.Reset();
			return false;
		}
		copyW_ = desc.Width;
		copyH_ = desc.Height;
		copyFmt_ = desc.Format;
		return true;
	}

	void RendererD3D11::AppendQuad(float x0, float y0, float x1, float y1, float r, float g, float b, float a)
	{
		if (vertices_.size() + 6 > kMaxVertices) {
			return;
		}
		vertices_.push_back({ x0, y0, r, g, b, a });
		vertices_.push_back({ x1, y0, r, g, b, a });
		vertices_.push_back({ x1, y1, r, g, b, a });
		vertices_.push_back({ x0, y0, r, g, b, a });
		vertices_.push_back({ x1, y1, r, g, b, a });
		vertices_.push_back({ x0, y1, r, g, b, a });
	}

	void RendererD3D11::AppendText(
		std::string_view text,
		float            x,
		float            y,
		float            scale,
		float            r,
		float            g,
		float            b,
		float            a)
	{
		const float step = 6.0f * scale;
		float       cx = x;
		for (const char ch : text) {
			const auto glyph = GetGlyph5x7(ch);
			for (int row = 0; row < 7; ++row) {
				const std::uint8_t bits = glyph.rows[static_cast<std::size_t>(row)];
				for (int col = 0; col < 5; ++col) {
					if ((bits & (1u << (4 - col))) == 0) {
						continue;
					}
					const float px = cx + static_cast<float>(col) * scale;
					const float py = y + static_cast<float>(row) * scale;
					AppendQuad(px, py, px + scale, py + scale, r, g, b, a);
				}
			}
			cx += step;
		}
	}

	bool RendererD3D11::Render(
		ID3D11RenderTargetView*          rtv,
		ID3D11Texture2D*                 backBufferTex,
		float                            viewportW,
		float                            viewportH,
		const Config&                    cfg,
		bool                             showCaptions,
		const std::vector<CaptionEntry>& activeCaptions,
		const StatusPillInfo&            status,
		double                           nowSec)
	{
		if (!initialized_ || !rtv || !cfg.enabled || viewportW < 64.0f || viewportH < 64.0f) {
			return false;
		}

		const bool needPost = (status.visionMode != VisionMode::Off) || status.flashLimiterOn;
		const bool needCaptions = showCaptions && cfg.enableCaptions && !activeCaptions.empty();
		const bool needBadge = cfg.showStatusBadge && (status.visionMode != VisionMode::Off || status.flashLimiterOn || status.slowMoActive);
		if (!needPost && !needCaptions && !needBadge) {
			return false;
		}

		Microsoft::WRL::ComPtr<ID3D11Device>        dev;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
		rtv->GetDevice(dev.GetAddressOf());
		dev->GetImmediateContext(ctx.GetAddressOf());
		if (!ctx) {
			return false;
		}

		D3D11StateGuard guard(ctx.Get());

		const D3D11_VIEWPORT vp{ 0.0f, 0.0f, viewportW, viewportH, 0.0f, 1.0f };
		ctx->RSSetViewports(1, &vp);
		ctx->RSSetState(rasterState_.Get());
		ctx->OMSetDepthStencilState(depthOff_.Get(), 0);
		ctx->GSSetShader(nullptr, nullptr, 0);
		ctx->HSSetShader(nullptr, nullptr, 0);
		ctx->DSSetShader(nullptr, nullptr, 0);

		static constexpr FLOAT kZeroFactor[4]{ 0.0f, 0.0f, 0.0f, 0.0f };

		// Pass 1: LMS Daltonization & Photosensitivity Flash Limiter
		if (needPost && backBufferTex && EnsureCopyTexture(dev.Get(), backBufferTex)) {
			ctx->CopyResource(copyTex_.Get(), backBufferTex);

			D3D11_MAPPED_SUBRESOURCE map{};
			if (SUCCEEDED(ctx->Map(postCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
				auto* cb = static_cast<PostCB*>(map.pData);
				cb->visionParams[0] = static_cast<float>(status.visionMode);
				cb->visionParams[1] = cfg.visionStrength;
				cb->visionParams[2] = status.flashLimiterOn ? 1.0f : 0.0f;
				cb->visionParams[3] = cfg.flashKneeLuma;
				cb->flashParams[0] = cfg.flashDamping;
				cb->flashParams[1] = 0.0f;
				cb->flashParams[2] = 0.0f;
				cb->flashParams[3] = 0.0f;
				ctx->Unmap(postCB_.Get(), 0);
			}

			ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ctx->OMSetBlendState(blendOpaque_.Get(), kZeroFactor, 0xFFFFFFFFu);
			ctx->IASetInputLayout(nullptr);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			ctx->VSSetShader(postVS_.Get(), nullptr, 0);
			ctx->PSSetShader(postPS_.Get(), nullptr, 0);
			ctx->PSSetConstantBuffers(0, 1, postCB_.GetAddressOf());
			ctx->PSSetShaderResources(0, 1, copySRV_.GetAddressOf());
			ctx->PSSetSamplers(0, 1, linearClamp_.GetAddressOf());
			ctx->Draw(3, 0);

			// Unbind SRV cleanly
			ID3D11ShaderResourceView* nullSRV = nullptr;
			ctx->PSSetShaderResources(0, 1, &nullSRV);
		}

		// Pass 2: WCAG AAA High-Contrast Directional Closed Captions & Status Pill
		vertices_.clear();
		if (needCaptions) {
			const float scale = cfg.fontScale;
			const float rowH = 7.0f * scale + 14.0f;
			const float gap = 6.0f;
			const float totalH = static_cast<float>(activeCaptions.size()) * (rowH + gap) - gap;

			float baseY = viewportH - 118.0f - totalH;
			if (cfg.anchor == CaptionAnchor::TopLeft) {
				baseY = 26.0f;
			} else if (cfg.anchor == CaptionAnchor::TopCenter) {
				baseY = 92.0f;
			}

			for (std::size_t idx = 0; idx < activeCaptions.size(); ++idx) {
				const auto& e = activeCaptions[idx];
				const double remain = std::max(0.0, e.expiresTimeSec - nowSec);
				const float  fade = (remain < 0.6) ? static_cast<float>(remain / 0.6) : 1.0f;
				const auto   accent = CategoryAccent(e.category);

				const std::string tag = CategoryTag(e.category);
				const std::string arrow = DirectionArrow(e.direction);
				std::string       line = tag + " " + e.text;
				if (!arrow.empty()) {
					line += "  " + arrow;
				}

				const float textW = static_cast<float>(line.size()) * (6.0f * scale);
				const float padX = 14.0f;
				const float stripeW = 5.0f;
				const float boxW = stripeW + padX * 2.0f + textW;
				const float y0 = baseY + static_cast<float>(idx) * (rowH + gap);
				const float x0 = (cfg.anchor == CaptionAnchor::TopLeft)
				                     ? 24.0f
				                     : (viewportW * 0.5f - boxW * 0.5f);

				// High-contrast charcoal backing (WCAG AAA contrast with ivory text!)
				AppendQuad(x0, y0, x0 + boxW, y0 + rowH, 0.03f, 0.03f, 0.04f, cfg.backgroundOpacity * fade);
				// Top/bottom hairline border + distinct color accent stripe
				AppendQuad(x0, y0, x0 + stripeW, y0 + rowH, accent.r, accent.g, accent.b, 0.98f * fade);
				AppendQuad(x0 + stripeW, y0, x0 + boxW, y0 + 1.0f, accent.r, accent.g, accent.b, 0.45f * fade);

				const float tx = x0 + stripeW + padX;
				const float ty = y0 + 7.0f;
				// Crisp shadow + bright ivory/white text
				AppendText(tag, tx + 1.0f, ty + 1.0f, scale, 0.0f, 0.0f, 0.0f, 0.85f * fade);
				AppendText(tag, tx, ty, scale, accent.r, accent.g, accent.b, 0.98f * fade);

				const float msgX = tx + static_cast<float>(tag.size() + 1) * (6.0f * scale);
				AppendText(e.text, msgX + 1.0f, ty + 1.0f, scale, 0.0f, 0.0f, 0.0f, 0.85f * fade);
				AppendText(e.text, msgX, ty, scale, 0.97f, 0.96f, 0.93f, 0.99f * fade);

				if (!arrow.empty()) {
					const float arrowX = msgX + static_cast<float>(e.text.size() + 2) * (6.0f * scale);
					AppendText(arrow, arrowX + 1.0f, ty + 1.0f, scale, 0.0f, 0.0f, 0.0f, 0.85f * fade);
					AppendText(arrow, arrowX, ty, scale, accent.r, accent.g, accent.b, 1.0f * fade);
				}
			}
		}

		if (needBadge) {
			std::string badge = "ACCESS:";
			if (status.visionMode != VisionMode::Off) {
				badge += std::string(" ") + VisionModeName(status.visionMode);
			}
			if (status.flashLimiterOn) {
				badge += " FLASH-GUARD";
			}
			if (status.slowMoActive) {
				badge += " SLOW-MO";
			}
			const float bs = 1.25f;
			const float bw = static_cast<float>(badge.size()) * (6.0f * bs) + 18.0f;
			const float bh = 7.0f * bs + 10.0f;
			const float bx = 24.0f;
			const float by = viewportH - bh - 22.0f;
			AppendQuad(bx, by, bx + bw, by + bh, 0.03f, 0.03f, 0.04f, 0.82f);
			AppendQuad(bx, by, bx + 4.0f, by + bh, 0.48f, 0.82f, 0.94f, 0.95f);
			AppendText(badge, bx + 11.0f, by + 5.0f, bs, 0.94f, 0.94f, 0.96f, 0.96f);
		}

		if (!vertices_.empty()) {
			D3D11_MAPPED_SUBRESOURCE vbMap{};
			if (SUCCEEDED(ctx->Map(vecVB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &vbMap))) {
				std::memcpy(vbMap.pData, vertices_.data(), vertices_.size() * sizeof(Vertex2D));
				ctx->Unmap(vecVB_.Get(), 0);
			}
			D3D11_MAPPED_SUBRESOURCE cbMap{};
			if (SUCCEEDED(ctx->Map(vecCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap))) {
				auto* vcb = static_cast<VectorCB*>(cbMap.pData);
				vcb->invViewport[0] = 2.0f / viewportW;
				vcb->invViewport[1] = -2.0f / viewportH;
				vcb->invViewport[2] = 0.0f;
				vcb->invViewport[3] = 0.0f;
				ctx->Unmap(vecCB_.Get(), 0);
			}

			const UINT stride = sizeof(Vertex2D);
			const UINT offset = 0;
			ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ctx->OMSetBlendState(blendAlpha_.Get(), kZeroFactor, 0xFFFFFFFFu);
			ctx->IASetInputLayout(vecLayout_.Get());
			ctx->IASetVertexBuffers(0, 1, vecVB_.GetAddressOf(), &stride, &offset);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			ctx->VSSetShader(vecVS_.Get(), nullptr, 0);
			ctx->PSSetShader(vecPS_.Get(), nullptr, 0);
			ctx->VSSetConstantBuffers(0, 1, vecCB_.GetAddressOf());
			ctx->Draw(static_cast<UINT>(vertices_.size()), 0);
		}

		return true;
	}
}
