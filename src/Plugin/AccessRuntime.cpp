// SPDX-License-Identifier: GPL-3.0-or-later
#include "Plugin/AccessRuntime.hpp"

#include "WayfarerAccess/CaptionFeed.hpp"
#include "WayfarerAccess/RendererD3D11.hpp"
#include "WayfarerAccess/SpeechEngine.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <numbers>

namespace WayfarerAccess::Plugin
{
	namespace
	{
		using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
		using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

		struct AccessState
		{
			Config                                config{};
			CaptionFeed                           captions{ 16, 2.2 };
			Speech::SpeechEngine                  speech{};
			std::atomic<std::uint32_t>            visionMode{ 0 };
			std::atomic<bool>                     flashLimiterOn{ true };
			std::atomic<bool>                     captionsOn{ true };
			std::atomic<bool>                     slowMoEnabled{ false };
			std::atomic<bool>                     weOwnSlowMo{ false };
			std::atomic<bool>                     hudVisible{ false };
			std::atomic<bool>                     taskQueued{ false };
			std::atomic<bool>                     hooksInstalled{ false };
			std::atomic<bool>                     sinksInstalled{ false };
			std::atomic<bool>                     shuttingDown{ false };

			// Change-detection cache (game thread only)
			bool        prevInCombat = false;
			bool        prevSneaking = false;
			bool        prevLowHP = false;
			bool        prevLowMP = false;
			bool        prevLowSP = false;
			std::string prevWeather;
			std::string prevLocation;
			std::uint32_t prevCrosshairFormId = 0;

			std::chrono::steady_clock::time_point startTime{ std::chrono::steady_clock::now() };
			std::chrono::steady_clock::time_point lastPollTime{};

			std::mutex                                     renderMutex{};
			Render::RendererD3D11                          renderer{};
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView> backbufferRTV{};
			Microsoft::WRL::ComPtr<ID3D11Texture2D>        backbufferTex{};
			float                                          rtvWidth = 0.0f;
			float                                          rtvHeight = 0.0f;

			PresentFn       origPresent = nullptr;
			ResizeBuffersFn origResizeBuffers = nullptr;
			void**          swapVtable = nullptr;
		};

		AccessState g_state{};

		[[nodiscard]] double NowSec()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_state.startTime).count();
		}

		[[nodiscard]] std::string SafeCStr(const char* s)
		{
			return s ? std::string{ s } : std::string{};
		}

		[[nodiscard]] float GetVitalPct(RE::ActorValueOwner* owner, RE::ActorValue av)
		{
			if (!owner) {
				return 100.0f;
			}
			const float maxV = owner->GetPermanentActorValue(av);
			if (maxV <= 0.01f) {
				return 100.0f;
			}
			return std::clamp((owner->GetActorValue(av) / maxV) * 100.0f, 0.0f, 100.0f);
		}

		[[nodiscard]] bool ContainsInsensitive(std::string_view hay, std::string_view needle)
		{
			if (hay.empty() || needle.empty()) {
				return false;
			}
			auto it = std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), [](char a, char b) {
				return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
			});
			return it != hay.end();
		}

		[[nodiscard]] bool ShouldShowCaptionsAndSlowMo()
		{
			auto* ui = RE::UI::GetSingleton();
			if (!ui || ui->GameIsPaused() || !ui->IsMenuOpen(RE::HUDMenu::MENU_NAME)) {
				return false;
			}
			static constexpr std::array<std::string_view, 16> kBlocking = {
				RE::MainMenu::MENU_NAME,
				RE::LoadingMenu::MENU_NAME,
				RE::MapMenu::MENU_NAME,
				RE::InventoryMenu::MENU_NAME,
				RE::MagicMenu::MENU_NAME,
				RE::JournalMenu::MENU_NAME,
				RE::DialogueMenu::MENU_NAME,
				RE::ContainerMenu::MENU_NAME,
				RE::BarterMenu::MENU_NAME,
				RE::TweenMenu::MENU_NAME,
				RE::LockpickingMenu::MENU_NAME,
				RE::FavoritesMenu::MENU_NAME,
				RE::Console::MENU_NAME,
				RE::RaceSexMenu::MENU_NAME,
				RE::CraftingMenu::MENU_NAME,
				RE::SleepWaitMenu::MENU_NAME
			};
			for (const auto m : kBlocking) {
				if (ui->IsMenuOpen(m)) {
					return false;
				}
			}
			return true;
		}

		void ReleaseSlowMoIfOwned()
		{
			if (!g_state.weOwnSlowMo.exchange(false, std::memory_order_acq_rel)) {
				return;
			}
			if (auto* vats = RE::VATS::GetSingleton()) {
				vats->SetMagicTimeSlowdown(0.0f, 0.0f);
			}
		}

		void UpdateSlowMo(bool inCombat, bool hudVisible)
		{
			const bool want = g_state.slowMoEnabled.load(std::memory_order_relaxed) && inCombat && hudVisible;
			auto*      vats = RE::VATS::GetSingleton();
			if (!vats) {
				return;
			}
			if (want) {
				if (!g_state.weOwnSlowMo.load(std::memory_order_relaxed)) {
					// Do not fight vanilla Slow Time shouts or other time effects
					if (vats->magicTimeSlowdown <= 0.001f) {
						vats->SetMagicTimeSlowdown(g_state.config.slowMoWorldMult, g_state.config.slowMoPlayerMult);
						g_state.weOwnSlowMo.store(true, std::memory_order_release);
					}
				}
			} else {
				ReleaseSlowMoIfOwned();
			}
		}

		void PushCaptionAndMaybeSpeak(
			CaptionCategory  cat,
			DirectionCue     dir,
			std::string_view text,
			bool             speak,
			bool             urgent = false)
		{
			const double now = NowSec();
			if (g_state.captions.Push(cat, dir, text, now, g_state.config.captionDurationSec)) {
				if (speak && g_state.config.enableTts && g_state.config.autoSpeakAlerts) {
					std::string spoken{ text };
					if (dir != DirectionCue::None) {
						spoken += " ";
						spoken += DirectionWord(dir);
					}
					g_state.speech.Speak(spoken, urgent);
				}
			}
		}

		std::string ReadCurrentCrosshairSpeech(std::uint32_t& outFormId)
		{
			outFormId = 0;
			auto* pick = RE::CrosshairPickData::GetSingleton();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!pick) {
				return "Nothing directly under the crosshair.";
			}
			RE::TESObjectREFRPtr refPtr = pick->targetActor.get();
			if (!refPtr) {
				refPtr = pick->target.get();
			}
			auto* ref = refPtr.get();
			if (!ref) {
				return "Nothing directly under the crosshair.";
			}
			outFormId = ref->GetFormID();
			std::string name = SafeCStr(ref->GetDisplayFullName());
			if (name.empty()) {
				name = SafeCStr(ref->GetName());
			}
			if (auto* actor = ref->As<RE::Actor>()) {
				const int hp = static_cast<int>(std::round(GetVitalPct(actor->AsActorValueOwner(), RE::ActorValue::kHealth)));
				return FormatCrosshairSpeech(
					name,
					"actor",
					true,
					actor->GetLevel(),
					hp,
					actor->IsDead(),
					player ? actor->IsHostileToActor(player) : false,
					false,
					"");
			}
			std::string kind = "object";
			if (auto* base = ref->GetBaseObject()) {
				switch (base->GetFormType()) {
				case RE::FormType::Door:
					kind = "door";
					break;
				case RE::FormType::Container:
					kind = "container";
					break;
				case RE::FormType::Book:
					kind = "book";
					break;
				case RE::FormType::Weapon:
					kind = "weapon";
					break;
				case RE::FormType::Armor:
					kind = "armor";
					break;
				case RE::FormType::Activator:
					kind = "activator";
					break;
				default:
					kind = "object";
					break;
				}
			}
			const bool locked = ref->IsLocked();
			return FormatCrosshairSpeech(name, kind, false, 0, 100, false, false, locked, "");
		}

		void SpeakOrientationBrief()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			std::string loc;
			if (auto* l = player->GetCurrentLocation()) {
				loc = SafeCStr(l->GetName());
			} else if (auto* c = player->GetParentCell()) {
				loc = SafeCStr(c->GetName());
			}
			std::string weather;
			if (auto* sky = RE::Sky::GetSingleton()) {
				if (sky->mode.get() == RE::Sky::Mode::kInterior) {
					weather = "indoors";
				} else if (sky->IsSnowing()) {
					weather = "snowing";
				} else if (sky->IsRaining()) {
					weather = "raining";
				} else {
					weather = "clear sky";
				}
			}

			auto* av = player->AsActorValueOwner();
			const int hp = static_cast<int>(std::round(GetVitalPct(av, RE::ActorValue::kHealth)));
			const int mp = static_cast<int>(std::round(GetVitalPct(av, RE::ActorValue::kMagicka)));
			const int sp = static_cast<int>(std::round(GetVitalPct(av, RE::ActorValue::kStamina)));

			int          hostiles = 0;
			float        bestDistSq = 1e20f;
			DirectionCue nearestDir = DirectionCue::None;
			const auto   pPos = player->GetPosition();
			const float  heading = player->GetAngleZ();
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& h : lists->highActorHandles) {
					auto ptr = h.get();
					auto* a = ptr.get();
					if (!a || a == player || a->IsDead() || !a->IsHostileToActor(player)) {
						continue;
					}
					const auto  tPos = a->GetPosition();
					const float dSq = tPos.GetSquaredDistance(pPos);
					if (dSq > 3200.0f * 3200.0f) {
						continue;
					}
					++hostiles;
					if (dSq < bestDistSq) {
						bestDistSq = dSq;
						const float bearing = std::atan2(tPos.x - pPos.x, tPos.y - pPos.y);
						nearestDir = DirectionFromRelativeAngle(bearing - heading);
					}
				}
			}

			const std::string text = FormatOrientationSpeech(loc, heading, hp, mp, sp, player->IsInCombat(), hostiles, nearestDir, weather);
			g_state.speech.Speak(text, true);
			g_state.captions.Push(CaptionCategory::System, nearestDir, text.substr(0, std::min<std::size_t>(52, text.size())), NowSec(), g_state.config.captionDurationSec);
		}

		void PollGameStateOnMainThread()
		{
			const bool visible = ShouldShowCaptionsAndSlowMo();
			g_state.hudVisible.store(visible, std::memory_order_relaxed);

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!visible || !player) {
				ReleaseSlowMoIfOwned();
				g_state.taskQueued.store(false, std::memory_order_release);
				return;
			}

			const bool inCombat = player->IsInCombat();
			const bool sneaking = player->IsSneaking();
			UpdateSlowMo(inCombat, visible);

			if (inCombat && !g_state.prevInCombat) {
				PushCaptionAndMaybeSpeak(CaptionCategory::Danger, DirectionCue::None, "COMBAT STARTED", true, true);
			} else if (!inCombat && g_state.prevInCombat) {
				PushCaptionAndMaybeSpeak(CaptionCategory::System, DirectionCue::None, "COMBAT ENDED", false);
			}
			g_state.prevInCombat = inCombat;

			if (sneaking != g_state.prevSneaking) {
				PushCaptionAndMaybeSpeak(CaptionCategory::Stealth, DirectionCue::None, sneaking ? "CROUCHING" : "STANDING", false);
				g_state.prevSneaking = sneaking;
			}

			auto* av = player->AsActorValueOwner();
			const float hp = GetVitalPct(av, RE::ActorValue::kHealth);
			const float mp = GetVitalPct(av, RE::ActorValue::kMagicka);
			const float sp = GetVitalPct(av, RE::ActorValue::kStamina);
			const float thresh = g_state.config.lowVitalThresholdPct;

			const bool lowHP = hp <= thresh;
			const bool lowMP = mp <= thresh;
			const bool lowSP = sp <= thresh;
			if (lowHP && !g_state.prevLowHP) {
				PushCaptionAndMaybeSpeak(CaptionCategory::Alert, DirectionCue::None, "LOW HEALTH", true, true);
			}
			if (lowMP && !g_state.prevLowMP) {
				PushCaptionAndMaybeSpeak(CaptionCategory::Alert, DirectionCue::None, "LOW MAGICKA", false);
			}
			if (lowSP && !g_state.prevLowSP) {
				PushCaptionAndMaybeSpeak(CaptionCategory::Alert, DirectionCue::None, "LOW STAMINA", false);
			}
			g_state.prevLowHP = lowHP;
			g_state.prevLowMP = lowMP;
			g_state.prevLowSP = lowSP;

			std::string weather = "CLEAR";
			if (auto* sky = RE::Sky::GetSingleton()) {
				if (sky->mode.get() == RE::Sky::Mode::kInterior) {
					weather = "INTERIOR";
				} else if (sky->IsSnowing()) {
					weather = "SNOWFALL";
				} else if (sky->IsRaining()) {
					weather = "RAIN";
				}
			}
			if (!g_state.prevWeather.empty() && weather != g_state.prevWeather && weather != "INTERIOR") {
				PushCaptionAndMaybeSpeak(CaptionCategory::World, DirectionCue::None, weather, false);
			}
			g_state.prevWeather = weather;

			std::string loc;
			if (auto* l = player->GetCurrentLocation()) {
				loc = SafeCStr(l->GetName());
			}
			if (!loc.empty() && loc != g_state.prevLocation) {
				g_state.prevLocation = loc;
				PushCaptionAndMaybeSpeak(CaptionCategory::World, DirectionCue::None, loc, false);
			}

			// Directional combat & dragon audio cues
			const auto  pPos = player->GetPosition();
			const float heading = player->GetAngleZ();
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				bool        foundAttacking = false;
				bool        foundDragon = false;
				float       bestAtkDistSq = 1e20f;
				DirectionCue atkDir = DirectionCue::None;
				DirectionCue dragonDir = DirectionCue::None;

				for (const auto& h : lists->highActorHandles) {
					auto ptr = h.get();
					auto* a = ptr.get();
					if (!a || a == player || a->IsDead() || !a->IsHostileToActor(player)) {
						continue;
					}
					const auto  tPos = a->GetPosition();
					const float dSq = tPos.GetSquaredDistance(pPos);
					if (dSq > 3200.0f * 3200.0f) {
						continue;
					}
					const float bearing = std::atan2(tPos.x - pPos.x, tPos.y - pPos.y);
					const auto  dir = DirectionFromRelativeAngle(bearing - heading);
					if (auto* race = a->GetRace()) {
						if (ContainsInsensitive(SafeCStr(race->GetName()), "dragon")) {
							foundDragon = true;
							dragonDir = dir;
						}
					}
					if (a->IsInCombat() && dSq < bestAtkDistSq) {
						bestAtkDistSq = dSq;
						foundAttacking = true;
						atkDir = dir;
					}
				}

				if (foundDragon) {
					PushCaptionAndMaybeSpeak(CaptionCategory::Dragon, dragonDir, "DRAGON NEARBY", true, false);
				} else if (foundAttacking) {
					PushCaptionAndMaybeSpeak(CaptionCategory::Danger, atkDir, "HOSTILE ATTACKING", false);
				}
			}

			if (g_state.config.enableTts && g_state.config.autoSpeakCrosshair) {
				std::uint32_t formId = 0;
				const auto    speechText = ReadCurrentCrosshairSpeech(formId);
				if (formId != 0 && formId != g_state.prevCrosshairFormId) {
					g_state.prevCrosshairFormId = formId;
					g_state.speech.Speak(speechText, false);
				} else if (formId == 0) {
					g_state.prevCrosshairFormId = 0;
				}
			}

			g_state.taskQueued.store(false, std::memory_order_release);
		}

		void MaybeQueuePollTask()
		{
			if (g_state.shuttingDown.load(std::memory_order_relaxed)) {
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (g_state.lastPollTime.time_since_epoch().count() > 0 &&
			    (now - g_state.lastPollTime) < std::chrono::milliseconds(83)) {
				return;
			}
			if (g_state.taskQueued.exchange(true, std::memory_order_acq_rel)) {
				return;
			}
			g_state.lastPollTime = now;
			if (auto* tasks = SKSE::GetTaskInterface()) {
				tasks->AddTask([]() {
					PollGameStateOnMainThread();
				});
			} else {
				g_state.taskQueued.store(false, std::memory_order_release);
			}
		}

		bool EnsureBackBuffer(IDXGISwapChain* swapChain, ID3D11Device* device)
		{
			if (g_state.backbufferRTV && g_state.backbufferTex) {
				return true;
			}
			if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(g_state.backbufferTex.ReleaseAndGetAddressOf())))) {
				return false;
			}
			D3D11_TEXTURE2D_DESC desc{};
			g_state.backbufferTex->GetDesc(&desc);
			if (FAILED(device->CreateRenderTargetView(g_state.backbufferTex.Get(), nullptr, g_state.backbufferRTV.ReleaseAndGetAddressOf()))) {
				g_state.backbufferTex.Reset();
				return false;
			}
			g_state.rtvWidth = static_cast<float>(desc.Width);
			g_state.rtvHeight = static_cast<float>(desc.Height);
			return true;
		}

		HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
		{
			if (swapChain && g_state.config.enabled && !g_state.shuttingDown.load(std::memory_order_relaxed)) {
				MaybeQueuePollTask();

				const bool           hudVis = g_state.hudVisible.load(std::memory_order_relaxed);
				const VisionMode     vMode = static_cast<VisionMode>(g_state.visionMode.load(std::memory_order_relaxed));
				const bool           flash = g_state.flashLimiterOn.load(std::memory_order_relaxed);
				const bool           capOn = g_state.captionsOn.load(std::memory_order_relaxed) && hudVis;
				const double         now = NowSec();
				const auto           active = capOn ? g_state.captions.GetActive(now, g_state.config.maxVisibleCaptions) : std::vector<CaptionEntry>{};
				const bool           anyWork = (vMode != VisionMode::Off) || flash || !active.empty() || g_state.weOwnSlowMo.load(std::memory_order_relaxed);

				if (anyWork) {
					std::scoped_lock renderLock(g_state.renderMutex);
					Microsoft::WRL::ComPtr<ID3D11Device>        dev;
					Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
					if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(dev.GetAddressOf())))) {
						dev->GetImmediateContext(ctx.GetAddressOf());
						if (ctx) {
							if (!g_state.renderer.IsInitialized()) {
								if (!g_state.renderer.Initialize(dev.Get(), ctx.Get())) {
									logger::error("Renderer init failed: {}", g_state.renderer.LastError());
								}
							}
							if (g_state.renderer.IsInitialized() && EnsureBackBuffer(swapChain, dev.Get())) {
								Render::StatusPillInfo st{
									.visionMode = vMode,
									.flashLimiterOn = flash,
									.slowMoActive = g_state.weOwnSlowMo.load(std::memory_order_relaxed),
									.ttsOn = g_state.config.enableTts
								};
								g_state.renderer.Render(
									g_state.backbufferRTV.Get(),
									g_state.backbufferTex.Get(),
									g_state.rtvWidth,
									g_state.rtvHeight,
									g_state.config,
									capOn,
									active,
									st,
									now);
							}
						}
					}
				}
			}

			return g_state.origPresent ? g_state.origPresent(swapChain, syncInterval, flags) : S_OK;
		}

		HRESULT STDMETHODCALLTYPE HookedResizeBuffers(
			IDXGISwapChain* swapChain,
			UINT            bufferCount,
			UINT            width,
			UINT            height,
			DXGI_FORMAT     newFormat,
			UINT            swapChainFlags)
		{
			{
				std::scoped_lock renderLock(g_state.renderMutex);
				g_state.renderer.OnResizeBegin();
				g_state.backbufferRTV.Reset();
				g_state.backbufferTex.Reset();
				g_state.rtvWidth = 0.0f;
				g_state.rtvHeight = 0.0f;
			}
			return g_state.origResizeBuffers
			           ? g_state.origResizeBuffers(swapChain, bufferCount, width, height, newFormat, swapChainFlags)
			           : S_OK;
		}

		bool PatchVtableSlot(void** vtable, std::size_t index, void* newFn, void** outOrig)
		{
			DWORD oldProtect = 0;
			if (!::VirtualProtect(&vtable[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
				return false;
			}
			*outOrig = vtable[index];
			vtable[index] = newFn;
			::VirtualProtect(&vtable[index], sizeof(void*), oldProtect, &oldProtect);
			return true;
		}

		class DeathSink final : public RE::BSTEventSink<RE::TESDeathEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(
				const RE::TESDeathEvent* a_event,
				RE::BSTEventSource<RE::TESDeathEvent>*) override
			{
				if (!a_event || !a_event->dead || !a_event->actorDying || !a_event->actorKiller) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* killer = a_event->actorKiller.get();
				auto* kActor = killer->As<RE::Actor>();
				if (killer != player && !(kActor && kActor->IsPlayerTeammate())) {
					return RE::BSEventNotifyControl::kContinue;
				}
				std::string name = SafeCStr(a_event->actorDying->GetDisplayFullName());
				if (name.empty()) {
					name = SafeCStr(a_event->actorDying->GetName());
				}
				if (!name.empty()) {
					PushCaptionAndMaybeSpeak(CaptionCategory::System, DirectionCue::None, "DEFEATED: " + name, false);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class EquipSink final : public RE::BSTEventSink<RE::TESEquipEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(
				const RE::TESEquipEvent* a_event,
				RE::BSTEventSource<RE::TESEquipEvent>*) override
			{
				if (!a_event || !a_event->equipped || !a_event->actor) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player || a_event->actor.get() != player) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* form = RE::TESForm::LookupByID(a_event->baseObject);
				if (!form || form->GetFormType() != RE::FormType::Weapon) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string name = SafeCStr(form->GetName());
				if (!name.empty()) {
					PushCaptionAndMaybeSpeak(CaptionCategory::Item, DirectionCue::None, "EQUIPPED: " + name, false);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(
				RE::InputEvent* const* a_event,
				RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_event || !g_state.config.enabled) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* ui = RE::UI::GetSingleton();
				if (!ui || ui->IsMenuOpen(RE::Console::MENU_NAME)) {
					return RE::BSEventNotifyControl::kContinue;
				}

				for (auto* ev = *a_event; ev != nullptr; ev = ev->next) {
					const auto* btn = ev->AsButtonEvent();
					if (!btn || !btn->IsDown() || btn->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
						continue;
					}
					const bool shift = (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
					const bool ctrl = (::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
					const bool alt = (::GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
					if (g_state.config.requireShift && !shift) {
						continue;
					}

					const auto code = btn->GetIDCode();
					if (code == g_state.config.speechKeyCode) {
						if (alt) {
							const auto next = NextVisionMode(static_cast<VisionMode>(g_state.visionMode.load()));
							g_state.visionMode.store(static_cast<std::uint32_t>(next));
							const std::string msg = std::string("VISION MODE: ") + VisionModeName(next);
							g_state.captions.Push(CaptionCategory::System, DirectionCue::None, msg, NowSec(), g_state.config.captionDurationSec);
							if (g_state.config.enableTts) {
								g_state.speech.Speak(msg, true);
							}
						} else if (ctrl) {
							SpeakOrientationBrief();
						} else {
							std::uint32_t fid = 0;
							const auto    spoken = ReadCurrentCrosshairSpeech(fid);
							g_state.captions.Push(CaptionCategory::System, DirectionCue::None, spoken.substr(0, std::min<std::size_t>(56, spoken.size())), NowSec(), g_state.config.captionDurationSec);
							if (g_state.config.enableTts) {
								g_state.speech.Speak(spoken, true);
							}
						}
						break;
					}
					if (code == g_state.config.assistKeyCode) {
						if (ctrl) {
							const bool next = !g_state.captionsOn.load();
							g_state.captionsOn.store(next);
							const std::string msg = next ? "CAPTIONS ON" : "CAPTIONS OFF";
							if (next) {
								g_state.captions.Push(CaptionCategory::System, DirectionCue::None, msg, NowSec(), g_state.config.captionDurationSec);
							}
							if (g_state.config.enableTts) {
								g_state.speech.Speak(msg, true);
							}
						} else {
							const bool next = !g_state.slowMoEnabled.load();
							g_state.slowMoEnabled.store(next);
							if (!next) {
								ReleaseSlowMoIfOwned();
							}
							const std::string msg = next ? "COMBAT SLOW-MO ON" : "COMBAT SLOW-MO OFF";
							g_state.captions.Push(CaptionCategory::System, DirectionCue::None, msg, NowSec(), g_state.config.captionDurationSec);
							if (g_state.config.enableTts) {
								g_state.speech.Speak(msg, true);
							}
						}
						break;
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		DeathSink g_deathSink{};
		EquipSink g_equipSink{};
		InputSink g_inputSink{};
	}

	void Initialize(const Config& config)
	{
		g_state.config = config;
		g_state.visionMode.store(static_cast<std::uint32_t>(config.visionMode));
		g_state.flashLimiterOn.store(config.enableFlashLimiter);
		g_state.captionsOn.store(config.enableCaptions);
		g_state.slowMoEnabled.store(config.enableCombatSlowMo);
		g_state.shuttingDown.store(false);
		if (config.enableTts) {
			g_state.speech.Start(config.speechRate, config.speechVolume);
		}
	}

	void OnDataLoaded()
	{
		if (!g_state.sinksInstalled.exchange(true)) {
			if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) {
				events->AddEventSink(&g_deathSink);
				events->AddEventSink(&g_equipSink);
			}
			if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
				input->AddEventSink(&g_inputSink);
			}
		}

		if (g_state.hooksInstalled.exchange(true)) {
			return;
		}
		auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
		if (!renderer || !renderer->data.renderWindows[0].swapChain) {
			logger::error("Primary IDXGISwapChain unavailable.");
			return;
		}
		auto* swapChain = renderer->data.renderWindows[0].swapChain;
		g_state.swapVtable = *reinterpret_cast<void***>(swapChain);
		void* origP = nullptr;
		void* origR = nullptr;
		const bool okP = PatchVtableSlot(g_state.swapVtable, 8, reinterpret_cast<void*>(&HookedPresent), &origP);
		const bool okR = PatchVtableSlot(g_state.swapVtable, 13, reinterpret_cast<void*>(&HookedResizeBuffers), &origR);
		g_state.origPresent = reinterpret_cast<PresentFn>(origP);
		g_state.origResizeBuffers = reinterpret_cast<ResizeBuffersFn>(origR);

		if (okP && okR) {
			logger::info("Hooked IDXGISwapChain::Present (slot 8) and ResizeBuffers (slot 13). SAPI5 TTS available={}.", g_state.speech.IsAvailable());
		} else {
			logger::error("Failed to patch swapchain vtable (Present={}, ResizeBuffers={}).", okP, okR);
		}
	}

	void OnGameTransition()
	{
		ReleaseSlowMoIfOwned();
		g_state.captions.Clear();
		g_state.prevInCombat = false;
		g_state.prevLocation.clear();
		g_state.prevWeather.clear();
		g_state.prevCrosshairFormId = 0;
	}

	void Shutdown()
	{
		g_state.shuttingDown.store(true);
		ReleaseSlowMoIfOwned();
		g_state.speech.Stop();
		std::scoped_lock renderLock(g_state.renderMutex);
		g_state.backbufferRTV.Reset();
		g_state.backbufferTex.Reset();
		g_state.renderer.Shutdown();
	}
}
