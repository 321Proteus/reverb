/**
 * @file tree.cpp
 * @brief Tree serialization into a netnode blob, see tree.hpp.
 */
#include "tree.hpp"
#include <netnode.hpp>

namespace rv {

/** @brief Blob format version; other versions are ignored on load */
static constexpr uchar VERSION = 1;

/** @brief Flag bits of a node */
enum : uchar { F_LIVE = 1, F_TITLE = 2, F_OPEN = 4 };

void store_tree(const char* node, const std::vector<ui::tree_node_t>& nodes) {
	bytevec_t b;
	b.pack_db(VERSION);
	b.pack_dd(uint32(nodes.size()));

	for (const ui::tree_node_t& n : nodes) {
		b.pack_dd(uint32(n.parent + 1)); // 0 for a root
		b.pack_ea64(n.ea);
		b.pack_db(uchar((n.live ? F_LIVE : 0) | (n.title ? F_TITLE : 0) |
						(n.open ? F_OPEN : 0)));
		b.pack_str(n.text);
		b.pack_str(n.note);
	}

	netnode nn(node, 0, true);
	nn.setblob(b.begin(), b.size(), 0, stag);
}

bool load_tree(const char* node, std::vector<ui::tree_node_t>& out) {
	out.clear();

	netnode nn(node);
	if (nn == BADNODE) return false;

	bytevec_t b;
	if (nn.getblob(&b, 0, stag) <= 0) return false;

	memory_deserializer_t d(b);
	if (d.unpack_db() != VERSION) return false;

	const uint32 count = d.unpack_dd();
	for (uint32 i = 0; i < count && !d.empty(); i++) {
		ui::tree_node_t n;
		n.parent = int(d.unpack_dd()) - 1;
		n.ea = ea_t(d.unpack_ea64());
		const uchar f = d.unpack_db();
		n.live = (f & F_LIVE) != 0;
		n.title = (f & F_TITLE) != 0;
		n.open = (f & F_OPEN) != 0;
		d.unpack_str(&n.text);
		d.unpack_str(&n.note);
		out.push_back(std::move(n));
	}
	return out.size() == count;
}

} // namespace rv
