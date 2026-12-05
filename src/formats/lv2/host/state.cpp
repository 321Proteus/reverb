/**
 * @file state.cpp
 * @brief LV2 state blobs, and state:interface save and restore
 */
#include "state.hpp"
#include "features.hpp"
#include "minihost/host.hpp"
#include <cstring>

namespace rv::lv2 {

using namespace abi;

namespace {

constexpr char MAGIC[4] = { 'R', 'V', 'L', '2' };
constexpr uint32_t VERSION = 1;

// clang-format off
const char* const STATUS[] = {
	"success",
	"unknown error",
	"bad type",
	"bad flags",
	"no feature",
	"no property",
	"no space"
};
// clang-format on

const char* status_name(LV2_State_Status s) {
	return s >= 0 && s < 7 ? STATUS[s] : "?";
}

void put(std::vector<uint8_t>& b, const void* p, size_t n) {
	b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n);
}

void put_u32(std::vector<uint8_t>& b, uint32_t v) { put(b, &v, 4); }
void put_str(std::vector<uint8_t>& b, const std::string& s) {
	put_u32(b, uint32_t(s.size()));
	put(b, s.data(), s.size());
}

// Reads what put() wrote, failing at the end
struct Reader {
	const std::vector<uint8_t>& b;
	size_t pos = 0;

	bool get(void* p, size_t n) {
		if (b.size() - pos < n) return false;

		std::memcpy(p, b.data() + pos, n);
		pos += n;
		return true;
	}

	bool u32(uint32_t& v) { return get(&v, 4); }
	bool str(std::string& s) {
		uint32_t n;
		if (!u32(n) || b.size() - pos < n) return false;

		s.assign((const char*)b.data() + pos, n);
		pos += n;
		return true;
	}
};

// What store() writes into
struct Saving {
	State* state;
	Features* features;
};

LV2_State_Status store(LV2_State_Handle h, uint32_t key, const void* value,
	size_t size, uint32_t type, uint32_t flags) {
	Saving* s = (Saving*)h;

	const char* k = s->features->unmap(key);
	const char* t = s->features->unmap(type);
	if (k == nullptr) return LV2_STATE_ERR_UNKNOWN;

	if ((flags & LV2_STATE_IS_POD) == 0)
		rv_host_log("state: %s is not plain data, kept as it is", k);

	State::Property p;
	p.key = k;
	p.type = t ? t : "";
	p.flags = flags;
	p.value.assign((const uint8_t*)value, (const uint8_t*)value + size);
	s->state->props.push_back(std::move(p));
	return LV2_STATE_SUCCESS;
}

// What retrieve() reads from: the props by their key's URID
struct Restoring {
	const State* state;
	Features* features;
	std::vector<LV2_URID> keys, types;
};

const void* retrieve(LV2_State_Handle h, uint32_t key, size_t* size,
	uint32_t* type, uint32_t* flags) {

	const Restoring* r = (const Restoring*)h;
	for (size_t i = 0; i < r->keys.size(); i++) {
		if (r->keys[i] != key) continue;

		const State::Property& p = r->state->props[i];
		*size = p.value.size();
		*type = r->types[i];
		*flags = p.flags;
		return p.value.data();
	}

	return nullptr;
}

} // namespace

void State::encode(std::vector<uint8_t>* out) const {
	std::vector<uint8_t>& b = *out;
	b.clear();
	put(b, MAGIC, 4);
	put_u32(b, VERSION);

	put_u32(b, uint32_t(ports.size()));
	for (const auto& [symbol, value] : ports) {
		put_str(b, symbol);
		put(b, &value, sizeof value);
	}

	put_u32(b, uint32_t(props.size()));

	for (const Property& p : props) {
		put_str(b, p.key);
		put_str(b, p.type);
		put_u32(b, p.flags);
		put_u32(b, uint32_t(p.value.size()));
		put(b, p.value.data(), p.value.size());
	}
}

bool State::decode(const std::vector<uint8_t>& in) {
	Reader r{ in };
	char magic[4];
	uint32_t version, n;

	if (!r.get(magic, 4) || std::memcmp(magic, MAGIC, 4) != 0 ||
		!r.u32(version) || version != VERSION)
		return false;

	ports.clear();
	props.clear();

	if (!r.u32(n)) return false;

	for (; n > 0; n--) {
		std::pair<std::string, float> p;
		if (!r.str(p.first) || !r.get(&p.second, sizeof p.second)) return false;

		ports.push_back(std::move(p));
	}

	if (!r.u32(n)) return false;

	for (; n > 0; n--) {
		Property p;
		uint32_t size;
		if (!r.str(p.key) || !r.str(p.type) || !r.u32(p.flags) ||
			!r.u32(size) || in.size() - r.pos < size)
			return false;

		p.value.assign(in.begin() + r.pos, in.begin() + r.pos + size);
		r.pos += size;
		props.push_back(std::move(p));
	}

	return r.pos == in.size();
}

bool State::save(
	const LV2_State_Interface* iface, LV2_Handle instance, Features& features) {
	props.clear();
	Saving s{ this, &features };
	const LV2_Feature* none[] = { nullptr };

	const LV2_State_Status st = iface->save(
		instance, store, &s, LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE, none);
	rv_host_log("state:interface save -> %s, %zu properties", status_name(st),
		props.size());
	return st == LV2_STATE_SUCCESS;
}

bool State::restore(const LV2_State_Interface* iface, LV2_Handle instance,
	Features& features) const {

	Restoring r{ this, &features, {}, {} };
	for (const Property& p : props) {
		r.keys.push_back(features.map(p.key.c_str()));
		r.types.push_back(p.type.empty() ? 0 : features.map(p.type.c_str()));
	}

	const LV2_Feature* none[] = { nullptr };

	const LV2_State_Status st = iface->restore(instance, retrieve, &r, 0, none);
	rv_host_log("state:interface restore -> %s, %zu properties",
		status_name(st), props.size());

	return st == LV2_STATE_SUCCESS;
}

} // namespace rv::lv2
