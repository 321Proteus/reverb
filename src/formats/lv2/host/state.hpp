#pragma once
/**
 * @file state.hpp
 * @brief An LV2 plugin's state blob - the control input values and properties
 * stored through state:interface
 *
 * URIDs are only valid in one run of the host, so keys and types are kept as
 * URIs. The numbers are in the machine's byte order
 */
#include "abi.hpp"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rv::lv2 {

class Features;

struct State {
	struct Property {
		std::string key;  ///< URI
		std::string type; ///< URI
		uint32_t flags = 0;
		std::vector<uint8_t> value;
	};

	/// Control input symbol -> value
	std::vector<std::pair<std::string, float>> ports;
	std::vector<Property> props;

	void encode(std::vector<uint8_t>* out) const;

	/// False if @p in isn't a blob of encode()
	bool decode(const std::vector<uint8_t>& in);

	/// Replaces props with what @p iface saves of @p instance, logged
	bool save(const abi::LV2_State_Interface* iface, abi::LV2_Handle instance,
		Features& features);

	/// Gives props to @p iface for @p instance, logged. Not while run()
	bool restore(const abi::LV2_State_Interface* iface,
		abi::LV2_Handle instance, Features& features) const;
};

} // namespace rv::lv2
