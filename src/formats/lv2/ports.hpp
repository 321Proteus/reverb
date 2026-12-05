#pragma once

#include "descriptor.hpp"
#include "patterns/taint/taint.hpp"

namespace rv::lv2 {

/**
 * The instance fields connect_port() stores each port's buffer in, for the
 * ports the bundle describes. connect_port() is evaluated once per port index
 * (see decomp/eval.hpp), so switches, ranges and loops over arrays all resolve.
 * A port stored in the instance becomes a member named after its
 * symbol. Ports stored through a pointer to an array make that pointer a
 * member. Adds report rows
 */
void label_ports(const desc_t& d, const char* inst_type);

/**
 * The taint seeds label_ports() made: run's instance argument, shaped to the
 * audio and CV port members (<instance>_audio). Null when there are none
 */
const taint::extra_seeds_t* taint_seeds();

/** Forgets the seeds, at the start of a scan */
void reset_taint_seeds();

} // namespace rv::lv2
