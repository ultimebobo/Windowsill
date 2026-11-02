#pragma once
#include <algorithm>
#include <cctype>
#include <string>

namespace ws
{
inline std::string NormalizeAssetPath(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return c == '\\' ? '/' : static_cast<char>(std::tolower(c)); });
    return s;
}
} // namespace ws
