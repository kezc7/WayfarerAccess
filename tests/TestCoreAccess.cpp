// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "WayfarerAccess/CaptionFeed.hpp"
#include "WayfarerAccess/Config.hpp"

#include <numbers>

TEST_CASE("ParseConfigText parses all accessibility sections and clamps values", "[config]")
{
	const char* ini = R"(
[General]
bEnabled = true
uLogLevel = 9
bShowStatusBadge = false

[Captions]
bEnableCaptions = true
sAnchor = TopCenter
fFontScale = 4.0
fBackgroundOpacity = 0.1
fCaptionDurationSec = 6.0
uMaxVisibleCaptions = 12
fLowVitalThresholdPct = 35

[Vision]
sVisionMode = Deuteranopia
fVisionStrength = 0.75
bEnableFlashLimiter = true
fFlashKneeLuma = 0.78
fFlashDamping = 3.0

[Speech]
bEnableTts = true
bAutoSpeakCrosshair = true
bAutoSpeakAlerts = false
iSpeechRate = 9
uSpeechVolume = 150

[Motor]
bEnableCombatSlowMo = true
fSlowMoWorldMult = 0.55
fSlowMoPlayerMult = 0.90

[Hotkeys]
uSpeechKey = 0x43
uAssistKey = 0x42
bRequireShift = true
)";
	const auto cfg = WayfarerAccess::ParseConfigText(ini);
	REQUIRE(cfg.enabled);
	REQUIRE(cfg.logLevel == 4u);
	REQUIRE_FALSE(cfg.showStatusBadge);
	REQUIRE(cfg.anchor == WayfarerAccess::CaptionAnchor::TopCenter);
	REQUIRE(cfg.fontScale == Catch::Approx(2.8f));
	REQUIRE(cfg.backgroundOpacity == Catch::Approx(0.30f));
	REQUIRE(cfg.maxVisibleCaptions == 6u);
	REQUIRE(cfg.visionMode == WayfarerAccess::VisionMode::Deuteranopia);
	REQUIRE(cfg.visionStrength == Catch::Approx(0.75f));
	REQUIRE(cfg.enableFlashLimiter);
	REQUIRE(cfg.speechRate == 5);
	REQUIRE(cfg.speechVolume == 100u);
	REQUIRE(cfg.enableCombatSlowMo);
	REQUIRE(cfg.slowMoWorldMult == Catch::Approx(0.55f));
	REQUIRE(cfg.slowMoPlayerMult == Catch::Approx(0.90f));
}

TEST_CASE("DirectionFromRelativeAngle and CompassHeadingName classify all bearings", "[captions]")
{
	constexpr float kPi = std::numbers::pi_v<float>;
	REQUIRE(WayfarerAccess::DirectionFromRelativeAngle(0.0f) == WayfarerAccess::DirectionCue::Ahead);
	REQUIRE(WayfarerAccess::DirectionFromRelativeAngle(kPi * 0.5f) == WayfarerAccess::DirectionCue::Right);
	REQUIRE(WayfarerAccess::DirectionFromRelativeAngle(-kPi * 0.5f) == WayfarerAccess::DirectionCue::Left);
	REQUIRE(WayfarerAccess::DirectionFromRelativeAngle(kPi) == WayfarerAccess::DirectionCue::Behind);

	REQUIRE(std::string(WayfarerAccess::CompassHeadingName(0.0f)) == "North");
	REQUIRE(std::string(WayfarerAccess::CompassHeadingName(kPi * 0.5f)) == "East");
	REQUIRE(std::string(WayfarerAccess::CompassHeadingName(kPi)) == "South");
	REQUIRE(std::string(WayfarerAccess::CompassHeadingName(-kPi * 0.5f)) == "West");
}

TEST_CASE("CaptionFeed deduplicates, expires, and bounds visible entries", "[captions]")
{
	WayfarerAccess::CaptionFeed feed(4, 2.0);
	REQUIRE(feed.Push(WayfarerAccess::CaptionCategory::Danger, WayfarerAccess::DirectionCue::Left, "BANDIT", 1.0, 3.0));
	REQUIRE_FALSE(feed.Push(WayfarerAccess::CaptionCategory::Danger, WayfarerAccess::DirectionCue::Left, "BANDIT", 2.0, 3.0));
	REQUIRE(feed.Push(WayfarerAccess::CaptionCategory::Danger, WayfarerAccess::DirectionCue::Left, "BANDIT", 3.5, 3.0));
	REQUIRE(feed.Push(WayfarerAccess::CaptionCategory::Dragon, WayfarerAccess::DirectionCue::Ahead, "DRAGON", 3.6, 3.0));

	const auto activeNow = feed.GetActive(3.8, 2);
	REQUIRE(activeNow.size() == 2);
	REQUIRE(activeNow.back().text == "DRAGON");

	const auto afterExpire = feed.GetActive(10.0, 4);
	REQUIRE(afterExpire.empty());
}

TEST_CASE("Speech narration formatters build clear natural screen-reader prompts", "[speech]")
{
	const auto npc = WayfarerAccess::FormatCrosshairSpeech("Bandit Chief", "actor", true, 24, 62, false, true, false, "");
	REQUIRE(npc.find("Bandit Chief") != std::string::npos);
	REQUIRE(npc.find("hostile") != std::string::npos);
	REQUIRE(npc.find("62 percent") != std::string::npos);

	const auto chest = WayfarerAccess::FormatCrosshairSpeech("Chest", "container", false, 0, 100, false, false, true, "Master");
	REQUIRE(chest.find("locked Master") != std::string::npos);

	const auto orient = WayfarerAccess::FormatOrientationSpeech("Whiterun", 0.0f, 80, 50, 90, true, 2, WayfarerAccess::DirectionCue::Behind, "snowing");
	REQUIRE(orient.find("Facing North in Whiterun") != std::string::npos);
	REQUIRE(orient.find("2 hostiles nearby, nearest behind you") != std::string::npos);
}
