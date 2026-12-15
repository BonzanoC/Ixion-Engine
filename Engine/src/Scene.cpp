#include "ixion/engine/Scene.h"

namespace ixion {

void TagComponent::SetName(const char* newName) noexcept {
    if (newName == nullptr) {
        name[0] = '\0';
        return;
    }

    usize i = 0;
    while (i + 1 < kMaxNameLength && newName[i] != '\0') {
        name[i] = newName[i];
        ++i;
    }
    name[i] = '\0';
}

Entity Scene::CreateEntity(const char* name) noexcept {
    const Entity entity = m_registry.create();

    auto& tag = m_registry.emplace<TagComponent>(entity);
    tag.SetName(name != nullptr ? name : "Entity");

    m_registry.emplace<TransformComponent>(entity);
    m_registry.emplace<RelationshipComponent>(entity);
    return entity;
}

void Scene::DestroyEntity(Entity entity) noexcept {
    if (!IsValid(entity)) {
        return;
    }

    DetachFromParent(entity);
    DestroySubtree(entity);
}

void Scene::DestroySubtree(Entity entity) noexcept {
    if (!IsValid(entity)) {
        return;
    }

    if (const auto* rel = m_registry.try_get<RelationshipComponent>(entity)) {
        Entity child = rel->firstChild;
        while (child != kNullEntity) {
            Entity next = kNullEntity;
            if (const auto* childRel = m_registry.try_get<RelationshipComponent>(child)) {
                next = childRel->nextSibling;
            }
            DestroySubtree(child);
            child = next;
        }
    }

    m_registry.destroy(entity);
}

bool Scene::IsValid(Entity entity) const noexcept {
    return entity != kNullEntity && m_registry.valid(entity);
}

usize Scene::GetEntityCount() const noexcept {
    const auto* storage = m_registry.storage<TagComponent>();
    return storage != nullptr ? static_cast<usize>(storage->size()) : 0;
}

bool Scene::IsDescendantOf(Entity candidate, Entity ancestor) const noexcept {
    if (!IsValid(candidate) || !IsValid(ancestor)) {
        return false;
    }

    Entity current = candidate;
    while (current != kNullEntity && m_registry.valid(current)) {
        const auto* rel = m_registry.try_get<RelationshipComponent>(current);
        if (rel == nullptr) {
            break;
        }
        if (rel->parent == ancestor) {
            return true;
        }
        current = rel->parent;
    }

    return false;
}

void Scene::DetachFromParent(Entity child) noexcept {
    if (!IsValid(child)) {
        return;
    }

    auto* childRel = m_registry.try_get<RelationshipComponent>(child);
    if (childRel == nullptr || childRel->parent == kNullEntity) {
        return;
    }

    const Entity oldParent = childRel->parent;
    if (m_registry.valid(oldParent)) {
        auto& parentRel = m_registry.get<RelationshipComponent>(oldParent);

        if (childRel->prevSibling != kNullEntity) {
            m_registry.get<RelationshipComponent>(childRel->prevSibling).nextSibling = childRel->nextSibling;
        } else {
            parentRel.firstChild = childRel->nextSibling;
        }

        if (childRel->nextSibling != kNullEntity) {
            m_registry.get<RelationshipComponent>(childRel->nextSibling).prevSibling = childRel->prevSibling;
        }

        if (parentRel.childCount > 0) {
            --parentRel.childCount;
        }
    }

    childRel->parent      = kNullEntity;
    childRel->prevSibling = kNullEntity;
    childRel->nextSibling = kNullEntity;
    MarkTransformDirty(child);
}

bool Scene::SetParent(Entity child, Entity newParent) noexcept {
    if (!IsValid(child)) {
        return false;
    }

    if (newParent == kNullEntity) {
        DetachFromParent(child);
        return true;
    }

    if (!IsValid(newParent) || child == newParent || IsDescendantOf(newParent, child)) {
        return false;
    }

    auto& childRel = m_registry.get<RelationshipComponent>(child);
    if (childRel.parent == newParent) {
        return true;
    }

    DetachFromParent(child);

    auto& parentRel = m_registry.get<RelationshipComponent>(newParent);
    childRel.parent      = newParent;
    childRel.prevSibling = kNullEntity;
    childRel.nextSibling = parentRel.firstChild;

    if (parentRel.firstChild != kNullEntity) {
        m_registry.get<RelationshipComponent>(parentRel.firstChild).prevSibling = child;
    }

    parentRel.firstChild = child;
    ++parentRel.childCount;

    MarkTransformDirty(child);
    return true;
}

void Scene::MarkTransformDirty(Entity entity) noexcept {
    if (!IsValid(entity)) {
        return;
    }
    if (auto* tr = m_registry.try_get<TransformComponent>(entity)) {
        tr->dirty = true;
    }
}

void Scene::UpdateWorldTransforms() noexcept {
    auto view = m_registry.view<TransformComponent, RelationshipComponent>();
    for (const Entity entity : view) {
        const auto& rel = view.get<RelationshipComponent>(entity);
        if (rel.parent == kNullEntity) {
            UpdateSubtreeTransforms(entity, Mat4(1.0f), false);
        }
    }
}

void Scene::UpdateSubtreeTransforms(Entity entity, const Mat4& parentWorld, bool parentDirty) noexcept {
    auto& tr = m_registry.get<TransformComponent>(entity);
    const bool needsUpdate = parentDirty || tr.dirty;
    if (needsUpdate) {
        tr.worldMatrix = parentWorld * tr.local.ToMatrix();
        tr.dirty       = false;
    }

    const Mat4 currentWorld = tr.worldMatrix;
    const auto& rel = m_registry.get<RelationshipComponent>(entity);
    Entity child = rel.firstChild;
    while (child != kNullEntity) {
        UpdateSubtreeTransforms(child, currentWorld, needsUpdate);
        child = m_registry.get<RelationshipComponent>(child).nextSibling;
    }
}

} // namespace ixion