// Normalize asset paths for lookups across the game's path spellings.
#pragma once
#include <algorithm>
#include <cctype>
#include <string>

namespace ws
{
// Convert runtime Data-relative mesh and texture paths to their authored form.
inline std::string NormalizeAssetPath(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return c == '\\' ? '/' : static_cast<char>(std::tolower(c)); });
    if (s.starts_with("data/textures/") || s.starts_with("data/meshes/"))
    {
        s.erase(0, 5);
    }
    return s;
}
} // namespace ws
