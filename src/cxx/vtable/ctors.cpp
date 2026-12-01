/**
 * @file ctors.cpp
 * @brief Constructor and destructor labeling, see ctors.hpp.
 */
#include "ctors.hpp"
#include "apply.hpp"
#include "hexrays.hpp"
#include "layout.hpp"
#include "core/log.hpp"
#include "ui/progress.hpp"
#include "decomp/analysis.hpp"
#include <funcs.hpp>
#include <map>
#include <algorithm>
#include <name.hpp>
#include <set>
#include <typeinf.hpp>
#include <xref.hpp>

namespace rv::vtbl {

namespace {

/** @brief Functions decompiled at most, the rest are left alone */
constexpr size_t MAX_CANDIDATES = 3000;

/** @brief `AudioBuffer` of `juce::AudioBuffer<float>` */
qstring bare_name(const qstring& cls) {
	qstring s = rtti::short_name(cls);
	const size_t lt = s.find('<');
	if (lt != qstring::npos) s.resize(lt);
	return s;
}

/**
 * @brief Whether REverb may rename @p f: a dummy name, or the `C::vfuncN` the
 * slot labeling gave it
 */
bool renamable(ea_t f) {
	const flags64_t fl = get_flags(f);
	if (has_dummy_name(fl)) return true;

	qstring cur;
	get_ea_name(&cur, f);
	return cur.find("::vfunc") != qstring::npos;
}

/** @brief Names @p f @p base, or `base_N` when the name is taken */
bool name_unique(ea_t f, const qstring& base) {
	qstring n = base;
	for (int k = 1; k < 32; k++) {
		if (set_name(f, n.c_str(), SN_NOWARN | SN_NOCHECK)) return true;
		n.sprnt("%s_%d", base.c_str(), k);
	}
	return false;
}

/** @brief Types the first argument of @p cf's function as `cls *` */
bool type_this(cfunc_t* cf, const tinfo_t& cls) {
	const ea_t f = cf->entry_ea;
	if (is_userti(f)) return false;

	tinfo_t cur;
	func_type_data_t fd;
	if (!cf->get_func_type(&cur) || !cur.get_func_details(&fd) || fd.empty())
		return false;

	tinfo_t self;
	self.create_ptr(cls);
	fd[0].type = self;

	tinfo_t ft;
	return ft.create_func(fd) && apply_tinfo(f, ft, TINFO_DEFINITE);
}

} // namespace

void label_ctors(const rtti::class_hierarchy& classes, ctor_index_t* index) {
	// primary vtable -> class, and the primary vtables holding each function
	std::map<ea_t, ea_t> primary;
	std::multimap<ea_t, ea_t> slot_of;

	for (const auto& [ti, n] : classes.nodes())
		for (const ea_t vt : n.vtables) {
			rtti::class_info ci;
			if (!rtti::parse_rtti(vt, &ci) || ci.sub_offset != 0) continue;
			primary[vt] = ti;

			const size_t ext = extent(vt);
			for (size_t j = 0; j < ext; j++) {
				const ea_t f = read_slot(vt, j);
				if (is_slot_target(f)) slot_of.emplace(f, vt);
			}
		}

	// the functions referring to a primary vtable
	std::set<ea_t> cands;
	ui::progress_t find("Finding constructor candidates", primary.size());
	for (const auto& [vt, ti] : primary) {
		if (!find.step()) return;
		xrefblk_t xb;
		for (bool ok = xb.first_to(vt, XREF_DATA); ok; ok = xb.next_to()) {
			const func_t* pf = get_func(xb.from);
			if (pf != nullptr && (pf->flags & FUNC_LIB) == 0)
				cands.insert(pf->start_ea);
		}
	}

	if (cands.size() > MAX_CANDIDATES)
		rv_log("Constructors: %u candidates, only the first %u checked",
			unsigned(cands.size()), unsigned(MAX_CANDIDATES));

	int ctors = 0, dtors = 0, named = 0, typed = 0;
	size_t checked = 0;

	ui::progress_t prog("Labeling constructors and destructors",
		std::min(cands.size(), MAX_CANDIDATES));
	for (const ea_t f : cands) {
		if (checked++ >= MAX_CANDIDATES || !prog.step()) break;

		cfuncptr_t cf = decompile_at(f);
		if (cf == nullptr || cf->argidx.empty()) continue;

		// the class it builds: the vtable stored last at this+0
		const ea_t vt = ctor_vtable(&*cf, cf->argidx[0]);
		auto p = primary.find(vt);
		if (p == primary.end()) continue;

		const rtti::class_node* node = classes.find(p->second);
		if (node == nullptr) continue;
		const qstring& cls = node->info.name;

		// in a slot of its own vtable: the virtual destructor; in another
		// class's slot it is some other method that resets the vptr
		bool dtor = false, foreign = false;
		auto [lo, hi] = slot_of.equal_range(f);
		for (auto it = lo; it != hi; ++it)
			(it->second == vt ? dtor : foreign) = true;
		if (foreign && !dtor) continue;

		(dtor ? dtors : ctors)++;
		if (!dtor && index != nullptr) (*index)[p->second].push_back(f);

		qstring name;
		name.sprnt(
			"%s::%s%s", cls.c_str(), dtor ? "~" : "", bare_name(cls).c_str());
		if (renamable(f) && name_unique(f, name)) named++;

		const tinfo_t t = find_class_type(cls);
		if (!t.empty() && type_this(&*cf, t)) typed++;
	}

	rv_log("Constructors: %u candidates, %d constructors, %d destructors, "
		   "%d named, %d typed",
		unsigned(cands.size()), ctors, dtors, named, typed);
}

} // namespace rv::vtbl
