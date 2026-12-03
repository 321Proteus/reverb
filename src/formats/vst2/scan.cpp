/**
 * @file scan.cpp
 * @brief VST2 scan.
 */
#include "ui/widgets/progress.hpp"
#include "core/log.hpp"
#include "opcode.hpp"
#include "db/names.hpp"
#include "decomp/analysis.hpp"
#include "cxx/vtable.hpp"
#include "aeffect.hpp"
#include "debugger/breakpoint.hpp"
#include "vst2.hpp"
#include <auto.hpp>
#include <funcs.hpp>
#include <hexrays.hpp>
#include <ida.hpp>
#include <nalt.hpp>
#include <name.hpp>
#include <pro.h>
#include <search.hpp>
#include <bytes.hpp>
#include <segment.hpp>
#include <map>
#include <set>
#include <utility>
#include <ua.hpp>
#include "db/func_iter.hpp"
#include "db/types.hpp"
#include "ui/views/report.hpp"

/**
 * @brief Calls @p data(ea) for every aligned occurrence of @p x in data, and
 * @p code(insn_ea) for every instruction with @p x as an immediate (the bytes
 * of an x86 immediate are the value itself)
 */
template <typename D, typename C>
static void iterate_magic_dword(D&& data, C&& code, uint32 x = VST2_MAGIC) {

	uchar b[4];
	for (int i = 0; i < 4; i++)
		b[i] = uchar(x >> (inf_is_be() ? 24 - 8 * i : 8 * i));

	qstring pat;
	pat.sprnt("%02X %02X %02X %02X", b[0], b[1], b[2], b[3]);

	compiled_binpat_vec_t bp;
	qstring err;

	if (!parse_binpat_str(
			&bp, inf_get_min_ea(), pat.c_str(), 16, PBSENC_DEF1BPU, &err)) {
		rv_log("Failed to compile VST2 magic pattern: %s", err.c_str());
		return;
	}

	for (segment_t* s = get_first_seg(); s != nullptr;
		s = get_next_seg(s->start_ea)) {
		if (s->type == SEG_XTRN || s->type == SEG_BSS) continue;

		for (ea_t ea = s->start_ea; ea < s->end_ea; ea++) {
			ea = bin_search(ea, s->end_ea, bp,
				BIN_SEARCH_FORWARD | BIN_SEARCH_NOBREAK | BIN_SEARCH_NOSHOW);

			if (ea == BADADDR) break;

			const ea_t head = get_item_head(ea);
			if (is_code(get_flags(head))) {
				insn_t insn;
				if (decode_insn(&insn, head) <= 0) continue;

				for (const op_t& op : insn.ops) {
					if (op.type == o_void) break;
					if (op.type == o_imm && uint32(op.value) == x) {
						code(head);
						break;
					}
				}
				continue;
			}

			if (ea % 4 == 0) data(ea);
		}
	}
}

/**
 * @brief Collects the functions that may build an `AEffect`: those with the
 * VST2 magic as an immediate, or referencing it in data
 *
 * Waits for auto-analysis first.
 *
 * @param funcs Receives the function start addresses
 */
static void find_candidates(std::set<ea_t>& funcs) {

	char buf[256];
	get_input_file_path(buf, sizeof(buf));

	rv_log("waiting for analysis of %s", buf);
	{
		rv::ui::progress_t w("Waiting for the IDA analysis");
		auto_wait();
	}
	rv::ui::progress_t p("Finding AEffect initializers");

	int hits = 0;
	auto found_imm = [&](ea_t ea) {
		const func_t* f = get_func(ea);
		if (f == nullptr) return;
		funcs.insert(f->start_ea);
		rv_log("Magic imm at %a (func %a)", ea, f->start_ea);
		hits++;
	};

	// arm64 builds the magic in halves; x86 immediates are found by the byte
	// search below
	const bool arm64 = (inf_get_procname() == "ARM") && inf_is_64bit();
	const bool x86 = inf_get_procname() == "metapc";

	for (int i = 0, n = x86 ? 0 : get_func_qty(); i < n; i++) {

		ea_t func_ea = rv_func_start(i);
		if (func_ea == BADADDR) continue;
		rv_fii_t fii;

		for (bool ok = rv_fii_set(fii, func_ea); ok; ok = fii.next_code()) {

			ea_t ea = fii.current();
			insn_t insn;

			if (decode_insn(&insn, ea) <= 0) continue;
			for (const op_t& op : insn.ops) {

				if (op.type == o_void) break;
				if (op.type != o_imm) continue;

				if (uint32(op.value) == VST2_MAGIC) {
					found_imm(ea);
				}

				else if (arm64 && uint32(op.value) == VST2_MAGIC >> 16) {

					qstring mnem;
					print_insn_mnem(&mnem, ea);
					if (mnem == "MOVK") {
						funcs.insert(func_ea);
						rv_log("Magic MOVK half at %a (func %a)", ea, func_ea);
						hits++;
					}
				}
			}
		}
	}

	iterate_magic_dword(
		[&](ea_t d) {
			xrefblk_t xb;
			for (bool ok = xb.first_to(d, XREF_DATA); ok; ok = xb.next_to())
				if (func_t* f = get_func(xb.from)) funcs.insert(f->start_ea);
		},
		[&](ea_t ea) {
			if (!x86) return; // already seen by the loop
			found_imm(ea);
		});
}

namespace rv::vst2 {

namespace {

/** @brief The callbacks of the `AEffect`s found: (offset in it, function) */
std::vector<std::pair<int64, ea_t>> g_callbacks;

/** @brief Offset of `AEffect::object`, -1 if the layout lacks it */
int64 g_object_off = -1;

} // namespace

/**
 * @brief Most derived vtables of the object behind an `AEffect`
 *
 * When the `AEffect` initializer stores its own object as `AEffect::object`, it
 * is a constructor and the classes built on top of it are the plugin classes.
 * Otherwise follows `audioMaster` from the entry point.
 */
static std::vector<ea_t> plugin_vtables(const aeffect_hit_t& h) {
	auto o = h.fields.find("object");

	if (o != h.fields.end() && o->second.v.t == val_t::LOCAL &&
		o->second.v.loc.var == h.root && o->second.v.loc.off == 0) {

		cfuncptr_t cf = decompile_at(h.func);

		if (cf != nullptr && !cf->argidx.empty() && cf->argidx[0] == h.root) {
			std::vector<ea_t> v = vtbl::most_derived(h.func);
			for (const ea_t vt : v)
				rv_log("Most derived from ctor %a: vtable %a", h.func, vt);
			if (!v.empty()) return v;
		}
	}

	const ea_t vt = find_plugin_vtable(find_entry());
	if (vt == BADADDR) return {};

	return { vt };
}

/**
 * @brief Names the method of `AEffect::object` that a callback only forwards to
 * `vst2_<field>_impl`
 */
static void label_impls(const aeffect_hit_t& h, ea_t vtable, int64 object_off) {
	obj_tracker_t obj;
	obj.src_off = object_off;
	obj.vtable = vtable;

	for (const auto& [field, fv] : h.fields) {
		if (field == "dispatcher" || fv.v.t != val_t::ADDR ||
			!is_code_addr(fv.v.ea))
			continue;

		const ea_t impl = virtual_tail_callee(fv.v.ea, obj);
		if (impl == BADADDR) continue;

		if (!vtbl::unique_slot(vtable, impl)) {
			rv_log("    %s -> %a: shared by several methods, left unnamed",
				field.c_str(), impl);
			continue;
		}

		qstring nm;
		nm.sprnt("vst2_%s_impl", field.c_str());
		debug::note_role(impl, nm.c_str());

		if (!has_dummy_name(get_flags(impl))) {
			get_ea_name(&nm, impl);
			qstring role;
			role.sprnt("vst2_%s_impl", field.c_str());
			note_kept_role(impl, role.c_str());
			rv_log("    %s -> %a: implementation keeps its name '%s'",
				field.c_str(), impl, nm.c_str());
			continue;
		}

		if (set_name(impl, nm.c_str(), SN_NOWARN | SN_FORCE)) {
			rv_log("    %s -> %a: implementation named %s", field.c_str(), impl,
				nm.c_str());
			mark_cfunc_dirty(fv.v.ea);
		}
	}
}

void scan() {

	const ea_t entry = find_entry();
	report::heading("VST2 entry", entry);
	report::addr_row("entry", entry);

	std::set<ea_t> candidates;
	find_candidates(candidates);

	std::vector<aeffect_hit_t> all_hits;

	layout_t layout;
	load_layout("AEffect", members, layout, inf_is_64bit() ? 192 : 144, false);
	const std::vector<aeffect_field_t>& fields = layout.fields;
	const int size = layout.size;

	{
		ui::progress_t p("Reading AEffect initializers", candidates.size());
		for (const ea_t c_ea : candidates) {
			if (!p.step()) return;

			cfuncptr_t cf = decompile_at(c_ea);
			if (cf != nullptr) {
				auto hits = extract_aeffects(fields, size, cf);
				all_hits.insert(all_hits.end(), hits.begin(), hits.end());
			}
		}
	}
	ui::progress_t p("Analyzing the plugin object and dispatcher");

	if (all_hits.empty()) {
		report::heading("VST2 AEffect");
		report::row("AEffect", "(not found)");
	}

	int64 object_off = -1;
	for (const aeffect_field_t& f : fields)
		if (f.name == "object") object_off = f.off;

	// for type_object(), once the classes are known
	g_callbacks.clear();
	g_object_off = object_off;
	for (const aeffect_hit_t& h : all_hits) {
		for (const aeffect_field_t& f : fields) {

			auto v = h.fields.find(f.name);
			if (v != h.fields.end() && v->second.v.t == val_t::ADDR &&
				is_code_addr(v->second.v.ea))
				g_callbacks.emplace_back(f.off, v->second.v.ea);
		}
	}

	// Some plugins share a single dispatcher between classes
	std::map<ea_t, std::vector<dispatcher_info_t>> results;
	std::set<std::pair<ea_t, ea_t>> done; // (dispatcher, vtable)

	for (const aeffect_hit_t& h : all_hits) {
		apply_aeffect(fields, h, all_hits.size() > 1);

		auto d = h.fields.find("dispatcher");
		if (d == h.fields.end() || d->second.v.t != val_t::ADDR) continue;
		const ea_t disp = d->second.v.ea;

		std::vector<ea_t> vtables = plugin_vtables(h);

		// Several plugin classes would need a name per class
		if (vtables.size() == 1 && object_off >= 0)
			label_impls(h, vtables[0], object_off);

		if (vtables.empty()) vtables.push_back(BADADDR); // direct only

		for (const ea_t vt : vtables) {
			if (!done.insert({ disp, vt }).second) continue;
			rv_log("Plugin object vtable %a (%s)", vt,
				vt == BADADDR ? "none" : rtti::class_name(vt).c_str());

			dispatcher_info_t info;
			if (analyze_dispatcher(disp, vt, object_off, info))
				results[disp].push_back(std::move(info));
		}
	}

	for (const auto& [disp, infos] : results)
		apply_dispatcher(infos);
}
/**
 * @brief Whether class @p ti is @p base or has it as a non-virtual base at
 * offset 0
 */
static bool derives_at_0(
	const rtti::class_hierarchy& classes, ea_t ti, const char* base) {
	const rtti::class_node* n = classes.find(ti);
	if (n == nullptr) return false;
	if (rtti::short_name(n->info.name) == base) return true;

	for (const rtti::base_info& b : n->info.bases)
		if (!b.is_virtual && b.offset == 0 && rtti::short_name(b.name) == base)
			return true;
	return false;
}

void type_object(
	const rtti::class_hierarchy& classes, const vtbl::object_index_t& objects) {
	if (g_object_off < 0 || g_callbacks.empty()) return;

	// the classes that store a callback and a pointer to themselves, both in
	// the same AEffect: P - X == offset of the callback - offset of object
	std::set<ea_t> found;
	for (const auto& [cb_off, func] : g_callbacks) {
		auto [flo, fhi] = objects.funcs.equal_range(func);

		for (auto f = flo; f != fhi; ++f) {
			const auto [cls, at] = f->second;

			auto [slo, shi] = objects.self.equal_range(cls);
			for (auto s = slo; s != shi; ++s) {
				const auto [self_at, k] = s->second;

				if (k == 0 && at - self_at == cb_off - g_object_off)
					found.insert(cls);
			}
		}
	}
	if (found.empty()) {
		rv_log("AEffect::object: the class it points to is unknown, left "
			   "as is");
		return;
	}

	// the SDK class all of them are, with a typed vtable in the types
	const char* sdk = nullptr;
	for (const char* c : { "AudioEffectX", "AudioEffect" }) {
		bool all = true;

		for (const ea_t ti : found)
			all = all && derives_at_0(classes, ti, c);
		if (all) {
			sdk = c;
			break;
		}
	}

	qstring names;
	for (const ea_t ti : found) {
		const rtti::class_node* n = classes.find(ti);
		names.cat_sprnt("%s%s", names.empty() ? "" : ", ",
			n != nullptr ? n->info.name.c_str() : "?");
	}
	if (sdk == nullptr) {
		rv_log("AEffect::object points to %s, not a VST2 SDK class, left as is",
			names.c_str());
		return;
	}

	tinfo_t ae, cls;
	if (!ae.get_named_type(nullptr, "AEffect") || !ae.is_udt() ||
		!cls.get_named_type(nullptr, sdk) || !cls.is_udt()) {
		rv_log("AEffect::object: AEffect or %s has no struct type", sdk);
		return;
	}

	udm_t m;
	m.name = "object";
	const int idx = ae.find_udm(&m, STRMEM_NAME);
	if (idx < 0) return;

	tinfo_t want;
	want.create_ptr(cls);
	if (m.type == want) return; // done before

	// only the SDK's untyped pointer is replaced, never a user's choice
	if (!m.type.is_ptr() || !m.type.get_pointed_object().is_void()) {
		rv_log("AEffect::object is typed %s, left as is", m.type.dstr());
		return;
	}

	info("AUTOHIDE DATABASE\n"
		 "REverb will retype AEffect::object from void * to %s *.\n\n"
		 "It points to the plugin object (%s), which derives from the VST2 "
		 "SDK class %s, so calls through it read as "
		 "effect->object->processReplacing(...).\n\n"
		 "The type changes in this database only and can be reverted in "
		 "Local Types.",
		sdk, names.c_str(), sdk);

	if (ae.set_udm_type(size_t(idx), want) != TERR_OK) {
		rv_log("AEffect::object: retyping to %s * failed", sdk);
		return;
	}
	rv_log("AEffect::object retyped %s * (%s)", sdk, names.c_str());
}

} // namespace rv::vst2
