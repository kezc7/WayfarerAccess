// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <mutex>
#include <condition_variable>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <atomic>

namespace WayfarerAccess::Speech
{
	class SpeechEngine
	{
	public:
		SpeechEngine() = default;
		~SpeechEngine();

		SpeechEngine(const SpeechEngine&) = delete;
		SpeechEngine& operator=(const SpeechEngine&) = delete;

		void Start(std::int32_t rate, std::uint32_t volumePct);
		void Stop();
		void SetParams(std::int32_t rate, std::uint32_t volumePct);

		// Non-blocking: urgent interrupts current speech; normal drops if queue already holds one item.
		void Speak(std::string_view utf8Text, bool urgent = false);
		void SpeakBlockingForCli(std::string_view utf8Text, std::int32_t rate, std::uint32_t volumePct);

		[[nodiscard]] bool IsAvailable() const noexcept { return available_.load(std::memory_order_relaxed); }

	private:
		struct Item
		{
			std::string text;
			bool        urgent = false;
		};

		void WorkerLoop(std::stop_token st);

		std::mutex              mutex_;
		std::condition_variable cv_;
		std::optional<Item>     pending_;
		std::atomic<bool>       stopping_{ false };
		std::atomic<bool>       available_{ false };
		std::atomic<std::int32_t>  rate_{ 1 };
		std::atomic<std::uint32_t> volume_{ 90 };
		std::jthread            worker_;
	};
}
