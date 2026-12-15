#pragma once

#include "ixion/rhi/RhiTypes.h"
#include <utility>
#include <vector>

namespace ixion::rhi::detail {

template <typename TEntry, typename THandle>
class HandlePool {
public:
    template <typename... Args>
    THandle Emplace(Args&&... args) noexcept {
        u32 slotIndex = 0;
        if (!m_freeIndices.empty()) {
            slotIndex = m_freeIndices.back();
            m_freeIndices.pop_back();
        } else {
            slotIndex = static_cast<u32>(m_slots.size());
            m_slots.emplace_back();
        }

        Slot& slot = m_slots[slotIndex];
        slot.entry    = TEntry(std::forward<Args>(args)...);
        slot.occupied = true;
        ++m_liveCount;

        return THandle{slotIndex, slot.generation};
    }

    TEntry* Get(THandle handle) noexcept {
        if (!handle.IsValid() || handle.index >= m_slots.size()) {
            return nullptr;
        }
        Slot& slot = m_slots[handle.index];
        if (!slot.occupied || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot.entry;
    }

    const TEntry* Get(THandle handle) const noexcept {
        if (!handle.IsValid() || handle.index >= m_slots.size()) {
            return nullptr;
        }
        const Slot& slot = m_slots[handle.index];
        if (!slot.occupied || slot.generation != handle.generation) {
            return nullptr;
        }
        return &slot.entry;
    }

    bool Remove(THandle handle, TEntry* outRemoved = nullptr) noexcept {
        if (!handle.IsValid() || handle.index >= m_slots.size()) {
            return false;
        }
        Slot& slot = m_slots[handle.index];
        if (!slot.occupied || slot.generation != handle.generation) {
            return false;
        }

        if (outRemoved != nullptr) {
            *outRemoved = std::move(slot.entry);
        } else {
            slot.entry = TEntry{};
        }

        slot.occupied = false;
        ++slot.generation;
        if (slot.generation == 0U) {
            slot.generation = 1U;
        }

        m_freeIndices.push_back(handle.index);
        if (m_liveCount > 0) {
            --m_liveCount;
        }
        return true;
    }

    u32 GetLiveCount() const noexcept { return m_liveCount; }

    template <typename Func>
    void ForEachLive(Func&& fn) noexcept {
        for (auto& slot : m_slots) {
            if (slot.occupied) {
                fn(slot.entry);
            }
        }
    }

    void Clear() noexcept {
        m_slots.clear();
        m_freeIndices.clear();
        m_liveCount = 0;
    }

private:
    struct Slot {
        TEntry entry{};
        u32    generation = 1U;
        bool   occupied   = false;
    };

    std::vector<Slot> m_slots{};
    std::vector<u32>  m_freeIndices{};
    u32               m_liveCount = 0;
};

} // namespace ixion::rhi::detail