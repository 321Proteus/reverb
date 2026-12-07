#pragma once
#include "core/reverb.hpp"
#include "debugger/breakpoint.hpp"
#include "patterns/taint/taint.hpp"
#include <cstddef>

/**
 * @file format.hpp
 * @brief Plugin format modules (VST2, VST3, CLAP) and their registry.
 */
namespace rv {

/**
 * @brief What a plugin format provides
 */
typedef struct {
	void (*scan)();	 /**< Finds the format's entry points and records what they
						say */
	void (*label)(); /**< Names and types what scan() found */
	/** Functions to break on, by the names label() gives or null */
	const bpt_spec_t* breakpoints;
	const taint::seed_spec_t*
		seeds;		/**< Functions introducing audio signal input or output */
	size_t n_seeds; /**< The total number of taint seeds */
	const taint::dir_spec_t* dirs; /**< Members holding output buffers */
	size_t n_dirs;				   /**< The total number of output members */
	/** Asks the user for what scan() needs, before the wait box opens, or
	 * null */
	void (*prepare)();
	/** Seeds found by label() (see taint::extra_seeds_t) or null */
	const taint::extra_seeds_t* (*extra_seeds)();
} FormatModule;

/**
 * @brief The module of @p iface
 *
 * @return The module, or null if the interface has none (AU, AAX)
 */
const FormatModule* get_format_module(Interface iface);

} // namespace rv