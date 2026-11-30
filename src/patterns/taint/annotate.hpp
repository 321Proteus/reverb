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
