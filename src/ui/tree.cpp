/**
 * @file tree.cpp
 * @brief A folding tree in a dockable subview, see tree.hpp.
 */
#include "tree.hpp"
#include "core/log.hpp"
#include <funcs.hpp>
#include <lines.hpp>
#include <loader.hpp>
#include <name.hpp>

namespace rv::ui {

namespace {

/** @brief Menu the open actions are attached to */
constexpr const char* MENU = "View/Open subviews/";

/** @brief @p s with bytes below 0x20 (color tags) replaced by `?` */
qstring printable(const qstring& s) {
	qstring r = s;
	for (size_t i = 0; i < r.length(); i++)
		if (uchar(r[i]) < 0x20) r[i] = '?';
	return r;
}

/** @brief @p s in color @p c */
qstring colored(const qstring& s, const char* c) {
	qstring r;
	r.sprnt("%s%s%s%s%s", SCOLOR_ON, c, printable(s).c_str(), SCOLOR_OFF, c);
	return r;
}

/** @brief The view behind a viewer callback */
tree_view_t* view_of(void* ud) { return static_cast<tree_view_t*>(ud); }

bool idaapi on_dblclick(TWidget*, int, void* ud) {
	return view_of(ud)->activate(false);
}

bool idaapi on_key(TWidget*, int key, int shift, void* ud) {
	if (shift != 0) return false;
	if (key == IK_RETURN) return view_of(ud)->activate(false);
	if (key == IK_SPACE) return view_of(ud)->activate(true);
	return false;
}

void idaapi on_close_cb(TWidget* cv, void* ud) { view_of(ud)->on_close(cv); }

const custom_viewer_handlers_t HANDLERS(
	on_key, nullptr, nullptr, nullptr, on_dblclick, nullptr, on_close_cb);

/** @brief Opens a view once the current event has returned */
struct show_req_t : public ui_request_t {
	tree_view_t* view;
	qstring dest;
	int flags;

	show_req_t(tree_view_t* v, const char* d, int f)
		: view(v), dest(d != nullptr ? d : ""), flags(f) {}

	bool idaapi run() override {
		view->show(dest.empty() ? nullptr : dest.c_str(), flags);
		return false;
	}
};

/** @brief Refreshes a view once the current event has returned */
struct refresh_req_t : public ui_request_t {
	tree_view_t* view;
	bool* pending;

	refresh_req_t(tree_view_t* v, bool* p) : view(v), pending(p) {}

	bool idaapi run() override {
		*pending = false;
		view->refresh();
		return false;
	}
};

} // namespace

qstring where(ea_t ea) {
	qstring n;
	if (ea == BADADDR) return n;

	const func_t* f = get_func(ea);
	if (f != nullptr) {
		get_short_name(&n, f->start_ea);
		if (ea != f->start_ea)
			n.cat_sprnt("+0x%llX", (unsigned long long)(ea - f->start_ea));
		return n;
	}

	if (get_short_name(&n, ea) <= 0) n.sprnt("%a", ea);
	return n;
}

tree_view_t::tree_view_t(
	const char* title, const char* action, const char* label, const char* hint)
	: title_(title), action_(action), label_(label), hint_(hint) {
	ah_.view = this;
}

tree_view_t::~tree_view_t() = default;

int idaapi tree_view_t::show_ah_t::activate(action_activation_ctx_t*) {
	view->show();
	return 1;
}

void tree_view_t::init(int icon) {
	icon_ = icon;
	if (action_ == nullptr) return; // opened by its owner
	const action_desc_t desc = ACTION_DESC_LITERAL_OWNER(
		action_, label_, &ah_, &PLUGIN, nullptr, hint_, icon, ADF_OT_PLUGIN);

	if (register_action(desc))
		attach_action_to_menu(MENU, action_, SETMENU_APP);
}

void tree_view_t::term() {
	close();
	if (action_ == nullptr) return;
	detach_action_from_menu(MENU, action_);
	unregister_action(action_);
}

void tree_view_t::set(std::vector<tree_node_t> nodes) {
	nodes_ = std::move(nodes);

	kids_.assign(nodes_.size(), {});
	open_.assign(nodes_.size(), false);
	for (size_t i = 0; i < nodes_.size(); i++) {
		open_[i] = nodes_[i].open;
		const int p = nodes_[i].parent;
		if (p >= 0 && size_t(p) < i) kids_[p].push_back(int(i));
		else
			nodes_[i].parent = -1; // a bad parent makes a root
	}

	if (viewer_ != nullptr) rebuild();
}

void tree_view_t::add_lines(int i, int depth) {
	const tree_node_t& n = nodes_[i];
	const bool folds = !kids_[i].empty();

	qstring line(size_t(depth) * 2, ' ');
	const int marker = int(line.length());
	line.append(folds ? (open_[i] ? "\xE2\x96\xBE " : "\xE2\x96\xB8 ") : "  ");

	const qstring text = n.live ? where(n.ea) : n.text;
	line.append(colored(text, n.title ? SCOLOR_DNAME : SCOLOR_DEFAULT));
	if (!n.note.empty()) {
		line.append("  ");
		line.append(colored(n.note, SCOLOR_AUTOCMT));
	}

	lines_.push_back(simpleline_t(line));
	line_node_.push_back(i);
	line_indent_.push_back(marker);

	if (open_[i])
		for (int k : kids_[i])
			add_lines(k, depth + 1);
}

void tree_view_t::build() {
	lines_.clear();
	line_node_.clear();
	line_indent_.clear();

	if (nodes_.empty()) {
		lines_.push_back(simpleline_t(
			colored("Nothing yet: the scan has not run", SCOLOR_AUTOCMT)));
		line_node_.push_back(-1);
		line_indent_.push_back(0);
		return;
	}

	for (size_t i = 0; i < nodes_.size(); i++) {
		if (nodes_[i].parent != -1) continue;
		if (!lines_.empty() && nodes_[i].title) {
			lines_.push_back(simpleline_t(""));
			line_node_.push_back(-1);
			line_indent_.push_back(0);
		}
		add_lines(int(i), 0);
	}
}

int tree_view_t::node_at(int* x) const {
	if (viewer_ == nullptr) return -1;

	int cx = 0, cy = 0;
	place_t* p = get_custom_viewer_place(viewer_, false, &cx, &cy);
	if (p == nullptr) return -1;

	const uint32 n = static_cast<simpleline_place_t*>(p)->n;
	if (n >= line_node_.size()) return -1;
	if (x != nullptr) *x = cx - line_indent_[n];
	return line_node_[n];
}

void tree_view_t::rebuild() {
	if (viewer_ == nullptr) return;

	int x = 0, y = 0;
	place_t* p = get_custom_viewer_place(viewer_, false, &x, &y);
	simpleline_place_t at(
		p != nullptr ? static_cast<simpleline_place_t*>(p)->n : 0);

	build();
	if (at.n >= lines_.size()) at.n = uint32(lines_.size() - 1);

	simpleline_place_t first, last(int(lines_.size()) - 1);
	set_custom_viewer_range(viewer_, &first, &last);
	refresh_custom_viewer(viewer_);
	jumpto(viewer_, &at, x, y);
}

bool tree_view_t::activate(bool toggle) {
	int x = 0;
	const int i = node_at(&x);
	if (i < 0) return false;

	// a click on the marker folds
	const bool folds = !kids_[i].empty();
	if (folds && (toggle || x < 2 || nodes_[i].ea == BADADDR)) {
		open_[i] = !open_[i];
		rebuild();
		return true;
	}

	if (nodes_[i].ea == BADADDR) return false;
	jumpto(nodes_[i].ea);
	return true;
}

void tree_view_t::on_close(TWidget* cv) {
	if (cv != viewer_) return;
	viewer_ = nullptr;
	widget_ = nullptr;
}

void tree_view_t::show(const char* dest, int flags) {
	if (!is_idaq()) return;

	build();
	simpleline_place_t first, last(int(lines_.size()) - 1);

	if (widget_ != nullptr) {
		set_custom_viewer_range(viewer_, &first, &last);
		jumpto(viewer_, &first, 0, 0);
		refresh_custom_viewer(viewer_);
		activate_widget(widget_, true);
		return;
	}

	// create_custom_viewer takes no icon, so it goes inside a container
	widget_ = create_empty_widget(title_, icon_);
	viewer_ = widget_ == nullptr
				  ? nullptr
				  : create_custom_viewer(title_, &first, &last, &first, nullptr,
						&lines_, &HANDLERS, this, widget_);

	if (viewer_ == nullptr) {
		rv_log("Could not create the %s view", title_);
		if (widget_ != nullptr) close_widget(widget_, 0);
		widget_ = nullptr;
		return;
	}

	if (dest != nullptr && find_widget(dest) != nullptr)
		display_widget(widget_, flags | WOPN_RESTORE, dest);
	else
		display_widget(widget_, WOPN_DP_RIGHT | WOPN_RESTORE, "IDA View-A");
}

void tree_view_t::show_later(const char* dest, int flags) {
	if (is_idaq())
		execute_ui_requests(new show_req_t(this, dest, flags), nullptr);
}

void tree_view_t::refresh() { rebuild(); }

void tree_view_t::refresh_later() {
	if (viewer_ == nullptr || refresh_pending_) return;

	refresh_pending_ = true;
	execute_ui_requests(new refresh_req_t(this, &refresh_pending_), nullptr);
}

void tree_view_t::on_visible(TWidget* w) {
	if (w != nullptr && w == widget_) refresh();
}

bool tree_view_t::shows(ea_t ea) const {
	for (const tree_node_t& n : nodes_) {
		if (!n.live || n.ea == BADADDR) continue;
		if (n.ea == ea) return true;

		// a call site shows the name of its function
		const func_t* f = get_func(n.ea);
		if (f != nullptr && f->start_ea == ea) return true;
	}
	return false;
}

void tree_view_t::close_widget_only() {
	if (widget_ != nullptr) close_widget(widget_, 0);
	widget_ = nullptr;
	viewer_ = nullptr;
}

void tree_view_t::close() {
	if (widget_ != nullptr) close_widget(widget_, 0);
	widget_ = nullptr;
	viewer_ = nullptr;
	nodes_.clear();
	kids_.clear();
	open_.clear();
	lines_.clear();
	line_node_.clear();
	line_indent_.clear();
}

} // namespace rv::ui
