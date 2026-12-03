#pragma once

/**
 * @file tree.hpp
 * @brief A folding tree in a dockable IDA subview.
 */
#include <pro.h>
#include <kernwin.hpp>
#include <vector>

namespace rv::ui {

/**
 * @brief One node of a tree
 */
struct tree_node_t {
	int parent = -1;	/**< Index of the parent node, -1 for a root */
	ea_t ea = BADADDR;	/**< Where double-click jumps */
	qstring text;		/**< Shown as is, unless #live */
	qstring note;		/**< Shown dimmed after the text */
	bool live = false;	/**< Show the current name at #ea instead of #text */
	bool title = false; /**< A section title */
	bool open = false;	/**< Expanded when first shown */
};

/**
 * @brief The current name at @p ea: the function name, `func+0x12` inside one,
 * or the address
 */
qstring where(ea_t ea);

/**
 * @brief A folding tree shown in a custom viewer, opened from a menu action
 *
 * Nodes must come after their parents. Enter or double-click folds a node
 * with children, or jumps to its address.
 */
class tree_view_t {
public:
	/**
	 * @param title  Window title, also the widget's name
	 * @param action Id of the action that opens it, null if its owner opens
	 *               it
	 * @param label  Menu label of the action
	 * @param hint   Tooltip of the action
	 */
	tree_view_t(const char* title, const char* action, const char* label,
		const char* hint);
	~tree_view_t();

	tree_view_t(const tree_view_t&) = delete;
	tree_view_t& operator=(const tree_view_t&) = delete;

	/** @brief Sets the icon and registers the action under View/Open
	 * subviews */
	void init(int icon);

	/** @brief Closes the view and removes the action */
	void term();

	/** @brief Replaces the nodes, refreshing the open view */
	void set(std::vector<tree_node_t> nodes);

	/** @return The nodes */
	const std::vector<tree_node_t>& nodes() const { return nodes_; }

	/**
	 * @brief Opens the view, or refreshes it and brings it to front
	 *
	 * @param dest  Widget to dock next to, may be null
	 * @param flags `WOPN_DP_*` placement relative to @p dest
	 */
	void show(const char* dest = nullptr, int flags = 0);

	/** @brief show() once the current event has returned */
	void show_later(const char* dest = nullptr, int flags = 0);

	/** @brief Rebuilds the open view, e.g. after a rename */
	void refresh();

	/** @brief refresh() once the current event has returned */
	void refresh_later();

	/** @brief Refreshes the view when it is the widget @p w that was shown */
	void on_visible(TWidget* w);

	/** @brief Whether a live node shows @p ea */
	bool shows(ea_t ea) const;

	/** @brief Closes the view and forgets the nodes */
	void close();

	/**
	 * @brief Enter or double-click: folds the node under the cursor, or jumps
	 * to its address
	 *
	 * @param toggle Fold even when the node has an address (Space, a click on
	 *               the marker)
	 */
	bool activate(bool toggle);

	/** @brief Forgets the widget when the viewer @p cv is closed */
	void on_close(TWidget* cv);

private:
	const char *title_, *action_, *label_, *hint_;
	int icon_ = -1;
	TWidget* widget_ = nullptr;
	TWidget* viewer_ = nullptr;

	std::vector<tree_node_t> nodes_;
	std::vector<std::vector<int>> kids_; /**< Children of each node */
	std::vector<bool> open_;			 /**< Expanded nodes */
	std::vector<int> line_node_;		 /**< Node behind each line */
	std::vector<int> line_indent_;		 /**< Marker column of each line */
	strvec_t lines_;					 /**< The viewer's lines */
	bool refresh_pending_ = false;

	/** @brief Rebuilds the lines from the nodes and their folding */
	void build();

	/** @brief Appends node @p i and its open subtree at @p depth */
	void add_lines(int i, int depth);

	/** @brief Rebuilds the lines, keeping the cursor where it was */
	void rebuild();

	/** @brief Opens the view from its menu action */
	struct show_ah_t : public action_handler_t {
		tree_view_t* view = nullptr;
		int idaapi activate(action_activation_ctx_t*) override;
		action_state_t idaapi update(action_update_ctx_t*) override {
			return AST_ENABLE_ALWAYS;
		}
	} ah_;

	/** @brief The node behind the cursor, and the cursor column */
	int node_at(int* x = nullptr) const;

public:
	/** @brief The widget, null when closed */
	TWidget* widget() const { return widget_; }

	/** @brief Whether @p w is this view's widget or its viewer */
	bool owns(const TWidget* w) const {
		return w != nullptr && (w == widget_ || w == viewer_);
	}

	/** @brief Closes the widget, keeping the nodes */
	void close_widget_only();
};

} // namespace rv::ui
