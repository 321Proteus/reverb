#pragma once

/**
 * @file value.hpp
 * @brief The audio taint value and shape.
 *
 * The shape is the declared type behind the value, independent of the type
 * Hex-Rays displays for it:
 * `ProcessData * -> AudioBusBuffers * -> float ** -> float * -> float`.
 * A pointer shape points into audio buffers or at something holding them,
 * any other shape is a sample.
 */
#include "taint.hpp"
#include <pro.h>
#include <typeinf.hpp>
#include <vector>

namespace rv::taint {

/** @brief An unknown byte offset */
inline constexpr int64 OFF_ANY = INT64_MIN;

/**
 * @brief The taint of one value, empty if it carries no audio
 */
struct taint_val_t {
	tinfo_t type;  ///< The shape. For a pointer, of the object it points into
	int64 off = 0; ///< pointers: byte offset into the pointee, or OFF_ANY
	uint64 seeds = 0;	 ///< bits of the seeds it comes from
	bool output = false; ///< points into (or is) an output buffer

	bool empty() const { return seeds == 0; }
	bool is_ptr() const { return !empty() && type.is_ptr(); }
	bool is_sample() const { return !empty() && !type.is_ptr(); }

	/** @brief A pointer straight at the samples (`float *`) */
	bool at_samples() const;

	/** @brief Joins @p o into this value; true if it grew */
	bool merge(const taint_val_t& o);
};

/**
 * @brief The value a seed argument of type @p t holds
 *
 * @param t      Applied type of the argument
 * @param output Whether it carries output buffers
 * @param idx    Index of the seed, for taint_val_t::seeds
 */
taint_val_t seed_val(const tinfo_t& t, bool output, int idx);

/**
 * @brief The pointer @p p moved by @p off bytes
 *
 * @param es Element size of the arithmetic: an unknown index of whole
 *           pointee elements keeps the offset
 */
taint_val_t advance(const taint_val_t& p, int64 off, int es = 0);

/**
 * @brief The value loaded through the pointer @p p
 *
 * @param p    Tainted pointer
 * @param hint Type of the load as displayed, picks a union member
 *             (channelBuffers64 over channelBuffers32)
 * @param dirs Output members of the active formats
 * @return Empty if the loaded member carries no audio (numSamples, ...)
 */
taint_val_t load(const taint_val_t& p, const tinfo_t& hint,
	const std::vector<const dir_spec_t*>& dirs);

/**
 * @brief The type of the member that @p p points at, whether it carries audio
 * or not: `IParameterChanges *` for `&data->outputParameterChanges`
 *
 * @param hint Type of the load as displayed, picks a union member
 * @return Empty if unknown
 */
tinfo_t member_type(const taint_val_t& p, const tinfo_t& hint);

} // namespace rv::taint
