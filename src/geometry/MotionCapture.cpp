// Sample live NIF transform and path interpolators into numeric playback tracks.
#include "geometry/MotionCapture.h"
#include "geometry/OwnedNodeGraph.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneTraversal.h"
#include <RE/N/NiAVObjectPalette.h>
#include <RE/N/NiBillboardNode.h>
#include <RE/N/NiControllerManager.h>
#include <RE/N/NiControllerSequence.h>
#include <RE/N/NiInterpController.h>

namespace RE
{
// Output ABI of NiInterpolator::Update1. CommonLib declares the type.
class NiQuatTransform
{
  public:
    NiPoint3 translate;
    NiQuaternion rotate;
    float scale;
};
static_assert(offsetof(NiQuatTransform, rotate) == 0x0C && offsetof(NiQuatTransform, scale) == 0x1C &&
              sizeof(NiQuatTransform) == 0x20);
} // namespace RE

namespace ws
{
// Release only capture-time caches; retained draws keep their numeric animation tracks.
IncrementalTask MotionCapture::ReleaseInputs()
{
    auto& tracks = retainedTracks.Get();
    auto& trackOwners = retainedOwners.Get();
    while (!tracks.empty())
    {
        co_await IncrementalTask::Pause{};
        tracks.erase(tracks.begin());
    }
    while (!trackOwners.empty())
    {
        co_await IncrementalTask::Pause{};
        trackOwners.pop_back();
    }
}
namespace
{
constexpr unsigned missingNode = ~0u;
constexpr unsigned maxNodeDepth = 80;

struct SourceTrack
{
    RE::NiInterpolator* interpolator{};
    unsigned cycle{};
    float begin{}, end{}, phase{}, unwrappedTime{}, frequency{};
};

// Accept self-contained NIF tracks that can be evaluated with no live target.
bool CanSample(RE::NiInterpolator& interpolator)
{
    const auto* type = interpolator.GetRTTI();
    if (!type || !interpolator.IsTransformValueSupported())
    {
        return false;
    }
    const std::string_view name = type->GetName();
    return name == "NiTransformInterpolator" || name == "NiPathInterpolator" ||
           name == "NiBSplineTransformInterpolator" || name == "NiBSplineCompTransformInterpolator";
}

// Read the strongest playing transform sequence bound to the given node.
SourceTrack SequenceTrack(RE::NiControllerManager& manager, RE::NiAVObject& node)
{
    if (node.name.empty() || manager.activeSequences.size() > 64)
    {
        return {};
    }
    auto name = node.name;
    auto* resolved = manager.objectPalette ? manager.objectPalette->GetAVObject(name) : nullptr;
    if (resolved && resolved != &node)
    {
        return {};
    }
    const RE::NiControllerSequence* selected = nullptr;
    RE::NiInterpolator* source = nullptr;
    for (const auto* sequence : manager.activeSequences)
    {
        if (!sequence || sequence->Inactive() || !std::isfinite(sequence->seqWeight) ||
            (selected && sequence->seqWeight <= selected->seqWeight))
        {
            continue;
        }
        const auto count =
            std::min({sequence->interpArray.size(), sequence->idTagArray.size(), std::size_t{4096}});
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& id = sequence->idTagArray[i];
            auto* interp = sequence->interpArray[i].interpolator.get();
            if (id.avObjectName == name && id.propertyType.empty() && interp && CanSample(*interp))
            {
                selected = sequence;
                source = interp;
                break;
            }
        }
    }
    if (!selected)
    {
        return {};
    }
    return {source,
            selected->cycleType.underlying(),
            selected->beginKeyTime,
            selected->endKeyTime,
            selected->lastScaledTime,
            selected->weightedLastTime,
            selected->frequency};
}

// Find a manager on this node or an ancestor, with a direct controller as fallback.
SourceTrack FindSource(RE::NiAVObject& node)
{
    SourceTrack direct;
    unsigned depth = 0;
    for (auto* parent = &node; parent && depth++ <= maxNodeDepth; parent = parent->parent)
    {
        unsigned visited = 0;
        for (auto* controller = parent->GetControllers(); controller && visited++ < 32;
             controller = controller->GetNext())
        {
            using Flag = RE::NiTimeController::Flag;
            if (auto* manager = controller->AsNiControllerManager())
            {
                const auto source = SequenceTrack(*manager, node);
                if (source.interpolator)
                {
                    return source;
                }
            }
            if (parent != &node || direct.interpolator || !controller->flags.any(Flag::kActive) ||
                controller->flags.any(Flag::kManagerControlled) || !controller->IsTransformController())
            {
                continue;
            }
            auto* interp = netimmerse_cast<RE::NiInterpController*>(controller);
            auto* source =
                interp && interp->GetInterpolatorCount() == 1 ? interp->GetInterpolator() : nullptr;
            if (source && CanSample(*source))
            {
                const auto cycle = (controller->flags.underlying() >> 1) & 3u;
                const float frequency = controller->flags.any(Flag::kPlayBackwards) ? -controller->frequency
                                                                                    : controller->frequency;
                direct = {source,
                          cycle,
                          controller->loKeyTime,
                          controller->hiKeyTime,
                          controller->scaledTime,
                          controller->weightedLastTime,
                          frequency};
            }
        }
    }
    return direct;
}

// Check a sampled channel for the engine's invalid-value sentinel.
bool ValidComponent(float value)
{
    return std::isfinite(value) && std::abs(value) < 1e20f;
}

// Sample a private interpolator clone, using the node's captured pose for absent channels.
IncrementalTask SampleTrack(std::shared_ptr<const TransformTrack>& result, SourceTrack source,
                            RE::NiPointer<RE::NiAVObject> node, double captureDelay)
{
    if (!source.interpolator || source.cycle > 2 || !std::isfinite(source.begin) ||
        !std::isfinite(source.end) || source.end <= source.begin || source.end - source.begin > 3600 ||
        !std::isfinite(source.frequency))
    {
        co_return;
    }
    profiling::Scope cloning(profiling::Phase::AnimationClone);
    RE::NiPointer<RE::NiObject> copy{source.interpolator->Clone()};
    cloning.Finish();
    auto* sampler = netimmerse_cast<RE::NiInterpolator*>(copy.get());
    if (!sampler || sampler == source.interpolator)
    {
        co_return;
    }
    auto track = std::make_shared<TransformTrack>();
    track->captureDelay = captureDelay;
    track->begin = source.begin;
    track->end = source.end;
    track->cycle = source.cycle;
    track->phase =
        std::isfinite(source.phase) ? std::clamp(source.phase, source.begin, source.end) : source.begin;
    track->frequency = source.frequency;
    const float duration = track->end - track->begin;
    if (track->cycle == 1 && std::isfinite(source.unwrappedTime) &&
        std::remainder(source.unwrappedTime - track->begin, 2 * duration) < 0)
    {
        track->phase = track->end + (track->end - track->phase);
    }
    const auto capturedLocal = node->local;
    const RE::NiQuaternion capturedRotation(capturedLocal.rotate);
    const auto steps = static_cast<unsigned>(std::clamp(std::ceil(duration * 60), 16.f, 2048.f));
    track->samples.reserve(steps + 1);
    for (unsigned i = 0; i <= steps; ++i)
    {
        co_await IncrementalTask::Pause{};
        constexpr float invalid = -std::numeric_limits<float>::max();
        RE::NiQuatTransform value{{invalid, invalid, invalid}, {invalid, invalid, invalid, invalid}, invalid};
        bool sampled = false;
        {
            profiling::Scope sampling(profiling::Phase::AnimationSample);
            sampled = sampler->Update1(std::lerp(track->begin, track->end, static_cast<float>(i) / steps),
                                       nullptr, value);
        }
        if (!sampled)
        {
            co_return;
        }
        const auto position = ValidComponent(value.translate.x) && ValidComponent(value.translate.y) &&
                                      ValidComponent(value.translate.z)
                                  ? value.translate
                                  : capturedLocal.translate;
        auto rotation = value.rotate;
        const float norm = rotation.Dot(rotation);
        if (!std::isfinite(norm) || norm < 1e-10f || norm > 4)
        {
            rotation = capturedRotation;
        }
        const float scale = ValidComponent(value.scale) ? value.scale : capturedLocal.scale;
        track->samples.push_back(
            {ToVector(position), {rotation.w, rotation.x, rotation.y, rotation.z}, scale});
    }
    result = std::move(track);
}
} // namespace

// Reuse tracks where multiple shapes or bone partitions depend on the same node.
std::shared_ptr<const TransformTrack> MotionCapture::TrackFor(RE::NiAVObject& node)
{
    auto& tracks = retainedTracks.Get();
    auto& trackOwners = retainedOwners.Get();
    const auto [found, inserted] = tracks.try_emplace(&node);
    if (inserted)
    {
        trackOwners.emplace_back(&node);
        auto sample = SampleTrack(found->second, FindSource(node), RE::NiPointer<RE::NiAVObject>{&node},
                                  origin ? AnimationTime() - *origin : 0);
        while (sample.Resume())
        {
        }
    }
    return found->second;
}

// Sample a node once per capture, retaining its ancestry while its private sampler yields.
IncrementalTask MotionCapture::PrepareNode(RE::NiPointer<RE::NiAVObject> node, unsigned depth)
{
    auto& tracks = retainedTracks.Get();
    auto& trackOwners = retainedOwners.Get();
    if (!node || depth > maxNodeDepth || tracks.contains(node.get()))
    {
        co_return;
    }
    co_await IncrementalTask::Pause{};
    if (node->parent)
    {
        co_await PrepareNode(RE::NiPointer<RE::NiAVObject>{node->parent}, depth + 1);
    }
    const auto [found, inserted] = tracks.try_emplace(node.get());
    if (inserted)
    {
        trackOwners.push_back(node);
        co_await SampleTrack(found->second, FindSource(*node), node, origin ? AnimationTime() - *origin : 0);
    }
}
// Resolve weak bone links through an owned hierarchy before any sampling can yield.
IncrementalTask MotionCapture::Prepare(RE::BSGeometry& geometry)
{
    auto skin = geometry.GetGeometryRuntimeData().skinInstance;
    auto partitions = skin ? skin->skinPartition : nullptr;
    std::unordered_set<RE::NiAVObject*> bones;
    if (skin && skin->skinData && skin->bones && partitions && partitions->numPartitions <= 64 &&
        partitions->numPartitions <= partitions->partitions.size())
    {
        // rootParent is also weak. Accept it only when it is a live geometry ancestor.
        RE::NiAVObject* root = &geometry;
        unsigned depth = 0;
        while (root && root != skin->rootParent && depth++ <= maxNodeDepth)
        {
            root = root->parent;
        }
        OwnedNodeGraph<RE::NiPointer<RE::NiAVObject>> hierarchy;
        if (root && root == skin->rootParent && depth <= maxNodeDepth &&
            hierarchy.Capture(RE::NiPointer<RE::NiAVObject>{root},
                              [](RE::NiAVObject& object) -> std::span<const RE::NiPointer<RE::NiAVObject>>
                              {
                                  if (auto* node = object.AsNode())
                                  {
                                      auto& children = node->GetChildren();
                                      return {children.begin(), children.capacity()};
                                  }
                                  return {};
                              },
                              maxMotionNodes))
        {
            for (unsigned index = 0; index < partitions->numPartitions; ++index)
            {
                const auto& partition = partitions->partitions[index];
                if (!partition.bones || partition.numBones > maxSkinBones)
                {
                    continue;
                }
                for (unsigned indexInPalette = 0; indexInPalette < partition.numBones; ++indexInPalette)
                {
                    const auto bone = partition.bones[indexInPalette];
                    if (bone < skin->skinData->GetBoneCount())
                    {
                        if (auto node = hierarchy.Resolve(skin->bones[bone]))
                        {
                            bones.insert(node.get());
                        }
                    }
                }
            }
            hierarchy.RetainIn(retainedOwners.Get());
        }
    }
    co_await PrepareNode(RE::NiPointer<RE::NiAVObject>{&geometry});
    for (auto* bone : bones)
    {
        co_await PrepareNode(RE::NiPointer<RE::NiAVObject>{bone});
    }
}
// Store a topologically ordered hierarchy and preserve supported billboard modes.
unsigned MotionCapture::AddNode(RE::NiAVObject& node, ObjectMotion& motion,
                                std::unordered_map<RE::NiAVObject*, unsigned>& indices, unsigned depth)
{
    if (depth > maxNodeDepth)
    {
        return missingNode;
    }
    if (const auto found = indices.find(&node); found != indices.end())
    {
        return found->second;
    }
    if (motion.nodes.size() >= maxMotionNodes)
    {
        return missingNode;
    }
    unsigned parent = missingNode;
    if (node.parent)
    {
        parent = AddNode(*node.parent, motion, indices, depth + 1);
        if (parent == missingNode)
        {
            return missingNode;
        }
    }
    auto local = ToMatrix(node.local);
    auto track = TrackFor(node);
    if (!node.parent && !track)
    {
        local = ToMatrix(node.world);
    }
    const auto* billboard = netimmerse_cast<RE::NiBillboardNode*>(&node);
    const unsigned mode = billboard ? static_cast<unsigned>(billboard->GetMode()) : missingNode;
    if (billboard && !SupportedBillboard(mode))
    {
        return missingNode;
    }
    const unsigned index = static_cast<unsigned>(motion.nodes.size());
    motion.nodes.push_back({local, std::move(track), parent, mode});
    indices.emplace(&node, index);
    return index;
}

// Retain an animated rigid draw and derive its bounds in mesh-local coordinates.
bool MotionCapture::CaptureRigid(RE::NiAVObject& geometry, Draw& draw)
{
    unsigned depth = 0;
    auto* moving = &geometry;
    while (moving && depth++ <= maxNodeDepth && !TrackFor(*moving))
    {
        moving = moving->parent;
    }
    if (!moving || depth > maxNodeDepth + 1)
    {
        return false;
    }
    std::unordered_map<RE::NiAVObject*, unsigned> indices;
    auto motion = std::make_shared<ObjectMotion>();
    Mat4 inverse{};
    const float scale = std::abs(geometry.world.scale);
    if (!Inverse(draw.world, inverse) || scale < 1e-6f || AddNode(geometry, *motion, indices) == missingNode)
    {
        return false;
    }
    motion->localCenter = Transform(inverse, draw.center);
    motion->localRadius = draw.radius / scale;
    draw.motion = std::move(motion);
    return true;
}

// Copy a conventional NiSkinInstance partition into its own compact palette.
bool MotionCapture::CaptureSkin(RE::NiSkinInstance& skin, std::span<const std::uint16_t> palette, Draw& draw)
{
    const auto* data = skin.skinData.get();
    if (!data || !skin.bones || palette.empty() || palette.size() > maxSkinBones)
    {
        return false;
    }
    auto motion = std::make_shared<ObjectMotion>();
    std::unordered_map<RE::NiAVObject*, unsigned> indices;
    for (auto index : palette)
    {
        // A live skin can be rebound while Prepare is suspended. Never dereference a new weak link.
        if (index >= data->GetBoneCount() || !skin.bones[index] ||
            !retainedTracks.Get().contains(skin.bones[index]))
        {
            return false;
        }
        const auto node = AddNode(*skin.bones[index], *motion, indices);
        if (node == missingNode)
        {
            return false;
        }
        const auto& bound = data->GetBoneDataBound(index);
        if (!std::isfinite(bound.radius) || !ValidComponent(bound.center.x) ||
            !ValidComponent(bound.center.y) || !ValidComponent(bound.center.z))
        {
            return false;
        }
        motion->bones.push_back({ToMatrix(data->GetBoneDataSkinToBone(index)), node, ToVector(bound.center),
                                 std::max(0.f, bound.radius)});
    }
    draw.motion = std::move(motion);
    return true;
}
} // namespace ws
