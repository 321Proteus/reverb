/**
 * @file discover.cpp
 * @brief Class info writers from the category strings, see discover.hpp.
 */
#include "discover.hpp"
#include "layout.hpp"
#include "core/log.hpp"
#include "db/segments.hpp"
#include "decomp/analysis.hpp"
#include <algorithm>
#include <bytes.hpp>
#include <cstring>
#include <funcs.hpp>
#include <segment.hpp>
#include <set>
#include <string_view>
#include <xref.hpp>

namespace rv::vst3 {

namespace {

/** @brief More would mean the strings are used for something else */
constexpr size_t MAX_USERS = 64;

/** @brief The function containing the code at @p ea, or BADADDR */
ea_t func_of(ea_t ea) {
	const func_t* f = get_func(ea);
	return f != nullptr ? f->start_ea : BADADDR;
}

/**
 * @brief The functions referring to @p ea, directly or through one data item
 * holding its address
 */
void add_refs(ea_t ea, std::set<ea_t>& out) {
	xrefblk_t xb;
	for (bool ok = xb.first_to(ea, XREF_DATA); ok; ok = xb.next_to()) {
		if (const ea_t f = func_of(xb.from); f != BADADDR) {
			out.insert(f);
			continue;
		}

		// a pointer to the string in data
		xrefblk_t x2;
		for (bool ok2 = x2.first_to(get_item_head(xb.from), XREF_DATA); ok2;
			ok2 = x2.next_to())
			if (const ea_t f = func_of(x2.from); f != BADADDR) out.insert(f);
	}
}

} // namespace

std::vector<ea_t> category_users() {
	std::set<ea_t> found;
	const std::vector<const char*> cats = known_categories();

	for (segment_t* seg = get_first_seg(); seg != nullptr;
		seg = get_next_seg(seg->start_ea)) {

		const bool code = seg->type == SEG_CODE ||
						  (seg->type == SEG_NORM && (seg->perm & SEGPERM_EXEC));
		if (!code && !is_data_seg(seg)) continue;

		if (in_metadata_seg(seg->start_ea) || in_got_seg(seg->start_ea))
			continue;

		const asize_t n = seg->size();
		if (n < 8 || n > 256 * 1024 * 1024) continue;

		std::vector<uchar> b(n);
		const ssize_t got = get_bytes(b.data(), ssize_t(n), seg->start_ea);
		if (got <= 0) continue;
		const std::string_view bytes((const char*)b.data(), size_t(got));

		for (const char* c : cats) {
			// an immediate holds the first 8 bytes, an SSE constant the first
			// 16 (the rest is written as an immediate)
			const std::string_view pat(
				c, std::min<size_t>(strlen(c), code ? 8 : 16));

			for (size_t at = bytes.find(pat); at != std::string_view::npos;
				at = bytes.find(pat, at + 1)) {
				const ea_t ea = seg->start_ea + at;

				if (!code) add_refs(ea, found);
				else if (const ea_t f = func_of(ea); f != BADADDR)
					found.insert(f);
			}
		}
	}

	if (found.size() > MAX_USERS) {
		rv_log("Category strings used by %u functions, more than %u: none "
			   "scanned",
			unsigned(found.size()), unsigned(MAX_USERS));
		return {};
	}

	return { found.begin(), found.end() };
}

} // namespace rv::vst3
