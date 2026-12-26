# WayfarerAccess v1.0.0

**Comprehensive Accessibility Suite for Skyrim SE / AE / VR**

## What the Mod Does

WayfarerAccess is a zero-ESP, zero-SWF, zero-Papyrus, zero-ImGui native SKSE64 plugin that adds four independently toggleable accessibility systems:

1. **Deaf & Hard-of-Hearing — Directional Sound & Combat Closed Captions:**
   - High-contrast (WCAG AAA) dark-charcoal caption banners with category tags (`[DANGER]`, `[DRAGON]`, `[ALERT]`, `[STEALTH]`, `[WORLD]`, `[ITEM]`, `[ACCESS]`) AND directional arrow cues (`^^^` ahead, `<--` left, `-->` right, `vvv` behind) — never relying on color alone.
   - Announces combat start/end, attacking hostiles, nearby dragons, low Health/Magicka/Stamina alerts, sneak state changes, weather changes, location arrivals, weapon equips, and defeats. Scalable font (`1.0`–`2.8`).
2. **Colorblind, Low-Vision & Photosensitive — Pure D3D11 HLSL 5.0 Vision Shaders:**
   - **LMS Daltonization:** `Protanopia`, `Deuteranopia`, `Tritanopia`, plus a shadow-lifting **High-Contrast** mode.
   - **Photosensitivity Flash Limiter:** soft-knee Rec.709 luminance compressor that tames blinding lightning, explosion, and spell flashes while preserving hue and midtone clarity.
3. **Blind & Low-Vision — Asynchronous Windows SAPI5 Screen-Reader Narrator:**
   - Speaks crosshair targets (NPC name, hostility, level, health%, lock state, item type), full orientation/vitals briefs, and optional urgent combat/dragon alerts on a dedicated background thread (zero FPS stall).
4. **Motor & Reflex Assist — Safe Combat Slow-Motion Assist:**
   - Uses Skyrim's native `RE::VATS::SetMagicTimeSlowdown` (opt-in, toggleable with `Shift+F8`) to slow enemies while keeping player movement responsive, automatically resetting outside combat, in menus, on save/load, and on shutdown (and never fighting vanilla Slow Time shouts).

## Compatibility with *Journals of Jyggalag* (`JOJ - Jaiyes`)

Checked `G:\modlists\JOJ\profiles\JOJ - Jaiyes` strictly **read-only** (nothing in JOJ was modified). The list has `Floating Subtitles` and `Lingering Subtitles Fix` for dialogue, with **no** directional combat captions, **no** colorblind/Daltonization filter, **no** photosensitivity flash limiter, **no** SAPI5 screen-reader narration, and **no** combat slow-mo assist.

- Hooks `IDXGISwapChain::Present` (slot 8) and `ResizeBuffers` (slot 13) on `kDataLoaded` with full D3D11 pipeline state backup & restore — safe alongside `Community Shaders`, `Upscaling`, `Edge UI`, `Detailed MiniMap`, `TrueHUD`, `STB Widgets`, `Wheeler`, `QuickLoot IE`, and `Prisma UI`.
- Zero `.swf`, `.esp`, Papyrus, or ImGui dependencies; uses clean `Shift+F8`/`Shift+F9` hotkeys.

## How to Install and Use

1. Install `WayfarerAccess-1.0.0.zip` with **Mod Organizer 2** or **Vortex** (or copy `SKSE\Plugins\*` into `Data\SKSE\Plugins\`).
2. Requires **SKSE64** and **Address Library for SKSE Plugins**. No `.esp` is added.
3. Optional: customize defaults in `SKSE\Plugins\WayfarerAccess.ini`.

### Hotkeys

| Hotkey | Action |
| --- | --- |
| `Shift + F9` | Speak crosshair target (NPC, hostility, HP%, lock, item type) |
| `Ctrl + Shift + F9` | Speak orientation, location, weather, vitals & nearest threat |
| `Alt + Shift + F9` | Cycle Vision Mode (`Off` → `Protanopia` → `Deuteranopia` → `Tritanopia` → `High-Contrast`) |
| `Shift + F8` | Toggle Combat Slow-Motion Assist (`On` / `Off`) |
| `Ctrl + Shift + F8` | Toggle Directional Closed-Captions (`On` / `Off`) |

### Standalone Tools (`Tools\WayfarerAccessTest.exe`)

```powershell
# Render a 1280x720 D3D11 WARP preview (Deuteranopia + Flash Limiter + Closed Captions):
.\Tools\WayfarerAccessTest.exe --preview preview.png

# Test Windows SAPI5 speech synthesis outside Skyrim:
.\Tools\WayfarerAccessTest.exe --speak "Bandit Chief, hostile, level 24, health 62 percent."
```

## How It Was Tested (Verified Offline)

- **Clean C++23 Release build** (`MSVC 14.52.37025`, `/W4`, `/MD`) — 0 errors, 0 warnings.
- **Catch2 automated tests (`ctest`)**: INI parsing & clamping, directional bearing/compass math, caption deduplication/expiration/bounds, SAPI5 narration formatters, **real D3D11 WARP photosensitivity flash-limiter verification** (confirming white `1.0` flashes compress safely below `242/255`), all 4 vision modes (`Protanopia`, `Deuteranopia`, `Tritanopia`, `HighContrast`), caption rendering, and **D3D11 pipeline state restore**.
- **Visual PNG inspection**: rendered `1280×720` preview via `WayfarerAccessTest.exe --preview` and inspected directly for caption readability, contrast, arrows, flash limiting, and status pill clarity.
- **Binary inspection (`dumpbin`)**: confirmed `SKSEPlugin_Load`, `SKSEPlugin_Query`, `SKSEPlugin_Version` exports and clean Windows system / Release CRT dependencies only.
- **Package verification**: verified MO2-ready ZIP layout (`WayfarerAccess-1.0.0.zip`).

## What Has NOT Been Tested

- Live in-game launch in Skyrim SE 1.5.97 / AE 1.6.x / VR 1.4.15 alongside `JOJ - Jaiyes`'s active `Community Shaders`, `Upscaling`, `TrueHUD`, `Edge UI`, and `Detailed MiniMap`.
- Live in-game `ISpVoice` audio output alongside Skyrim's XAudio2 mixing and headphones/speakers.
- Live `RE::VATS::SetMagicTimeSlowdown` feel during intense multi-enemy combat (especially with combat overhauls in JOJ) and interaction with Slow Time shouts.
- Real HDR/borderless swapchain resize/alt-tab behavior and ultrawide caption scaling.

## Credits & License

100% clean-room original C++23 and HLSL 5.0 code built against **CommonLibSSE-NG** (alandtse `ng` branch), **spdlog**, and Windows SDK (`Direct3D 11`, `SAPI5`). Zero non-GPL-3.0 code was copied.

Licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)**. See [LICENSE](LICENSE).

---

WayfarerAccess is an all-in-one Skyrim accessibility suite combining directional closed captions, LMS colorblind Daltonization, a photosensitivity flash limiter, SAPI5 text-to-speech, and combat slow-motion assist.
Built as a pure-D3D11 SKSE64 plugin with zero ESPs or SWF conflicts, it opens Skyrim up to deaf, colorblind, low-vision, photosensitive, and motor-limited players alongside modern UI stacks like JOJ.
