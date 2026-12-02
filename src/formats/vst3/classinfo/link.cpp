/**
 * @file link.cpp
 * @brief Create function linking, see link.hpp.
 */
#include "link.hpp"
#include "core/log.hpp"
#include "db/segments.hpp"
#include "decomp/analysis.hpp"

namespace rv::vst3 {

bool find_register_call(const std::vector<call_t>& calls,
	const factory_struct_t& s, class_rec_t& r) {

	for (const call_t& c : calls) {
		size_t self = c.args.size();

		for (size_t i = 0; i < c.args.size() && self == c.args.size(); i++) {
			const call_arg_t& a = c.args[i];

			if (s.root == GLOBAL_ROOT
					? a.k == call_arg_t::OBJ && a.ea == ea_t(s.base_off)
					: a.k == call_arg_t::VAR && a.var == s.root)
				self = i;
		}

		if (self == c.args.size()) continue;

		for (size_t i = 0; i < c.args.size(); i++) {
			const call_arg_t& a = c.args[i];

			if (i == self || a.k != call_arg_t::OBJ || !is_code_addr(a.ea) ||
				in_data_seg(a.ea))
				continue;

			const ea_t f = resolve_thunk(a.ea);
			if (ensure_func(f) == nullptr) {
				rv_log(
					"  registerClass call at %a: no function at %a", c.ea, f);
				return false;
			}

			r.call_ea = c.ea;
			r.callee = c.callee;
			r.create = f;

			return true;
		}
	}

	return false;
}

} // namespace rv::vst3
