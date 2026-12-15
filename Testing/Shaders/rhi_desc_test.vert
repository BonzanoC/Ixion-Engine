#version 450

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;

layout(set = 0, binding = 0) uniform UBO {
    mat4 mvp;
} ubo;

layout(push_constant) uniform Push {
    vec4 offsetAndScale;
} pc;

layout(location = 0) out vec2 fragUv;

void main() {
    vec2 p = inPos * pc.offsetAndScale.zw + pc.offsetAndScale.xy;
    gl_Position = ubo.mvp * vec4(p, 0.0, 1.0);
    fragUv = inUv;
}
