#pragma once
#if defined(ENGINE_DLL_EXPORT)
#define ENGINE_API __declspec(dllexport)
#elif defined(ENGINE_DLL_IMPORT)
#define ENGINE_API __declspec(dllimport)
#else
#define ENGINE_API
#endif

using FModuleHandle = void*;
