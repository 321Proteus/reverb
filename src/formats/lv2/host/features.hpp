#pragma once
/**
 * @file features.hpp
 * @brief URID mapping, options, the bounded block length, the log and the
 * worker given the LV2 by the minihost on instantiate()
 */
#include "abi.hpp"
#include "worker.hpp"
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace rv::lv2 {

class Features {
public:
	Features();
	Features(const Features&) = delete;
	Features& operator=(const Features&) = delete;

	/// The URID of @p uri, mapped on first use. Safe on any thread
	abi::LV2_URID map(const char* uri);
	/// The URI of @p urid, or null
	const char* unmap(abi::LV2_URID urid);

	/**
	 * @brief The null-terminated features array for an instance at
	 * @p sample_rate, run with at most @p max_block frames and with atom
	 * buffers of @p sequence_size bytes. Valid until the next call
	 */
	const abi::LV2_Feature* const* get(
		double sample_rate, uint32_t max_block, uint32_t sequence_size);

	/// The worker the worker:schedule feature schedules on
	Worker& worker() { return worker_; }

	/// Whether get() includes the feature @p uri
	bool provides(const std::string& uri) const;

	/// The feature @p uri of the last get(), or null
	const abi::LV2_Feature* find(const char* uri) const;

private:
	std::mutex mutex_;
	std::deque<std::string> uris_; ///< URID - 1 -> URI, stable addresses
	std::unordered_map<std::string, abi::LV2_URID> urids_;

	abi::LV2_URID_Map map_;
	abi::LV2_URID_Unmap unmap_;
	abi::LV2_Log_Log log_;

	// The values the options point to
	float sample_rate_ = 0;
	int32_t min_block_ = 0, max_block_ = 0, nominal_block_ = 0,
			sequence_size_ = 0;
	abi::LV2_Options_Option options_[6] = {};

	Worker worker_;

	abi::LV2_Feature map_f_, unmap_f_, options_f_, log_f_, bounded_f_,
		worker_f_;
	const abi::LV2_Feature* list_[7] = {};
};

} // namespace rv::lv2
