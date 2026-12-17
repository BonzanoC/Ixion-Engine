#version 450

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(push_constant) uniform ImGuiPushConstants {
    vec2 scale;
    vec2 translate;
} uPush;

layout(location = 0) out vec2 fragUv;
layout(location = 1) out vec4 fragColor;

void main() {
    fragUv      = inUv;
    fragColor   = inColor;
    gl_Position = vec4(inPos * uPush.scale + uPush.translate, 0.0, 1.0);
}
