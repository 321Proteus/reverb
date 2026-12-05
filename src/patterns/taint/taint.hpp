#pragma once

#include "core/reverb.hpp"
#include "cxx/rtti/hierarchy.hpp"
#include "cxx/objects/ctors.hpp"
#include <pro.h>
#include <typeinf.hpp>
#include <vector>

namespace rv::taint {

// Strip every pointer and array level
tinfo_t innermost(tinfo_t t);

/**
 * @brief Where the audio signal buffer pointer enters the binary, declared per
 * format.
 *
 * A function matches when its applied prototype has arg 0 pointing to `owner`
 * and arg `arg` pointing (through any number of pointers) to `arg_type`. Names
 * are compared after resolving typedefs, so use the struct name
 */
struct seed_spec_t {
	const char* owner;	  ///< pointee type of arg 0 (the plugin instance)
	int arg;			  ///< tainted argument index
	const char* arg_type; ///< innermost pointee type of the tainted arg
	bool output;		  ///< written buffers
	int ptrsize;		  ///< 4 or 8 when known, 0 when the root carries both
	const char* reason;	  ///< e.g. "VST2 process inputs"
};

/**
 * @brief A struct member holding output buffers, declared per format
 *
 * Seeds like ProcessData carry inputs and outputs together. Loading @p member
 * of @p owner marks the loaded pointer as an output.
 */
struct dir_spec_t {
	const char* owner;	///< struct name, compared like seed_spec_t::arg_type
	const char* member; ///< member holding the output buffers
};

/** @brief a single taint seed */
struct seed_t {
	ea_t func = BADADDR;			   ///< the tainted function
	const seed_spec_t* spec = nullptr; ///< into a FormatModule's table
	/** The seeded argument's shape (see value.hpp), empty for its applied
	 * type */
	tinfo_t shape;
};

// Functions whose applied prototype matches a spec of the detected formats,
// then the formats' extra seeds
std::vector<seed_t> find_seeds(InterfaceSet is);

/**
 * @brief Seeds found in the binary itself at label time (e.g. LV2 port
 * members), so no static spec matches them
 *
 * Owned by the format module, valid until rescan
 */
struct extra_seeds_t {
	std::vector<seed_t> seeds;
	std::vector<dir_spec_t> dirs;
	/** Struct type -> a function building it, for virtual calls on objects
	 * it holds (see vtbl::devirt_t::add_struct_ctor) */
	std::vector<std::pair<qstring, ea_t>> struct_ctors;
};

// The struct builders of the detected formats' extra seeds
std::vector<std::pair<qstring, ea_t>> find_struct_ctors(InterfaceSet is);

// The output members of the detected formats, both static and extra
std::vector<const dir_spec_t*> find_dirs(InterfaceSet is);

// Find the seeds and propagate their taint through the calls, virtual ones
// resolved with the RTTI classes
void run(InterfaceSet is, const rtti::class_hierarchy& classes,
	const vtbl::ctor_index_t& ctors, const vtbl::object_index_t& objects);

} // namespace rv::taint
