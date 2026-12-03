#pragma once

/**
 * @file graph_view.hpp
 * @brief A graph of boxes and colored arrows in a dockable IDA graph viewer.
 */
#include <pro.h>
#include <graph.hpp>
#include <kernwin.hpp>
#include <vector>

namespace rv::ui {

/**
 * @brief One box
 */
struct graph_node_t {
	ea_t ea = BADADDR;			/**< Where double-click jumps */
	bool live = false;			/**< First line: the current name at #ea */
	qstring text;				/**< First line otherwise */
	qstring note;				/**< Further lines, dimmed */
	qstring hint;				/**< Tooltip */
	bgcolor_t bg = DEFCOLOR;	/**< Background */
	bgcolor_t frame = DEFCOLOR; /**< Frame */
};

/**
 * @brief One arrow
 */
struct graph_edge_t {
	int src = 0, dst = 0;		/**< Node indices */
	bgcolor_t color = DEFCOLOR; /**< Arrow color */
	int width = 1;
};

/**
 * @brief The boxes and arrows of a graph
 */
struct graph_model_t {
	std::vector<graph_node_t> nodes;
	std::vector<graph_edge_t> edges;
};

/**
 * @brief A graph shown in IDA's graph viewer, laid out like a function graph
 */
class graph_view_t {
public:
	/**
	 * @param title Window title, also the widget's name
	 * @param id    Name of the netnode that identifies the graph
	 */
	graph_view_t(const char* title, const char* id);

	/** @brief The icon of the view's tab */
	void set_icon(int icon) { icon_ = icon; }

	/** @brief Replaces the graph, refreshing the open view */
	void set(graph_model_t m);

	/** @return The graph */
	const graph_model_t& model() const { return m_; }

	/**
	 * @brief Opens the view, or brings it to front
	 *
	 * @param dest  Widget to dock next to, may be null
	 * @param flags `WOPN_DP_*` placement relative to @p dest
	 */
	void show(const char* dest = nullptr, int flags = 0);

	/** @brief Redraws the open view, e.g. after a rename */
	void refresh();

	/** @brief Whether a live box shows @p ea */
	bool shows(ea_t ea) const;

	/** @brief The widget, null when closed */
	TWidget* widget() const;

	/** @brief Whether @p w is this view's widget or the graph inside it */
	bool owns(const TWidget* w) const {
		return w != nullptr && widget() != nullptr && (w == box_ || w == gv_);
	}

	/** @brief Closes the view */
	void close();

	/** @brief Graph viewer callback */
	static ssize_t idaapi callback(void* ud, int code, va_list va);

private:
	const char *title_, *id_;
	graph_model_t m_;
	int icon_ = -1;
	TWidget* box_ = nullptr;	   /**< Container, it carries the icon */
	graph_viewer_t* gv_ = nullptr; /**< The graph viewer inside it */
	std::vector<qstring> texts_;   /**< Box texts, kept for the viewer */

	/** @brief Rebuilds the box texts */
	void make_texts();
};

} // namespace rv::ui
