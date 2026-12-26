// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace WayfarerAccess
{
	enum class VisionMode : std::uint32_t
	{
		Off = 0,
		Protanopia = 1,
		Deuteranopia = 2,
		Tritanopia = 3,
		HighContrast = 4
	};

	enum class CaptionAnchor : std::uint32_t
	{
		BottomCenter = 0,
		TopLeft = 1,
		TopCenter = 2
	};

	struct Config
	{
		// [General]
		bool          enabled = true;
		std::uint32_t logLevel = 2;
		bool          showStatusBadge = true;

		// [Captions]
		bool          enableCaptions = true;
		CaptionAnchor anchor = CaptionAnchor::BottomCenter;
		float         fontScale = 1.6f;
		float         backgroundOpacity = 0.86f;
		float         captionDurationSec = 4.5f;
		std::uint32_t maxVisibleCaptions = 4;
		float         lowVitalThresholdPct = 30.0f;

		// [Vision]
		VisionMode visionMode = VisionMode::Off;
		float      visionStrength = 0.85f;
		bool       enableFlashLimiter = true;
		float      flashKneeLuma = 0.80f;
		float      flashDamping = 2.2f;

		// [Speech]
		bool          enableTts = true;
		bool          autoSpeakCrosshair = false;
		bool          autoSpeakAlerts = true;
		std::int32_t  speechRate = 1;
		std::uint32_t speechVolume = 90;

		// [Motor]
		bool  enableCombatSlowMo = false;
		float slowMoWorldMult = 0.60f;
		float slowMoPlayerMult = 0.85f;

		// [Hotkeys]
		std::uint32_t speechKeyCode = 0x43;  // DX scan code F9
		std::uint32_t assistKeyCode = 0x42;  // DX scan code F8
		bool          requireShift = true;
	};

	[[nodiscard]] const char* VisionModeName(VisionMode mode) noexcept;
	[[nodiscard]] VisionMode  NextVisionMode(VisionMode mode) noexcept;
	[[nodiscard]] Config      ParseConfigText(std::string_view iniText);
	[[nodiscard]] Config      LoadConfigFile(const std::filesystem::path& path);
}
