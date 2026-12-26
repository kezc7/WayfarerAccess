// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "WayfarerAccess/CaptionFeed.hpp"
#include "WayfarerAccess/Config.hpp"

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace WayfarerAccess::Render
{
	struct StatusPillInfo
	{
		VisionMode visionMode = VisionMode::Off;
		bool       flashLimiterOn = false;
		bool       slowMoActive = false;
		bool       ttsOn = false;
	};

	class RendererD3D11
	{
	public:
		RendererD3D11() = default;
		~RendererD3D11() = default;

		RendererD3D11(const RendererD3D11&) = delete;
		RendererD3D11& operator=(const RendererD3D11&) = delete;

		bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context);
		void Shutdown();
		void OnResizeBegin();

		bool Render(
			ID3D11RenderTargetView*           rtv,
			ID3D11Texture2D*                  backBufferTex,
			float                             viewportW,
			float                             viewportH,
			const Config&                     cfg,
			bool                              showCaptions,
			const std::vector<CaptionEntry>&  activeCaptions,
			const StatusPillInfo&             status,
			double                            nowSec);

		[[nodiscard]] bool               IsInitialized() const noexcept { return initialized_; }
		[[nodiscard]] const std::string& LastError() const noexcept { return lastError_; }

	private:
		struct Vertex2D
		{
			float x;
			float y;
			float r;
			float g;
			float b;
			float a;
		};

		struct PostCB
		{
			float visionParams[4];  // mode(0..4), strength, enableFlash(0/1), kneeLuma
			float flashParams[4];   // damping, 0, 0, 0
		};

		struct VectorCB
		{
			float invViewport[4];
		};

		bool CompileShaders(ID3D11Device* device);
		bool CreateStates(ID3D11Device* device);
		bool CreateBuffers(ID3D11Device* device);
		bool EnsureCopyTexture(ID3D11Device* device, ID3D11Texture2D* backBufferTex);

		void AppendQuad(float x0, float y0, float x1, float y1, float r, float g, float b, float a);
		void AppendText(
			std::string_view text,
			float            x,
			float            y,
			float            scale,
			float            r,
			float            g,
			float            b,
			float            a);

		static constexpr std::size_t kMaxVertices = 32768;

		bool        initialized_ = false;
		std::string lastError_;

		Microsoft::WRL::ComPtr<ID3D11VertexShader>      postVS_;
		Microsoft::WRL::ComPtr<ID3D11PixelShader>       postPS_;
		Microsoft::WRL::ComPtr<ID3D11SamplerState>      linearClamp_;
		Microsoft::WRL::ComPtr<ID3D11Buffer>            postCB_;
		Microsoft::WRL::ComPtr<ID3D11Texture2D>         copyTex_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> copySRV_;
		UINT                                            copyW_ = 0;
		UINT                                            copyH_ = 0;
		DXGI_FORMAT                                     copyFmt_ = DXGI_FORMAT_UNKNOWN;

		Microsoft::WRL::ComPtr<ID3D11VertexShader>      vecVS_;
		Microsoft::WRL::ComPtr<ID3D11PixelShader>       vecPS_;
		Microsoft::WRL::ComPtr<ID3D11InputLayout>       vecLayout_;
		Microsoft::WRL::ComPtr<ID3D11Buffer>            vecCB_;
		Microsoft::WRL::ComPtr<ID3D11Buffer>            vecVB_;
		Microsoft::WRL::ComPtr<ID3D11BlendState>        blendAlpha_;
		Microsoft::WRL::ComPtr<ID3D11BlendState>        blendOpaque_;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState>   rasterState_;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthOff_;

		std::vector<Vertex2D> vertices_;
	};
}
