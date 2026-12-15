#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUv;
layout(location = 3) in vec4 inTangent;

layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition; // xyz = world pos, w = timeSeconds
    vec4 sunDirection;   // xyz = normalized dir to light, w = intensity
    vec4 sunColor;       // xyz = linear RGB, w = ambientStrength
} uScene;

layout(push_constant) uniform ObjectPush {
    mat4 model;
    mat4 normalMatrix;
} uObject;

layout(location = 0) out vec3 fragWorldPos;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec2 fragUv;
layout(location = 3) out vec4 fragTangent;

void main() {
    vec4 worldPos = uObject.model * vec4(inPosition, 1.0);
    gl_Position   = uScene.viewProj * worldPos;
    fragWorldPos  = worldPos.xyz;
    fragNormal    = mat3(uObject.normalMatrix) * inNormal;
    fragUv        = inUv;
    fragTangent   = vec4(mat3(uObject.model) * inTangent.xyz, inTangent.w);
}
