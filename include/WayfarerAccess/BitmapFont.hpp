// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>

namespace WayfarerAccess
{
	struct Glyph5x7
	{
		std::array<std::uint8_t, 7> rows{};
	};

	[[nodiscard]] Glyph5x7 GetGlyph5x7(char ch) noexcept;
}
