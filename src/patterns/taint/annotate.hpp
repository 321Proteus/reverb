#pragma once

/**
 * @file annotate.hpp
 * @brief Marks what the taint reached in the database.
 */
#include "engine.hpp"
#include "taint.hpp"
#include <vector>

namespace rv::taint {

/**
 * @brief A seed as text: `vst2_processReplacing(outputs), VST2 process
 * outputs`
 */
qstring seed_label(const seed_t& s);

/**
 * @brief The seed bits of everything a function is entered with
 */
uint64 entry_seeds(const entry_t& e);

/**
 * @brief Comments every walked function as DSP, with the seeds that reach it,
 * and names its tainted locals `sigN`
 *
 * Locals the user named, and arguments named by a prototype, are kept.
 * Tainted pointers held in integer locals (not arguments) get their shape as
 * type.
 *
 * @param eng   The finished propagation
 * @param seeds The seeds it started from, by taint_val_t::seeds bit
 */
void annotate(const engine_t& eng, const std::vector<seed_t>& seeds);

} // namespace rv::taint
