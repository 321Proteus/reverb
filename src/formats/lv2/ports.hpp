#pragma once

#include "descriptor.hpp"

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

} // namespace rv::lv2
