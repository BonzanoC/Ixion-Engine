#version 450

layout(location = 0) in vec3 inPosition;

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
    mat4 normalMatrix;
} uObject;

void main() {
    vec4 worldPos = uObject.model * vec4(inPosition, 1.0);
    gl_Position   = uScene.viewProj * worldPos;
}
