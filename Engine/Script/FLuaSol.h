#pragma once
// Include this wrapper whenever using sol2 so all modules use the same ABI and
// the vendored Lua library retains C linkage.
#ifndef SOL_ALL_SAFETIES_ON
#define SOL_ALL_SAFETIES_ON 1
#elif SOL_ALL_SAFETIES_ON != 1
#error SOL_ALL_SAFETIES_ON must be enabled
#endif
#ifndef SOL_USING_CXX_LUA
#define SOL_USING_CXX_LUA 0
#elif SOL_USING_CXX_LUA != 0
#error SOL_USING_CXX_LUA must be disabled
#endif
#ifndef SOL_PRINT_ERRORS
#define SOL_PRINT_ERRORS 0
#elif SOL_PRINT_ERRORS != 0
#error SOL_PRINT_ERRORS must be disabled
#endif
#include "LuaInclude.h"
// GCC 15 diagnoses an unused upstream sol2 optional<T&> template body while
// parsing the released single header. Keep the compatibility suppression
// scoped to that third-party header.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 15
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtemplate-body"
#endif
#include <sol/sol.hpp>
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 15
#pragma GCC diagnostic pop
#endif
