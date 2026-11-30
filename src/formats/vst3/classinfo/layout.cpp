/**
 * @file layout.cpp
 * @brief The layouts of the class and factory infos, see layout.hpp.
 */
#include "layout.hpp"
#include "db/type_name.hpp"
#include <iterator>

namespace rv::vst3 {

namespace {

/**
 * @brief `PFactoryInfo` members that are resolved
 */
constexpr const char* FACTORY_INFO_MEMBERS[] = { "vendor", "url", "email",
	"flags" };

/**
 * @brief `PClassInfo2` members that are resolved
 */
constexpr const char* CLASS_INFO_MEMBERS[] = { "cid", "cardinality", "category",
	"name", "classFlags", "subCategories", "vendor", "version", "sdkVersion" };

/**
 * @brief The category strings, which are fixed SDK constants
 */
constexpr const char* KNOWN_CATEGORIES[] = {
	"Audio Module Class",
	"Component Controller Class",
	"Plugin Compatibility Class",
	"Test Class",
};

} // namespace

bool class_info_layout(layout_t& out) {
	return load_layout(
		vst3_type("PClassInfo2").c_str(), CLASS_INFO_MEMBERS, out);
}

bool factory_info_layout(layout_t& out) {
	return load_layout(
		vst3_type("PFactoryInfo").c_str(), FACTORY_INFO_MEMBERS, out);
}

std::vector<const char*> known_categories() {
	return { std::begin(KNOWN_CATEGORIES), std::end(KNOWN_CATEGORIES) };
}

bool is_known_category(const qstring& s) {
	for (const char* k : KNOWN_CATEGORIES)
		if (s == k) return true;
	return false;
}

} // namespace rv::vst3
