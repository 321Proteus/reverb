/**
 * @file cid.cpp
 * @brief Class ids, see cid.hpp.
 */
#include "cid.hpp"
#include <bytes.hpp>
#include <cstring>
#include <utility>

namespace rv::vst3 {

void tuid_from_longs(const uint32 (&l)[4], bool com, uchar (&out)[16]) {
	for (int w = 0; w < 4; w++)
		for (int k = 0; k < 4; k++)
			out[4 * w + k] = uchar(l[w] >> (24 - 8 * k));
	if (!com) return;
	std::swap(out[0], out[3]);
	std::swap(out[1], out[2]);
	std::swap(out[4], out[5]);
	std::swap(out[6], out[7]);
}

store_t raw_store(loc_t at, const uchar* raw, int size, ea_t ea) {
	store_t s = num_store(at, size, 0, ea);
	memcpy(s.val.raw, raw, size);
	s.val.raw_len = size;
	for (int i = 0; i < size && i < 8; i++)
		s.val.num |= uint64(raw[i]) << (8 * i);
	return s;
}

bool match_uid_builder(const std::vector<call_arg_t>& a, uint32 (&l)[4]) {
	if (a.size() != 5 || a[0].k != call_arg_t::VAR) return false;

	for (int i = 1; i < 5; i++)
		if (a[i].k != call_arg_t::NUM) return false;

	for (int i = 0; i < 4; i++)
		l[i] = uint32(a[i + 1].num);

	return true;
}

qstring cid_hex(const factory_struct_t& s) {
	qstring out;
	auto it = s.fields.find("cid");
	if (it == s.fields.end()) return out;

	const val_t& v = it->second.v;
	uchar raw[16];

	if (v.t == val_t::NUM && v.raw_len == 16) memcpy(raw, v.raw, 16);
	else if (v.t != val_t::ADDR || get_bytes(raw, 16, v.ea) != 16)
		return out;

	for (uchar b : raw)
		out.cat_sprnt("%02X", b);

	return out;
}

} // namespace rv::vst3
