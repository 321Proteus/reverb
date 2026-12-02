/**
 * @file graph.cpp
 * @brief Graph serialization into a netnode blob, see graph.hpp.
 */
#include "graph.hpp"
#include <netnode.hpp>

namespace rv {

/** @brief Blob format version; other versions are ignored on load */
static constexpr uchar VERSION = 1;

void store_graph(const char* node, const ui::graph_model_t& m) {
	bytevec_t b;
	b.pack_db(VERSION);

	b.pack_dd(uint32(m.nodes.size()));
	for (const ui::graph_node_t& n : m.nodes) {
		b.pack_ea64(n.ea);
		b.pack_db(n.live ? 1 : 0);
		b.pack_str(n.text);
		b.pack_str(n.note);
		b.pack_str(n.hint);
		b.pack_dd(n.bg);
		b.pack_dd(n.frame);
	}

	b.pack_dd(uint32(m.edges.size()));
	for (const ui::graph_edge_t& e : m.edges) {
		b.pack_dd(uint32(e.src));
		b.pack_dd(uint32(e.dst));
		b.pack_dd(e.color);
		b.pack_dd(uint32(e.width));
	}

	netnode nn(node, 0, true);
	nn.setblob(b.begin(), b.size(), 0, stag);
}

bool load_graph(const char* node, ui::graph_model_t& out) {
	out = {};

	netnode nn(node);
	if (nn == BADNODE) return false;

	bytevec_t b;
	if (nn.getblob(&b, 0, stag) <= 0) return false;

	memory_deserializer_t d(b);
	if (d.unpack_db() != VERSION) return false;

	const uint32 nodes = d.unpack_dd();
	for (uint32 i = 0; i < nodes && !d.empty(); i++) {

		ui::graph_node_t n;
		n.ea = ea_t(d.unpack_ea64());
		n.live = d.unpack_db() != 0;
		d.unpack_str(&n.text);
		d.unpack_str(&n.note);
		d.unpack_str(&n.hint);
		n.bg = d.unpack_dd();
		n.frame = d.unpack_dd();
		out.nodes.push_back(std::move(n));
	}

	if (out.nodes.size() != nodes) return false;

	const uint32 edges = d.unpack_dd();
	for (uint32 i = 0; i < edges; i++) {
		ui::graph_edge_t e;
		e.src = int(d.unpack_dd());
		e.dst = int(d.unpack_dd());
		e.color = d.unpack_dd();
		e.width = int(d.unpack_dd());
		out.edges.push_back(e);
	}
	return true;
}

} // namespace rv
