/**
 * @file host_message.cpp
 * @brief The host's IMessage and IAttributeList, and the relays between the
 * component and the controller, as raw vtables
 */
#include "host_message.hpp"
#include "host_objects.hpp"
#include "minihost/host.hpp"
#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <variant>
#include <vector>

namespace rv::vst3::abi {
namespace {

// Attributes

typedef std::variant<int64_t, double, std::u16string, std::vector<uint8_t>>
	AttrValue;

// Created by the plugin through the host: counted for real, unlike the
// host's long-lived objects
struct HostAttributes {
	IAttributeList base;
	std::atomic<uint32> refs{ 1 };
	std::map<std::string, AttrValue> values;
};

tresult RV_PLUGIN_API attrs_qi(
	IAttributeList* self, const char* iid, void** obj) {
	if (IID_FUnknown == iid || IID_IAttributeList == iid) {
		self->__vftable->addRef(self);
		*obj = self;
		return kResultOk;
	}
	*obj = nullptr;
	return kNoInterface;
}

uint32 RV_PLUGIN_API attrs_add_ref(IAttributeList* self) {
	return ++((HostAttributes*)self)->refs;
}

uint32 RV_PLUGIN_API attrs_release(IAttributeList* self) {
	auto* a = (HostAttributes*)self;
	const uint32 n = --a->refs;
	if (n == 0) delete a;
	return n;
}

template <class T> const T* attr(IAttributeList* self, const char* id) {
	auto& values = ((HostAttributes*)self)->values;
	auto it = id ? values.find(id) : values.end();
	return it == values.end() ? nullptr : std::get_if<T>(&it->second);
}

tresult set_attr(IAttributeList* self, const char* id, AttrValue v) {
	if (id == nullptr) return kResultFalse;
	((HostAttributes*)self)->values[id] = std::move(v);
	return kResultOk;
}

tresult RV_PLUGIN_API attrs_set_int(
	IAttributeList* self, const char* id, int64_t v) {
	return set_attr(self, id, v);
}

tresult RV_PLUGIN_API attrs_get_int(
	IAttributeList* self, const char* id, int64_t* v) {
	const int64_t* p = attr<int64_t>(self, id);
	if (p == nullptr || v == nullptr) return kResultFalse;
	*v = *p;
	return kResultOk;
}

tresult RV_PLUGIN_API attrs_set_float(
	IAttributeList* self, const char* id, double v) {
	return set_attr(self, id, v);
}

tresult RV_PLUGIN_API attrs_get_float(
	IAttributeList* self, const char* id, double* v) {
	const double* p = attr<double>(self, id);
	if (p == nullptr || v == nullptr) return kResultFalse;
	*v = *p;
	return kResultOk;
}

tresult RV_PLUGIN_API attrs_set_string(
	IAttributeList* self, const char* id, const TChar* s) {
	return set_attr(self, id, std::u16string(s ? s : u""));
}

tresult RV_PLUGIN_API attrs_get_string(
	IAttributeList* self, const char* id, TChar* out, uint32 bytes) {
	const std::u16string* p = attr<std::u16string>(self, id);
	const size_t room = bytes / sizeof(TChar);
	if (p == nullptr || out == nullptr || room == 0) return kResultFalse;
	const size_t n = std::min(p->size(), room - 1);
	p->copy(out, n);
	out[n] = 0;
	return kResultOk;
}

tresult RV_PLUGIN_API attrs_set_binary(
	IAttributeList* self, const char* id, const void* data, uint32 bytes) {
	const uint8_t* b = (const uint8_t*)data;
	return set_attr(self, id,
		b ? std::vector<uint8_t>(b, b + bytes) : std::vector<uint8_t>());
}

// The data stays the attribute list's
tresult RV_PLUGIN_API attrs_get_binary(
	IAttributeList* self, const char* id, const void** data, uint32* bytes) {
	const std::vector<uint8_t>* p = attr<std::vector<uint8_t>>(self, id);
	if (p == nullptr || data == nullptr || bytes == nullptr)
		return kResultFalse;
	*data = p->data();
	*bytes = uint32(p->size());
	return kResultOk;
}

IAttributeList_vtbl g_attrs_vtbl = { attrs_qi, attrs_add_ref, attrs_release,
	attrs_set_int, attrs_get_int, attrs_set_float, attrs_get_float,
	attrs_set_string, attrs_get_string, attrs_set_binary, attrs_get_binary };

HostAttributes* new_attributes() {
	auto* a = new HostAttributes;
	a->base.__vftable = &g_attrs_vtbl;
	return a;
}

// Messages

struct HostMessage {
	IMessage base;
	std::atomic<uint32> refs{ 1 };
	std::string id;
	HostAttributes* attrs;
};

tresult RV_PLUGIN_API msg_qi(IMessage* self, const char* iid, void** obj) {
	if (IID_FUnknown == iid || IID_IMessage == iid) {
		self->__vftable->addRef(self);
		*obj = self;
		return kResultOk;
	}
	*obj = nullptr;
	return kNoInterface;
}

uint32 RV_PLUGIN_API msg_add_ref(IMessage* self) {
	return ++((HostMessage*)self)->refs;
}

uint32 RV_PLUGIN_API msg_release(IMessage* self) {
	auto* m = (HostMessage*)self;
	const uint32 n = --m->refs;
	if (n == 0) {
		attrs_release(&m->attrs->base);
		delete m;
	}
	return n;
}

const char* RV_PLUGIN_API msg_get_id(IMessage* self) {
	return ((HostMessage*)self)->id.c_str();
}

void RV_PLUGIN_API msg_set_id(IMessage* self, const char* id) {
	((HostMessage*)self)->id = id ? id : "";
}

// Not counted, as the SDK's own host does
IAttributeList* RV_PLUGIN_API msg_get_attrs(IMessage* self) {
	return &((HostMessage*)self)->attrs->base;
}

IMessage_vtbl g_msg_vtbl = { msg_qi, msg_add_ref, msg_release, msg_get_id,
	msg_set_id, msg_get_attrs };

// Logging what passes through the relays

// The attributes of one of the host's lists, as `name=value` pairs
std::string describe(const HostAttributes& a) {
	std::string out;
	char buf[64];
	for (const auto& [name, v] : a.values) {
		out += out.empty() ? " " : ", ";
		out += name + "=";

		if (const int64_t* i = std::get_if<int64_t>(&v)) {

			// Pointers go as ints
			if (*i > 0xFFFFF || *i < -0xFFFFF)
				std::snprintf(buf, sizeof(buf), "0x%" PRIx64, uint64_t(*i));
			else
				std::snprintf(buf, sizeof(buf), "%" PRId64, *i);

			out += buf;
		} else if (const double* d = std::get_if<double>(&v)) {
			std::snprintf(buf, sizeof(buf), "%g", *d);
			out += buf;

		} else if (const auto* s = std::get_if<std::u16string>(&v)) {
			std::string u = utf8(s->c_str(), s->size());
			if (u.size() > 40) u = u.substr(0, 40) + "...";
			out += "\"" + u + "\"";

		} else if (const auto* b = std::get_if<std::vector<uint8_t>>(&v)) {
			std::snprintf(buf, sizeof(buf), "<%zu bytes>", b->size());
			out += buf;
		}
	}

	return out;
}

// Each message id is logged its first few times each way
constexpr int LOG_PER_ID = 3;

void log_message(const char* route, IMessage* msg) {
	if (msg == nullptr) {
		rv_host_log("message %s: null", route);
		return;
	}

	const char* id = msg->__vftable->getMessageID(msg);
	const std::string key = std::string(route) + "|" + (id ? id : "");

	static std::mutex mutex;
	static std::map<std::string, int> counts;
	int n;
	{
		std::lock_guard<std::mutex> lock(mutex);
		n = counts[key]++;
	}
	if (n > LOG_PER_ID) return;

	if (n == LOG_PER_ID) {
		rv_host_log(
			"message '%s' %s: further ones not logged", id ? id : "", route);
		return;
	}

	// The attributes are listed when they are the host's: the interface
	// has no way to enumerate someone else's
	std::string attrs = " (the plugin's own message)";
	if (msg->__vftable == &g_msg_vtbl)
		attrs = describe(*((HostMessage*)msg)->attrs);
	rv_host_log("message '%s' %s:%s", id ? id : "", route, attrs.c_str());
}

// Relays

// The peer the component or the controller is connected to: logs what it's
// sent, then passes it on to the other side
struct Relay {
	IConnectionPoint base;
	IConnectionPoint* dest;
	const char* route;
};

tresult RV_PLUGIN_API relay_qi(
	IConnectionPoint* self, const char* iid, void** obj) {
	if (IID_FUnknown == iid || IID_IConnectionPoint == iid) {
		*obj = self;
		return kResultOk;
	}
	*obj = nullptr;
	return kNoInterface;
}

uint32 RV_PLUGIN_API relay_ref(IConnectionPoint*) { return 1; }

tresult RV_PLUGIN_API relay_connect(IConnectionPoint*, IConnectionPoint*) {
	return kResultOk;
}

tresult RV_PLUGIN_API relay_notify(IConnectionPoint* self, void* message) {
	auto* r = (Relay*)self;
	log_message(r->route, (IMessage*)message);
	if (r->dest == nullptr) return kResultFalse;
	return r->dest->__vftable->notify(r->dest, message);
}

IConnectionPoint_vtbl g_relay_vtbl = { relay_qi, relay_ref, relay_ref,
	relay_connect, relay_connect, relay_notify };

Relay g_to_controller = { { &g_relay_vtbl }, nullptr,
	"component -> controller" };
Relay g_to_component = { { &g_relay_vtbl }, nullptr,
	"controller -> component" };

} // namespace

tresult create_host_object(const char* cid, const char* iid, void** obj) {
	*obj = nullptr;
	if (cid == nullptr || iid == nullptr) return kNoInterface;

	if (IID_IMessage == cid && IID_IMessage == iid) {
		auto* m = new HostMessage;
		m->base.__vftable = &g_msg_vtbl;
		m->attrs = new_attributes();
		*obj = m;
		return kResultOk;
	}

	if (IID_IAttributeList == cid && IID_IAttributeList == iid) {
		*obj = new_attributes();
		return kResultOk;
	}

	return kNoInterface;
}

void connect_through_host(
	IConnectionPoint* component, IConnectionPoint* controller) {
	g_to_controller.dest = controller;
	g_to_component.dest = component;
	const tresult a =
		component->__vftable->connect(component, &g_to_controller.base);
	const tresult b =
		controller->__vftable->connect(controller, &g_to_component.base);
	rv_host_log("component and controller connected through the host (%d, "
				"%d): their messages are logged",
		a, b);
}

void disconnect_through_host(
	IConnectionPoint* component, IConnectionPoint* controller) {
	component->__vftable->disconnect(component, &g_to_controller.base);
	controller->__vftable->disconnect(controller, &g_to_component.base);
	g_to_controller.dest = g_to_component.dest = nullptr;
}

} // namespace rv::vst3::abi
