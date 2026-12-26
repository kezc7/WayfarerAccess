// SPDX-License-Identifier: GPL-3.0-or-later
#include "WayfarerAccess/CaptionFeed.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <sstream>

namespace WayfarerAccess
{
	namespace
	{
		constexpr float kPi = std::numbers::pi_v<float>;
		constexpr float kTwoPi = 2.0f * kPi;

		[[nodiscard]] float WrapSignedPi(float rad) noexcept
		{
			if (!std::isfinite(rad)) {
				return 0.0f;
			}
			float r = std::fmod(rad + kPi, kTwoPi);
			if (r < 0.0f) {
				r += kTwoPi;
			}
			return r - kPi;
		}
	}

	const char* CategoryTag(CaptionCategory cat) noexcept
	{
		switch (cat) {
		case CaptionCategory::Danger:
			return "[DANGER]";
		case CaptionCategory::Dragon:
			return "[DRAGON]";
		case CaptionCategory::Alert:
			return "[ALERT]";
		case CaptionCategory::Stealth:
			return "[STEALTH]";
		case CaptionCategory::World:
			return "[WORLD]";
		case CaptionCategory::Item:
			return "[ITEM]";
		case CaptionCategory::System:
			return "[ACCESS]";
		}
		return "[ACCESS]";
	}

	const char* DirectionArrow(DirectionCue dir) noexcept
	{
		switch (dir) {
		case DirectionCue::Ahead:
			return "^^^";
		case DirectionCue::Left:
			return "<--";
		case DirectionCue::Right:
			return "-->";
		case DirectionCue::Behind:
			return "vvv";
		case DirectionCue::None:
			return "";
		}
		return "";
	}

	const char* DirectionWord(DirectionCue dir) noexcept
	{
		switch (dir) {
		case DirectionCue::Ahead:
			return "ahead";
		case DirectionCue::Left:
			return "to your left";
		case DirectionCue::Right:
			return "to your right";
		case DirectionCue::Behind:
			return "behind you";
		case DirectionCue::None:
			return "";
		}
		return "";
	}

	DirectionCue DirectionFromRelativeAngle(float relAngleRad) noexcept
	{
		const float a = WrapSignedPi(relAngleRad);
		const float q = kPi * 0.25f;
		const float tq = kPi * 0.75f;
		if (std::abs(a) <= q) {
			return DirectionCue::Ahead;
		}
		if (a > q && a < tq) {
			return DirectionCue::Right;
		}
		if (a < -q && a > -tq) {
			return DirectionCue::Left;
		}
		return DirectionCue::Behind;
	}

	const char* CompassHeadingName(float headingRad) noexcept
	{
		static constexpr std::array<const char*, 8> kNames = {
			"North",
			"Northeast",
			"East",
			"Southeast",
			"South",
			"Southwest",
			"West",
			"Northwest"
		};
		float wrapped = std::isfinite(headingRad) ? std::fmod(headingRad, kTwoPi) : 0.0f;
		if (wrapped < 0.0f) {
			wrapped += kTwoPi;
		}
		const int idx = static_cast<int>(std::floor((wrapped + kPi / 8.0f) / (kPi / 4.0f))) % 8;
		return kNames[static_cast<std::size_t>(idx)];
	}

	std::string FormatCrosshairSpeech(
		std::string_view name,
		std::string_view kind,
		bool             isActor,
		int              level,
		int              healthPct,
		bool             isDead,
		bool             isHostile,
		bool             isLocked,
		std::string_view lockLevel)
	{
		if (name.empty() && kind.empty()) {
			return "Nothing directly under the crosshair.";
		}
		std::ostringstream oss;
		oss << (name.empty() ? "Unnamed target" : name);
		if (isActor) {
			if (isDead) {
				oss << ", defeated";
			} else {
				if (isHostile) {
					oss << ", hostile";
				}
				if (level > 0) {
					oss << ", level " << level;
				}
				oss << ", health " << std::clamp(healthPct, 0, 100) << " percent";
			}
		} else {
			if (!kind.empty()) {
				oss << ", " << kind;
			}
			if (isLocked) {
				oss << ", locked";
				if (!lockLevel.empty()) {
					oss << " " << lockLevel;
				}
			}
		}
		oss << ".";
		return oss.str();
	}

	std::string FormatOrientationSpeech(
		std::string_view location,
		float            headingRad,
		int              healthPct,
		int              magickaPct,
		int              staminaPct,
		bool             inCombat,
		int              hostileCount,
		DirectionCue     nearestThreatDir,
		std::string_view weather)
	{
		std::ostringstream oss;
		oss << "Facing " << CompassHeadingName(headingRad);
		if (!location.empty()) {
			oss << " in " << location;
		}
		if (!weather.empty()) {
			oss << ", " << weather;
		}
		oss << ". Health " << std::clamp(healthPct, 0, 100)
		    << ", magicka " << std::clamp(magickaPct, 0, 100)
		    << ", stamina " << std::clamp(staminaPct, 0, 100) << " percent.";
		if (hostileCount > 0) {
			oss << " " << hostileCount << (hostileCount == 1 ? " hostile" : " hostiles") << " nearby";
			if (nearestThreatDir != DirectionCue::None) {
				oss << ", nearest " << DirectionWord(nearestThreatDir);
			}
			oss << ".";
		} else if (inCombat) {
			oss << " In combat.";
		} else {
			oss << " Area is clear.";
		}
		return oss.str();
	}

	CaptionFeed::CaptionFeed(std::size_t maxStored, double dedupCooldownSec) :
		maxStored_(std::max<std::size_t>(1, maxStored)),
		dedupCooldownSec_(std::max(0.0, dedupCooldownSec))
	{}

	bool CaptionFeed::Push(
		CaptionCategory  category,
		DirectionCue     direction,
		std::string_view text,
		double           nowSec,
		double           durationSec)
	{
		if (text.empty()) {
			return false;
		}
		std::string key;
		key.push_back(static_cast<char>('0' + static_cast<int>(category)));
		key.push_back('|');
		key.append(text);

		std::scoped_lock lock(mutex_);
		if (const auto it = lastSeenSec_.find(key); it != lastSeenSec_.end()) {
			if ((nowSec - it->second) < dedupCooldownSec_) {
				return false;
			}
		}
		lastSeenSec_[key] = nowSec;
		// Keep dedup table bounded
		if (lastSeenSec_.size() > 64) {
			for (auto it = lastSeenSec_.begin(); it != lastSeenSec_.end();) {
				if ((nowSec - it->second) > 15.0) {
					it = lastSeenSec_.erase(it);
				} else {
					++it;
				}
			}
		}

		entries_.push_back(CaptionEntry{
			.category = category,
			.direction = direction,
			.text = std::string(text),
			.createdTimeSec = nowSec,
			.expiresTimeSec = nowSec + std::max(0.5, durationSec)
		});
		while (entries_.size() > maxStored_) {
			entries_.pop_front();
		}
		return true;
	}

	std::vector<CaptionEntry> CaptionFeed::GetActive(double nowSec, std::size_t maxVisible)
	{
		std::scoped_lock lock(mutex_);
		while (!entries_.empty() && entries_.front().expiresTimeSec <= nowSec) {
			entries_.pop_front();
		}
		std::vector<CaptionEntry> out;
		out.reserve(std::min(maxVisible, entries_.size()));
		for (auto it = entries_.rbegin(); it != entries_.rend() && out.size() < maxVisible; ++it) {
			if (it->expiresTimeSec > nowSec) {
				out.push_back(*it);
			}
		}
		std::reverse(out.begin(), out.end());
		return out;
	}

	void CaptionFeed::Clear()
	{
		std::scoped_lock lock(mutex_);
		entries_.clear();
		lastSeenSec_.clear();
	}

	std::size_t CaptionFeed::Size() const
	{
		std::scoped_lock lock(mutex_);
		return entries_.size();
	}
}
