#pragma once

/**
 * @file model.hpp
 * @brief The class and factory infos as read from the binary.
 */
#include "decomp/fields.hpp"
#include <pro.h>

namespace rv::vst3 {

/**
 * @brief `kManyInstances`, the `cardinality` that classes use in practice
 */
constexpr uint32 MANY_INSTANCES = 0x7FFFFFFF;

/**
 * @brief A `PFactoryInfo` or `PClassInfo2` built by the factory function
 */
struct factory_struct_t : object_fields_t {
	const char* type = nullptr; /**< Which struct it is */

	/** The create function stored beside a copy of the class info, see
	 * link_entries() */
	ea_t create = BADADDR;
	ea_t create_site = BADADDR; /**< Where it is stored */
};

/**
 * @brief A `PClassInfo2` and the `registerClass` call that passes it
 */
struct class_rec_t {
	const factory_struct_t* s = nullptr;
	qstring name, category, cid;
	bool have_flags = false;
	uint64 flags = 0;

	ea_t call_ea = BADADDR;	 /**< The `registerClass` call */
	ea_t callee = BADADDR;	 /**< `registerClass` itself */
	ea_t create = BADADDR;	 /**< The create function */
	ea_t found_in = BADADDR; /**< The function that writes the class info */
};

/**
 * @brief Reads the string field @p f of @p s from the address it was set to
 *
 * @return false if the field is missing or not a string
 */
bool str_field(const factory_struct_t& s, const char* f, qstring& out);

/**
 * @brief Reads the number field @p f of @p s, with the bits set by `|=` added
 *
 * @return false if the field is missing or not a number
 */
bool num_field(const factory_struct_t& s, const char* f, uint64& out);

} // namespace rv::vst3
