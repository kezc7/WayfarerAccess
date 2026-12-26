// SPDX-License-Identifier: GPL-3.0-or-later
#include "WayfarerAccess/Config.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>

namespace WayfarerAccess
{
	namespace
	{
		[[nodiscard]] std::string TrimCopy(std::string_view sv)
		{
			std::size_t s = 0;
			while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s]))) {
				++s;
			}
			std::size_t e = sv.size();
			while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1]))) {
				--e;
			}
			return std::string{ sv.substr(s, e - s) };
		}

		[[nodiscard]] std::string ToLowerCopy(std::string_view sv)
		{
			std::string out{ sv };
			std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
				return static_cast<char>(std::tolower(c));
			});
			return out;
		}

		[[nodiscard]] bool ParseBool(std::string_view v, bool fallback)
		{
			const auto low = ToLowerCopy(TrimCopy(v));
			if (low == "true" || low == "1" || low == "yes" || low == "on") {
				return true;
			}
			if (low == "false" || low == "0" || low == "no" || low == "off") {
				return false;
			}
			return fallback;
		}

		[[nodiscard]] std::uint32_t ParseUInt(std::string_view v, std::uint32_t fallback)
		{
			const auto t = TrimCopy(v);
			if (t.empty()) {
				return fallback;
			}
			int              base = 10;
			std::string_view d = t;
			if (d.size() > 2 && d[0] == '0' && (d[1] == 'x' || d[1] == 'X')) {
				base = 16;
				d.remove_prefix(2);
			}
			std::uint32_t val = 0;
			const auto [ptr, ec] = std::from_chars(d.data(), d.data() + d.size(), val, base);
			if (ec != std::errc{} || ptr != d.data() + d.size()) {
				return fallback;
			}
			return val;
		}

		[[nodiscard]] std::int32_t ParseInt(std::string_view v, std::int32_t fallback)
		{
			const auto t = TrimCopy(v);
			if (t.empty()) {
				return fallback;
			}
			std::int32_t val = 0;
			const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), val, 10);
			if (ec != std::errc{} || ptr != t.data() + t.size()) {
				return fallback;
			}
			return val;
		}

		[[nodiscard]] float ParseFloat(std::string_view v, float fallback)
		{
			const auto t = TrimCopy(v);
			if (t.empty()) {
				return fallback;
			}
			try {
				std::size_t idx = 0;
				const float parsed = std::stof(t, &idx);
				if (idx == t.size()) {
					return parsed;
				}
			} catch (...) {
			}
			return fallback;
		}

		void StripInlineComment(std::string& v)
		{
			for (std::size_t i = 0; i < v.size(); ++i) {
				if ((v[i] == ';' || v[i] == '#') && (i == 0 || std::isspace(static_cast<unsigned char>(v[i - 1])))) {
					v.resize(i);
					break;
				}
			}
		}
	}

	const char* VisionModeName(VisionMode mode) noexcept
	{
		switch (mode) {
		case VisionMode::Off:
			return "Off";
		case VisionMode::Protanopia:
			return "Protanopia";
		case VisionMode::Deuteranopia:
			return "Deuteranopia";
		case VisionMode::Tritanopia:
			return "Tritanopia";
		case VisionMode::HighContrast:
			return "High-Contrast";
		}
		return "Off";
	}

	VisionMode NextVisionMode(VisionMode mode) noexcept
	{
		return static_cast<VisionMode>((static_cast<std::uint32_t>(mode) + 1u) % 5u);
	}

	Config ParseConfigText(std::string_view iniText)
	{
		Config             cfg{};
		std::string        section;
		std::istringstream ss{ std::string{ iniText } };
		std::string        line;

		while (std::getline(ss, line)) {
			if (!line.empty() && line.back() == '\r') {
				line.pop_back();
			}
			if (line.size() >= 3 &&
			    static_cast<unsigned char>(line[0]) == 0xEF &&
			    static_cast<unsigned char>(line[1]) == 0xBB &&
			    static_cast<unsigned char>(line[2]) == 0xBF) {
				line.erase(0, 3);
			}
			auto t = TrimCopy(line);
			if (t.empty() || t[0] == ';' || t[0] == '#') {
				continue;
			}
			if (t.front() == '[' && t.back() == ']') {
				section = ToLowerCopy(TrimCopy(t.substr(1, t.size() - 2)));
				continue;
			}
			const auto eq = t.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			const auto key = ToLowerCopy(TrimCopy(t.substr(0, eq)));
			std::string val = t.substr(eq + 1);
			StripInlineComment(val);
			val = TrimCopy(val);

			if (section == "general") {
				if (key == "benabled") {
					cfg.enabled = ParseBool(val, cfg.enabled);
				} else if (key == "uloglevel") {
					cfg.logLevel = std::clamp(ParseUInt(val, cfg.logLevel), 0u, 4u);
				} else if (key == "bshowstatusbadge") {
					cfg.showStatusBadge = ParseBool(val, cfg.showStatusBadge);
				}
			} else if (section == "captions") {
				if (key == "benablecaptions") {
					cfg.enableCaptions = ParseBool(val, cfg.enableCaptions);
				} else if (key == "sanchor") {
					const auto a = ToLowerCopy(val);
					if (a == "bottomcenter" || a == "bottom-center") {
						cfg.anchor = CaptionAnchor::BottomCenter;
					} else if (a == "topleft" || a == "top-left") {
						cfg.anchor = CaptionAnchor::TopLeft;
					} else if (a == "topcenter" || a == "top-center") {
						cfg.anchor = CaptionAnchor::TopCenter;
					}
				} else if (key == "ffontscale") {
					cfg.fontScale = std::clamp(ParseFloat(val, cfg.fontScale), 1.0f, 2.8f);
				} else if (key == "fbackgroundopacity") {
					cfg.backgroundOpacity = std::clamp(ParseFloat(val, cfg.backgroundOpacity), 0.30f, 1.0f);
				} else if (key == "fcaptiondurationsec") {
					cfg.captionDurationSec = std::clamp(ParseFloat(val, cfg.captionDurationSec), 1.5f, 12.0f);
				} else if (key == "umaxvisiblecaptions") {
					cfg.maxVisibleCaptions = std::clamp(ParseUInt(val, cfg.maxVisibleCaptions), 1u, 6u);
				} else if (key == "flowvitalthresholdpct") {
					cfg.lowVitalThresholdPct = std::clamp(ParseFloat(val, cfg.lowVitalThresholdPct), 10.0f, 60.0f);
				}
			} else if (section == "vision") {
				if (key == "svisionmode") {
					const auto m = ToLowerCopy(val);
					if (m == "off" || m == "0") {
						cfg.visionMode = VisionMode::Off;
					} else if (m == "protanopia" || m == "1") {
						cfg.visionMode = VisionMode::Protanopia;
					} else if (m == "deuteranopia" || m == "2") {
						cfg.visionMode = VisionMode::Deuteranopia;
					} else if (m == "tritanopia" || m == "3") {
						cfg.visionMode = VisionMode::Tritanopia;
					} else if (m == "highcontrast" || m == "high-contrast" || m == "4") {
						cfg.visionMode = VisionMode::HighContrast;
					}
				} else if (key == "fvisionstrength") {
					cfg.visionStrength = std::clamp(ParseFloat(val, cfg.visionStrength), 0.0f, 1.0f);
				} else if (key == "benableflashlimiter") {
					cfg.enableFlashLimiter = ParseBool(val, cfg.enableFlashLimiter);
				} else if (key == "fflashkneeluma") {
					cfg.flashKneeLuma = std::clamp(ParseFloat(val, cfg.flashKneeLuma), 0.55f, 0.95f);
				} else if (key == "fflashdamping") {
					cfg.flashDamping = std::clamp(ParseFloat(val, cfg.flashDamping), 0.5f, 6.0f);
				}
			} else if (section == "speech") {
				if (key == "benabletts") {
					cfg.enableTts = ParseBool(val, cfg.enableTts);
				} else if (key == "bautospeakcrosshair") {
					cfg.autoSpeakCrosshair = ParseBool(val, cfg.autoSpeakCrosshair);
				} else if (key == "bautospeakalerts") {
					cfg.autoSpeakAlerts = ParseBool(val, cfg.autoSpeakAlerts);
				} else if (key == "ispeechrate") {
					cfg.speechRate = std::clamp(ParseInt(val, cfg.speechRate), -5, 5);
				} else if (key == "uspeechvolume") {
					cfg.speechVolume = std::clamp(ParseUInt(val, cfg.speechVolume), 0u, 100u);
				}
			} else if (section == "motor") {
				if (key == "benablecombatslowmo") {
					cfg.enableCombatSlowMo = ParseBool(val, cfg.enableCombatSlowMo);
				} else if (key == "fslowmoworldmult") {
					cfg.slowMoWorldMult = std::clamp(ParseFloat(val, cfg.slowMoWorldMult), 0.30f, 0.90f);
				} else if (key == "fslowmoplayermult") {
					cfg.slowMoPlayerMult = std::clamp(ParseFloat(val, cfg.slowMoPlayerMult), 0.50f, 1.00f);
				}
			} else if (section == "hotkeys") {
				if (key == "uspeechkey") {
					cfg.speechKeyCode = ParseUInt(val, cfg.speechKeyCode);
				} else if (key == "uassistkey") {
					cfg.assistKeyCode = ParseUInt(val, cfg.assistKeyCode);
				} else if (key == "brequireshift") {
					cfg.requireShift = ParseBool(val, cfg.requireShift);
				}
			}
		}

		return cfg;
	}

	Config LoadConfigFile(const std::filesystem::path& path)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in) {
			return Config{};
		}
		std::ostringstream oss;
		oss << in.rdbuf();
		return ParseConfigText(oss.str());
	}
}
