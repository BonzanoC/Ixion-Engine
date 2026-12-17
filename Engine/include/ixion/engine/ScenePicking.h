#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/MathTypes.h"
#include "ixion/core/Types.h"
#include "ixion/engine/Camera.h"
#include "ixion/engine/Scene.h"

namespace ixion {

struct Ray {
    Vec3 origin{0.0f, 0.0f, 0.0f};
    Vec3 direction{0.0f, 0.0f, -1.0f};
};

struct RayPickResult {
    Entity entity   = kNullEntity;
    f32    distance = 0.0f;
    bool   hit      = false;
};

// Converts normalized viewport coordinates (u, v) in [0, 1] x [0, 1] with origin top-left
// (ImGui/screen convention) into a world-space pick ray matching Vulkan projection conventions.
Ray ComputeViewportPickRay(const Camera& camera, f32 normalizedX, f32 normalizedY) noexcept;

// Slabs ray-AABB intersection with zero-division guard and origin-inside-box support.
bool IntersectRayAABB(const Ray& ray, const AABB& box, f32& outDistance) noexcept;

// CPU ray-picking against visible MeshComponent localBounds (exact OBB via inverse(worldMatrix))
// plus proxy boxes for LightComponent / CameraComponent entities without a MeshComponent.
RayPickResult PickEntityByRay(const Scene& scene,
                              const Ray& worldRay,
                              f32 proxyHalfExtent = 0.35f) noexcept;

// Resolves the first valid entity with CameraComponent where isPrimary == true into outCamera.
bool ResolvePrimarySceneCamera(const Scene& scene,
                               f32 aspectRatio,
                               Camera& outCamera,
                               Entity* outCameraEntity = nullptr) noexcept;

} // namespace ixion
