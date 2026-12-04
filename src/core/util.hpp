
#include <string>

/**
 * @file util.hpp
 * @brief cool utils for the program
 */
namespace rv {

/**
 * @brief Create a lowercase version of the input string
 */
inline std::string lower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(),
		[](unsigned char c) { return (char)std::tolower(c); });
	return s;
}

inline std::string lower(const char* s) { return lower(std::string(s)); }

} // namespace rv
