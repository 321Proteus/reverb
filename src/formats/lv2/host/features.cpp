/**
 * @file features.cpp
 * @brief The features reverb-minihost gives LV2 plugins
 */
#include "features.hpp"
#include "minihost/host.hpp"
#include <cstdio>
#include <cstring>

namespace rv::lv2 {

using namespace abi;

namespace {

// The plugin's log lines, without their trailing newline
int log_vprintf(void* handle, LV2_URID type, const char* fmt, va_list ap) {
	char buf[1024];
	const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);

	size_t len = std::strlen(buf);
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
		buf[--len] = '\0';

	Features* f = (Features*)handle;
	const char* uri = f->unmap(type);
	const char* hash = uri ? std::strrchr(uri, '#') : nullptr;
	rv_host_log("plugin %s: %s", hash ? hash + 1 : "log", buf);
	return n;
}

int log_printf(void* handle, LV2_URID type, const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	const int n = log_vprintf(handle, type, fmt, ap);
	va_end(ap);
	return n;
}

} // namespace

Features::Features() {
	map_ = { this,
		[](void* h, const char* uri) { return ((Features*)h)->map(uri); } };
	unmap_ = { this,
		[](void* h, LV2_URID u) { return ((Features*)h)->unmap(u); } };
	log_ = { this, log_printf, log_vprintf };

	map_f_ = { kUridMap, &map_ };
	unmap_f_ = { kUridUnmap, &unmap_ };
	options_f_ = { kOptions, options_ };
	log_f_ = { kLog, &log_ };
	bounded_f_ = { kBoundedBlockLength, nullptr };
	worker_f_ = { kWorkerSchedule, worker_.schedule() };

	list_[0] = &map_f_;
	list_[1] = &unmap_f_;
	list_[2] = &options_f_;
	list_[3] = &log_f_;
	list_[4] = &bounded_f_;
	list_[5] = &worker_f_;
	list_[6] = nullptr;
}

LV2_URID Features::map(const char* uri) {
	if (uri == nullptr) return 0;

	std::lock_guard<std::mutex> lock(mutex_);
	auto it = urids_.find(uri);
	if (it != urids_.end()) return it->second;

	uris_.emplace_back(uri);
	const LV2_URID u = LV2_URID(uris_.size());
	urids_.emplace(uris_.back(), u);
	return u;
}

const char* Features::unmap(LV2_URID urid) {
	std::lock_guard<std::mutex> lock(mutex_);
	return urid > 0 && urid <= uris_.size() ? uris_[urid - 1].c_str() : nullptr;
}

const LV2_Feature* const* Features::get(
	double sample_rate, uint32_t max_block, uint32_t sequence_size) {
	sample_rate_ = float(sample_rate);
	min_block_ = 0;
	max_block_ = int32_t(max_block);
	nominal_block_ = int32_t(max_block);
	sequence_size_ = int32_t(sequence_size);

	const LV2_URID f = map(kAtomFloat), i = map(kAtomInt);
	auto option = [](LV2_URID key, LV2_URID type, const void* v,
					  uint32_t size) {
		return LV2_Options_Option{ LV2_OPTIONS_INSTANCE, 0, key, size, type,
			v };
	};
	options_[0] = option(map(kSampleRate), f, &sample_rate_, sizeof(float));
	options_[1] = option(map(kMinBlockLength), i, &min_block_, 4);
	options_[2] = option(map(kMaxBlockLength), i, &max_block_, 4);
	options_[3] = option(map(kNominalBlockLength), i, &nominal_block_, 4);
	options_[4] = option(map(kSequenceSize), i, &sequence_size_, 4);
	options_[5] = {}; // the end: key 0, value null
	return list_;
}

bool Features::provides(const std::string& uri) const {
	for (const LV2_Feature* const* f = list_; *f != nullptr; f++)
		if (uri == (*f)->URI) return true;

	return false;
}

const LV2_Feature* Features::find(const char* uri) const {
	for (const LV2_Feature* const* f = list_; *f != nullptr; f++)
		if (std::strcmp(uri, (*f)->URI) == 0) return *f;

	return nullptr;
}

} // namespace rv::lv2
