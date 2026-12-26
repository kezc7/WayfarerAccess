// SPDX-License-Identifier: GPL-3.0-or-later
#include "Plugin/AccessRuntime.hpp"
#include "WayfarerAccess/Config.hpp"

#include <Windows.h>

namespace
{
	void ConfigAnchor() noexcept {}

	[[nodiscard]] spdlog::level::level_enum MapLogLevel(std::uint32_t level) noexcept
	{
		switch (level) {
		case 0:
			return spdlog::level::trace;
		case 1:
			return spdlog::level::debug;
		case 2:
			return spdlog::level::info;
		case 3:
			return spdlog::level::warn;
		case 4:
			return spdlog::level::err;
		default:
			return spdlog::level::info;
		}
	}

	[[nodiscard]] std::string SafePathUtf8(const std::filesystem::path& p)
	{
		const auto u8 = p.u8string();
		return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
	}

	std::filesystem::path ResolvePluginDir()
	{
		HMODULE mod = nullptr;
		if (::GetModuleHandleExW(
				GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				reinterpret_cast<LPCWSTR>(&ConfigAnchor),
				&mod) &&
		    mod != nullptr) {
			std::array<wchar_t, MAX_PATH> dllPath{};
			const DWORD                   len = ::GetModuleFileNameW(mod, dllPath.data(), static_cast<DWORD>(dllPath.size()));
			if (len > 0 && len < dllPath.size()) {
				return std::filesystem::path{ dllPath.data(), dllPath.data() + len }.parent_path();
			}
		}
		return std::filesystem::path{ L"Data\\SKSE\\Plugins" };
	}

	void InitializeLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			SKSE::stl::report_and_fail("WayfarerAccess: Failed to resolve SKSE log directory."sv);
		}
		std::error_code ec;
		std::filesystem::create_directories(*dir, ec);

		const auto logPath = *dir / "WayfarerAccess.log"sv;
		auto       sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(SafePathUtf8(logPath), true);
		auto       log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);

		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v"s);
		logger::info("WayfarerAccess v1.0.0 (GPL-3.0-or-later)");
	}

	void MessageHandler(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			WayfarerAccess::Plugin::OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			WayfarerAccess::Plugin::OnGameTransition();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	if (!a_skse || a_skse->IsEditor()) {
		return false;
	}

	SKSE::Init(a_skse);
	InitializeLog();

	const auto runtime = a_skse->RuntimeVersion();
	logger::info(
		"Loaded on Skyrim runtime {}.{}.{}.{}.",
		runtime.major(),
		runtime.minor(),
		runtime.patch(),
		runtime.build());

	const auto pluginDir = ResolvePluginDir();
	const auto iniPath = pluginDir / "WayfarerAccess.ini"sv;
	const auto cfg = WayfarerAccess::LoadConfigFile(iniPath);
	spdlog::set_level(MapLogLevel(cfg.logLevel));

	logger::info("Config path: {}", SafePathUtf8(iniPath));
	logger::info(
		"Enabled={} | Captions={} | Vision={} | FlashLimiter={} | TTS={} | SlowMo={}",
		cfg.enabled,
		cfg.enableCaptions,
		WayfarerAccess::VisionModeName(cfg.visionMode),
		cfg.enableFlashLimiter,
		cfg.enableTts,
		cfg.enableCombatSlowMo);

	WayfarerAccess::Plugin::Initialize(cfg);

	if (const auto messaging = SKSE::GetMessagingInterface(); messaging != nullptr) {
		messaging->RegisterListener(MessageHandler);
	}
	return true;
}
