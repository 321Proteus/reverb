#pragma once

/**
 * @file comments.hpp
 * @brief Comments REverb adds next to the user's own
 */
#include <pro.h>

namespace rv {

/**
 * @brief Appends @p text to the function comment of @p ea unless it already
 * holds it
 */
void add_func_cmt(ea_t ea, const qstring& text);

/**
 * @brief Appends @p text to the comment at @p ea unless it already holds it
 */
void add_cmt(ea_t ea, const qstring& text);

/**
 * @brief Puts @p text in the function comment of @p ea in place of the block
 * an earlier run left, or appends it
 *
 * A block is a line starting with @p head and the lines indented by two
 * spaces after it. Lines of the user are kept.
 */
void replace_func_cmt(ea_t ea, const char* head, const qstring& text);

/**
 * @brief Removes the block starting with @p head (see replace_func_cmt) from
 * every function comment
 *
 * @return Number of functions changed
 */
int remove_func_cmts(const char* head);

} // namespace rv
