#pragma once
#include "core/PCH.h"

namespace ws
{
inline bool Check(HRESULT result, const char* operation)
{
    if (SUCCEEDED(result))
    {
        return true;
    }
    spdlog::error("{} failed: {:08X}", operation, static_cast<unsigned>(result));
    return false;
}
} // namespace ws
