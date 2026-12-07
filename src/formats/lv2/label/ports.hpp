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
 * The port indices of the plugin d is, or is a UI of, from the bundle: the
 * enum lv2_port with a PORT_<symbol> constant per port. With more than one
 * plugin in the binary, lv2_port_<plugin> and PORT_<plugin>_<symbol>. Empty
 * without the plugin's ports. Adds a report row
 */
tinfo_t port_enum(const desc_t& d);

/**
 * LV2UI_Write_Function with its port_index typed as ports
 * (<enum>_write_fn), LV2UI_Write_Function when ports is empty
 */
tinfo_t write_function_type(const tinfo_t& ports);

/**
 * Types the port index argument of connect_port (a plugin) or port_event
 * (a UI) as ports, so switches and comparisons show the port symbols
 */
void type_port_index(const desc_t& d, const tinfo_t& ports);

/**
 * The taint seeds label_ports() made: run's instance argument, shaped to the
 * audio and CV port members (<instance>_audio). Null when there are none
 */
const taint::extra_seeds_t* taint_seeds();

/** Forgets the seeds, at the start of a scan */
void reset_taint_seeds();

} // namespace rv::lv2
