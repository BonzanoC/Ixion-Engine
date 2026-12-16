#version 450

layout(location = 0) in vec2 fragUv;

layout(set = 0, binding = 0) uniform sampler2D uHdrColor;
layout(set = 0, binding = 1) uniform sampler2D uBloomTex;

layout(set = 0, binding = 2, std140) uniform PostProcessUBO {
    float exposure;
    float bloomIntensity;
    uint  bloomEnabled;
    uint  tonemapOperator;
    float bloomThreshold;
    float bloomSoftKnee;
    float bloomFilterRadius;
    uint  padding;
} uPost;

layout(location = 0) out vec4 outColor;

const uint TONEMAP_ACES_FILMIC = 0u;
const uint TONEMAP_REINHARD    = 1u;

vec3 AcesFilmicNarkowicz(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 hdr = max(texture(uHdrColor, fragUv).rgb, vec3(0.0));
    if (uPost.bloomEnabled != 0u) {
        vec3 bloom = max(texture(uBloomTex, fragUv).rgb, vec3(0.0));
        hdr += bloom * max(uPost.bloomIntensity, 0.0);
    }

    vec3 exposed = hdr * max(uPost.exposure, 0.0);

    vec3 mapped;
    if (uPost.tonemapOperator == TONEMAP_ACES_FILMIC) {
        mapped = AcesFilmicNarkowicz(exposed);
    } else if (uPost.tonemapOperator == TONEMAP_REINHARD) {
        mapped = clamp(exposed / (vec3(1.0) + exposed), 0.0, 1.0);
    } else {
        mapped = clamp(exposed, 0.0, 1.0);
    }

    // Output linear RGB; BGRA8_SRGB / RGBA8_SRGB target performs linear -> sRGB conversion in hardware
    outColor = vec4(mapped, 1.0);
}
