/**
 * @file engine.cpp
 * @brief Interprocedural audio taint, see engine.hpp.
 */
#include "engine.hpp"
#include "library.hpp"
#include "core/log.hpp"
#include "ui/widgets/progress.hpp"
#include "decomp/analysis.hpp"
#include "decomp/ctree.hpp"
#include <algorithm>
#include <idp.hpp>
#include <name.hpp>
#include <ua.hpp>
#include <xref.hpp>
#include <typeinf.hpp>
#include <set>

namespace rv::taint {

/**
 * Memory keys an entry or summary takes at most. Context-insensitive joins of
 * one method entered on different member objects shift keys by the distance
 * between them, which can go on forever
 */
constexpr size_t MAX_MEM_KEYS = 2048;

/**
 * @brief Joins map @p src into @p dst, with at most @p cap keys.
 * @returns True if anything grew
 */
template <class K>
static bool merge_map(std::map<K, taint_val_t>& dst,
	const std::map<K, taint_val_t>& src, size_t cap = SIZE_MAX) {
	bool grew = false;

	for (const auto& [k, v] : src) {
		auto it = dst.find(k);
		if (it == dst.end()) {
			if (v.empty() || dst.size() >= cap) continue;
			it = dst.emplace(k, taint_val_t()).first;
		}
		grew |= it->second.merge(v);
	}

	return grew;
}

bool entry_t::merge(const entry_t& o) {
	const bool a = merge_map(args, o.args);
	return merge_map(mem, o.mem, MAX_MEM_KEYS) || a;
}

int entry_t::min_args() const {
	int n = 0;
	for (const auto& [pos, v] : args)
		n = std::max(n, pos + 1);

	for (const auto& [k, v] : mem)
		n = std::max(n, k.first + 1);

	return n;
}

bool summary_t::merge(const summary_t& o) {
	const bool r = ret.merge(o.ret);
	return merge_map(mem, o.mem, MAX_MEM_KEYS) || r;
}

// For the log: the keys of after that are new or grew over before
static bool differs(const taint_val_t& a, const taint_val_t& b) {
	return a.seeds != b.seeds || a.output != b.output || a.off != b.off ||
		   a.type.is_ptr() != b.type.is_ptr();
}

static void key_str(qstring& out, int k) { out.cat_sprnt("arg %d", k); }

static void key_str(qstring& out, const arg_mem_t& k) {
	if (k.second == OFF_ANY) out.cat_sprnt("*(%d+any)", k.first);
	else
		out.cat_sprnt("*(%d%+lld)", k.first, (long long)k.second);
}

template <class K>
static void grown(qstring& out, const std::map<K, taint_val_t>& before,
	const std::map<K, taint_val_t>& after) {
	constexpr int MAX_KEYS = 6;
	int n = 0;
	for (const auto& [k, v] : after) {
		auto it = before.find(k);
		if (it != before.end() && !differs(it->second, v)) continue;
		if (n++ == MAX_KEYS) {
			out += " ...";
			return;
		}
		out += out.empty() ? "" : " ";
		key_str(out, k);
		if (it != before.end()) out += "(grew)";
	}
}

bool engine_t::once(ea_t key) { return logged_.insert(key).second; }

void engine_t::enqueue(ea_t ea) {
	func_rec_t& r = funcs_[ea];
	if (r.queued) return;

	r.queued = true;
	queue_.push_back(ea);
}

void engine_t::add_seed(ea_t ea, int arg, const taint_val_t& v) {
	func_rec_t& r = funcs_[ea];
	r.depth = 0;
	r.entry.args[arg].merge(v);
	enqueue(ea);
}

void engine_t::run() {
	ui::progress_t p("Tracing the audio signal (functions walked)");
	while (!queue_.empty()) {
		if (!p.step()) break;
		const ea_t ea = queue_.front();
		queue_.pop_front();
		analyze(ea);
	}
}

/**
 * @brief Decompiles the direct callees of @p cf that have no user prototype,
 * so Hex-Rays stores the prototype it finds for them
 *
 * At scan time a callee may not have been decompiled yet, and the call is
 * shown with a guess from its registers that can drop the audio arguments:
 * `v6 = (int)inputs; f(object, v6)`.
 *
 * @return Whether a callee's prototype changed: @p cf is stale then
 */
static bool settle_callees(cfunc_t* cf) {
	constexpr int MAX_CALLEES = 32;

	struct finder_t : public ctree_visitor_t {
		std::set<ea_t> callees;
		finder_t() : ctree_visitor_t(CV_FAST) {}
		int idaapi visit_expr(cexpr_t* e) override {
			if (e->op != cot_call) return 0;
			const cexpr_t* fn = strip_casts(e->x);
			if (fn->op == cot_obj) callees.insert(fn->obj_ea);
			return 0;
		}
	} f;

	f.apply_to(&cf->body, nullptr);

	bool changed = false;
	int n = 0;
	for (const ea_t c : f.callees) {
		const ea_t t = resolve_thunk(c);
		if (t == cf->entry_ea || is_library(t) || is_userti(t)) continue;
		if (++n > MAX_CALLEES) break;

		qstring before, after;
		tinfo_t ti;

		if (get_tinfo(&ti, t)) ti.print(&before);
		if (decompile_at(t) == nullptr) continue;

		if (get_tinfo(&ti, t)) ti.print(&after);
		changed |= before != after;
	}
	return changed;
}

void engine_t::analyze(ea_t ea) {
	func_rec_t& rec = funcs_[ea];
	rec.queued = false;

	if (rec.runs >= lim_.max_runs) {
		if (once(ea)) {
			rv_log("Taint: %a walked %d times, stopping (last queued by %s; "
				   "entry %u arg(s) %u mem, summary %u mem)",
				ea, rec.runs, rec.why.empty() ? "?" : rec.why.c_str(),
				unsigned(rec.entry.args.size()), unsigned(rec.entry.mem.size()),
				unsigned(rec.sum.mem.size()));

			if (rec.entry.mem.size() >= MAX_MEM_KEYS ||
				rec.sum.mem.size() >= MAX_MEM_KEYS)
				rv_log("Taint: %a memory keys capped at %u", ea,
					unsigned(MAX_MEM_KEYS));

			cap_hits_++;
		}
		return;
	}

	// once: callees decompiled first, then this again if they changed
	if (rec.runs == 0)
		if (cfuncptr_t first = decompile_at(ea);
			first != nullptr && settle_callees(&*first))
			mark_cfunc_dirty(ea);

	rec.runs++;

	cfuncptr_t cf = decompile_with_args(
		ea, rec.entry.min_args(), rec.site.empty() ? nullptr : &rec.site);
	if (cf == nullptr) return;

	const intvec_t& argidx = cf->argidx;
	taint_walker_t w(&*cf, dirs_, this);

	for (const auto& [pos, v] : rec.entry.args)
		if (size_t(pos) < argidx.size()) w.taint_var(argidx[pos], v);

	for (const auto& [k, v] : rec.entry.mem) {
		if (size_t(k.first) < argidx.size())
			w.state.regions[{ argidx[k.first], k.second }].merge(v);
	}

	cur_ = ea;
	w.run();
	cur_ = BADADDR;

	// funcs_ may have grown during the walk, rec is still valid
	rec.state = w.state;
	rec.walked = true;

	summary_t s;
	s.ret = w.state.ret;
	for (const auto& [k, v] : w.state.regions) {
		for (size_t pos = 0; pos < argidx.size(); pos++)
			if (argidx[pos] == k.first) s.mem[{ int(pos), k.second }].merge(v);
	}

	// for the log of a function walked too often
	const bool watch = rec.runs >= lim_.max_runs / 2;
	const summary_t before = watch ? rec.sum : summary_t();

	if (rec.sum.merge(s)) {
		qstring why;
		if (watch) {

			why.sprnt("summary of %a: ", ea);
			qstring keys;
			if (differs(before.ret, rec.sum.ret)) keys = "ret";
			grown(keys, before.mem, rec.sum.mem);
			why += keys;
		}

		for (ea_t c : rec.callers) {
			if (watch) funcs_[c].why = why;
			enqueue(c);
		}
	}
}

/**
 * @brief The arguments of @p call its callee declares
 *
 * Hex-Rays casts a typed member to a guessed prototype when registers look
 * live, `changes->addParameterData(changes, &id, &index, stale_rcx)`; the
 * member keeps the real one.
 */
static size_t declared_args(const cexpr_t* call) {
	const size_t n = call->a->size();
	const cexpr_t* fn = strip_casts(call->x);
	if (fn->op != cot_memptr && fn->op != cot_memref) return n;

	tinfo_t t = fn->type;
	if (t.is_funcptr()) t = t.get_pointed_object();

	func_type_data_t ft;
	if (!t.get_func_details(&ft) || ft.is_vararg_cc()) return n;
	return std::min(n, ft.size());
}

/** @brief The tainted arguments of @p e: `1 *2`, arg 1 and what 2 points to */
static qstring args_str(const entry_t& e) {
	qstring which;
	for (const auto& [pos, v] : e.args)
		which.cat_sprnt(" %d", pos);

	int last = -1;
	for (const auto& [k, v] : e.mem)
		if (k.first != last) which.cat_sprnt(" *%d", last = k.first);
	return which.empty() ? which : which.substr(1);
}

taint_val_t engine_t::library_call(taint_walker_t& w, cexpr_t* call,
	const qstring& name, const std::vector<taint_val_t>& vals, bool any) {
	const lib_model_t m = lib_model(name.c_str());

	switch (m.kind) {
	case lib_kind_t::COPY:
		if (size_t(std::max(m.dst, m.src)) >= vals.size()) return {};

		w.copy(&call->a->at(m.dst), &call->a->at(m.src), call->ea);
		return w.eval(&call->a->at(m.dst));

	case lib_kind_t::IGNORE: return {};

	case lib_kind_t::MATH:	 {
		taint_val_t r;
		for (const taint_val_t& v : vals)
			if (v.is_sample()) r.merge(v);
		return r;
	}

	case lib_kind_t::NONE: break;
	}

	if (!any) return {};

	// an unknown function returning a float of samples is still math
	taint_val_t r;
	if (call->type.is_floating()) {
		for (const taint_val_t& v : vals)
			if (v.is_sample()) r.merge(v);
	}

	if (r.empty() && once(call->ea)) {
		rv_log("Taint: %a passes audio to library %s", call->ea, name.c_str());

		call_note_t n;
		n.kind = call_note_t::LIBRARY;
		n.site = call->ea;
		n.func = cur_;
		n.what = name;
		notes_.push_back(std::move(n));
	}

	return r;
}

taint_val_t engine_t::on_call(taint_walker_t& w, cexpr_t* call) {
	if (call->a == nullptr) return {};

	const size_t nargs = declared_args(call);

	// what the call is handed
	site_t site;
	site.vals.resize(nargs);
	site.ptees.resize(nargs);
	site.has_ptee.assign(nargs, false);

	for (size_t i = 0; i < nargs; i++) {
		cexpr_t* a = &call->a->at(i);
		site.vals[i] = w.eval(a);
		if (!site.vals[i].empty()) site.e.args[int(i)] = site.vals[i];

		site.has_ptee[i] =
			!site.vals[i].is_ptr() && w.pointee(a, site.ptees[i]);
		if (site.has_ptee[i]) {
			for (const auto& [off, v] : w.pointee_taint(site.ptees[i]))
				site.e.mem[{ int(i), off }].merge(v);
		}
	}

	site.any = !site.e.args.empty() || !site.e.mem.empty();

	const cexpr_t* fn = strip_casts(call->x);
	if (fn->op == cot_obj)
		return follow(w, call, fn->obj_ea, site, 0, false,
			site.any ? passed_self(w, call) : vtbl::class_set_t{});
	if (!site.any) return {};

	// a virtual call: its targets by RTTI
	qstring how;
	std::vector<vtbl::vtarget_t> ts;
	if (devirt_ != nullptr) {
		// the object's shape names its class where Hex-Rays shows none
		qstring hint;
		if (vtbl::vcall_t vc; vtbl::read_vcall(w.cf, call, vc))
			hint = w.class_of(vc.obj);
		ts = devirt_->resolve(w.cf, call, &how,
			hint.empty() ? nullptr : hint.c_str(), &funcs_[cur_].self);
	}

	if (!ts.empty() && ts.size() <= lim_.max_vtargets) {
		if (once(call->ea)) {
			qstring names;
			for (const vtbl::vtarget_t& t : ts) {
				qstring n;
				get_short_name(&n, t.func);
				names.cat_sprnt("%s%s", names.empty() ? "" : ", ", n.c_str());
			}
			rv_log("Taint: %a virtual call -> %s (%s)", call->ea, names.c_str(),
				how.c_str());

			call_note_t n;
			n.kind = call_note_t::VIRTUAL;
			n.site = call->ea;
			n.func = cur_;
			for (const vtbl::vtarget_t& t : ts)
				n.targets.push_back(t.func);
			n.what = how;
			n.args = args_str(site.e);
			notes_.push_back(std::move(n));

			// so IDA's xrefs and call graph see through the call
			if (insn_t insn;
				decode_insn(&insn, call->ea) > 0 && is_call_insn(insn))
				for (const vtbl::vtarget_t& t : ts)
					if (add_cref(call->ea, t.func, cref_t(fl_CN | XREF_USER)))
						xrefs_++;
		}

		taint_val_t r;
		for (const vtbl::vtarget_t& t : ts)
			r.merge(follow(w, call, t.func, site, t.this_delta, true,
				{ { t.cls, t.sub } }));
		return r;
	}

	if (ts.size() > lim_.max_vtargets) {
		const qstring why = how;
		how.sprnt("%u candidates (%s)", unsigned(ts.size()), why.c_str());
	}

	if (once(call->ea)) {
		call_note_t n;
		n.kind = call_note_t::INDIRECT;
		n.site = call->ea;
		n.func = cur_;
		n.what = how;
		n.args = args_str(site.e);

		rv_log("Taint: %a indirect call with audio arguments (%s), "
			   "unresolved: %s",
			call->ea, n.args.c_str(), how.c_str());
		notes_.push_back(std::move(n));
	}

	w.add_role(R_PASS);
	return {};
}

vtbl::class_set_t engine_t::passed_self(taint_walker_t& w, cexpr_t* call) {
	vtbl::class_set_t out;
	sval_t k;
	if (devirt_ == nullptr || call->a == nullptr || call->a->empty() ||
		!vtbl::devirt_t::this_plus(w.cf, &call->a->at(0), k))
		return out;

	vtbl::class_set_t mine = devirt_->classes_of(cur_);
	const vtbl::class_set_t& known = funcs_[cur_].self;
	mine.insert(known.begin(), known.end());

	for (const auto& [ti, sub] : mine)
		out.insert({ ti, sub + k });
	return out;
}

taint_val_t engine_t::follow(taint_walker_t& w, cexpr_t* call, ea_t target,
	const site_t& site, sval_t this_delta, bool virt,
	const vtbl::class_set_t& self) {
	const size_t nargs = site.vals.size();

	if (is_library(target)) {
		qstring name;
		get_short_name(&name, target);
		return library_call(w, call, name, site.vals, site.any);
	}

	if (!site.any) return {};

	w.add_role(R_PASS);

	// an adjustor thunk moves this offsets into it move the other way
	entry_t e = site.e;
	if (this_delta != 0) {
		if (auto a0 = e.args.find(0); a0 != e.args.end() && a0->second.is_ptr())
			a0->second = advance(a0->second, this_delta);

		std::map<arg_mem_t, taint_val_t> mem;
		for (const auto& [k, v] : e.mem) {
			arg_mem_t key = k;
			if (k.first == 0 && k.second != OFF_ANY) key.second -= this_delta;
			mem[key].merge(v);
		}
		e.mem = std::move(mem);
	}

	const ea_t callee = resolve_thunk(target);
	const int depth = funcs_[cur_].depth + 1;
	const bool fresh = funcs_.count(callee) == 0;

	if (fresh) {
		if (funcs_.size() >= lim_.max_funcs || depth > lim_.max_depth) {
			if (once(callee)) {
				rv_log("Taint: %a not followed (%s limit)", callee,
					depth > lim_.max_depth ? "depth" : "function count");
				cap_hits_++;
			}

			return {};
		}
	}

	func_rec_t& rec = funcs_[callee];
	rec.depth = fresh ? depth : std::min(rec.depth, depth);
	if (rec.first_caller == BADADDR && rec.depth != 0) rec.first_caller = cur_;

	rec.callers.insert(cur_);
	edges_[{ cur_, callee }] |= virt ? E_VIRTUAL : E_DIRECT;
	if (rec.site.empty()) rec.site = call->x->type;
	// a new class for this can resolve more virtual calls
	const size_t known = rec.self.size();
	rec.self.insert(self.begin(), self.end());

	const bool watch = rec.runs >= lim_.max_runs / 2;
	const entry_t before = watch ? rec.entry : entry_t();

	const bool grew = rec.entry.merge(e);
	if (grew || rec.self.size() != known) {
		if (watch) {
			rec.why.sprnt("entry from %a: ", cur_);
			qstring keys;

			grown(keys, before.args, rec.entry.args);
			grown(keys, before.mem, rec.entry.mem);

			if (rec.self.size() != known)
				keys.cat_sprnt("%sself +%u", keys.empty() ? "" : " ",
					unsigned(rec.self.size() - known));
			rec.why += keys;
		}

		enqueue(callee);
	}

	// what it hands back
	for (const auto& [k, v] : rec.sum.mem) {
		if (size_t(k.first) >= nargs || !site.has_ptee[k.first]) continue;

		int64 off = k.second;
		if (k.first == 0 && off != OFF_ANY) off += this_delta;
		w.taint_pointee(site.ptees[k.first], off, v);
	}

	return rec.sum.ret;
}

} // namespace rv::taint
