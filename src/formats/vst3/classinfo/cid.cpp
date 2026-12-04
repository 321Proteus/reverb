/**
 * @file cid.cpp
 * @brief Class ids, see cid.hpp.
 */
#include "cid.hpp"
#include "collector.hpp"
#include "core/log.hpp"
#include "decomp/analysis.hpp"
#include <bytes.hpp>
#include <cstring>
#include <funcs.hpp>
#include <name.hpp>
#include <set>
#include <utility>
#include <xref.hpp>

namespace rv::vst3 {

namespace {

/** @brief Whether the 16 bytes at @p ea are in the file and not all zero */
bool initialized(ea_t ea) {
	uchar b[16];
	for (int i = 0; i < 16; i++)
		if (!is_loaded(ea + i)) return false;
	if (get_bytes(b, 16, ea) != 16) return false;

	for (uchar c : b)
		if (c != 0) return true;
	return false;
}

/**
 * @brief The second long of a JUCE class id, by the `InterfaceType` passed to
 * `convertJucePluginId`
 */
bool juce_interface_long(uint64 type, uint32& out) {
	switch (type) {
	case 1:	 out = 0x1234ABCD; return true; // controller
	case 2:	 out = 0xC0DEF00D; return true; // compatibility
	case 3:	 out = 0x9182FAEB; return true; // component
	default: return false;
	}
}

/**
 * @brief The class id a static initializer gives the global @p obj (JUCE 7+):
 *
 *     v18 = VST3ClientExtensions::convertJucePluginId(mfr, code, 3);
 *     FUID::fromTUID(&JuceVST3Component::iid, &v18);
 *
 * `convertJucePluginId` builds `{ 0xABCDEF01, id(type), mfr, code }`.
 */
bool from_initializer(ea_t obj, bool com, uchar (&out)[16]) {
	std::set<ea_t> funcs;
	xrefblk_t xb;
	for (bool ok = xb.first_to(obj, XREF_DATA); ok; ok = xb.next_to())
		if (const func_t* f = get_func(xb.from)) funcs.insert(f->start_ea);

	for (const ea_t f : funcs) {
		cfuncptr_t cf = decompile_at(f);
		if (cf == nullptr) continue;

		call_collector_t cc;
		cc.apply_to(&cf->body, nullptr);

		// FUID::FUID(&iid, &v) with v holding a constant TUID (JUCE 7.0):
		//     si128 = _mm_load_si128(&xmmword_X); FUID::FUID(&iid, &si128);
		factory_collector_t col(&*cf);
		col.apply_to(&cf->body, nullptr);
		for (const call_t& c : cc.calls) {
			bool passes = false;
			for (const call_arg_t& a : c.args)
				passes |= a.k == call_arg_t::OBJ && a.ea == obj;
			if (!passes) continue;

			for (const call_arg_t& a : c.args) {
				if (a.k == call_arg_t::VAR) {
					auto w = col.wide_args.find({ c.ea, a.var });
					if (w == col.wide_args.end() || w->second.raw_len < 16)
						continue;
					memcpy(out, w->second.raw, 16);
				} else if (a.k == call_arg_t::OBJ && a.ea != obj &&
						   initialized(a.ea)) {
					if (get_bytes(out, 16, a.ea) != 16) continue;
				} else
					continue;

				rv_log("  cid of %a from the constant passed at %a", obj, c.ea);
				return true;
			}
		}

		bool have = false;
		uint32 l[4] = {};
		for (const call_t& c : cc.calls) {
			qstring n;
			if (c.callee != BADADDR && get_name(&n, c.callee) > 0 &&
				strstr(n.c_str(), "convertJucePluginId") != nullptr &&
				c.args.size() >= 3 && c.args[0].k == call_arg_t::NUM &&
				c.args[1].k == call_arg_t::NUM &&
				c.args[2].k == call_arg_t::NUM &&
				juce_interface_long(c.args[2].num, l[1])) {
				l[0] = 0xABCDEF01;
				l[2] = uint32(c.args[0].num);
				l[3] = uint32(c.args[1].num);
				have = true;
				continue;
			}

			if (!have) continue;
			for (const call_arg_t& a : c.args)
				if (a.k == call_arg_t::OBJ && a.ea == obj) {
					tuid_from_longs(l, com, out);
					rv_log("  cid of %a from convertJucePluginId at %a", obj,
						c.ea);
					return true;
				}
		}
	}
	return false;
}

} // namespace

void tuid_from_longs(const uint32 (&l)[4], bool com, uchar (&out)[16]) {
	for (int w = 0; w < 4; w++)
		for (int k = 0; k < 4; k++)
			out[4 * w + k] = uchar(l[w] >> (24 - 8 * k));
	if (!com) return;
	std::swap(out[0], out[3]);
	std::swap(out[1], out[2]);
	std::swap(out[4], out[5]);
	std::swap(out[6], out[7]);
}

store_t raw_store(loc_t at, const uchar* raw, int size, ea_t ea) {
	store_t s = num_store(at, size, 0, ea);
	memcpy(s.val.raw, raw, size);
	s.val.raw_len = size;
	for (int i = 0; i < size && i < 8; i++)
		s.val.num |= uint64(raw[i]) << (8 * i);
	return s;
}

bool match_uid_builder(const std::vector<call_arg_t>& a, uint32 (&l)[4]) {
	if (a.size() != 5 || a[0].k != call_arg_t::VAR) return false;

	for (int i = 1; i < 5; i++)
		if (a[i].k != call_arg_t::NUM) return false;

	for (int i = 0; i < 4; i++)
		l[i] = uint32(a[i + 1].num);

	return true;
}

bool global_tuid(ea_t ea, bool com, uchar (&out)[16]) {
	if (initialized(ea)) return get_bytes(out, 16, ea) == 16;

	// a member of a global object: FUID::data
	const ea_t head = get_item_head(ea);
	return from_initializer(head, com, out) ||
		   (head != ea && from_initializer(ea, com, out));
}

qstring cid_hex(const factory_struct_t& s) {
	qstring out;
	auto it = s.fields.find("cid");
	if (it == s.fields.end()) return out;

	const val_t& v = it->second.v;
	uchar raw[16];

	if (v.t == val_t::NUM && v.raw_len == 16) memcpy(raw, v.raw, 16);
	else if (v.t != val_t::ADDR ||
			 !global_tuid(v.ea, inf_get_filetype() == f_PE, raw))
		return out;

	for (uchar b : raw)
		out.cat_sprnt("%02X", b);

	return out;
}

} // namespace rv::vst3
