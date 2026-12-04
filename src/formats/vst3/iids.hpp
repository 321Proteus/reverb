#pragma once

/**
 * @file iids.hpp
 * @brief The VST3 interface ids of `iids.inc`.
 */
#include <pro.h>

namespace rv::vst3 {

/**
 * @brief An interface id: its name and the four longs of its `INLINE_UID`
 */
struct iid_t {
	const char* name;
	uint32 l[4];
};

/**
 * @brief The interface ids that queryInterface is matched against, from
 * `iids.inc`
 */
inline constexpr iid_t KNOWN_IIDS[] = {
#define RV_IID(n, l1, l2, l3, l4) { #n, { l1, l2, l3, l4 } },
#include "iids.inc"
#undef RV_IID
};

/**
 * @brief Names the interface ids of `iids.inc` found in data
 * (`vst3_iid_IComponent`), so the `queryInterface` compares read by name
 *
 * Constants that have a name already, or sit inside another item, are left
 * alone. They are typed `TUID` when the type is loaded.
 */
void name_iids();

} // namespace rv::vst3
