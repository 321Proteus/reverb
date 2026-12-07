#pragma once
/**
 * @file worker.hpp
 * @brief The LV2 worker, scheduled in run(), worked on the
 * main thread, and the responses go back to it on the audio thread
 */
#include "abi.hpp"
#include <cstdint>
#include <mutex>
#include <vector>

namespace rv::lv2 {

class Worker {
public:
	Worker();
	Worker(const Worker&) = delete;
	Worker& operator=(const Worker&) = delete;

	/// The worker:schedule feature's data
	abi::LV2_Worker_Schedule* schedule() { return &schedule_; }

	/// The instance to work for and its worker interface (null for none):
	/// set after instantiate, cleared before cleanup. Drops what is queued
	void attach(abi::LV2_Handle instance, const abi::LV2_Worker_Interface* w);

	/// On the main thread: works what was scheduled since the last call
	void work();

	/// On the audio thread, after run(): hands the responses to the plugin,
	/// then calls end_run
	void respond();

private:
	typedef std::vector<uint8_t> Message;

	static abi::LV2_Worker_Status schedule_work(
		void* handle, uint32_t size, const void* data);
	static abi::LV2_Worker_Status respond_work(
		void* handle, uint32_t size, const void* data);

	abi::LV2_Worker_Schedule schedule_;
	abi::LV2_Handle instance_ = nullptr;
	const abi::LV2_Worker_Interface* iface_ = nullptr;

	std::mutex mutex_;
	std::vector<Message> requests_, responses_;
	std::vector<Message> taken_; ///< Reused by work() and respond()
	bool logged_ = false;		 ///< The first request, logged
};

} // namespace rv::lv2
