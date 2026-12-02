/**
 * @file comments.cpp
 * @brief Comment helpers, see comments.hpp.
 */
#include "comments.hpp"
#include <bytes.hpp>
#include <funcs.hpp>

namespace rv {

void add_func_cmt(ea_t ea, const qstring& text) {
	qstring cur;
	func_t* func = get_func(ea);

	get_func_cmt(&cur, func, false);
	if (cur.find(text) != qstring::npos) return;

	if (!cur.empty()) cur.append('\n');
	cur.append(text);
	set_func_cmt(func, cur.c_str(), false);
}

void add_cmt(ea_t ea, const qstring& text) {
	qstring cur;
	get_cmt(&cur, ea, false);
	if (cur.find(text) == qstring::npos) append_cmt(ea, text.c_str(), false);
}

/** @brief @p cur without the block starting with @p head */
static qstring without_block(const qstring& cur, const char* head) {
	qstring kept;
	bool in_block = false;
	for (size_t pos = 0; pos < cur.length();) {
		size_t end = cur.find('\n', pos);
		if (end == qstring::npos) end = cur.length();
		const qstring line = cur.substr(pos, end - pos);
		pos = end + 1;

		if (line.starts_with(head)) in_block = true;
		else if (!line.starts_with("  "))
			in_block = false;
		if (in_block) continue;

		if (!kept.empty()) kept.append('\n');
		kept.append(line);
	}
	return kept;
}

void replace_func_cmt(ea_t ea, const char* head, const qstring& text) {
	func_t* func = get_func(ea);
	if (func == nullptr) return;

	qstring cur;
	get_func_cmt(&cur, func, false);

	qstring kept = without_block(cur, head);
	if (!kept.empty()) kept.append('\n');
	kept.append(text);
	set_func_cmt(func, kept.c_str(), false);
}

int remove_func_cmts(const char* head) {
	int n = 0;
	for (size_t i = 0; i < get_func_qty(); i++) {
		func_t* func = getn_func(i);

		qstring cur;
		if (get_func_cmt(&cur, func, false) <= 0 ||
			cur.find(head) == qstring::npos)
			continue;

		const qstring kept = without_block(cur, head);
		if (kept == cur) continue;

		set_func_cmt(func, kept.c_str(), false);
		n++;
	}
	return n;
}

} // namespace rv
