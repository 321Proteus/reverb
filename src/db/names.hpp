#pragma once

/**
 * @file names.hpp
 * @brief Naming helpers shared by the formats.
 */
#include <funcs.hpp>
#include <pro.h>

namespace rv {

/**
 * @brief Records the role REverb found for @p ea when it keeps the existing
 * name (debug info, exports, a user's): a repeatable function comment
 * `REverb: <role>`, added once
 *
 * On binaries with symbols the names are kept, and the comment is where the
 * role shows.
 */
inline void note_kept_role(ea_t ea, const char* role) {
	func_t* f = get_func(ea);
	if (f == nullptr || f->start_ea != ea) return;

	qstring line, cur;
	line.sprnt("REverb: %s", role);
	get_func_cmt(&cur, f, true);
	if (cur.find(line) != qstring::npos) return;

	if (!cur.empty()) cur.append('\n');
	cur.append(line);
	set_func_cmt(f, cur.c_str(), true);
}

} // namespace rv
