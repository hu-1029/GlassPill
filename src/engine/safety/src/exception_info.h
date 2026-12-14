#pragma once

#include <gp/base/core/win32.h>

#include <cstdint>

namespace gp::engine::safety::detail
{
struct ExceptionInfo
{
    DWORD code;
    uintptr_t address;
};

inline ExceptionInfo CopyException(const EXCEPTION_RECORD& record) noexcept
{
    return {record.ExceptionCode, reinterpret_cast<uintptr_t>(record.ExceptionAddress)};
}

void NotifyException(ExceptionInfo info) noexcept;
} // namespace gp::engine::safety::detail
