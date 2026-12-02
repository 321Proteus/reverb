#pragma once

/**
 * @file library.hpp
 * @brief How library functions (imports, runtime and compiler helpers) move
 * audio taint, since their bodies are not walked.
 */
#include <pro.h>

namespace rv::taint {

/** @brief What a library function does with its arguments */
enum class lib_kind_t {
	NONE,	/**< Unknown: tainted arguments are only logged */
	IGNORE, /**< Moves no audio (memset, free, ...) */
	COPY,	/**< Copies memory from lib_model_t::src to lib_model_t::dst */
	MATH,	/**< Returns a function of its sample arguments */
};

/** @brief The model of one library function */
struct lib_model_t {
	lib_kind_t kind = lib_kind_t::NONE;
	int dst = -1; /**< COPY: destination argument */
	int src = -1; /**< COPY: source argument */
};

/**
 * @brief The library function name without import, thunk and decoration
 * prefixes: `__imp_memcpy`, `j_memcpy` and `_memcpy` are all `memcpy`
 */
qstring lib_base_name(const char* name);

/**
 * @brief Looks up the model of a library function by name
 *
 * @param name Function or helper name, decorated or not
 * @return The model; kind NONE if the function is not known
 */
lib_model_t lib_model(const char* name);

/**
 * @brief Whether @p ea is library code whose body is not walked: an import,
 * a FUNC_LIB function or a thunk to one of them
 */
bool is_library(ea_t ea);

} // namespace rv::taint
