/**
 * @file classes.cpp
 * @brief Labeling and reporting of VST3 classes: create function names,
 * comments and the report.
 */
#include "classes.hpp"
#include "object.hpp"
#include "classinfo/cid.hpp"
#include "classinfo/link.hpp"
#include "core/log.hpp"
#include "db/comments.hpp"
#include "db/names.hpp"
#include "db/type_name.hpp"
#include "db/segments.hpp"
#include "debugger/breakpoint.hpp"
#include "decomp/analysis.hpp"
#include "decomp/call.hpp"
#include "ui/views/report.hpp"
#include <bytes.hpp>
#include <cstring>
#include <map>
#include <name.hpp>
#include <set>
#include <vector>

namespace rv::vst3 {

namespace {

/**
 * @brief @p s as an identifier: other characters become single `_`, trimmed at
 * the ends
 */
qstring sanitize(const qstring& s) {
	qstring out;

	for (char ch : s) {
		const bool ok = qisalnum(uchar(ch)) || ch == '_';
		if (ok) out.append(ch);

		else if (!out.empty() && out.last() != '_')
			out.append('_');
	}

	while (!out.empty() && out.last() == '_')
		out.remove_last();

	return out;
}

/**
 * @brief Names the function @p ea @p nm, keeping a name a user gave it
 */
void name_func(ea_t ea, const qstring& nm) {
	debug::note_role(ea, nm.c_str());
	if (has_user_name(get_flags(ea))) {
		qstring cur;
		get_ea_name(&cur, ea);
		rv_log("    %a: keeping existing name '%s'", ea, cur.c_str());
		note_kept_role(ea, nm.c_str());
	} else if (set_name(ea, nm.c_str(), SN_NOWARN | SN_FORCE)) {
		rv_log("    %a: named %s", ea, nm.c_str());
	}
}

/**
 * @brief Names the create function of @p r @p fname and refreshes its
 * decompilation
 */
void apply_class(const class_rec_t& r, const qstring& fname) {
	name_func(r.create, fname);

	if (!is_userti(r.create)) {
		qstring d;
		const qstring unk = resolve_type(VST3_SCOPE, "FUnknown");

		d.sprnt("%s f(void *context);",
			unk.empty() ? "void *" : (unk + " *").c_str());

		if (apply_definite_proto(r.create, d.c_str()))
			rv_log("    %a: prototype applied", r.create);
	}

	qstring c = "REverb: VST3 createInstance";

	c.cat_sprnt("\nclass \"%s\"", r.name.c_str());
	c.cat_sprnt("\ncid %s", r.cid.empty() ? "?" : r.cid.c_str());
	c.cat_sprnt("\ncategory %s", r.category.c_str());

	if (r.have_flags)
		c.cat_sprnt("\nclassFlags 0x%llX", (unsigned long long)r.flags);
	else
		c.append("\nclassFlags ?");

	add_func_cmt(r.create, c);

	qstring site;
	site.sprnt("%s: %s (%s)",
		r.callee != BADADDR ? "registerClass" : "VST3 class entry",
		r.name.c_str(), r.category.c_str());
	add_cmt(r.call_ea, site);

	if (r.callee != BADADDR && !in_extern_seg(r.callee))
		debug::note_role(r.callee, "vst3_registerClass");
	if (r.callee != BADADDR && !in_extern_seg(r.callee) &&
		!has_user_name(get_flags(r.callee)) &&
		set_name(r.callee, "vst3_registerClass", SN_NOWARN | SN_FORCE)) {
		rv_log("    %a: named vst3_registerClass", r.callee);
	}

	mark_cfunc_dirty(r.create);
}

/**
 * @brief Adds the class @p r to the report
 *
 * @param missing Shown as the `createInstance` row when no create function was
 * found, null otherwise
 */
void report_class(
	const class_rec_t& r, const char* missing, const qstring& role) {
	// one line per class, for test/test.py
	qstring create = "?", via = "?";
	if (r.create != BADADDR) create.sprnt("%a", r.create);
	if (r.found_in != BADADDR) get_short_name(&via, r.found_in);
	rv_log("VST3 class: cid=%s category=\"%s\" name=\"%s\" create=%s via=%s",
		r.cid.empty() ? "?" : r.cid.c_str(), r.category.c_str(), r.name.c_str(),
		create.c_str(), via.c_str());

	qstring title;
	title.sprnt("VST3 class \"%s\"", r.name.empty() ? "?" : r.name.c_str());
	report::heading(title, r.create);

	report::row("category", r.category.empty() ? "(none)" : r.category);

	qstring v;
	for (const char* f :
		{ "subCategories", "vendor", "version", "sdkVersion" }) {
		if (str_field(*r.s, f, v) && !v.empty()) report::row(f, v);
	}

	report::row("cid", r.cid.empty() ? "(unknown)" : r.cid);

	if (r.have_flags) {
		v.sprnt("0x%llX", (unsigned long long)r.flags);
		report::row("classFlags", v);
	}

	if (missing != nullptr) report::row("createInstance", missing);
	else
		report::slot_row("createInstance", r.create, role);
}

} // namespace

void label_classes(const std::vector<class_src_t>& srcs) {
	// key -> position in found
	std::map<qstring, size_t> by_key;
	std::vector<std::pair<const factory_struct_t*, const class_src_t*>> found;

	for (const class_src_t& src : srcs)
		for (const factory_struct_t& s : src.structs) {
			if (!s.type || strcmp(s.type, "PClassInfo2") != 0) continue;

			qstring key = cid_hex(s);
			if (key.empty()) {
				qstring cat, name;
				str_field(s, "category", cat);
				str_field(s, "name", name);
				key.sprnt("%s/%s", cat.c_str(), name.c_str());
			}

			auto it = by_key.find(key);
			if (it == by_key.end()) {
				by_key.emplace(key, found.size());
				found.emplace_back(&s, &src);
			} else if (s.fields.size() > found[it->second].first->fields.size())
				found[it->second] = { &s, &src }; // the richer one
		}

	std::map<const class_src_t*, call_collector_t> calls;

	std::vector<class_rec_t> recs, unmatched;
	for (const auto& [sp, src] : found) {
		const factory_struct_t& s = *sp;

		class_rec_t r;
		r.s = &s;
		r.found_in = src->cf->entry_ea;
		str_field(s, "name", r.name);
		str_field(s, "category", r.category);
		r.cid = cid_hex(s);

		r.have_flags = num_field(s, "classFlags", r.flags);

		if (s.root != GLOBAL_ROOT && s.base_off != 0) {
			rv_log("class \"%s\" [%s]: local PClassInfo2 at var%d%+lld, "
				   "skipped",
				r.name.c_str(), r.category.c_str(), s.root,
				(long long)s.base_off);
			unmatched.push_back(std::move(r));
			continue;
		}

		auto cc = calls.find(src);
		if (cc == calls.end()) {
			cc = calls.emplace(src, call_collector_t()).first;
			cc->second.apply_to(&src->cf->body, nullptr);
		}

		if (s.create != BADADDR && ensure_func(s.create) != nullptr) {
			r.create = resolve_thunk(s.create);
			r.call_ea = s.create_site;
		} else if (!find_register_call(cc->second.calls, s, r)) {
			rv_log("class \"%s\" [%s]: no registerClass call found",
				r.name.c_str(), r.category.c_str());
			unmatched.push_back(std::move(r));
			continue;
		}

		rv_log("class \"%s\" [%s] -> createFunc %a", r.name.c_str(),
			r.category.c_str(), r.create);
		recs.push_back(std::move(r));
	}

	if (recs.empty() && unmatched.empty())
		report::row("classes", "(no PClassInfo2 found)");

	for (const class_rec_t& r : unmatched)
		report_class(r, "(no registerClass call found)", qstring());

	if (recs.empty()) return;

	std::map<qstring, int> uses;
	for (const class_rec_t& r : recs)
		uses[sanitize(r.name)]++;

	std::set<ea_t> done;
	std::map<ea_t, qstring> roles; // create function -> its name, as reported
	for (const class_rec_t& r : recs) {
		qstring n = sanitize(r.name);

		if (n.empty()) n = "class";

		if (uses[sanitize(r.name)] > 1) {

			if (r.category == "Audio Module Class") {
				n.append("_processor");
			} else if (r.category == "Component Controller Class") {
				n.append("_controller");
			} else {
				n.cat_sprnt("_%s", sanitize(r.category).c_str());
			}
		}

		if (!done.insert(r.create).second) {
			rv_log("  createFunc %a shared with another class", r.create);
			qstring site;

			site.sprnt(
				"registerClass: %s (%s)", r.name.c_str(), r.category.c_str());
			add_cmt(r.call_ea, site);
			continue;
		}

		roles[r.create] = qstring("vst3_createInstance_") + n;
		apply_class(r, roles[r.create]);
		type_object(r);
	}

	for (const class_rec_t& r : recs)
		report_class(r, nullptr, roles[r.create]);

	for (const class_src_t& src : srcs)
		mark_cfunc_dirty(src.cf->entry_ea);
}

} // namespace rv::vst3
