/**
 * @file signal_view.cpp
 * @brief The audio signal propagation view, see signal_view.hpp.
 */
#include "signal_view.hpp"
#include "panel.hpp"
#include "db/graph.hpp"
#include "db/tree.hpp"
#include <loader.hpp>
#include <netnode.hpp>
#include <registry.hpp>

namespace rv::signal_view {

namespace {

/** @brief Netnodes holding the results */
constexpr const char* TREE_NODE = "$ reverb.signal";
constexpr const char* GRAPH_NODE = "$ reverb.signal_graph";

/** @brief Netnode that identifies the graph to the viewer */
constexpr const char* GRAPH_ID = "$ reverb.signal_graph_id";

/** @brief Actions: open the view, switch to the graph, switch to the tree */
constexpr const char* A_SHOW = "reverb:show_signal";
constexpr const char* A_GRAPH = "reverb:signal_graph_view";
constexpr const char* A_TREE = "reverb:signal_tree_view";
constexpr const char* MENU = "View/Open subviews/";

/** @brief Registry value of the chosen view, 1 for the graph */
constexpr const char* REG_GRAPH = "signal_view_graph";

ui::tree_view_t g_tree(TREE_TITLE, nullptr, TREE_TITLE, nullptr);
ui::graph_view_t g_graph(TITLE, GRAPH_ID);

bool graph_mode() { return reg_read_int(REG_GRAPH, 1, "REverb") != 0; }

bool have_results() {
	return !g_tree.nodes().empty() || !g_graph.model().nodes.empty();
}

/** @brief Opens the chosen view next to @p dest */
void show_mode(const char* dest, int flags) {
	if (graph_mode()) g_graph.show(dest, flags);
	else
		g_tree.show(dest, flags);
}

/** @brief Switches to the graph or the tree in place of the other */
void switch_to(bool graph) {
	if (graph == graph_mode()) return;
	reg_write_int(REG_GRAPH, graph ? 1 : 0, "REverb");

	// opened as a tab of the one it replaces, which then closes
	TWidget* old = graph ? g_tree.widget() : g_graph.widget();
	const char* old_title = graph ? TREE_TITLE : TITLE;
	show_mode(old != nullptr ? old_title : panel::TITLE, WOPN_DP_TAB);
	if (old != nullptr) {
		if (graph) g_tree.close_widget_only();
		else
			g_graph.close();
	}
}

struct show_ah_t : public action_handler_t {
	int idaapi activate(action_activation_ctx_t*) override {
		show_mode(panel::TITLE, WOPN_DP_TAB);
		return 1;
	}
	action_state_t idaapi update(action_update_ctx_t*) override {
		return AST_ENABLE_ALWAYS;
	}
};

struct switch_ah_t : public action_handler_t {
	bool graph;
	explicit switch_ah_t(bool g) : graph(g) {}

	int idaapi activate(action_activation_ctx_t*) override {
		switch_to(graph);
		return 1;
	}
	action_state_t idaapi update(action_update_ctx_t*) override {
		return AST_ENABLE_ALWAYS;
	}
};

show_ah_t g_show_ah;
switch_ah_t g_graph_ah(true), g_tree_ah(false);

/** @brief Opens the view once the current event has returned */
struct show_req_t : public ui_request_t {
	bool idaapi run() override {
		show_mode(panel::TITLE, WOPN_DP_TAB);
		return false;
	}
};

} // namespace

void init(int icon) {
	g_tree.init(icon);
	g_graph.set_icon(icon);

	const action_desc_t show = ACTION_DESC_LITERAL_OWNER(A_SHOW, TITLE,
		&g_show_ah, &PLUGIN, nullptr,
		"Where the audio signal flows: the functions reached from the process "
		"callbacks, and the calls not followed",
		icon, ADF_OT_PLUGIN);
	if (register_action(show)) attach_action_to_menu(MENU, A_SHOW, SETMENU_APP);

	const action_desc_t graph = ACTION_DESC_LITERAL_OWNER(A_GRAPH, "Graph view",
		&g_graph_ah, &PLUGIN, nullptr, "Show the signal propagation as a graph",
		-1, ADF_OT_PLUGIN);
	const action_desc_t tree = ACTION_DESC_LITERAL_OWNER(A_TREE, "Tree view",
		&g_tree_ah, &PLUGIN, nullptr, "Show the signal propagation as a tree",
		-1, ADF_OT_PLUGIN);
	register_action(graph);
	register_action(tree);
}

void term() {
	close();
	g_tree.term();
	detach_action_from_menu(MENU, A_SHOW);
	unregister_action(A_SHOW);
	unregister_action(A_GRAPH);
	unregister_action(A_TREE);
}

void publish(std::vector<ui::tree_node_t> tree, ui::graph_model_t graph) {
	store_tree(TREE_NODE, tree);
	store_graph(GRAPH_NODE, graph);
	g_tree.set(std::move(tree));
	g_graph.set(std::move(graph));
}

void show_later() {
	if (have_results() && is_idaq())
		execute_ui_requests(new show_req_t, nullptr);
}

void clear_stored() {
	g_tree.set({});
	g_graph.set({});
	for (const char* name : { TREE_NODE, GRAPH_NODE }) {
		netnode n(name);
		if (n != BADNODE) n.kill();
	}
}

bool load() {
	std::vector<ui::tree_node_t> tree;
	ui::graph_model_t graph;
	const bool t = load_tree(TREE_NODE, tree);
	const bool g = load_graph(GRAPH_NODE, graph);

	if (t) g_tree.set(std::move(tree));
	if (g) g_graph.set(std::move(graph));
	return t || g;
}

void on_visible(TWidget* w) {
	if (g_tree.owns(w)) g_tree.refresh_later();
	if (g_graph.owns(w)) g_graph.refresh();
}

void on_popup(TWidget* w, TPopupMenu* popup) {
	if (w == nullptr) return;
	if (g_graph.owns(w)) attach_action_to_popup(w, popup, A_TREE);
	else if (g_tree.owns(w))
		attach_action_to_popup(w, popup, A_GRAPH);
}

void on_renamed(ea_t ea) {
	if (g_tree.shows(ea)) g_tree.refresh_later();
	if (g_graph.shows(ea)) g_graph.refresh();
}

void refresh_later() {
	g_tree.refresh_later();
	g_graph.refresh();
}

void close() {
	g_tree.close();
	g_graph.close();
	g_graph.set({});
}

} // namespace rv::signal_view
