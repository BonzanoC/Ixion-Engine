#pragma once

#include "ixion/core/MathTypes.h"
#include "ixion/core/Transform.h"
#include "ixion/core/Types.h"

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#endif
#include <entt/entt.hpp>
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif

namespace ixion {

using Entity = entt::entity;
inline constexpr Entity kNullEntity = entt::null;

struct TagComponent {
    static constexpr usize kMaxNameLength = 64;
    char name[kMaxNameLength]{};

    void SetName(const char* newName) noexcept;
};

struct TransformComponent {
    Transform local{};
    Mat4      worldMatrix{1.0f};
    bool      dirty = true;
};

struct RelationshipComponent {
    Entity parent      = kNullEntity;
    Entity firstChild  = kNullEntity;
    Entity prevSibling = kNullEntity;
    Entity nextSibling = kNullEntity;
    u32    childCount  = 0;
};

class Scene {
public:
    Scene() = default;

    Entity CreateEntity(const char* name = "Entity") noexcept;
    void   DestroyEntity(Entity entity) noexcept;
    bool   IsValid(Entity entity) const noexcept;
    usize  GetEntityCount() const noexcept;

    bool   SetParent(Entity child, Entity newParent) noexcept;
    void   DetachFromParent(Entity child) noexcept;
    bool   IsDescendantOf(Entity candidate, Entity ancestor) const noexcept;

    void   MarkTransformDirty(Entity entity) noexcept;
    void   UpdateWorldTransforms() noexcept;

    entt::registry&       GetRegistry() noexcept { return m_registry; }
    const entt::registry& GetRegistry() const noexcept { return m_registry; }

private:
    void DestroySubtree(Entity entity) noexcept;
    void UpdateSubtreeTransforms(Entity entity, const Mat4& parentWorld, bool parentDirty) noexcept;

    entt::registry m_registry{};
};

} // namespace ixion