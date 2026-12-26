// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "WayfarerAccess/CaptionFeed.hpp"
#include "WayfarerAccess/Config.hpp"
#include "WayfarerAccess/RendererD3D11.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <vector>

namespace
{
	std::uint8_t ReadFirstPixelR(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* rtTex, D3D11_TEXTURE2D_DESC td)
	{
		td.Usage = D3D11_USAGE_STAGING;
		td.BindFlags = 0;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
		REQUIRE(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, staging.GetAddressOf())));
		ctx->CopyResource(staging.Get(), rtTex);

		D3D11_MAPPED_SUBRESOURCE map{};
		REQUIRE(SUCCEEDED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
		const std::uint8_t r = static_cast<const std::uint8_t*>(map.pData)[0];
		ctx->Unmap(staging.Get(), 0);
		return r;
	}
}

TEST_CASE("RendererD3D11 compresses white flashes, runs all Daltonize modes, draws captions, and restores state", "[d3d11]")
{
	Microsoft::WRL::ComPtr<ID3D11Device>        dev;
	Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
	D3D_FEATURE_LEVEL                           fl{};
	REQUIRE(SUCCEEDED(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, dev.GetAddressOf(), &fl, ctx.GetAddressOf())));

	constexpr UINT       kW = 320;
	constexpr UINT       kH = 180;
	D3D11_TEXTURE2D_DESC td{};
	td.Width = kW;
	td.Height = kH;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

	Microsoft::WRL::ComPtr<ID3D11Texture2D>        rtTex;
	Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
	REQUIRE(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, rtTex.GetAddressOf())));
	REQUIRE(SUCCEEDED(dev->CreateRenderTargetView(rtTex.Get(), nullptr, rtv.GetAddressOf())));

	WayfarerAccess::Render::RendererD3D11 renderer;
	REQUIRE(renderer.Initialize(dev.Get(), ctx.Get()));

	// 1. Photosensitivity flash limiter must compress blinding 1.0 white down below 242!
	const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	ctx->ClearRenderTargetView(rtv.Get(), white);

	const D3D11_VIEWPORT sentinelVP{ 5.0f, 6.0f, 120.0f, 90.0f, 0.0f, 1.0f };
	ctx->RSSetViewports(1, &sentinelVP);

	WayfarerAccess::Config cfg{};
	cfg.visionMode = WayfarerAccess::VisionMode::Off;
	cfg.enableFlashLimiter = true;
	cfg.flashKneeLuma = 0.78f;
	cfg.flashDamping = 3.0f;
	cfg.showStatusBadge = false;

	WayfarerAccess::Render::StatusPillInfo st{ .visionMode = cfg.visionMode, .flashLimiterOn = true };
	REQUIRE(renderer.Render(rtv.Get(), rtTex.Get(), kW, kH, cfg, false, {}, st, 1.0));
	const auto limitedR = ReadFirstPixelR(dev.Get(), ctx.Get(), rtTex.Get(), td);
	REQUIRE(limitedR < 242);
	REQUIRE(limitedR > 190);

	// Verify viewport state restored after Render()
	D3D11_VIEWPORT afterVP{};
	UINT           vpCount = 1;
	ctx->RSGetViewports(&vpCount, &afterVP);
	REQUIRE(afterVP.TopLeftX == Catch::Approx(5.0f));
	REQUIRE(afterVP.Width == Catch::Approx(120.0f));

	// 2. All vision modes (Protanopia, Deuteranopia, Tritanopia, HighContrast) run cleanly
	const float redGreen[4] = { 0.85f, 0.25f, 0.15f, 1.0f };
	for (auto mode : { WayfarerAccess::VisionMode::Protanopia,
	                   WayfarerAccess::VisionMode::Deuteranopia,
	                   WayfarerAccess::VisionMode::Tritanopia,
	                   WayfarerAccess::VisionMode::HighContrast }) {
		ctx->ClearRenderTargetView(rtv.Get(), redGreen);
		cfg.visionMode = mode;
		cfg.enableFlashLimiter = false;
		st.visionMode = mode;
		st.flashLimiterOn = false;
		REQUIRE(renderer.Render(rtv.Get(), rtTex.Get(), kW, kH, cfg, false, {}, st, 1.0));
	}

	// 3. Captions render cleanly onto dark background
	const float dark[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	ctx->ClearRenderTargetView(rtv.Get(), dark);
	WayfarerAccess::CaptionFeed feed;
	feed.Push(WayfarerAccess::CaptionCategory::Danger, WayfarerAccess::DirectionCue::Right, "ALERT", 1.0, 5.0);
	cfg.visionMode = WayfarerAccess::VisionMode::Off;
	st.visionMode = WayfarerAccess::VisionMode::Off;
	REQUIRE(renderer.Render(rtv.Get(), rtTex.Get(), kW, kH, cfg, true, feed.GetActive(1.5, 4), st, 1.5));
}
