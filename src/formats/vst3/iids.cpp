/**
 * @file iids.cpp
 * @brief Naming of the VST3 interface ids in data, see iids.hpp.
 */
#include "iids.hpp"
#include "classinfo/cid.hpp"
#include "core/log.hpp"
#include "db/segments.hpp"
#include "db/type_name.hpp"
#include <array>
#include <bytes.hpp>
#include <cstring>
#include <map>
#include <name.hpp>
#include <segment.hpp>
#include <typeinf.hpp>

namespace rv::vst3 {

void name_iids() {
	const bool com = inf_get_filetype() == f_PE;

	// first dword -> the IIDs starting with it
	std::multimap<uint32, std::pair<const iid_t*, std::array<uchar, 16>>>
		by_head;
	for (const iid_t& k : KNOWN_IIDS) {

		std::array<uchar, 16> t;
		uchar raw[16];
		tuid_from_longs(k.l, com, raw);

		memcpy(t.data(), raw, 16);
		uint32 head;

		memcpy(&head, raw, 4);
		by_head.emplace(head, std::make_pair(&k, t));
	}

	tinfo_t tuid;
	const bool have_tuid =
		tuid.get_named_type(nullptr, vst3_type("TUID").c_str()) &&
		tuid.get_size() == 16;

	unsigned named = 0;
	for (segment_t* seg = get_first_seg(); seg != nullptr;
		seg = get_next_seg(seg->start_ea)) {

		if (!is_data_seg(seg) || in_metadata_seg(seg->start_ea) ||
			in_got_seg(seg->start_ea))
			continue;

		const asize_t n = seg->size();
		if (n < 16 || n > 64 * 1024 * 1024) continue;

		std::vector<uchar> b(n);
		if (get_bytes(b.data(), ssize_t(n), seg->start_ea) != ssize_t(n))
			continue; // partly unloaded (bss tail)

		for (asize_t o = (4 - seg->start_ea % 4) % 4; o + 16 <= n; o += 4) {
			uint32 head;
			memcpy(&head, &b[o], 4);

			auto [lo, hi] = by_head.equal_range(head);
			for (auto it = lo; it != hi; ++it) {
				if (memcmp(&b[o], it->second.second.data(), 16) != 0) continue;

				const ea_t ea = seg->start_ea + o;
				const flags64_t f = get_flags(ea);
				if (get_item_head(ea) != ea ||
					(has_name(f) && !has_dummy_name(f)))
					break; // inside another item, or named already

				qstring nm;
				nm.sprnt("vst3_iid_%s", it->second.first->name);

				if (have_tuid) {
					del_items(ea, DELIT_SIMPLE, 16);
					apply_tinfo(ea, tuid, TINFO_DEFINITE);
				}

				if (set_name(ea, nm.c_str(), SN_NOWARN | SN_FORCE)) named++;
				break;
			}
		}
	}
	if (named != 0) rv_log("Named %u VST3 interface ids", named);
}

} // namespace rv::vst3
