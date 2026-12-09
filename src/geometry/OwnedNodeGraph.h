// Resolve weak scene links only through nodes reached by owning child links.
#pragma once
#include <unordered_map>
#include <vector>
#include <cstddef>
#include <utility>

namespace ws
{
template <class Pointer> class OwnedNodeGraph
{
  public:
    using Node = typename Pointer::element_type;

    // Retain a bounded hierarchy without dereferencing any external weak links.
    template <class Children> bool Capture(Pointer root, Children children, std::size_t limit)
    {
        nodes.clear();
        if (!root || !limit)
        {
            return false;
        }
        nodes.emplace(root.get(), root);
        std::vector<Pointer> pending{root};
        while (!pending.empty())
        {
            auto node = std::move(pending.back());
            pending.pop_back();
            for (const auto& child : children(*node))
            {
                if (!child || nodes.contains(child.get()))
                {
                    continue;
                }
                if (nodes.size() == limit)
                {
                    nodes.clear();
                    return false;
                }
                nodes.emplace(child.get(), child);
                pending.push_back(child);
            }
        }
        return true;
    }

    // Compare the weak address with owned addresses before acquiring its owner.
    Pointer Resolve(Node* address) const
    {
        const auto found = nodes.find(address);
        return found == nodes.end() ? Pointer{} : found->second;
    }

    // Keep every captured ancestor alive while cooperative sampling is suspended.
    void RetainIn(std::vector<Pointer>& owners) const
    {
        for (const auto& [address, node] : nodes)
        {
            owners.push_back(node);
        }
    }

  private:
    std::unordered_map<Node*, Pointer> nodes;
};
} // namespace ws
