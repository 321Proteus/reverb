#include "ports.hpp"
#include "bundle.hpp"
#include "core/log.hpp"
#include "db/members.hpp"
#include "db/read.hpp"
#include "decomp/analysis.hpp"
#include "decomp/eval.hpp"
#include "formats/fn_table.hpp"
#include "ui/views/report.hpp"
#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace rv::lv2 {

namespace {

// Where connect_port put one port's buffer
struct dest_t {
	const port_t* port = nullptr;
	enum { NONE, FIELD, ARRAY } how = NONE;
	int64 off = 0;	// FIELD: the member, ARRAY: the member pointing to it
	int64 elem = 0; // ARRAY: byte offset in the array
	ea_t ea = BADADDR;
};

const char* kind_name(port_t::kind_t k) {
	switch (k) {
	case port_t::AUDIO:	  return "audio";
	case port_t::CONTROL: return "control";
	case port_t::CV:	  return "cv";
	case port_t::ATOM:	  return "atom";
	case port_t::EVENT:	  return "event";
	default:			  return "port";
	}
}

const char* dir_name(port_t::dir_t d) {
	return d == port_t::IN ? "in" : d == port_t::OUT ? "out" : "";
}

// The buffer's type: const for inputs
tinfo_t buffer_type(const port_t& p) {
	tinfo_t t;
	switch (p.kind) {
	case port_t::AUDIO:
	case port_t::CONTROL:
	case port_t::CV:	  t.create_simple_type(BTF_FLOAT); break;
	case port_t::ATOM:
		if (!t.get_named_type(nullptr, "LV2_Atom_Sequence"))
			t.create_simple_type(BTF_VOID);
		break;
	default: t.create_simple_type(BTF_VOID); break;
	}
	if (p.dir == port_t::IN) t.set_const();

	tinfo_t ptr;
	ptr.create_ptr(t);
	return ptr;
}

dest_t evaluate(ea_t cp, const port_t& p) {
	dest_t d;
	d.port = &p;

	mc_eval_t ev;
	const ev_val_t inst = ev.input(0);
	const ev_val_t data = ev.input(2);
	if (!ev.run(cp, { inst, ev_val_t::number(p.index), data }))
		rv_log("connect_port at %a: port %u not fully evaluated", cp, p.index);

	for (const ev_store_t& s : ev.stores()) {
		if (!(s.val == data) || !s.addr.is_sym()) continue;

		if (s.addr.sym == inst.sym) {
			d.how = dest_t::FIELD;
			d.off = s.addr.off();
		} else {
			const ev_sym_t& base = ev.sym(s.addr.sym);
			if (base.kind != ev_sym_t::LOAD || base.base != inst.sym) continue;
			d.how = dest_t::ARRAY;
			d.off = base.off;
			d.elem = s.addr.off();
		}
		d.ea = s.ea;
		break;
	}
	return d;
}

// Adds a member, with a suffix when the name is taken; false if the offset is
bool add_member(tinfo_t& st, qstring name, const tinfo_t& type, int64 off,
	const qstring& cmt) {
	udm_t cur;
	cur.offset = uint64(off) * 8;
	if (st.find_udm(&cur, STRMEM_OFFSET) >= 0) {
		if (cur.name != name)
			rv_log(
				"+0x%llX is %s already, kept", (uint64)off, cur.name.c_str());
		return false;
	}

	udm_t m;
	m.name = name;
	m.type = type;
	m.offset = uint64(off) * 8;
	m.size = uint64(ptr_size()) * 8;
	m.cmt = cmt;

	if (st.add_udm(m) == TERR_OK) return true;
	m.name.cat_sprnt("_%llX", (uint64)off);
	if (st.add_udm(m) == TERR_OK) return true;

	rv_log("Could not add %s at +0x%llX", name.c_str(), (uint64)off);
	return false;
}

// The extra taint seeds, and the strings their specs point to
struct seed_store_t {
	taint::extra_seeds_t x;
	std::deque<taint::seed_spec_t> specs;
	std::deque<qstring> strs;

	const char* keep(const qstring& s) {
		strs.push_back(s);
		return strs.back().c_str();
	}
};

seed_store_t g_seeds;

bool is_signal(const port_t& p) {
	return (p.kind == port_t::AUDIO || p.kind == port_t::CV) &&
		   p.dir != port_t::DIR_NONE;
}

/*
	run's instance, seeded with a shape of its own: <instance>_audio has only
	the audio and CV port members (float *, float ** for an array of them), so
	the taint follows those and not the control ports, atom ports or features
	stored next to them. Output members are marked by dir specs
*/
void add_seed(const desc_t& d, const char* inst_type, const tinfo_t& st,
	const std::vector<dest_t>& dests) {
	const ea_t run = member_ptr(d.ea, d.kind->type, "run");
	if (run == 0 || run == BADADDR) return;

	for (const taint::seed_t& s : g_seeds.x.seeds)
		if (s.func == run) {
			rv_log(
				"run at %a is shared, seeded for the first plugin only", run);
			return;
		}

	struct member_t {
		int64 off;
		qstring name;
		tinfo_t type;
		bool out;
	};
	std::vector<member_t> ms;

	tinfo_t f, fp, fpp;
	f.create_simple_type(BTF_FLOAT);
	fp.create_ptr(f);
	fpp.create_ptr(fp);

	for (const dest_t& x : dests)
		if (x.how == dest_t::FIELD && is_signal(*x.port))
			ms.push_back({ x.off, c_ident(x.port->symbol.c_str()), fp,
				x.port->dir == port_t::OUT });

	std::map<int64, std::vector<const dest_t*>> arrays;
	for (const dest_t& x : dests)
		if (x.how == dest_t::ARRAY) arrays[x.off].push_back(&x);

	for (const auto& [off, elems] : arrays) {
		const port_t& first = *elems.front()->port;
		bool same = is_signal(first);
		for (const dest_t* e : elems)
			same &= e->port->kind == first.kind && e->port->dir == first.dir;
		if (!same) continue;

		qstring name;
		name.sprnt("%s_%s_ports", kind_name(first.kind), dir_name(first.dir));
		ms.push_back({ off, name, fpp, first.dir == port_t::OUT });
	}

	if (ms.empty()) {
		rv_log("%s: no audio or CV port members, no taint seed", inst_type);
		return;
	}

	std::sort(ms.begin(), ms.end(),
		[](const member_t& a, const member_t& b) { return a.off < b.off; });

	udt_type_data_t udt;
	udt.taudt_bits |= TAUDT_FIXED;
	udt.total_size = udt.unpadded_size = st.get_size();

	std::set<qstring> names;
	for (const member_t& m : ms) {
		if (!udt.empty() && udt.back().offset == uint64(m.off) * 8) continue;

		udm_t u;
		u.name = m.name;
		if (!names.insert(u.name).second)
			u.name.cat_sprnt("_%llX", (uint64)m.off);
		u.type = m.type;
		u.offset = uint64(m.off) * 8;
		u.size = uint64(ptr_size()) * 8;
		udt.push_back(u);

		if (m.out) {
			taint::dir_spec_t ds;
			ds.member = g_seeds.keep(u.name);
			ds.owner = nullptr; // set below, once the name is kept
			g_seeds.x.dirs.push_back(ds);
		}
	}

	const qstring shape_name = qstring(inst_type) + "_audio";
	tinfo_t shape;
	if (!shape.create_udt(udt) ||
		shape.set_named_type(get_idati(), shape_name.c_str(), NTF_REPLACE) !=
			TERR_OK ||
		!shape.get_named_type(get_idati(), shape_name.c_str())) {
		rv_log("Could not create %s", shape_name.c_str());
		auto& ds = g_seeds.x.dirs;
		ds.erase(
			std::remove_if(ds.begin(), ds.end(),
				[](const taint::dir_spec_t& d) { return d.owner == nullptr; }),
			ds.end());
		return;
	}

	const char* owner = g_seeds.keep(shape_name);
	for (taint::dir_spec_t& ds : g_seeds.x.dirs)
		if (ds.owner == nullptr) ds.owner = owner;

	taint::seed_spec_t spec;
	spec.owner = g_seeds.keep(inst_type);
	spec.arg = 0;
	spec.arg_type = owner;
	spec.output = false;
	spec.ptrsize = 0;
	spec.reason =
		g_seeds.keep(qstring("LV2 run, the audio ports of ") + inst_type);
	g_seeds.specs.push_back(spec);

	taint::seed_t s;
	s.func = run;
	s.spec = &g_seeds.specs.back();
	s.shape.create_ptr(shape);
	g_seeds.x.seeds.push_back(s);

	// instance->plugin->run()
	if (d.instance.ctor != BADADDR)
		g_seeds.x.struct_ctors.push_back({ inst_type, d.instance.ctor });

	int ins = 0, outs = 0;
	for (const udm_t& u : udt)
		(std::any_of(g_seeds.x.dirs.begin(), g_seeds.x.dirs.end(),
			 [&](const taint::dir_spec_t& ds) {
				 return ds.owner == owner && u.name == ds.member;
			 })
				? outs
				: ins)++;

	qstring v;
	v.sprnt("run arg 0 as %s: %d input, %d output member(s)",
		shape_name.c_str(), ins, outs);
	report::row("taint seed", v, run);
	rv_log("LV2 taint seed: %s", v.c_str());
}

qstring port_text(const port_t& p) {
	qstring s;
	s.sprnt("port %u %s (%s %s)", p.index, p.symbol.c_str(), kind_name(p.kind),
		dir_name(p.dir));
	return s;
}

} // namespace

void label_ports(const desc_t& d, const char* inst_type) {
	const subject_t* subj = bundle_subject(d.uri);
	if (subj == nullptr || subj->is_ui || subj->ports.empty()) return;

	const ea_t cp = member_ptr(d.ea, d.kind->type, "connect_port");
	if (cp == 0 || cp == BADADDR) return;

	std::vector<dest_t> dests;
	for (const port_t& p : subj->ports)
		dests.push_back(evaluate(cp, p));

	tinfo_t st;
	const bool typed = inst_type != nullptr && *inst_type != '\0' &&
					   st.get_named_type(get_idati(), inst_type);

	// Direct members, named after the port
	for (const dest_t& x : dests) {
		if (x.how != dest_t::FIELD || !typed) continue;
		qstring cmt;
		cmt.sprnt("LV2 %s", port_text(*x.port).c_str());
		if (!x.port->name.empty())
			cmt.cat_sprnt(" \"%s\"", x.port->name.c_str());
		add_member(st, c_ident(x.port->symbol.c_str()), buffer_type(*x.port),
			x.off, cmt);
	}

	// Arrays of buffers, by the member pointing to them
	std::map<int64, std::vector<const dest_t*>> arrays;
	for (const dest_t& x : dests)
		if (x.how == dest_t::ARRAY) arrays[x.off].push_back(&x);

	for (const auto& [off, elems] : arrays) {
		if (!typed) break;
		const port_t& first = *elems.front()->port;

		bool same = true; // one kind and direction: <kind>_<dir>_ports
		for (const dest_t* e : elems)
			same &= e->port->kind == first.kind && e->port->dir == first.dir;

		qstring name;
		if (same && first.dir != port_t::DIR_NONE)
			name.sprnt(
				"%s_%s_ports", kind_name(first.kind), dir_name(first.dir));
		else
			name = "port_buffers";

		tinfo_t elem = same ? buffer_type(first) : tinfo_t();
		if (!same) {
			tinfo_t v;
			v.create_simple_type(BTF_VOID);
			elem.create_ptr(v);
		}
		tinfo_t arr;
		arr.create_ptr(elem);

		qstring cmt;
		cmt.sprnt("LV2 ports %u..%u, [i] = port %u + i", first.index,
			elems.back()->port->index,
			first.index - uint32(elems.front()->elem / ptr_size()));
		add_member(st, name, arr, off, cmt);
	}

	if (typed) add_seed(d, inst_type, st, dests);

	// Report
	int fields = 0, in_arrays = 0, none = 0;
	for (const dest_t& x : dests) {
		if (x.how == dest_t::FIELD) fields++;
		else if (x.how == dest_t::ARRAY)
			in_arrays++;
		else
			none++;
	}

	qstring sum;
	sum.sprnt("%d in members, %d in arrays", fields, in_arrays);
	if (none != 0) sum.cat_sprnt(", %d not found", none);
	report::group("port buffers", sum, cp);

	for (const dest_t& x : dests) {
		qstring k, v;
		k.sprnt("%u %s", x.port->index, x.port->symbol.c_str());

		switch (x.how) {
		case dest_t::FIELD: v.sprnt("+0x%llX", (uint64)x.off); break;
		case dest_t::ARRAY:
			v.sprnt("*(+0x%llX)[%lld]", (uint64)x.off,
				(long long)(x.elem / ptr_size()));
			break;
		default: v = "(not found)"; break;
		}

		v.cat_sprnt(" %s %s", kind_name(x.port->kind), dir_name(x.port->dir));
		report::child(k, v, x.ea);
	}

	rv_log("connect_port at %a: %s", cp, sum.c_str());
	mark_cfunc_dirty(cp);
}

// Plugins this binary has ports for
static std::set<qstring> port_plugins() {
	std::set<qstring> out;
	for (const subject_t& s : bundle().subjects)
		if (s.ours && !s.ports.empty())
			out.insert((s.is_ui ? s.plugin : s.uri).c_str());
	return out;
}

tinfo_t port_enum(const desc_t& d) {
	const subject_t* subj = bundle_subject(d.uri);
	if (subj == nullptr || subj->ports.empty()) return {};

	const qstring plugin = (subj->is_ui ? subj->plugin : subj->uri).c_str();
	const bool alone = port_plugins().size() <= 1;
	const qstring id = uri_ident(plugin);

	const qstring name =
		alone ? qstring("lv2_port") : qstring("lv2_port_") + id;
	const qstring prefix =
		alone ? qstring("PORT_") : qstring("PORT_") + id + "_";

	enum_type_data_t etd(BTE_ALWAYS | BTE_UDEC);
	etd.set_nbytes(4); // uint32_t
	for (const port_t& p : subj->ports) {
		edm_t m;
		m.name = prefix + c_ident(p.symbol.c_str());
		m.value = p.index;
		qstring c;
		c.sprnt("%s %s", kind_name(p.kind), dir_name(p.dir));
		if (!p.name.empty()) c.cat_sprnt(" \"%s\"", p.name.c_str());
		m.cmt = c;
		etd.push_back(m);
	}

	tinfo_t t;
	if (!t.create_enum(etd) ||
		t.set_named_type(get_idati(), name.c_str(), NTF_REPLACE) != TERR_OK ||
		!t.get_named_type(get_idati(), name.c_str())) {
		rv_log("Could not create the port enum %s", name.c_str());
		return {};
	}

	qstring v;
	v.sprnt("%s, %u constants", name.c_str(), unsigned(subj->ports.size()));
	report::row("port enum", v);
	return t;
}

tinfo_t write_function_type(const tinfo_t& ports) {
	tinfo_t base;
	if (!base.get_named_type(nullptr, "LV2UI_Write_Function")) return {};

	qstring en;
	func_type_data_t fi;
	if (ports.empty() || !ports.get_type_name(&en) ||
		!base.get_pointed_object().get_func_details(&fi) || fi.size() < 2)
		return base;

	fi[1].type = ports; // port_index
	tinfo_t fn, ptr;
	const qstring name = en + "_write_fn";
	if (!fn.create_func(fi) || !ptr.create_ptr(fn) ||
		ptr.set_named_type(get_idati(), name.c_str(), NTF_REPLACE) != TERR_OK ||
		!ptr.get_named_type(get_idati(), name.c_str())) {
		rv_log("Could not create %s", name.c_str());
		return base;
	}
	return ptr;
}

void type_port_index(const desc_t& d, const tinfo_t& ports) {
	if (ports.empty()) return;

	const bool ui = streq(d.kind->type, UI.type);
	const char* member = ui ? "port_event" : "connect_port";
	const ea_t fn = member_ptr(d.ea, d.kind->type, member);
	if (fn == 0 || fn == BADADDR) return;

	if (!rv::set_arg_type(fn, 1, ports)) {
		rv_log("Could not type the port index of %s at %a", member, fn);
		return;
	}
	mark_cfunc_dirty(fn);
}

const taint::extra_seeds_t* taint_seeds() {
	return g_seeds.x.seeds.empty() ? nullptr : &g_seeds.x;
}

void reset_taint_seeds() { g_seeds = {}; }

} // namespace rv::lv2
