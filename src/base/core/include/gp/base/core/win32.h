#pragma once

// GlassPill 唯一的 <windows.h> 引入入口。
// 目标平台宏通常由 CMake（GpCompilerOptions.cmake）统一定义；
// 此处补充兜底防重定义保护，并固定 <windows.h> 与 <winternl.h> 的包含顺序。

#ifndef UNICODE
#define UNICODE
#endif

#ifndef _UNICODE
#define _UNICODE
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifndef STRICT
#define STRICT
#endif

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A00000C
#endif

// <winternl.h> 依赖 <windows.h> 提前声明的基础类型，必须严格保持包含顺序
// clang-format off
#include <windows.h>
#include <winternl.h>
// clang-format on
