// Check engine object layouts before reading fields from a derived class.
#pragma once
#include <RE/RTTI.h>
#include <typeinfo>

namespace ws
{
// Resolve Skyrim's RTTI first. CommonLib's C++ classes have different qualified names.
template <class Target, class Source> const Target* CheckedEngineCast(const Source* object)
{
    if (!object)
    {
        return nullptr;
    }
    try
    {
        if (const auto* engineObject = skyrim_cast<const Target*>(object))
        {
            return engineObject;
        }
        // A plugin can supply a subclass with RTTI based on CommonLib's declarations.
        return dynamic_cast<const Target*>(object);
    }
    catch (const std::bad_typeid&)
    {
        return nullptr;
    }
}
} // namespace ws
