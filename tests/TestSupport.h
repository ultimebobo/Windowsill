#pragma once
#include <functional>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace test
{
inline void Require(bool condition, const char* message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}
struct Case
{
    std::string_view name;
    std::function<void()> run;
};
inline int Run(std::initializer_list<Case> cases)
{
    for (const auto& scenario : cases)
    {
        try
        {
            scenario.run();
            std::cout << "PASS " << scenario.name << '\n';
        }
        catch (const std::exception& error)
        {
            std::cerr << "FAIL " << scenario.name << ": " << error.what() << '\n';
            return 1;
        }
    }
    return 0;
}
} // namespace test
