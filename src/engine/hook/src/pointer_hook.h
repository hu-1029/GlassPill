#pragma once

#include "transaction.h"

namespace gp::engine::hook::detail
{
bool IsExecutable(const void* address) noexcept;
bool IsWritableSlot(void** slot) noexcept;
HRESULT PrepareEntry(Entry& entry, const HookSpec& spec);
HRESULT PrepareEntry(Entry& entry, const HookDefinition& spec);
HRESULT StagePointer(Entry& entry, Operation operation) noexcept;
HRESULT ExchangePointer(Entry& entry, Operation operation) noexcept;
void RollbackPointer(Entry& entry, Operation operation) noexcept;
} // namespace gp::engine::hook::detail
