#pragma once

#include "ixion/core/AABB.h"
#include "ixion/core/Types.h"

namespace ixion {

struct MeshComponent {
    u32  meshAssetId     = 0; // 0 == unassigned
    u32  materialAssetId = 0; // 0 == default material
    AABB localBounds{};
    bool visible         = true;
};

static_assert(sizeof(MeshComponent) == 36 && alignof(MeshComponent) == 4, "Unexpected MeshComponent ABI layout");

} // namespace ixion
