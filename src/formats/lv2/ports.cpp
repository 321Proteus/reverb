#include "ports.hpp"
#include "bundle.hpp"
#include "core/log.hpp"
#include "db/members.hpp"
#include "db/read.hpp"
#include "decomp/eval.hpp"
#include "formats/fn_table.hpp"
#include "ui/views/report.hpp"
#include <map>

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
		add_member(
			st, c_ident(x.port->symbol), buffer_type(*x.port), x.off, cmt);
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

} // namespace rv::lv2
