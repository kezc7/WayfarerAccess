// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "WayfarerAccess/Config.hpp"

namespace WayfarerAccess::Plugin
{
	void Initialize(const Config& config);
	void OnDataLoaded();
	void OnGameTransition();
	void Shutdown();
}
