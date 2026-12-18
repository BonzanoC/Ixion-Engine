#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;

layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition;
    vec4 sunDirection;
    vec4 sunColor;
} uScene;

layout(push_constant) uniform ObjectPush {
    mat4 model;
    mat4 normalMatrix; // normalMatrix[3].xyz transports materialId, lodLevel, meshletId inside 128 B
} uObject;

layout(location = 0) out vec3      fragWorldPos;
layout(location = 1) out vec3      fragNormal;
layout(location = 2) out vec2      fragUv;
layout(location = 3) out vec4      fragTangent;
layout(location = 4) out float     fragViewDepth;
layout(location = 5) flat out uint fragMaterialId;
layout(location = 6) flat out uint fragLodLevel;
layout(location = 7) flat out uint fragMeshletId;

void main() {
    vec4 worldPos = uObject.model * vec4(inPosition, 1.0);
    vec4 viewPos  = uScene.view * worldPos;
    gl_Position   = uScene.viewProj * worldPos;

    fragWorldPos   = worldPos.xyz;
    fragNormal     = mat3(uObject.normalMatrix) * inNormal;
    fragUv         = inUv;
    fragTangent    = vec4(mat3(uObject.model) * inTangent.xyz, inTangent.w);
    fragViewDepth  = -viewPos.z;
    fragMaterialId = uint(max(uObject.normalMatrix[3][0], 0.0) + 0.5);
    fragLodLevel   = uint(max(uObject.normalMatrix[3][1], 0.0) + 0.5);
    fragMeshletId  = uint(max(uObject.normalMatrix[3][2], 0.0) + 0.5);
}
