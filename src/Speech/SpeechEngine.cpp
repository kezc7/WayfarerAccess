// SPDX-License-Identifier: GPL-3.0-or-later
#include "WayfarerAccess/SpeechEngine.hpp"

#ifndef NOMINMAX
#	define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <objbase.h>
#include <sapi.h>

#include <algorithm>

namespace WayfarerAccess::Speech
{
	namespace
	{
		[[nodiscard]] std::wstring Utf8ToWide(std::string_view input)
		{
			if (input.empty()) {
				return {};
			}
			const int len = ::MultiByteToWideChar(
				CP_UTF8,
				0,
				input.data(),
				static_cast<int>(input.size()),
				nullptr,
				0);
			if (len <= 0) {
				return {};
			}
			std::wstring out(static_cast<std::size_t>(len), L'\0');
			::MultiByteToWideChar(
				CP_UTF8,
				0,
				input.data(),
				static_cast<int>(input.size()),
				out.data(),
				len);
			return out;
		}
	}

	SpeechEngine::~SpeechEngine()
	{
		Stop();
	}

	void SpeechEngine::Start(std::int32_t rate, std::uint32_t volumePct)
	{
		SetParams(rate, volumePct);
		if (worker_.joinable()) {
			return;
		}
		stopping_.store(false, std::memory_order_relaxed);
		worker_ = std::jthread([this](std::stop_token st) {
			WorkerLoop(st);
		});
	}

	void SpeechEngine::Stop()
	{
		stopping_.store(true, std::memory_order_relaxed);
		cv_.notify_all();
		if (worker_.joinable()) {
			worker_.request_stop();
			worker_.join();
		}
	}

	void SpeechEngine::SetParams(std::int32_t rate, std::uint32_t volumePct)
	{
		rate_.store(std::clamp(rate, -5, 5), std::memory_order_relaxed);
		volume_.store(std::clamp(volumePct, 0u, 100u), std::memory_order_relaxed);
	}

	void SpeechEngine::Speak(std::string_view utf8Text, bool urgent)
	{
		if (utf8Text.empty() || stopping_.load(std::memory_order_relaxed)) {
			return;
		}
		{
			std::scoped_lock lock(mutex_);
			if (!urgent && pending_.has_value()) {
				return;  // bounded single-slot queue: drop non-urgent spam
			}
			pending_ = Item{
				.text = std::string(utf8Text),
				.urgent = urgent
			};
		}
		cv_.notify_one();
	}

	void SpeechEngine::WorkerLoop(std::stop_token st)
	{
		const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		const bool    mustUninit = SUCCEEDED(comHr);

		ISpVoice* voice = nullptr;
		const HRESULT hr = ::CoCreateInstance(
			CLSID_SpVoice,
			nullptr,
			CLSCTX_ALL,
			IID_ISpVoice,
			reinterpret_cast<void**>(&voice));
		if (FAILED(hr) || !voice) {
			available_.store(false, std::memory_order_relaxed);
			if (mustUninit) {
				::CoUninitialize();
			}
			return;
		}

		available_.store(true, std::memory_order_relaxed);

		while (!st.stop_requested() && !stopping_.load(std::memory_order_relaxed)) {
			Item item{};
			{
				std::unique_lock lock(mutex_);
				cv_.wait(lock, [&]() {
					return st.stop_requested() || stopping_.load(std::memory_order_relaxed) || pending_.has_value();
				});
				if (st.stop_requested() || stopping_.load(std::memory_order_relaxed)) {
					break;
				}
				item = std::move(*pending_);
				pending_.reset();
			}

			voice->SetRate(static_cast<long>(rate_.load(std::memory_order_relaxed)));
			voice->SetVolume(static_cast<USHORT>(volume_.load(std::memory_order_relaxed)));

			const std::wstring wText = Utf8ToWide(item.text);
			if (!wText.empty()) {
				const DWORD flags = item.urgent ? (SPF_ASYNC | SPF_PURGEBEFORESPEAK) : SPF_ASYNC;
				voice->Speak(wText.c_str(), flags, nullptr);
			}
		}

		voice->Release();
		available_.store(false, std::memory_order_relaxed);
		if (mustUninit) {
			::CoUninitialize();
		}
	}

	void SpeechEngine::SpeakBlockingForCli(std::string_view utf8Text, std::int32_t rate, std::uint32_t volumePct)
	{
		if (utf8Text.empty()) {
			return;
		}
		const HRESULT comHr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		const bool    mustUninit = SUCCEEDED(comHr);

		ISpVoice* voice = nullptr;
		if (SUCCEEDED(::CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&voice))) && voice) {
			voice->SetRate(static_cast<long>(std::clamp(rate, -5, 5)));
			voice->SetVolume(static_cast<USHORT>(std::clamp(volumePct, 0u, 100u)));
			const std::wstring wText = Utf8ToWide(utf8Text);
			voice->Speak(wText.c_str(), 0, nullptr);
			voice->Release();
		}
		if (mustUninit) {
			::CoUninitialize();
		}
	}
}
