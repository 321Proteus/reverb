/**
 * @file graph_view.cpp
 * @brief A graph of boxes and colored arrows, see graph_view.hpp.
 */
#include "graph_view.hpp"
#include "tree.hpp"
#include "core/log.hpp"
#include <funcs.hpp>
#include <lines.hpp>
#include <netnode.hpp>

namespace rv::ui {

namespace {

/** @brief @p s with bytes below 0x20 (color tags) replaced by `?` */
qstring printable(const qstring& s) {
	qstring r = s;
	for (size_t i = 0; i < r.length(); i++)
		if (uchar(r[i]) < 0x20 && r[i] != '\n') r[i] = '?';
	return r;
}

/** @brief Each line of @p s in color @p c */
qstring colored(const qstring& s, const char* c) {
	qstring r;
	size_t start = 0;
	const qstring p = printable(s);
	while (start <= p.length()) {
		size_t end = p.find('\n', start);
		if (end == qstring::npos) end = p.length();
		if (!r.empty()) r.append('\n');
		r.cat_sprnt("%s%s%s%s%s", SCOLOR_ON, c, p.substr(start, end).c_str(),
			SCOLOR_OFF, c);
		start = end + 1;
	}
	return r;
}

} // namespace

graph_view_t::graph_view_t(const char* title, const char* id)
	: title_(title), id_(id) {}

void graph_view_t::make_texts() {
	texts_.assign(m_.nodes.size(), {});
	for (size_t i = 0; i < m_.nodes.size(); i++) {
		const graph_node_t& n = m_.nodes[i];
		qstring t = colored(n.live ? where(n.ea) : n.text, SCOLOR_DEFAULT);
		if (!n.note.empty()) {
			t.append('\n');
			t.append(colored(n.note, SCOLOR_AUTOCMT));
		}
		texts_[i] = t;
	}
}

ssize_t idaapi graph_view_t::callback(void* ud, int code, va_list va) {
	graph_view_t& v = *static_cast<graph_view_t*>(ud);

	switch (code) {
	case grcode_user_refresh: {
		interactive_graph_t* g = va_arg(va, interactive_graph_t*);
		g->clear();
		g->resize(int(v.m_.nodes.size()));

		for (const graph_edge_t& e : v.m_.edges) {
			if (e.src < 0 || e.dst < 0 || size_t(e.src) >= v.m_.nodes.size() ||
				size_t(e.dst) >= v.m_.nodes.size())
				continue;
			edge_info_t ei;
			ei.color = e.color;
			ei.width = e.width;
			g->add_edge(e.src, e.dst, &ei);
		}

		v.make_texts();

		// frames: the background comes with the text
		const netnode id(v.id_, 0, true);
		for (size_t i = 0; i < v.m_.nodes.size(); i++) {
			if (v.m_.nodes[i].frame == DEFCOLOR) continue;
			node_info_t ni;
			ni.frame_color = v.m_.nodes[i].frame;
			set_node_info(id, int(i), ni, NIF_FRAME_COLOR);
		}
		return 1;
	}

	case grcode_user_text: {
		va_arg(va, interactive_graph_t*);
		const int node = va_arg(va, int);
		const char** text = va_arg(va, const char**);
		bgcolor_t* bg = va_arg(va, bgcolor_t*);

		if (node < 0 || size_t(node) >= v.texts_.size()) return 0;
		*text = v.texts_[node].c_str();
		if (bg != nullptr) *bg = v.m_.nodes[node].bg;
		return 1;
	}

	case grcode_user_hint: {
		va_arg(va, interactive_graph_t*);
		const int node = va_argi(va, int);
		va_argi(va, int);
		va_argi(va, int);
		char** hint = va_arg(va, char**);

		if (node < 0 || size_t(node) >= v.m_.nodes.size() ||
			v.m_.nodes[node].hint.empty())
			return 0;
		*hint = qstrdup(printable(v.m_.nodes[node].hint).c_str());
		return 1;
	}

	case grcode_dblclicked: {
		va_arg(va, graph_viewer_t*);
		const selection_item_t* s = va_arg(va, selection_item_t*);
		if (s == nullptr || !s->is_node || s->node < 0 ||
			size_t(s->node) >= v.m_.nodes.size())
			return 0;

		const ea_t ea = v.m_.nodes[s->node].ea;
		if (ea != BADADDR) jumpto(ea);
		return 1;
	}

	default: return 0;
	}
}

void graph_view_t::set(graph_model_t m) {
	m_ = std::move(m);
	refresh();
}

TWidget* graph_view_t::widget() const {
	// the pointers outlive a close by the user; the title tells
	return box_ != nullptr && find_widget(title_) != nullptr ? box_ : nullptr;
}

void graph_view_t::show(const char* dest, int flags) {
	if (!is_idaq()) return;

	if (TWidget* w = widget(); w != nullptr) {
		refresh();
		activate_widget(w, true);
		return;
	}

	// create_graph_viewer takes no icon, so it goes inside a container
	const netnode id(id_, 0, true);
	box_ = create_empty_widget(title_, icon_);
	gv_ = box_ == nullptr
			  ? nullptr
			  : create_graph_viewer(title_, id, callback, this, 0, box_);
	if (gv_ == nullptr) {
		rv_log("Could not create the %s view", title_);
		if (box_ != nullptr) close_widget(box_, 0);
		box_ = nullptr;
		return;
	}

	if (dest != nullptr && find_widget(dest) != nullptr)
		display_widget(box_, flags | WOPN_RESTORE, dest);
	else
		display_widget(box_, WOPN_DP_RIGHT | WOPN_RESTORE, "IDA View-A");
	viewer_fit_window(gv_);
}

void graph_view_t::refresh() {
	if (widget() != nullptr) refresh_viewer(gv_);
}

bool graph_view_t::shows(ea_t ea) const {
	for (const graph_node_t& n : m_.nodes) {
		if (!n.live || n.ea == BADADDR) continue;
		if (n.ea == ea) return true;
		const func_t* f = get_func(n.ea);
		if (f != nullptr && f->start_ea == ea) return true;
	}
	return false;
}

void graph_view_t::close() {
	if (TWidget* w = widget(); w != nullptr) close_widget(w, 0);
	box_ = nullptr;
	gv_ = nullptr;
}

} // namespace rv::ui
