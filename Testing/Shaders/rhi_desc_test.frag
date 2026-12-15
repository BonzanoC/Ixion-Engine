#version 450

layout(location = 0) in vec2 fragUv;

layout(set = 0, binding = 1) readonly buffer SSBO {
    vec4 tint;
} ssbo;

layout(set = 1, binding = 0) uniform sampler2D tex;

layout(push_constant) uniform Push {
    vec4 offsetAndScale;
} pc;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 sampled = texture(tex, fragUv);
    outColor = sampled * ssbo.tint * vec4(pc.offsetAndScale.zw, 1.0, 1.0);
}
