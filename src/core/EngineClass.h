// Check engine object layouts before reading fields from a derived class.
#pragma once
#include <typeinfo>

namespace ws
{
// Use runtime inheritance to accept compatible subclasses and handle objects without C++ RTTI.
template <class Target, class Source> const Target* CheckedEngineCast(const Source* object)
{
    try
    {
        return dynamic_cast<const Target*>(object);
    }
    catch (const std::bad_typeid&)
    {
        return nullptr;
    }
}
} // namespace ws
