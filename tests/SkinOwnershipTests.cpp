// Exercise the production ownership graph against detached and invalid weak bone links.
#include "TestSupport.h"
#include "geometry/OwnedNodeGraph.h"
#include "core/IncrementalTask.h"
#include "core/DeferredReleaseQueue.h"
#include <memory>
#include <span>
#include <cstdint>

namespace
{
using test::Require;
struct Node
{
    std::vector<std::shared_ptr<Node>> children;
};
using Pointer = std::shared_ptr<Node>;
using Graph = ws::OwnedNodeGraph<Pointer>;

// Supply the same owning-edge view used by the engine adapter.
std::span<const Pointer> Children(Node& node)
{
    return node.children;
}

// Never dereference addresses from a stale or unrelated skin bone array.
void CheckWeakBoneResolution()
{
    const auto root = std::make_shared<Node>();
    const auto bone = std::make_shared<Node>();
    const auto unrelated = std::make_shared<Node>();
    root->children = {bone, {}, bone};
    Graph graph;
    Require(graph.Capture(root, Children, 2), "shared/null child links exhausted the hierarchy budget");
    Require(graph.Resolve(root.get()) == root && graph.Resolve(bone.get()) == bone,
            "reachable skin nodes were not retained");
    Require(!graph.Resolve(unrelated.get()) && !graph.Resolve(nullptr),
            "an external weak bone address was promoted to ownership");
    for (const auto address : {std::uintptr_t{0xC}, std::uintptr_t{0x3F0B12A53E19DEF0}, ~std::uintptr_t{0}})
    {
        Require(!graph.Resolve(reinterpret_cast<Node*>(address)),
                "an invalid weak bone address was dereferenced or retained");
    }
}

// Model the production handoff to deferred owners before sampling first suspends.
ws::IncrementalTask SampleRetainedBone(Pointer root, Node* weakBone, ws::DeferredReleaseQueue& retirement,
                                       bool& sampled)
{
    ws::DeferredContainer<std::vector<Pointer>> owners(&retirement);
    Node* resolved = nullptr;
    {
        Graph graph;
        if (!graph.Capture(root, Children, 512))
        {
            co_return;
        }
        resolved = graph.Resolve(weakBone).get();
        graph.RetainIn(owners.Get());
    }
    root.reset();
    co_await ws::IncrementalTask::Pause{};
    if (resolved)
    {
        sampled = resolved->children.empty();
    }
}

// Preserve the skeleton when the engine detaches it during a cooperative pause.
void CheckDetachedSkeleton()
{
    auto root = std::make_shared<Node>();
    auto bone = std::make_shared<Node>();
    root->children.push_back(bone);
    const std::weak_ptr<Node> observedRoot = root, observedBone = bone;
    ws::DeferredReleaseQueue retirement;
    bool sampled = false;
    auto task = SampleRetainedBone(root, bone.get(), retirement, sampled);
    Require(task.Resume(), "bone capture did not suspend");
    root->children.clear();
    root.reset();
    bone.reset();
    Require(!observedRoot.expired() && !observedBone.expired(),
            "detaching the skeleton invalidated suspended capture inputs");
    while (task.Resume())
    {
    }
    Require(sampled, "the retained bone could not be sampled after detachment");
    task = {};
    while (retirement.ReleaseOne())
    {
    }
    Require(observedRoot.expired() && observedBone.expired(), "completed skin capture leaked its skeleton");
}

// Cancel a paused capture through the same game-thread retirement path as other inputs.
void CheckCancellation()
{
    auto root = std::make_shared<Node>();
    auto bone = std::make_shared<Node>();
    root->children.push_back(bone);
    const std::weak_ptr<Node> observedBone = bone;
    ws::DeferredReleaseQueue retirement;
    bool sampled = false;
    auto task = SampleRetainedBone(root, bone.get(), retirement, sampled);
    Require(task.Resume(), "cancellation fixture did not suspend");
    root->children.clear();
    root.reset();
    bone.reset();
    task = {};
    Require(!sampled && !observedBone.expired() && !retirement.Empty(),
            "cancellation sampled stale inputs or bypassed deferred release");
    while (retirement.ReleaseOne())
    {
    }
    Require(observedBone.expired(), "cancelled skin capture leaked a bone owner");
}

// Rebinding the live skin must not promote replacement links into a previously captured hierarchy.
void CheckReboundSkeleton()
{
    auto root = std::make_shared<Node>();
    auto original = std::make_shared<Node>();
    auto replacement = std::make_shared<Node>();
    root->children = {original};
    Graph graph;
    Require(graph.Capture(root, Children, 512), "rebind fixture did not capture its skeleton");
    root->children = {replacement};
    Require(graph.Resolve(original.get()) == original && !graph.Resolve(replacement.get()),
            "live rebinding replaced the retained skeleton with unprepared bone links");
    Require(graph.Capture(root, Children, 512) && graph.Resolve(replacement.get()) == replacement &&
                !graph.Resolve(original.get()),
            "a later capture failed to adopt the new live hierarchy");
}

// Reject overlarge hierarchies and tolerate repeated/cyclic owning links without unbounded traversal.
void CheckTraversalLimits()
{
    auto root = std::make_shared<Node>();
    auto bone = std::make_shared<Node>();
    root->children = {bone};
    bone->children = {root};
    Graph graph;
    Require(graph.Capture(root, Children, 2), "a repeated hierarchy link did not terminate");
    Require(!graph.Capture(root, Children, 1) && !graph.Resolve(root.get()),
            "an overlarge hierarchy left partially trusted bone links");
    Require(!graph.Capture({}, Children, 512) && !graph.Capture(root, Children, 0),
            "an empty hierarchy or exhausted budget was accepted");
    bone->children.clear();
}
} // namespace

// Run ownership regressions without engine allocations or a running game.
int main()
{
    return test::Run({{"weak bone resolution", CheckWeakBoneResolution},
                      {"detached skeleton sampling", CheckDetachedSkeleton},
                      {"cancelled skeleton retirement", CheckCancellation},
                      {"rebound skeleton ownership", CheckReboundSkeleton},
                      {"bounded hierarchy traversal", CheckTraversalLimits}});
}
