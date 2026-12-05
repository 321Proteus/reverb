#include "taint.hpp"
#include "annotate.hpp"
#include "engine.hpp"
#include "view.hpp"
#include "ui/views/signal_view.hpp"
#include "core/log.hpp"
#include "ui/widgets/progress.hpp"
#include "decomp/analysis.hpp"
#include <algorithm>
#include <name.hpp>

namespace rv::taint {

static constexpr int MAX_DEPTH = 8;

tinfo_t innermost(tinfo_t t) {
	for (int i = 0; i < MAX_DEPTH && (t.is_ptr() || t.is_array()); i++)
		t = t.get_ptrarr_object();
	return t;
}

/**
 * @brief The applied type of argument @p arg of the function at @p ea
 *
 * @return An empty type if the function has no prototype or fewer arguments
 */
static tinfo_t arg_type(ea_t ea, int arg) {
	tinfo_t t;
	func_type_data_t ft;
	if (!get_tinfo(&t, ea) || !t.get_func_details(&ft) ||
		size_t(arg) >= ft.size())
		return {};
	return ft[arg].type;
}

/**
 * @brief Logs every function reached, nearest to the seeds first
 */
static void log_results(const engine_t& eng) {
	std::vector<std::pair<int, ea_t>> order;
	for (const auto& [ea, r] : eng.funcs())
		if (r.walked) order.push_back({ r.depth, ea });
	std::sort(order.begin(), order.end());

	for (const auto& [depth, ea] : order) {
		const func_rec_t& r = eng.funcs().at(ea);
		qstring name;
		get_short_name(&name, ea);

		qstring args;
		for (const auto& [pos, v] : r.entry.args)
			args.cat_sprnt("%s%d", args.empty() ? "" : ",", pos);
		if (!r.entry.mem.empty())
			args.cat_sprnt("%s+mem", args.empty() ? "" : ",");

		rv_log("Taint: d%-2d %a %-40s roles %-18s args %s", depth, ea,
			name.c_str(), roles_str(r.state.roles).c_str(), args.c_str());
	}
	rv_log("Taint: %u function(s) reached, %d limit hit(s), %d virtual call "
		   "xref(s) added",
		unsigned(order.size()), eng.cap_hits(), eng.xrefs());
}

void run(InterfaceSet is, const rtti::class_hierarchy& classes,
	const vtbl::ctor_index_t& ctors, const vtbl::object_index_t& objects) {
	const std::vector<seed_t> seeds = find_seeds(is);
	rv_log("Taint: %u seed(s) found", unsigned(seeds.size()));
	if (seeds.empty()) {
		signal_view::clear_stored(); // from an earlier scan
		return;
	}

	const std::vector<const dir_spec_t*> dirs = find_dirs(is);

	vtbl::devirt_t devirt;
	devirt.build(classes, &ctors, &objects);
	for (const auto& [type, func] : find_struct_ctors(is))
		devirt.add_struct_ctor(type, func);
	engine_t eng(dirs, &devirt);

	for (size_t i = 0; i < seeds.size(); i++) {
		const seed_spec_t& s = *seeds[i].spec;
		const tinfo_t& shape = seeds[i].shape;
		eng.add_seed(seeds[i].func, s.arg,
			seed_val(shape.empty() ? arg_type(seeds[i].func, s.arg) : shape,
				s.output, int(i)));
	}

	eng.run();
	log_results(eng);

	// a partial walk would replace the comments of a complete one
	if (ui::progress_t::cancelled()) return;
	annotate(eng, seeds);
	signal_view::publish(signal_tree(eng, seeds), signal_graph(eng, seeds));
}

} // namespace rv::taint
