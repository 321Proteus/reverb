#pragma once

#include <pro.h>
#include <typeinf.hpp>

/**
 * @file fn_table.hpp
 * @brief Naming and typing of function-pointer tables and their callbacks,
 * the structs of callbacks of the C formats (CLAP, LV2).
 * @internal Not part of the public API; used within the format modules only.
 */
namespace rv {
/** @cond INTERNAL */

/** @brief How a callback is referenced, see classify_fn() */
struct fn_ref_t {
	ea_t ea = BADADDR;
	bool keep_name = false; /**< Already named by someone else */
	bool shared = false;	/**< Referenced from elsewhere */
};

/**
 * @brief Whether @p fn is referenced from anywhere other than
 * `[owner, owner + owner_size)`
 */
fn_ref_t classify_fn(ea_t fn, ea_t owner, size_t owner_size);

/**
 * @brief Prototypes and names @p fn as `prefix__member`
 *
 * Shared and already-named functions are commented and skipped. A callback
 * that only forwards to another function also names that one
 * `prefix__member_impl`.
 *
 * @param fn         Function to label
 * @param m          Struct member the function was stored in
 * @param prefix     Name prefix, e.g. `clap_plugin`
 * @param owner      What references @p fn: the struct, or the function that
 * stores the pointer
 * @param owner_size Size of @p owner in bytes
 */
void label_fn(
	ea_t fn, const udm_t& m, const char* prefix, ea_t owner, size_t owner_size);

/**
 * @brief Types the struct at @p ea and labels every function member
 */
void label_fn_table(ea_t ea, const char* type, const char* prefix);

/** @brief @p s with non-alphanumerics replaced by `_` */
qstring c_ident(const qstring& s);

/**
 * @brief Whether the struct at @p ea is a table of callbacks of type @p tif
 *
 * Every function pointer member points into local code, other pointer members
 * don't, and the struct is loaded outside GOT. Runs of GOT slots (`strcmp`,
 * local functions in PIC) and vtables are not tables.
 *
 * @param allow_null Accept NULL callbacks (optional members, as in LV2); at
 * least one must be set
 */
bool is_fn_table(ea_t ea, const tinfo_t& tif, bool allow_null = false);

/**
 * @brief is_fn_table() at @p ea, or one pointer hop away (a GOT slot)
 *
 * @param ea Receives the table's address when it was found through a pointer
 */
bool resolve_table(ea_t& ea, const tinfo_t& tif, bool allow_null = false);

/** @endcond */
} // namespace rv
