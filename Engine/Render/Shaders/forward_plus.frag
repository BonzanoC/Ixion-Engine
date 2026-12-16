#version 450

layout(location = 0) in vec3  fragWorldPos;
layout(location = 1) in vec3  fragNormal;
layout(location = 2) in vec2  fragUv;
layout(location = 3) in vec4  fragTangent;
layout(location = 4) in float fragViewDepth;

layout(set = 0, binding = 0, std140) uniform SceneUBO {
    mat4 view;
    mat4 proj;
    mat4 viewProj;
    vec4 cameraPosition; // xyz = world pos, w = timeSeconds
    vec4 sunDirection;   // xyz = normalized dir to light, w = intensity
    vec4 sunColor;       // xyz = linear RGB, w = ambientStrength
} uScene;

layout(set = 0, binding = 1, std140) uniform ClusterParamsUBO {
    mat4  invProj;
    mat4  view;
    uint  gridDimX;
    uint  gridDimY;
    uint  gridDimZ;
    uint  totalClusters;
    uint  screenWidth;
    uint  screenHeight;
    uint  lightCount;
    uint  maxLightsPerCluster;
    float zNear;
    float zFar;
    float sliceScale;
    float sliceBias;
    uint  debugMode;
    uint  maxLightIndices;
    uint  pad0;
    uint  pad1;
} uCluster;

struct GpuLightData {
    vec4  positionAndRange;
    vec4  colorAndIntensity;
    vec4  directionAndOuterCos;
    float innerConeCos;
    uint  type;
    uint  flags;
    uint  padding;
};

struct LightGridCell {
    uint offset;
    uint count;
};

layout(set = 0, binding = 2, std430) readonly buffer LightBuffer {
    GpuLightData lights[];
} uLights;

layout(set = 0, binding = 3, std430) readonly buffer LightGridBuffer {
    LightGridCell cells[];
} uLightGrid;

layout(set = 0, binding = 4, std430) readonly buffer LightIndexBuffer {
    uint indices[];
} uLightIndices;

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

const uint LIGHT_TYPE_SPOT = 2u;

const uint DEBUG_MODE_LAMBERT = 1u;
const uint DEBUG_MODE_HEATMAP = 2u;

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
    float m  = clamp(1.0 - HdotV, 0.0, 1.0);
    float m2 = m * m;
    return F0 + (vec3(1.0) - F0) * (m2 * m2 * m);
}

vec3 EvaluateBrdf(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, bool lambertOnly) {
    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0) {
        return vec3(0.0);
    }

    if (lambertOnly) {
        return (albedo / PI) * radiance * NdotL;
    }

    vec3  halfVec = V + L;
    vec3  H       = (length(halfVec) > 1e-4) ? normalize(halfVec) : N;
    float NdotV   = max(dot(N, V), 1e-4);
    float NdotH   = max(dot(N, H), 0.0);
    float HdotV   = max(dot(H, V), 0.0);

    float D  = DistributionGGX(NdotH, roughness);
    float G  = GeometrySmith(NdotV, NdotL, roughness);
    vec3  F0 = mix(vec3(0.04), albedo, metallic);
    vec3  F  = FresnelSchlick(HdotV, F0);

    vec3 specular = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4);
    vec3 kD       = (vec3(1.0) - F) * (1.0 - metallic);
    vec3 diffuse  = kD * albedo / PI;
    return (diffuse + specular) * radiance * NdotL;
}

vec3 HeatmapRamp(float t) {
    float x = clamp(t, 0.0, 1.0);
    if (x < 0.25) {
        return mix(vec3(0.05, 0.15, 0.85), vec3(0.0, 0.85, 0.95), x * 4.0);
    } else if (x < 0.50) {
        return mix(vec3(0.0, 0.85, 0.95), vec3(0.1, 0.9, 0.2), (x - 0.25) * 4.0);
    } else if (x < 0.75) {
        return mix(vec3(0.1, 0.9, 0.2), vec3(1.0, 0.9, 0.05), (x - 0.50) * 4.0);
    }
    return mix(vec3(1.0, 0.9, 0.05), vec3(1.0, 0.1, 0.05), (x - 0.75) * 4.0);
}

void main() {
    uint flags = uMaterial.flags;

    // 1. Base color & Alpha Mask
    vec4 baseColorSample = ((flags & FLAG_HAS_BASE_COLOR) != 0u)
                               ? texture(uBaseColorMap, fragUv)
                               : vec4(1.0);
    vec4 baseColor = uMaterial.baseColorFactor * baseColorSample;

    if ((flags & FLAG_ALPHA_MASK) != 0u && baseColor.a < uMaterial.alphaCutoff) {
        discard;
    }

    vec3 albedo = baseColor.rgb;

    // 2. Normal & safe Gram-Schmidt TBN
    vec3 N = (length(fragNormal) > 1e-4) ? normalize(fragNormal) : vec3(0.0, 1.0, 0.0);
    if (!gl_FrontFacing && (flags & FLAG_DOUBLE_SIDED) != 0u) {
        N = -N;
    }

    if ((flags & FLAG_HAS_NORMAL) != 0u && length(fragTangent.xyz) > 1e-4) {
        vec3 T     = normalize(fragTangent.xyz);
        vec3 ortho = T - dot(T, N) * N;
        if (length(ortho) > 1e-4) {
            T = normalize(ortho);
            vec3 B      = cross(N, T) * fragTangent.w;
            vec3 mapN   = texture(uNormalMap, fragUv).xyz * 2.0 - 1.0;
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

    bool lambertOnly = (uCluster.debugMode == DEBUG_MODE_LAMBERT) || ((flags & FLAG_DEBUG_LAMBERT) != 0u);

    vec3 viewVec = uScene.cameraPosition.xyz - fragWorldPos;
    vec3 V       = (length(viewVec) > 1e-4) ? normalize(viewVec) : vec3(0.0, 0.0, 1.0);

    // 4. Directional Sun + Hemispherical Ambient
    vec3 sunDir      = (length(uScene.sunDirection.xyz) > 1e-4)
                           ? normalize(uScene.sunDirection.xyz)
                           : vec3(0.0, 1.0, 0.0);
    vec3 sunRadiance = uScene.sunColor.rgb * uScene.sunDirection.w;

    vec3 directSum = EvaluateBrdf(N, V, sunDir, sunRadiance, albedo, metallic, roughness, lambertOnly);

    // 5. Clustered Local Lights (Point & Spot)
    uint tileX = clamp(uint(floor((gl_FragCoord.x / max(float(uCluster.screenWidth), 1.0)) * float(uCluster.gridDimX))),
                       0u, uCluster.gridDimX - 1u);
    uint tileY = clamp(uint(floor((gl_FragCoord.y / max(float(uCluster.screenHeight), 1.0)) * float(uCluster.gridDimY))),
                       0u, uCluster.gridDimY - 1u);
    uint tileZ = clamp(uint(max(0.0, floor(log(max(fragViewDepth, uCluster.zNear)) * uCluster.sliceScale + uCluster.sliceBias))),
                       0u, uCluster.gridDimZ - 1u);

    uint clusterIdx = tileX +
                      tileY * uCluster.gridDimX +
                      tileZ * uCluster.gridDimX * uCluster.gridDimY;

    LightGridCell cell = uLightGrid.cells[clusterIdx];
    for (uint i = 0u; i < cell.count; ++i) {
        uint indexSlot = cell.offset + i;
        if (indexSlot >= uCluster.maxLightIndices) {
            break;
        }
        uint lightIdx = uLightIndices.indices[indexSlot];
        if (lightIdx >= uCluster.lightCount) {
            continue;
        }

        GpuLightData light = uLights.lights[lightIdx];
        vec3  toLight      = light.positionAndRange.xyz - fragWorldPos;
        float distSq       = max(dot(toLight, toLight), 1e-4);
        float dist         = sqrt(distSq);
        float range        = max(light.positionAndRange.w, 0.01);

        // Smooth physical range window (Karis / glTF KHR_lights_punctual)
        float ratio        = dist / range;
        float ratio2       = ratio * ratio;
        float windowBase   = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
        float attenuation  = (windowBase * windowBase) / distSq;

        vec3 L = toLight / dist;
        if (light.type == LIGHT_TYPE_SPOT) {
            vec3  lightDir   = light.directionAndOuterCos.xyz;
            float outerCos   = light.directionAndOuterCos.w;
            float innerCos   = light.innerConeCos;
            float cosTheta   = dot(-L, lightDir);
            float spotFactor = smoothstep(outerCos, innerCos, cosTheta);
            attenuation *= spotFactor;
        }

        if (attenuation > 1e-6) {
            vec3 radiance = light.colorAndIntensity.rgb * (light.colorAndIntensity.w * attenuation);
            directSum += EvaluateBrdf(N, V, L, radiance, albedo, metallic, roughness, lambertOnly);
        }
    }

    vec3 ambient = vec3(0.0);
    if (lambertOnly) {
        ambient = albedo * uScene.sunColor.rgb * uScene.sunColor.w;
    } else {
        float hemi        = mix(0.45, 1.0, N.y * 0.5 + 0.5);
        vec3  ambientTint = mix(albedo, mix(albedo, vec3(1.0), 0.25), metallic * 0.5);
        ambient           = ambientTint * uScene.sunColor.rgb * uScene.sunColor.w * hemi;
    }

    vec3 color = ambient + directSum + emissive;

    if (uCluster.debugMode == DEBUG_MODE_HEATMAP) {
        float density = float(cell.count) / max(float(uCluster.maxLightsPerCluster), 1.0);
        vec3  heat    = HeatmapRamp(density);
        color         = mix(color, heat, 0.65);
    }

    // Linear HDR output (tone mapping runs in M5-6 post-process pass)
    outColor = vec4(color, baseColor.a);
}
