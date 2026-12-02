/**
 * @file library.cpp
 * @brief Taint models of library functions, see library.hpp.
 */
#include "library.hpp"
#include "db/segments.hpp"
#include "decomp/analysis.hpp"
#include <cstring>
#include <funcs.hpp>

namespace rv::taint {

qstring lib_base_name(const char* name) {
	qstring n = name != nullptr ? name : "";

	for (const char* p : { "__imp_", "j_", "__imp__" })
		if (n.starts_with(p)) n.remove(0, strlen(p));
	while (n.starts_with("_") && n.length() > 1)
		n.remove(0, 1);

	// stdcall / fastcall decoration: memcpy@12
	const size_t at = n.find('@');
	if (at != qstring::npos && at > 0) n.resize(at);
	return n;
}

/** @brief A named COPY model */
struct copy_model_t {
	const char* name;
	int dst, src;
};

// clang-format off
static const copy_model_t kCopies[] = {
	{ "memcpy",           0, 1 },
	{ "memmove",          0, 1 },
	{ "qmemcpy",          0, 1 }, // Hex-Rays helper for an inlined copy
	{ "intel_fast_memcpy", 0, 1 },
	{ "memcpy_chk",       0, 1 },
	{ "memmove_chk",      0, 1 },
	{ "memcpy_s",         0, 2 }, // (dst, dstsize, src, count)
	{ "memmove_s",        0, 2 },
	{ "bcopy",            1, 0 },
};

static const char* const kIgnored[] = {
	"memset", "bzero", "memset_chk", "free", "operator delete",
	"operator delete[]", "intel_fast_memset",
	"memchr", "wmemchr", "memcmp", "wmemcmp", "strlen", "wcslen", "strchr",
	"wcschr", "strcmp", "wcscmp",
};

// return value derived from the sample arguments
static const char* const kMath[] = {
	"sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh",
	"tanh", "exp", "exp2", "expm1", "log", "log2", "log10", "log1p", "pow",
	"sqrt", "cbrt", "fabs", "floor", "ceil", "round", "trunc", "fmod",
	"lrint", "lround", "rint", "nearbyint", "hypot", "fmin", "fmax", "fma",
	"copysign", "frexp", "ldexp", "modf",
};
// clang-format on

/**
 * @brief Whether @p n is math function @p base, or its float / long double
 * variant (`sinf`, `sinl`)
 */
static bool math_name(const qstring& n, const char* base) {
	const size_t bl = strlen(base);
	if (strncmp(n.c_str(), base, bl) != 0) return false;
	const char* rest = n.c_str() + bl;
	return *rest == '\0' || ((*rest == 'f' || *rest == 'l') && rest[1] == '\0');
}

lib_model_t lib_model(const char* name) {
	const qstring n = lib_base_name(name);
	lib_model_t m;

	for (const copy_model_t& c : kCopies)
		if (n == c.name) {
			m.kind = lib_kind_t::COPY;
			m.dst = c.dst;
			m.src = c.src;
			return m;
		}

	for (const char* i : kIgnored)
		if (n == i) {
			m.kind = lib_kind_t::IGNORE;
			return m;
		}

	for (const char* f : kMath)
		if (math_name(n, f)) {
			m.kind = lib_kind_t::MATH;
			return m;
		}

	// std::sin, std::tanh, ...
	if (n.starts_with("std::")) {
		const lib_model_t s = lib_model(n.c_str() + 5);
		if (s.kind == lib_kind_t::MATH) return s;
	}
	return m;
}

bool is_library(ea_t ea) {
	if (ea == BADADDR) return false;
	if (in_extern_seg(ea) || !is_code_addr(ea)) return true; // imports, IAT

	const ea_t t = resolve_thunk(ea);
	if (t != ea && (in_extern_seg(t) || !is_code_addr(t))) return true;

	func_t* f = get_func(t);
	if (f == nullptr) return false;

	// a stub jumping through an import pointer, which resolve_thunk does not
	// follow: Mach-O __stubs (jmp [__la_symbol_ptr]), ELF .plt
	if ((f->flags & FUNC_THUNK) != 0) {
		ea_t fptr = BADADDR;
		const ea_t to = calc_thunk_func_target(f, &fptr);
		if (to != BADADDR ? in_extern_seg(to) || !is_code_addr(to)
						  : fptr != BADADDR)
			return true;
	}
	return (f->flags & FUNC_LIB) != 0;
}

} // namespace rv::taint
