#version 460

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;

struct GpuCullInstance {
    mat4 model;
    mat4 normalMatrix;
    vec4 worldBoundsSphere;
    uint meshIndex;
    uint materialId;
    uint flags;
    uint prevLod;
};

struct GpuVisibleDrawData {
    uint instanceIndex;
    uint materialId;
    uint lodLevel;
    uint meshletId;
};

layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 sunDirection;
    vec4 sunColor;
} uScene;

layout(set = 0, binding = 5, std430) readonly buffer GpuCullInstanceBuffer {
    GpuCullInstance instances[];
} uInstances;

layout(set = 0, binding = 6, std430) readonly buffer VisibleDrawDataBuffer {
    GpuVisibleDrawData draws[];
} uVisibleDraws;

layout(location = 0) out vec3      fragWorldPos;
layout(location = 1) out vec3      fragNormal;
layout(location = 2) out vec2      fragUv;
layout(location = 3) out vec4      fragTangent;
layout(location = 4) out float     fragViewDepth;
layout(location = 5) flat out uint fragMaterialId;
layout(location = 6) flat out uint fragLodLevel;
layout(location = 7) flat out uint fragMeshletId;

void main() {
    GpuVisibleDrawData draw = uVisibleDraws.draws[gl_InstanceIndex];
    GpuCullInstance    inst = uInstances.instances[draw.instanceIndex];

    vec4 worldPos = inst.model * vec4(inPosition, 1.0);
    vec4 viewPos  = uScene.view * worldPos;
    gl_Position   = uScene.viewProj * worldPos;

    fragWorldPos   = worldPos.xyz;
    fragNormal     = mat3(inst.normalMatrix) * inNormal;
    fragUv         = inUv;
    fragTangent    = vec4(mat3(inst.model) * inTangent.xyz, inTangent.w);
    fragViewDepth  = -viewPos.z;
    fragMaterialId = draw.materialId;
    fragLodLevel   = draw.lodLevel;
    fragMeshletId  = draw.meshletId;
}
