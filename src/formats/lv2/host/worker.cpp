/**
 * @file worker.cpp
 * @brief The LV2 worker, worked on the main thread
 */
#include "worker.hpp"
#include "minihost/host.hpp"

namespace rv::lv2 {

using namespace abi;

Worker::Worker() { schedule_ = { this, &Worker::schedule_work }; }

void Worker::attach(LV2_Handle instance, const LV2_Worker_Interface* w) {
	std::lock_guard<std::mutex> lock(mutex_);
	instance_ = instance;
	iface_ = w;
	requests_.clear();
	responses_.clear();
}

LV2_Worker_Status Worker::schedule_work(
	void* handle, uint32_t size, const void* data) {
	Worker* w = (Worker*)handle;
	const uint8_t* p = (const uint8_t*)data;

	std::lock_guard<std::mutex> lock(w->mutex_);
	if (w->iface_ == nullptr) return LV2_WORKER_ERR_UNKNOWN;
	w->requests_.emplace_back(p, p + size);

	return LV2_WORKER_SUCCESS;
}

LV2_Worker_Status Worker::respond_work(
	void* handle, uint32_t size, const void* data) {
	Worker* w = (Worker*)handle;
	const uint8_t* p = (const uint8_t*)data;

	std::lock_guard<std::mutex> lock(w->mutex_);
	w->responses_.emplace_back(p, p + size);

	return LV2_WORKER_SUCCESS;
}

void Worker::work() {
	std::vector<Message> todo;
	LV2_Handle instance;
	const LV2_Worker_Interface* iface;

	{
		std::lock_guard<std::mutex> lock(mutex_);
		todo.swap(requests_);
		instance = instance_;
		iface = iface_;
	}

	if (todo.empty() || iface == nullptr || iface->work == nullptr) return;

	if (!logged_) {
		rv_host_log("worker: first work (%zu bytes), more are not logged",
			todo.front().size());
		logged_ = true;
	}

	for (const Message& m : todo)
		iface->work(instance, &Worker::respond_work, this, uint32_t(m.size()),
			m.data());
}

void Worker::respond() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		if (iface_ == nullptr) return;

		taken_.clear();
		taken_.swap(responses_);
	}

	if (iface_->work_response != nullptr) {
		for (const Message& m : taken_)
			iface_->work_response(instance_, uint32_t(m.size()), m.data());
	}

	if (iface_->end_run != nullptr) iface_->end_run(instance_);
}

} // namespace rv::lv2
