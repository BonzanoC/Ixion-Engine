#version 450

layout(location = 0) in vec3 fragWorldPos;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec2 fragUv;
layout(location = 3) in vec4 fragTangent;

layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition; // xyz = world pos, w = timeSeconds
    vec4 sunDirection;   // xyz = normalized dir to light, w = intensity
    vec4 sunColor;       // xyz = linear RGB, w = ambientStrength
} uScene;

layout(set = 1, binding = 0, std140) uniform MaterialUBO {
    vec4  baseColorFactor;
    vec4  emissiveFactor;
    float metallicFactor;
    float roughnessFactor;
    float alphaCutoff;
    uint  flags;
} uMaterial;

layout(set = 1, binding = 1) uniform sampler2D uBaseColorMap;
layout(set = 1, binding = 2) uniform sampler2D uNormalMap;
layout(set = 1, binding = 3) uniform sampler2D uMetallicRoughnessMap;
layout(set = 1, binding = 4) uniform sampler2D uEmissiveMap;

layout(location = 0) out vec4 outColor;

const float PI = 3.14159265359;

const uint FLAG_HAS_BASE_COLOR         = 1u << 0u;
const uint FLAG_HAS_NORMAL             = 1u << 1u;
const uint FLAG_HAS_METALLIC_ROUGHNESS = 1u << 2u;
const uint FLAG_HAS_EMISSIVE           = 1u << 3u;
const uint FLAG_DOUBLE_SIDED           = 1u << 4u;
const uint FLAG_ALPHA_MASK             = 1u << 5u;
const uint FLAG_DEBUG_LAMBERT          = 1u << 6u;

float DistributionGGX(float NdotH, float roughness) {
    float a     = roughness * roughness;
    float a2    = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-5);
}

float GeometrySchlickGGX(float NdotX, float k) {
    return NdotX / max(NdotX * (1.0 - k) + k, 1e-5);
}

float GeometrySmith(float NdotV, float NdotL, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return GeometrySchlickGGX(NdotV, k) * GeometrySchlickGGX(NdotL, k);
}

vec3 FresnelSchlick(float HdotV, vec3 F0) {
    float m = clamp(1.0 - HdotV, 0.0, 1.0);
    float m2 = m * m;
    return F0 + (vec3(1.0) - F0) * (m2 * m2 * m);
}

vec3 AcesToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    uint flags = uMaterial.flags;

    // 1. Base color (linear, HW sRGB decode) & Alpha Mask
    vec4 baseColorSample = ((flags & FLAG_HAS_BASE_COLOR) != 0u)
                               ? texture(uBaseColorMap, fragUv)
                               : vec4(1.0);
    vec4 baseColor = uMaterial.baseColorFactor * baseColorSample;

    if ((flags & FLAG_ALPHA_MASK) != 0u && baseColor.a < uMaterial.alphaCutoff) {
        discard;
    }

    vec3 albedo = baseColor.rgb;

    // 2. Normal & safe Gram-Schmidt TBN normal mapping
    vec3 N = (length(fragNormal) > 1e-4) ? normalize(fragNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing && (flags & FLAG_DOUBLE_SIDED) != 0u) {
        N = -N;
    }

    if ((flags & FLAG_HAS_NORMAL) != 0u && length(fragTangent.xyz) > 1e-4) {
        vec3 T     = normalize(fragTangent.xyz);
        vec3 ortho = T - dot(T, N) * N;
        if (length(ortho) > 1e-4) {
            T = normalize(ortho);
            vec3 B = cross(N, T) * fragTangent.w;
            vec3 mapN = texture(uNormalMap, fragUv).xyz * 2.0 - 1.0;
            vec3 worldN = mat3(T, B, N) * mapN;
            if (length(worldN) > 1e-4) {
                N = normalize(worldN);
            }
        }
    }

    // 3. PBR parameters & Emissive
    vec3 mrSample = ((flags & FLAG_HAS_METALLIC_ROUGHNESS) != 0u)
                        ? texture(uMetallicRoughnessMap, fragUv).rgb
                        : vec3(1.0);
    float metallic  = clamp(uMaterial.metallicFactor * mrSample.b, 0.0, 1.0);
    float roughness = clamp(uMaterial.roughnessFactor * mrSample.g, 0.04, 1.0);

    vec3 emissiveSample = ((flags & FLAG_HAS_EMISSIVE) != 0u)
                              ? texture(uEmissiveMap, fragUv).rgb
                              : vec3(1.0);
    vec3 emissive = uMaterial.emissiveFactor.rgb * emissiveSample;

    // 4. Lighting (Single directional sun + hemispherical ambient)
    vec3 L           = (length(uScene.sunDirection.xyz) > 1e-4)
                           ? normalize(uScene.sunDirection.xyz)
                           : vec3(0.0, 1.0, 0.0);
    vec3 sunRadiance = uScene.sunColor.rgb * uScene.sunDirection.w;
    float NdotL      = max(dot(N, L), 0.0);

    vec3 color = vec3(0.0);
    if ((flags & FLAG_DEBUG_LAMBERT) != 0u) {
        vec3 direct  = (albedo / PI) * sunRadiance * NdotL;
        vec3 ambient = albedo * uScene.sunColor.rgb * uScene.sunColor.w;
        color        = direct + ambient + emissive;
    } else {
        vec3 viewVec = uScene.cameraPosition.xyz - fragWorldPos;
        vec3 V       = (length(viewVec) > 1e-4) ? normalize(viewVec) : vec3(0.0, 0.0, 1.0);
        vec3 halfVec = V + L;
        vec3 H       = (length(halfVec) > 1e-4) ? normalize(halfVec) : N;

        float NdotV = max(dot(N, V), 1e-4);
        float NdotH = max(dot(N, H), 0.0);
        float HdotV = max(dot(H, V), 0.0);

        float D = DistributionGGX(NdotH, roughness);
        float G = GeometrySmith(NdotV, NdotL, roughness);
        vec3  F0 = mix(vec3(0.04), albedo, metallic);
        vec3  F  = FresnelSchlick(HdotV, F0);

        vec3 specular = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
        vec3 kD       = (vec3(1.0) - F) * (1.0 - metallic);
        vec3 diffuse  = kD * albedo / PI;
        vec3 Lo       = (diffuse + specular) * sunRadiance * NdotL;

        float hemi        = mix(0.45, 1.0, N.y * 0.5 + 0.5);
        vec3  ambientTint = mix(albedo, mix(albedo, vec3(1.0), 0.25), metallic * 0.5);
        vec3  ambient     = ambientTint * uScene.sunColor.rgb * uScene.sunColor.w * hemi;

        color = ambient + Lo + emissive;
    }

    // Linear ACES tone mapping (swapchain BGRA8_SRGB performs linear -> sRGB in hardware)
    outColor = vec4(AcesToneMap(color), baseColor.a);
}
