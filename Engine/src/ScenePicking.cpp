#include "ixion/engine/ScenePicking.h"

#include "ixion/engine/Light.h"
#include "ixion/engine/MeshComponent.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace ixion {

Ray ComputeViewportPickRay(const Camera& camera, f32 normalizedX, f32 normalizedY) noexcept {
    // Vulkan projection applies Y-flip (proj[1][1] < 0), so:
    //   normalizedY == 0.0 (top)    -> ndcY == -1.0 -> unprojects toward +camera.GetUp()
    //   normalizedY == 1.0 (bottom) -> ndcY == +1.0 -> unprojects toward -camera.GetUp()
    const f32 ndcX = 2.0f * normalizedX - 1.0f;
    const f32 ndcY = 2.0f * normalizedY - 1.0f;

    const Mat4 viewProj    = camera.GetViewProjectionMatrix();
    const Mat4 invViewProj = glm::inverse(viewProj);

    Vec4 nearClip = invViewProj * Vec4(ndcX, ndcY, 0.0f, 1.0f);
    Vec4 farClip  = invViewProj * Vec4(ndcX, ndcY, 1.0f, 1.0f);

    if (std::abs(nearClip.w) > 1e-6f) {
        nearClip /= nearClip.w;
    }
    if (std::abs(farClip.w) > 1e-6f) {
        farClip /= farClip.w;
    }

    const Vec3 nearWorld(nearClip.x, nearClip.y, nearClip.z);
    const Vec3 farWorld(farClip.x, farClip.y, farClip.z);

    const Vec3 delta = farWorld - nearWorld;
    const f32  len   = glm::length(delta);

    Ray ray{};
    ray.origin    = (camera.GetProjection() == CameraProjection::Perspective)
                        ? camera.GetPosition()
                        : nearWorld;
    ray.direction = (len > 1e-6f) ? (delta / len) : camera.GetForward();
    return ray;
}

bool IntersectRayAABB(const Ray& ray, const AABB& box, f32& outDistance) noexcept {
    if (!box.IsValid()) {
        return false;
    }

    f32 tMin = 0.0f;
    f32 tMax = std::numeric_limits<f32>::max();

    for (i32 axis = 0; axis < 3; ++axis) {
        const f32 origin = ray.origin[axis];
        const f32 dir    = ray.direction[axis];
        const f32 bMin   = box.min[axis];
        const f32 bMax   = box.max[axis];

        if (std::abs(dir) < 1e-8f) {
            if (origin < bMin || origin > bMax) {
                return false;
            }
            continue;
        }

        const f32 invD = 1.0f / dir;
        f32 t0 = (bMin - origin) * invD;
        f32 t1 = (bMax - origin) * invD;
        if (t0 > t1) {
            std::swap(t0, t1);
        }

        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);
        if (tMax < tMin) {
            return false;
        }
    }

    outDistance = tMin;
    return true;
}

RayPickResult PickEntityByRay(const Scene& scene,
                              const Ray& worldRay,
                              f32 proxyHalfExtent) noexcept {
    RayPickResult best{};

    const f32 rayLen = glm::length(worldRay.direction);
    if (rayLen <= 1e-6f) {
        return best;
    }
    const Ray normRay{worldRay.origin, worldRay.direction / rayLen};

    f32 bestDistance = std::numeric_limits<f32>::max();
    const f32 safeProxyHalf = std::max(proxyHalfExtent, 0.01f);

    const auto& reg  = scene.GetRegistry();
    const auto  view = reg.view<TransformComponent>();

    for (const Entity entity : view) {
        const auto& tr = view.get<TransformComponent>(entity);

        if (const auto* mesh = reg.try_get<MeshComponent>(entity)) {
            if (!mesh->visible || !mesh->localBounds.IsValid()) {
                continue;
            }

            const f32 det = glm::determinant(tr.worldMatrix);
            if (std::abs(det) <= 1e-8f) {
                continue;
            }

            const Mat4 invWorld    = glm::inverse(tr.worldMatrix);
            const Vec4 localOrg4   = invWorld * Vec4(normRay.origin, 1.0f);
            const Vec4 localDir4   = invWorld * Vec4(normRay.direction, 0.0f);
            const Vec3 localDirRaw = Vec3(localDir4.x, localDir4.y, localDir4.z);
            const f32  localDirLen = glm::length(localDirRaw);
            if (localDirLen <= 1e-8f) {
                continue;
            }

            const Ray localRay{
                Vec3(localOrg4.x, localOrg4.y, localOrg4.z),
                localDirRaw / localDirLen
            };

            f32 localDist = 0.0f;
            if (IntersectRayAABB(localRay, mesh->localBounds, localDist)) {
                const Vec3 localHit  = localRay.origin + localRay.direction * localDist;
                const Vec4 worldHit4 = tr.worldMatrix * Vec4(localHit, 1.0f);
                const Vec3 worldHit(worldHit4.x, worldHit4.y, worldHit4.z);
                const f32  worldDist = glm::dot(worldHit - normRay.origin, normRay.direction);
                if (worldDist >= 0.0f && worldDist < bestDistance) {
                    bestDistance  = worldDist;
                    best.entity   = entity;
                    best.distance = worldDist;
                    best.hit      = true;
                }
            }
            continue;
        }

        if (reg.all_of<LightComponent>(entity) || reg.all_of<CameraComponent>(entity)) {
            const Vec3 worldPos(tr.worldMatrix[3].x, tr.worldMatrix[3].y, tr.worldMatrix[3].z);
            AABB proxyBox{};
            proxyBox.min = worldPos - Vec3(safeProxyHalf);
            proxyBox.max = worldPos + Vec3(safeProxyHalf);

            f32 dist = 0.0f;
            if (IntersectRayAABB(normRay, proxyBox, dist) && dist >= 0.0f && dist < bestDistance) {
                bestDistance  = dist;
                best.entity   = entity;
                best.distance = dist;
                best.hit      = true;
            }
        }
    }

    return best;
}

bool ResolvePrimarySceneCamera(const Scene& scene,
                               f32 aspectRatio,
                               Camera& outCamera,
                               Entity* outCameraEntity) noexcept {
    if (outCameraEntity != nullptr) {
        *outCameraEntity = kNullEntity;
    }

    const auto& reg  = scene.GetRegistry();
    const auto  view = reg.view<TransformComponent, CameraComponent>();

    for (const Entity entity : view) {
        if (!scene.IsValid(entity)) {
            continue;
        }
        const auto& camComp = view.get<CameraComponent>(entity);
        if (!camComp.isPrimary) {
            continue;
        }

        const auto& tr = view.get<TransformComponent>(entity);
        const Vec3 worldPos(tr.worldMatrix[3].x, tr.worldMatrix[3].y, tr.worldMatrix[3].z);

        // Local -Z axis transformed to world space is the glTF/Ixion camera forward direction.
        Vec3 forward(-tr.worldMatrix[2].x, -tr.worldMatrix[2].y, -tr.worldMatrix[2].z);
        const f32 fwdLen = glm::length(forward);
        if (fwdLen > 1e-6f) {
            forward /= fwdLen;
        } else {
            forward = Vec3(0.0f, 0.0f, -1.0f);
        }

        outCamera.SetPosition(worldPos);
        outCamera.LookAt(worldPos + forward);

        const f32 safeAspect = (aspectRatio > 1e-4f) ? aspectRatio : camComp.camera.GetAspectRatio();
        const f32 fovY       = camComp.camera.GetFovYRadians();
        const f32 orthoSize  = camComp.camera.GetOrthoSize();
        const f32 nearPlane  = camComp.camera.GetNearPlane();
        const f32 farPlane   = camComp.camera.GetFarPlane();

        if (camComp.camera.GetProjection() == CameraProjection::Perspective) {
            (void)outCamera.SetOrthographic(orthoSize, safeAspect, nearPlane, farPlane);
            (void)outCamera.SetPerspective(fovY, safeAspect, nearPlane, farPlane);
        } else {
            (void)outCamera.SetPerspective(fovY, safeAspect, nearPlane, farPlane);
            (void)outCamera.SetOrthographic(orthoSize, safeAspect, nearPlane, farPlane);
        }

        if (outCameraEntity != nullptr) {
            *outCameraEntity = entity;
        }
        return true;
    }

    return false;
}

} // namespace ixion
