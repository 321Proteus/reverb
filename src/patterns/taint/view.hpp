#pragma once

/**
 * @file view.hpp
 * @brief The results of a propagation as a tree for the signal view.
 */
#include "engine.hpp"
#include "taint.hpp"
#include "ui/widgets/graph_view.hpp"
#include "ui/widgets/tree.hpp"
#include <vector>

namespace rv::taint {

/**
 * @brief The functions reached, nested under the caller each was first
 * reached from, then the calls that were not plain direct calls: virtual
 * calls followed, indirect calls not followed, library calls
 *
 * @param eng   The finished propagation
 * @param seeds The seeds it started from
 */
std::vector<ui::tree_node_t> signal_tree(
	const engine_t& eng, const std::vector<seed_t>& seeds);

/**
 * @brief The functions reached as boxes, and the audio flowing between them
 * as arrows:
 * - green, caller to callee: a direct call passing audio;
 * - blue, caller to callee: a virtual call resolved through RTTI;
 * - red, callee to caller: audio handed back (returned or written through an
 *   argument);
 * - gray, to a gray box: a call not followed (indirect, host object, library).
 *
 * Boxes that read and write samples are filled strongest, those doing one of
 * them lighter; seeds have an orange frame.
 */
ui::graph_model_t signal_graph(
	const engine_t& eng, const std::vector<seed_t>& seeds);

} // namespace rv::taint
