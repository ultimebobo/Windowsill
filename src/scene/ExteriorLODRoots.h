// Enumerate the engine's independent exterior LOD branches without assuming shared scene parents.
#pragma once
#include <array>
#include <algorithm>
#include <vector>

namespace ws
{
// Keep terrain, distant objects, and tree impostors even when none is a child of the local scene root.
template <class Node, std::size_t Count>
std::vector<Node*> ExteriorLODRoots(const std::array<Node*, Count>& sources)
{
    std::vector<Node*> roots;
    for (auto* root : sources)
    {
        if (root && std::find(roots.begin(), roots.end(), root) == roots.end())
        {
            roots.push_back(root);
        }
    }
    return roots;
}
} // namespace ws
