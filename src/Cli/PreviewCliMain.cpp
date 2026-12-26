// SPDX-License-Identifier: GPL-3.0-or-later
#include "WayfarerAccess/CaptionFeed.hpp"
#include "WayfarerAccess/Config.hpp"
#include "WayfarerAccess/RendererD3D11.hpp"
#include "WayfarerAccess/SpeechEngine.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	std::uint32_t Crc32(const std::uint8_t* data, std::size_t len)
	{
		std::uint32_t c = 0xFFFFFFFFu;
		for (std::size_t i = 0; i < len; ++i) {
			c ^= data[i];
			for (int k = 0; k < 8; ++k) {
				c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
			}
		}
		return ~c;
	}

	std::uint32_t Adler32(const std::uint8_t* data, std::size_t len)
	{
		std::uint32_t s1 = 1u;
		std::uint32_t s2 = 0u;
		for (std::size_t i = 0; i < len; ++i) {
			s1 = (s1 + data[i]) % 65521u;
			s2 = (s2 + s1) % 65521u;
		}
		return (s2 << 16) | s1;
	}

	void WriteBE32(std::vector<std::uint8_t>& out, std::uint32_t v)
	{
		out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
		out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
		out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
		out.push_back(static_cast<std::uint8_t>(v & 0xFF));
	}

	void WritePngChunk(std::vector<std::uint8_t>& out, const char type[4], const std::vector<std::uint8_t>& data)
	{
		WriteBE32(out, static_cast<std::uint32_t>(data.size()));
		const std::size_t crcStart = out.size();
		out.insert(out.end(), type, type + 4);
		out.insert(out.end(), data.begin(), data.end());
		WriteBE32(out, Crc32(out.data() + crcStart, out.size() - crcStart));
	}

	bool WriteRgbaPng(const std::filesystem::path& path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint8_t>& rgba)
	{
		std::vector<std::uint8_t> raw;
		raw.reserve(static_cast<std::size_t>(h) * (1u + static_cast<std::size_t>(w) * 4u));
		for (std::uint32_t y = 0; y < h; ++y) {
			raw.push_back(0);
			const auto rowOff = static_cast<std::size_t>(y) * w * 4u;
			raw.insert(raw.end(), rgba.begin() + static_cast<std::ptrdiff_t>(rowOff), rgba.begin() + static_cast<std::ptrdiff_t>(rowOff + w * 4u));
		}

		std::vector<std::uint8_t> z = { 0x78, 0x01 };
		std::size_t               pos = 0;
		while (pos < raw.size()) {
			const std::size_t chunk = std::min<std::size_t>(65535u, raw.size() - pos);
			const bool        last = (pos + chunk == raw.size());
			z.push_back(last ? 0x01 : 0x00);
			const std::uint16_t len16 = static_cast<std::uint16_t>(chunk);
			const std::uint16_t nlen16 = static_cast<std::uint16_t>(~len16);
			z.push_back(static_cast<std::uint8_t>(len16 & 0xFF));
			z.push_back(static_cast<std::uint8_t>((len16 >> 8) & 0xFF));
			z.push_back(static_cast<std::uint8_t>(nlen16 & 0xFF));
			z.push_back(static_cast<std::uint8_t>((nlen16 >> 8) & 0xFF));
			z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + chunk));
			pos += chunk;
		}
		WriteBE32(z, Adler32(raw.data(), raw.size()));

		std::vector<std::uint8_t> png = { 137, 80, 78, 71, 13, 10, 26, 10 };
		std::vector<std::uint8_t> ihdr;
		WriteBE32(ihdr, w);
		WriteBE32(ihdr, h);
		ihdr.insert(ihdr.end(), { 8, 6, 0, 0, 0 });
		WritePngChunk(png, "IHDR", ihdr);
		WritePngChunk(png, "IDAT", z);
		WritePngChunk(png, "IEND", {});

		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out) {
			return false;
		}
		out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
		return out.good();
	}

	int RunPreview(const std::filesystem::path& outPath)
	{
		constexpr UINT kW = 1280;
		constexpr UINT kH = 720;

		Microsoft::WRL::ComPtr<ID3D11Device>        dev;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
		D3D_FEATURE_LEVEL                           fl{};
		if (FAILED(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, dev.GetAddressOf(), &fl, ctx.GetAddressOf()))) {
			std::cerr << "D3D11CreateDevice(WARP) failed.\n";
			return 1;
		}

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
		if (FAILED(dev->CreateTexture2D(&td, nullptr, rtTex.GetAddressOf())) ||
		    FAILED(dev->CreateRenderTargetView(rtTex.Get(), nullptr, rtv.GetAddressOf()))) {
			std::cerr << "Failed to create RT.\n";
			return 1;
		}

		// Scenic dusk Skyrim backdrop with a bright lightning-flash burst at upper-right to showcase the flash limiter!
		std::vector<std::uint8_t> bg(static_cast<std::size_t>(kW) * kH * 4u);
		for (UINT y = 0; y < kH; ++y) {
			const float fy = static_cast<float>(y) / static_cast<float>(kH - 1);
			for (UINT x = 0; x < kW; ++x) {
				const float fx = static_cast<float>(x) / static_cast<float>(kW - 1);
				const float ridge = 0.54f + 0.05f * std::sin(fx * 11.0f) + 0.025f * std::sin(fx * 27.0f);
				float       r = 0.14f + 0.18f * fy;
				float       g = 0.16f + 0.12f * fy;
				float       b = 0.25f + 0.06f * (1.0f - fy);
				if (fy > ridge) {
					r = 0.09f + 0.08f * (1.0f - fy);
					g = 0.13f + 0.06f * (1.0f - fy);
					b = 0.11f;
				}
				// Simulated bright lightning flash orb
				const float dx = (fx - 0.78f) * 1.6f;
				const float dy = fy - 0.24f;
				const float flash = std::exp(-(dx * dx + dy * dy) * 28.0f);
				r = std::min(1.0f, r + flash * 1.2f);
				g = std::min(1.0f, g + flash * 1.1f);
				b = std::min(1.0f, b + flash * 1.0f);

				// Subtle red/green potion/enemy swatches near upper-left for Daltonization visibility
				if (y >= 40 && y < 100 && x >= 40 && x < 240) {
					if (x < 106) {
						r = 0.85f; g = 0.16f; b = 0.14f;
					} else if (x < 172) {
						r = 0.18f; g = 0.78f; b = 0.22f;
					} else {
						r = 0.18f; g = 0.44f; b = 0.90f;
					}
				}

				const auto idx = (static_cast<std::size_t>(y) * kW + x) * 4u;
				bg[idx + 0] = static_cast<std::uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
				bg[idx + 1] = static_cast<std::uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
				bg[idx + 2] = static_cast<std::uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
				bg[idx + 3] = 255;
			}
		}
		ctx->UpdateSubresource(rtTex.Get(), 0, nullptr, bg.data(), kW * 4u, 0);

		WayfarerAccess::Render::RendererD3D11 renderer;
		if (!renderer.Initialize(dev.Get(), ctx.Get())) {
			std::cerr << "Renderer init failed: " << renderer.LastError() << "\n";
			return 1;
		}

		WayfarerAccess::Config cfg{};
		cfg.visionMode = WayfarerAccess::VisionMode::Deuteranopia;
		cfg.enableFlashLimiter = true;

		WayfarerAccess::CaptionFeed feed;
		feed.Push(WayfarerAccess::CaptionCategory::Dragon, WayfarerAccess::DirectionCue::Ahead, "DRAGON NEARBY", 1.0, 5.0);
		feed.Push(WayfarerAccess::CaptionCategory::Danger, WayfarerAccess::DirectionCue::Behind, "HOSTILE ATTACKING", 1.2, 5.0);
		feed.Push(WayfarerAccess::CaptionCategory::Alert, WayfarerAccess::DirectionCue::None, "LOW HEALTH (26%)", 1.4, 5.0);
		feed.Push(WayfarerAccess::CaptionCategory::World, WayfarerAccess::DirectionCue::None, "SNOWFALL", 1.6, 5.0);

		WayfarerAccess::Render::StatusPillInfo status{
			.visionMode = cfg.visionMode,
			.flashLimiterOn = true,
			.slowMoActive = true,
			.ttsOn = true
		};

		if (!renderer.Render(rtv.Get(), rtTex.Get(), static_cast<float>(kW), static_cast<float>(kH), cfg, true, feed.GetActive(2.0, 4), status, 2.0)) {
			std::cerr << "Render failed.\n";
			return 1;
		}

		td.Usage = D3D11_USAGE_STAGING;
		td.BindFlags = 0;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, staging.GetAddressOf()))) {
			return 1;
		}
		ctx->CopyResource(staging.Get(), rtTex.Get());

		D3D11_MAPPED_SUBRESOURCE map{};
		if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) {
			return 1;
		}
		std::vector<std::uint8_t> out(static_cast<std::size_t>(kW) * kH * 4u);
		for (UINT y = 0; y < kH; ++y) {
			const auto* s = static_cast<const std::uint8_t*>(map.pData) + static_cast<std::size_t>(y) * map.RowPitch;
			auto*       d = out.data() + static_cast<std::size_t>(y) * kW * 4u;
			std::copy(s, s + kW * 4u, d);
		}
		ctx->Unmap(staging.Get(), 0);

		if (!WriteRgbaPng(outPath, kW, kH, out)) {
			std::cerr << "Failed to write PNG.\n";
			return 1;
		}
		std::cout << "Wrote real D3D11 WARP preview: " << outPath.string() << "\n";
		return 0;
	}
}

int main(int argc, char** argv)
{
	if (argc >= 3 && std::string(argv[1]) == "--preview") {
		return RunPreview(argv[2]);
	}
	if (argc >= 3 && std::string(argv[1]) == "--speak") {
		WayfarerAccess::Speech::SpeechEngine tts;
		tts.SpeakBlockingForCli(argv[2], 1, 90);
		std::cout << "Spoke via Windows SAPI5.\n";
		return 0;
	}
	std::cout
		<< "WayfarerAccessTest v1.0.0 (GPL-3.0-or-later)\n"
		<< "Usage:\n"
		<< "  WayfarerAccessTest.exe --preview <out.png>   Render real D3D11 WARP preview\n"
		<< "  WayfarerAccessTest.exe --speak \"<text>\"      Test Windows SAPI5 text-to-speech\n";
	return 0;
}
