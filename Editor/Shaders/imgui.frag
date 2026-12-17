#version 450

layout(set = 0, binding = 0) uniform sampler2D uTexture;

layout(location = 0) in vec2 fragUv;
layout(location = 1) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

vec3 SrgbToLinear(vec3 c) {
    vec3 clamped = max(c, vec3(0.0));
    vec3 low     = clamped / 12.92;
    vec3 high    = pow((clamped + vec3(0.055)) / 1.055, vec3(2.4));
    return mix(low, high, step(vec3(0.04045), clamped));
}

void main() {
    vec4 linearVertColor = vec4(SrgbToLinear(fragColor.rgb), fragColor.a);
    vec4 sampled         = texture(uTexture, fragUv);
    outColor             = linearVertColor * sampled;
}
