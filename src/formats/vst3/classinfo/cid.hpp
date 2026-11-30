#pragma once

/**
 * @file cid.hpp
 * @brief Class ids: TUID bytes from `INLINE_UID` longs and `FUID` builders.
 */
#include "model.hpp"
#include "decomp/call.hpp"
#include "decomp/stores.hpp"
#include <pro.h>
#include <vector>

namespace rv::vst3 {

/**
 * @brief Builds the 16 TUID bytes from the four longs of `INLINE_UID`
 *
 * Every long is written big-endian. With `COM_COMPATIBLE` (Windows) the first
 * long and the two halves of the second are little-endian, like a GUID.
 *
 * @param l   The four longs
 * @param com Windows (`COM_COMPATIBLE`) layout
 * @param out Receives the bytes
 */
void tuid_from_longs(const uint32 (&l)[4], bool com, uchar (&out)[16]);

/**
 * @brief A NUM store of @p size raw bytes at @p at
 */
store_t raw_store(loc_t at, const uchar* raw, int size, ea_t ea);

/**
 * @brief Whether the call arguments @p a rebuild an `FUID`: `f(&tmp, l1, l2,
 * l3, l4)`
 *
 * @param l Receives the four longs
 */
bool match_uid_builder(const std::vector<call_arg_t>& a, uint32 (&l)[4]);

/**
 * @brief The 16 bytes of the class id in the global at @p ea
 *
 * A global the file leaves empty (`.bss`) is looked up in the static
 * initializer that fills it.
 *
 * @param com Windows (`COM_COMPATIBLE`) TUID layout
 */
bool global_tuid(ea_t ea, bool com, uchar (&out)[16]);

/**
 * @brief The class id of @p s as 32 hex digits, empty if it is not constant
 */
qstring cid_hex(const factory_struct_t& s);

} // namespace rv::vst3
