/**
 * @file value.cpp
 * @brief Taint values and their shapes, see value.hpp.
 */
#include "value.hpp"
#include "cxx/rtti/abi.hpp"
#include <algorithm>

namespace rv::taint {

static constexpr int MAX_DEPTH = 8;

/** @brief A pointer to samples, or to anything that holds such a pointer */
static bool carries(const tinfo_t& t, int depth = 0) {
	if (depth > MAX_DEPTH) return false;

	if (t.is_ptr()) {
		const tinfo_t p = t.get_pointed_object();
		return p.is_floating() || carries(p, depth + 1);
	}
	if (t.is_array()) return carries(t.get_array_element(), depth + 1);

	// scalar float members (ProcessContext::tempo) are no buffers
	udt_type_data_t u;
	if (!t.is_udt() || !t.get_udt_details(&u)) return false;

	for (const udm_t& m : u)
		if (carries(m.type, depth + 1)) return true;

	return false;
}

/** @brief Same sample width at the innermost level: double ** and Sample64 **
 */
static bool same_width(const tinfo_t& a, const tinfo_t& b) {
	const tinfo_t x = innermost(a), y = innermost(b);
	return x.is_floating() && y.is_floating() && x.get_size() == y.get_size();
}

/** @brief The innermost type stored at @p off within @p t */
static bool leaf(const tinfo_t& t, int64 off, const tinfo_t& hint, tinfo_t& out,
	int depth = 0) {
	if (depth > MAX_DEPTH || off < 0) return false;

	if (t.is_udt()) {
		udt_type_data_t u;
		if (!t.get_udt_details(&u)) return false;

		tinfo_t first; // of a union, when no member matches the hint
		for (const udm_t& m : u) {

			const int64 mo = int64(m.offset / 8), ms = int64(m.size / 8);
			if (off < mo || off >= mo + ms) continue;

			tinfo_t r;
			if (!leaf(m.type, off - mo, hint, r, depth + 1)) continue;

			if (!u.is_union || same_width(r, hint)) {
				out = r;
				return true;
			}

			if (first.empty() && carries(r)) first = r;
		}

		if (first.empty()) return false;

		out = first;
		return true;
	}

	if (t.is_array()) {
		const tinfo_t el = t.get_array_element();
		const size_t es = el.get_size();
		if (es == 0 || es == BADSIZE) return false;

		return leaf(el, off % int64(es), hint, out, depth + 1);
	}

	if (off != 0) return false;
	out = t;
	return true;
}

/** @brief Name of the member of struct @p t covering byte @p off */
static qstring member_at(const tinfo_t& t, int64 off) {
	udt_type_data_t u;
	if (!t.get_udt_details(&u)) return {};

	for (const udm_t& m : u) {
		if (off >= int64(m.offset / 8) && off < int64((m.offset + m.size) / 8))
			return m.name;
	}

	return {};
}

/** @brief Size of what @p t points to, 0 if unknown */
static int64 pointee_size(const tinfo_t& t) {
	const size_t s = t.get_pointed_object().get_size();
	return s == BADSIZE ? 0 : int64(s);
}

bool taint_val_t::at_samples() const {
	return is_ptr() && type.get_pointed_object().is_floating();
}

bool taint_val_t::merge(const taint_val_t& o) {
	if (o.empty()) return false;

	if (empty()) {
		*this = o;
		return true;
	}

	bool grew = false;
	if ((seeds | o.seeds) != seeds) {
		seeds |= o.seeds;
		grew = true;
	}
	if (o.output && !output) {
		output = true;
		grew = true;
	}

	// a pointer wins over a sample, it is what propagation follows
	if (!type.is_ptr() && o.type.is_ptr()) {
		type = o.type;
		off = o.off;
		grew = true;
	} else if (type.is_ptr() && off != o.off && off != OFF_ANY) {
		off = OFF_ANY;
		grew = true;
	}
	return grew;
}

taint_val_t seed_val(const tinfo_t& t, bool output, int idx) {
	taint_val_t v;

	v.type = t;
	v.seeds = uint64(1) << std::clamp(idx, 0, 63);
	v.output = output;

	return v;
}

taint_val_t advance(const taint_val_t& p, int64 off, int es) {
	if (!p.is_ptr()) return {};

	taint_val_t r = p;
	const int64 ps = pointee_size(p.type);
	if (off == OFF_ANY) {
		if (es <= 0 || ps <= 0 || es % ps != 0) r.off = OFF_ANY;
		return r;
	}

	if (r.off == OFF_ANY) return r;

	// within one element: p + 1 on a float * still points at samples
	r.off += off;
	if (ps > 0) r.off = ((r.off % ps) + ps) % ps;
	return r;
}

taint_val_t load(const taint_val_t& p, const tinfo_t& hint,
	const std::vector<const dir_spec_t*>& dirs) {
	if (!p.is_ptr()) return {};

	const tinfo_t pt = p.type.get_pointed_object();
	int64 off = p.off;

	if (off == OFF_ANY) {
		if (pt.is_udt()) return {}; // which member is unknown
		off = 0;
	}

	tinfo_t t;
	if (!leaf(pt, off, hint, t)) return {};
	if (t.is_floating() ? !pt.is_floating() && !pt.is_array() : !carries(t))
		return {};

	taint_val_t r = p;
	r.type = t;
	r.off = 0;

	if (!r.output && pt.is_udt()) {
		const qstring owner = rtti::short_name(pt);
		const qstring member = member_at(pt, off);
		for (const dir_spec_t* d : dirs)
			if (owner == d->owner && member == d->member) r.output = true;
	}

	return r;
}

tinfo_t member_type(const taint_val_t& p, const tinfo_t& hint) {
	if (!p.is_ptr() || p.off == OFF_ANY) return {};

	tinfo_t t;
	if (!leaf(p.type.get_pointed_object(), p.off, hint, t)) return {};
	return t;
}

} // namespace rv::taint
