#include <ixion/render/TransientResourcePool.h>

#include <ixion/core/Log.h>

namespace ixion {

TransientResourcePool::TransientResourcePool(IRhiDevice& device, u32 evictionFrameThreshold) noexcept
    : m_device(device)
    , m_evictionFrameThreshold(evictionFrameThreshold > 0U ? evictionFrameThreshold : 1U)
{
    m_textures.reserve(32U);
    m_buffers.reserve(32U);
}

TransientResourcePool::~TransientResourcePool() {
    Shutdown();
}

bool TransientResourcePool::IntervalsOverlap(const std::array<PassInterval, kRgMaxPasses>& intervals,
                                             u32 count,
                                             u32 firstPass,
                                             u32 lastPass) noexcept {
    for (u32 i = 0U; i < count; ++i) {
        const PassInterval& existing = intervals[i];
        const bool disjoint = (lastPass < existing.firstPass) || (firstPass > existing.lastPass);
        if (!disjoint) {
            return true;
        }
    }
    return false;
}

void TransientResourcePool::BeginFrame() noexcept {
    ++m_frameCounter;

    // Evict textures that remained idle for >= m_evictionFrameThreshold full frames.
    usize texIdx = 0U;
    while (texIdx < m_textures.size()) {
        TextureEntry& entry = m_textures[texIdx];
        if (entry.usedThisFrame) {
            entry.framesIdle = 0U;
        } else {
            ++entry.framesIdle;
            if (entry.framesIdle >= m_evictionFrameThreshold) {
                if (entry.handle.IsValid()) {
                    m_device.DestroyTexture(entry.handle);
                }
                if (texIdx + 1U < m_textures.size()) {
                    m_textures[texIdx] = m_textures.back();
                }
                m_textures.pop_back();
                continue;
            }
        }
        entry.intervalCount = 0U;
        entry.usedThisFrame = false;
        ++texIdx;
    }

    // Evict buffers that remained idle for >= m_evictionFrameThreshold full frames.
    usize bufIdx = 0U;
    while (bufIdx < m_buffers.size()) {
        BufferEntry& entry = m_buffers[bufIdx];
        if (entry.usedThisFrame) {
            entry.framesIdle = 0U;
        } else {
            ++entry.framesIdle;
            if (entry.framesIdle >= m_evictionFrameThreshold) {
                if (entry.handle.IsValid()) {
                    m_device.DestroyBuffer(entry.handle);
                }
                if (bufIdx + 1U < m_buffers.size()) {
                    m_buffers[bufIdx] = m_buffers.back();
                }
                m_buffers.pop_back();
                continue;
            }
        }
        entry.intervalCount = 0U;
        entry.usedThisFrame = false;
        ++bufIdx;
    }
}

RhiTextureHandle TransientResourcePool::AcquireTexture(const RhiTextureDesc& desc,
                                                       u32 firstPass,
                                                       u32 lastPass,
                                                       bool* outAliased) noexcept {
    if (outAliased != nullptr) {
        *outAliased = false;
    }
    if (desc.width == 0U || desc.height == 0U || desc.mipLevels == 0U ||
        desc.arrayLayers == 0U || desc.format == RhiFormat::Unknown ||
        desc.usage == RhiTextureUsage::None || firstPass > lastPass) {
        return {};
    }

    const TextureKey key{
        desc.width,
        desc.height,
        desc.mipLevels,
        desc.arrayLayers,
        desc.type,
        desc.format,
        desc.usage
    };

    for (TextureEntry& entry : m_textures) {
        if (!(entry.key == key)) {
            continue;
        }
        if (entry.intervalCount >= kRgMaxPasses) {
            continue;
        }
        if (IntervalsOverlap(entry.intervals, entry.intervalCount, firstPass, lastPass)) {
            continue;
        }

        const bool aliasedIntraFrame = (entry.intervalCount > 0U);
        entry.intervals[entry.intervalCount++] = PassInterval{firstPass, lastPass};
        entry.usedThisFrame = true;
        entry.framesIdle    = 0U;

        if (outAliased != nullptr) {
            *outAliased = aliasedIntraFrame;
        }
        return entry.handle;
    }

    const RhiTextureHandle handle = m_device.CreateTexture(desc);
    if (!handle.IsValid()) {
        IX_LOG_ERROR("RenderGraph",
                     "TransientResourcePool failed to create texture (%ux%u, mips=%u, layers=%u).",
                     desc.width, desc.height, desc.mipLevels, desc.arrayLayers);
        return {};
    }

    TextureEntry newEntry{};
    newEntry.key           = key;
    newEntry.handle        = handle;
    newEntry.intervals[0]  = PassInterval{firstPass, lastPass};
    newEntry.intervalCount = 1U;
    newEntry.framesIdle    = 0U;
    newEntry.usedThisFrame = true;
    m_textures.push_back(newEntry);

    return handle;
}

RhiBufferHandle TransientResourcePool::AcquireBuffer(const RhiBufferDesc& desc,
                                                     u32 firstPass,
                                                     u32 lastPass,
                                                     bool* outAliased) noexcept {
    if (outAliased != nullptr) {
        *outAliased = false;
    }
    if (desc.sizeBytes == 0U || desc.usage == RhiBufferUsage::None || firstPass > lastPass) {
        return {};
    }

    const BufferKey key{
        desc.sizeBytes,
        desc.usage,
        desc.memoryUsage
    };

    for (BufferEntry& entry : m_buffers) {
        if (!(entry.key == key)) {
            continue;
        }
        if (entry.intervalCount >= kRgMaxPasses) {
            continue;
        }
        if (IntervalsOverlap(entry.intervals, entry.intervalCount, firstPass, lastPass)) {
            continue;
        }

        const bool aliasedIntraFrame = (entry.intervalCount > 0U);
        entry.intervals[entry.intervalCount++] = PassInterval{firstPass, lastPass};
        entry.usedThisFrame = true;
        entry.framesIdle    = 0U;

        if (outAliased != nullptr) {
            *outAliased = aliasedIntraFrame;
        }
        return entry.handle;
    }

    const RhiBufferHandle handle = m_device.CreateBuffer(desc);
    if (!handle.IsValid()) {
        IX_LOG_ERROR("RenderGraph",
                     "TransientResourcePool failed to create buffer (size=%llu bytes).",
                     static_cast<unsigned long long>(desc.sizeBytes));
        return {};
    }

    BufferEntry newEntry{};
    newEntry.key           = key;
    newEntry.handle        = handle;
    newEntry.intervals[0]  = PassInterval{firstPass, lastPass};
    newEntry.intervalCount = 1U;
    newEntry.framesIdle    = 0U;
    newEntry.usedThisFrame = true;
    m_buffers.push_back(newEntry);

    return handle;
}

void TransientResourcePool::PurgeUnused() noexcept {
    usize texIdx = 0U;
    while (texIdx < m_textures.size()) {
        if (!m_textures[texIdx].usedThisFrame) {
            if (m_textures[texIdx].handle.IsValid()) {
                m_device.DestroyTexture(m_textures[texIdx].handle);
            }
            if (texIdx + 1U < m_textures.size()) {
                m_textures[texIdx] = m_textures.back();
            }
            m_textures.pop_back();
        } else {
            ++texIdx;
        }
    }

    usize bufIdx = 0U;
    while (bufIdx < m_buffers.size()) {
        if (!m_buffers[bufIdx].usedThisFrame) {
            if (m_buffers[bufIdx].handle.IsValid()) {
                m_device.DestroyBuffer(m_buffers[bufIdx].handle);
            }
            if (bufIdx + 1U < m_buffers.size()) {
                m_buffers[bufIdx] = m_buffers.back();
            }
            m_buffers.pop_back();
        } else {
            ++bufIdx;
        }
    }
}

void TransientResourcePool::Shutdown() noexcept {
    for (TextureEntry& entry : m_textures) {
        if (entry.handle.IsValid()) {
            m_device.DestroyTexture(entry.handle);
            entry.handle = {};
        }
    }
    m_textures.clear();

    for (BufferEntry& entry : m_buffers) {
        if (entry.handle.IsValid()) {
            m_device.DestroyBuffer(entry.handle);
            entry.handle = {};
        }
    }
    m_buffers.clear();
}

u32 TransientResourcePool::GetLiveTextureCount() const noexcept {
    return static_cast<u32>(m_textures.size());
}

u32 TransientResourcePool::GetLiveBufferCount() const noexcept {
    return static_cast<u32>(m_buffers.size());
}

} // namespace ixion
