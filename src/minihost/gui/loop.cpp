/**
 * @file loop.cpp
 * @brief The main thread's loop, the same on every OS: timers, then the OS's
 * events until the next one is due
 */
#include "gui.hpp"
#include "loop.hpp"
#include <algorithm>
#include <chrono>
#include <vector>

namespace rv::host::gui {

using Clock = std::chrono::steady_clock;

namespace {

struct Timer {
	uint32_t id;
	Clock::duration period;
	Clock::time_point next;
	std::function<void()> fn;
};

std::vector<Timer> g_timers;
uint32_t g_next_id = 1;

int ms_until(Clock::time_point t) {
	const auto d =
		std::chrono::duration_cast<std::chrono::milliseconds>(t - Clock::now());
	return int(std::max<long long>(d.count(), 0));
}

} // namespace

uint32_t add_timer(uint32_t period_ms, std::function<void()> fn) {
	// Some plugins ask for 0 ms: once per pass would spin
	const auto period = std::chrono::milliseconds(std::max(period_ms, 1u));
	const uint32_t id = g_next_id++;
	g_timers.push_back({ id, period, Clock::now() + period, std::move(fn) });
	return id;
}

bool remove_timer(uint32_t id) {
	auto it = std::find_if(g_timers.begin(), g_timers.end(),
		[id](const Timer& t) { return t.id == id; });
	if (it == g_timers.end()) return false;
	g_timers.erase(it);
	return true;
}

void pump(int ms) {
	const Clock::time_point end = Clock::now() + std::chrono::milliseconds(ms);
	for (;;) {
		const int next = detail::run_timers();
		const int left = ms_until(end);
		if (left <= 0) break;
		detail::wait_events(next >= 0 ? std::min(next, left) : left);
	}
}

namespace detail {

int run_timers() {
	const Clock::time_point now = Clock::now();

	// A timer may add or remove timers: the due ones are looked up again
	std::vector<uint32_t> due;
	for (const Timer& t : g_timers)
		if (t.next <= now) due.push_back(t.id);

	for (uint32_t id : due) {
		auto it = std::find_if(g_timers.begin(), g_timers.end(),
			[id](const Timer& t) { return t.id == id; });
		if (it == g_timers.end()) continue;
		it->next = now + it->period;
		const std::function<void()> fn = it->fn; // it may remove itself
		fn();
	}

	if (g_timers.empty()) return -1;
	Clock::time_point first = g_timers[0].next;
	for (const Timer& t : g_timers)
		first = std::min(first, t.next);
	return ms_until(first);
}

} // namespace detail
} // namespace rv::host::gui
