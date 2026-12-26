// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace WayfarerAccess
{
	enum class CaptionCategory : std::uint8_t
	{
		Danger = 0,
		Dragon = 1,
		Alert = 2,
		Stealth = 3,
		World = 4,
		Item = 5,
		System = 6
	};

	enum class DirectionCue : std::uint8_t
	{
		None = 0,
		Ahead = 1,
		Left = 2,
		Right = 3,
		Behind = 4
	};

	struct CaptionEntry
	{
		CaptionCategory category = CaptionCategory::System;
		DirectionCue    direction = DirectionCue::None;
		std::string     text;
		double          createdTimeSec = 0.0;
		double          expiresTimeSec = 0.0;
	};

	[[nodiscard]] const char*  CategoryTag(CaptionCategory cat) noexcept;
	[[nodiscard]] const char*  DirectionArrow(DirectionCue dir) noexcept;
	[[nodiscard]] const char*  DirectionWord(DirectionCue dir) noexcept;
	[[nodiscard]] DirectionCue DirectionFromRelativeAngle(float relAngleRad) noexcept;
	[[nodiscard]] const char*  CompassHeadingName(float headingRad) noexcept;

	[[nodiscard]] std::string FormatCrosshairSpeech(
		std::string_view name,
		std::string_view kind,
		bool             isActor,
		int              level,
		int              healthPct,
		bool             isDead,
		bool             isHostile,
		bool             isLocked,
		std::string_view lockLevel);

	[[nodiscard]] std::string FormatOrientationSpeech(
		std::string_view location,
		float            headingRad,
		int              healthPct,
		int              magickaPct,
		int              staminaPct,
		bool             inCombat,
		int              hostileCount,
		DirectionCue     nearestThreatDir,
		std::string_view weather);

	class CaptionFeed
	{
	public:
		explicit CaptionFeed(std::size_t maxStored = 16, double dedupCooldownSec = 2.0);

		bool Push(
			CaptionCategory  category,
			DirectionCue     direction,
			std::string_view text,
			double           nowSec,
			double           durationSec);

		[[nodiscard]] std::vector<CaptionEntry> GetActive(double nowSec, std::size_t maxVisible);
		void                                    Clear();
		[[nodiscard]] std::size_t               Size() const;

	private:
		mutable std::mutex                      mutex_;
		std::size_t                             maxStored_;
		double                                  dedupCooldownSec_;
		std::deque<CaptionEntry>                entries_;
		std::unordered_map<std::string, double> lastSeenSec_;
	};
}
