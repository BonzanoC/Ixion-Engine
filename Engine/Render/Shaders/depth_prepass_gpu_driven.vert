#version 460

layout(location = 0) in vec3 inPosition;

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

void main() {
    GpuVisibleDrawData draw = uVisibleDraws.draws[gl_InstanceIndex];
    GpuCullInstance    inst = uInstances.instances[draw.instanceIndex];

    vec4 worldPos = inst.model * vec4(inPosition, 1.0);
    gl_Position   = uScene.viewProj * worldPos;
}
