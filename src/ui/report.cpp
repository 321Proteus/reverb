/**
 * @file report.cpp
 * @brief Report storage.
 */
#include "report.hpp"
#include "debugger/breakpoint.hpp"
#include <name.hpp>

namespace rv::report {

/** @brief The entries of the current report */
static std::vector<report_entry_t> g_entries;

void clear() { g_entries.clear(); }

const std::vector<report_entry_t>& entries() { return g_entries; }

void heading(const qstring& title, ea_t ea) {
	g_entries.push_back({ HEADING, title, qstring(), ea });
}

void row(const qstring& key, const qstring& value, ea_t ea) {
	g_entries.push_back({ ROW, key, value, ea });
}

void group(const qstring& key, const qstring& value, ea_t ea) {
	g_entries.push_back({ GROUP, key, value, ea });
}

void child(const qstring& key, const qstring& value, ea_t ea) {
	g_entries.push_back({ CHILD, key, value, ea });
}

void addr_row(const qstring& key, ea_t ea) {
	if (ea == BADADDR) {
		row(key, "(none)");
		return;
	}

	g_entries.push_back({ ADDR, key, addr_value(ea), ea });
}

qstring addr_value(ea_t ea) {
	qstring n, v;
	get_ea_name(&n, ea, GN_VISIBLE | GN_DEMANGLED | GN_SHORT);
	v.sprnt("%s (%a)", n.empty() ? "?" : n.c_str(), ea);
	return v;
}

bool has_addr(ea_t ea) {
	for (const report_entry_t& e : g_entries)
		if (e.kind == ADDR && e.ea == ea) return true;

	return false;
}

void slot_row(const qstring& key, ea_t ea, const qstring& role) {
	debug::note_role(ea, role.c_str());
	addr_row(key, ea);
}

void assign(std::vector<report_entry_t> es) { g_entries = std::move(es); }

} // namespace rv::report
