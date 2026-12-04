#pragma once

#include <hexrays.hpp>
#include <pro.h>
#include <vector>

/**
 * @file id_returns.hpp
 * @brief Finding the objects a function returns for each string id it is asked.
 */

namespace rv {

/**
 * @brief A string id compared with a function argument, and the object returned
 * when it matches
 */
struct id_return_t {
	qstring id;
	ea_t ea = BADADDR;		  /**< Returned object */
	bool conditional = false; /**< `!cmp(id, x) && something_else()` */
};

/**
 * @brief ID compared with an argument of a function, and what is returned for
 * each
 *
 * The callee is not checked, so `strcmp`, `memcmp` and inlined helpers all
 * count. Accepts `cmp() == 0` and `!cmp()` (the then-branch), `cmp() != 0` and
 * a bare `cmp()` (the else-branch, or what follows the if when there is no
 * else). The compare result may be held in a local assigned once (`v =
 * strcmp(id, "a"); ... if (!v)`), and the return may be of a local assigned
 * before the if (`result = &a; if (v) { ... } return result;`). Inlined compare
 * loops count too, through their result variable. In `A || B` every id matches
 * the then-branch, in `A && B` the id is conditional. The match must end in a
 * return, possibly behind a goto or a nested `if (other) return x;` (also
 * conditional).
 *
 * @param fn_ea Function to analyze
 * @param arg   Position of the compared argument
 */
std::vector<id_return_t> find_id_returns(ea_t fn_ea, int arg = 0);

/**
 * @brief An if condition that compares with a string literal, in the forms
 * find_id_returns() accepts
 *
 * `cmp(x, "lit") == 0` and `!cmp()` match in the then-branch, `cmp() != 0`
 * and a bare `cmp()` in the else-branch.
 *
 * @param c       The condition
 * @param in_then Receives whether the match is in the then-branch
 * @param lit     Receives the literal
 * @return The call (its other arguments are what is compared), nullptr when
 * @p c is no such compare
 */
cexpr_t* literal_cmp(cexpr_t* c, bool& in_then, qstring& lit);

} // namespace rv
