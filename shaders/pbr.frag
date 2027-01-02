#version 430 core
out vec4 FragColor;

// 0: direct draw, 1: opaque fragments, 2: translucent fragments.
uniform int alphaPass;

in vec3 FragPos;
in vec3 Normal;
in vec2 TexCoords;
in mat3 TBN;

struct DirLight {
    vec3 direction;
    vec3 ambient;
    vec3 diffuse;
    vec3 specular;
};
uniform DirLight dirLight;

struct PointLight {
    vec4 position;
    vec4 color;
    float radius;
    float constant;
    float linear;
    float quadratic;
};

layout(std430, binding = 0) readonly buffer LightBuffer {
    PointLight pointLights[];
};

// 3D L2 SH Probe Grid: 9 vec4s per probe (sh[0..8].xyz; validity stored in sh[0].w).
layout(std430, binding = 4) readonly buffer ShProbeGridBuffer {
    vec4 shProbeData[];
};

uniform bool shProbeGridEnabled;
uniform vec3 shProbeGridBoundsMin;
uniform vec3 shProbeGridBoundsMax;
uniform ivec3 shProbeGridDim;
uniform float shProbeGridIntensity;

uniform int activePointLightCount;

struct Material {
    sampler2D albedoMap;
    sampler2D normalMap;
    sampler2D metallicMap;
    sampler2D roughnessMap;
    sampler2D aoMap;
};
uniform Material material;

uniform float materialOpacity;
uniform float aoStrength;

uniform bool albedoMapIsLinear;

uniform sampler2D brdfLUT;

uniform sampler2D ssaoMap;

uniform sampler2D ssgiMap;
uniform sampler2D ssgiNormalDepth;

uniform sampler2D ssrMap;

uniform vec3 cameraPos;

uniform float maxReflectionLOD;
uniform float ambientIntensity;
uniform float ssgiIntensity;
uniform float ssrIntensity;

uniform bool ssaoEnabled;
uniform bool ssgiEnabled;
uniform bool ssgiRadiancePass;
uniform bool ssrEnabled;
uniform bool atmosphericSkyEnabled;
uniform vec3 atmosphericZenithColor;
uniform vec3 atmosphericHorizonColor;
uniform vec3 atmosphericGroundColor;

vec3 sampleEdgeAwareSSGI(vec2 uv) {
    vec4 center = texture(ssgiNormalDepth, uv);
    float centerDepth = center.a;
    float normalLength = length(center.rgb);
    if (centerDepth <= 0.0 || normalLength < 0.5)
        return vec3(0.0);

    vec3 centerNormal = center.rgb / normalLength;
    ivec2 size = textureSize(ssgiMap, 0);
    vec2 samplePosition = uv * vec2(size) - 0.5;
    vec2 base = floor(samplePosition);
    vec2 fraction = fract(samplePosition);
    vec3 result = vec3(0.0);
    float totalWeight = 0.0;

    for (int y = 0; y <= 1; ++y) {
        for (int x = 0; x <= 1; ++x) {
            vec2 corner = vec2(x, y);
            vec2 sampleUV = (base + corner + 0.5) / vec2(size);
            sampleUV = clamp(sampleUV, vec2(0.5) / vec2(size), 1.0 - vec2(0.5) / vec2(size));
            vec4 geometry = texture(ssgiNormalDepth, sampleUV);
            float sampleNormalLength = length(geometry.rgb);
            if (geometry.a <= 0.0 || sampleNormalLength < 0.5)
                continue;

            vec3 sampleNormal = geometry.rgb / sampleNormalLength;
            float depthThreshold = max(0.025, centerDepth * 0.0125);
            float depthDelta = geometry.a - centerDepth;
            float depthWeight = exp(-(depthDelta * depthDelta) / (2.0 * depthThreshold * depthThreshold));
            float normalWeight = pow(max(dot(centerNormal, sampleNormal), 0.0), 16.0);
            vec2 bilinear = mix(1.0 - fraction, fraction, corner);
            float spatialWeight = bilinear.x * bilinear.y;
            float weight = depthWeight * normalWeight * spatialWeight;
            result += texture(ssgiMap, sampleUV).rgb * weight;
            totalWeight += weight;
        }
    }
    return result / max(totalWeight, 0.0001);
}
uniform sampler2DArrayShadow csmShadowMap;
uniform sampler2DArray csmShadowMapRaw;

uniform sampler2DShadow legacyShadowMap;
uniform sampler2D legacyShadowMapRaw;

uniform samplerCubeArrayShadow pointShadowMap;

uniform samplerCube irradianceMap;
uniform samplerCube prefilterMap;
uniform samplerCube reflectionProbeIrradianceMap;
uniform samplerCube reflectionProbePrefilterMap;

uniform mat4 legacyDirLightSpaceMatrix;
uniform mat4 dirLightSpaceMatrix[4];
uniform mat4 csmViewMatrix;

uniform vec3 reflectionProbePosition;
uniform vec3 reflectionProbeBoundsMin;
uniform vec3 reflectionProbeBoundsMax;

uniform float dirShadowCascadeSplits[4];
uniform float dirShadowBias;
uniform float dirShadowSlopeBias;

uniform float pointShadowBias;
uniform float pointShadowSlopeBias;

uniform float pcssLightWorldSize;

uniform float dirShadowNearPlane;
uniform float dirShadowFarPlane;
uniform float dirShadowFrustumWidth;
uniform float dirShadowCascadeNear[4];
uniform float dirShadowCascadeFar[4];
uniform float dirShadowCascadeWidth[4];

uniform float reflectionProbeIntensity;
uniform float skyIblIntensity;

uniform int dirShadowCascadeCount;
uniform int pointShadowCount;
uniform int shadowPCFSteps;
uniform int pcssBlockerSamples;
uniform int pcssPCFSamples;

uniform bool csmEnabled;
uniform bool shadowsEnabled;
uniform bool pcssEnabled;

uniform bool reflectionProbeEnabled;
uniform bool reflectionProbeCapture;

#define PI 3.14159265359

float computeMicrofacetDistribution(vec3 surfaceNormal, vec3 halfVector, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(surfaceNormal, halfVector), 0.0);
    float NdotH2 = NdotH * NdotH;

    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;

    return a2 / max(denom, 0.000001);
}

float computeGeometryAttenuationFactor(float NdotV, float roughness) {
    float r = (roughness + 1.0);
    float k = (r * r) / 8.0;

    float denom = NdotV * (1.0 - k) + k;
    return NdotV / max(denom, 0.000001);
}

float computeCombinedShadowMask(float NdotV, float NdotL, float roughness) {
    float geoView = computeGeometryAttenuationFactor(NdotV, roughness);
    float geoLight = computeGeometryAttenuationFactor(NdotL, roughness);
    return geoView * geoLight;
}

vec3 computeFresnelResponse(float cosTheta, vec3 baseReflectivity) {
    return baseReflectivity + (1.0 - baseReflectivity) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 computeFresnelWithRoughness(float cosTheta, vec3 baseReflectivity, float roughness) {
    return baseReflectivity + (max(vec3(1.0 - roughness), baseReflectivity) - baseReflectivity) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 boxProjectedDirection(vec3 worldPosition, vec3 reflectionDirection) {
    const float directionEpsilon = 0.00001;
    vec3 directionSign = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(reflectionDirection, vec3(0.0)));
    vec3 safeDirection = directionSign * max(abs(reflectionDirection), vec3(directionEpsilon));
    vec3 firstPlane = (reflectionProbeBoundsMin - worldPosition) / safeDirection;
    vec3 secondPlane = (reflectionProbeBoundsMax - worldPosition) / safeDirection;
    vec3 furthestPlane = max(firstPlane, secondPlane);
    // A ray parallel to a box face never exits through that axis. Treat that
    // axis as unbounded instead of letting epsilon division create a false hit.
    furthestPlane = mix(furthestPlane, vec3(1.0e30), lessThan(abs(reflectionDirection), vec3(directionEpsilon)));
    float distanceToBox = max(min(min(furthestPlane.x, furthestPlane.y), furthestPlane.z), 0.0);
    return normalize(worldPosition + reflectionDirection * distanceToBox - reflectionProbePosition);
}

vec3 sampleDiffuseGI(vec3 worldPos, vec3 normal, out float edgeWeight) {
    edgeWeight = 0.0;
    if (!shProbeGridEnabled || any(lessThan(worldPos, shProbeGridBoundsMin)) || any(greaterThan(worldPos, shProbeGridBoundsMax))) {
        return vec3(0.0);
    }

    vec3 extent = max(shProbeGridBoundsMax - shProbeGridBoundsMin, vec3(0.0001));
    float minDim = min(min(extent.x, extent.y), extent.z);
    float fadeDist = max(minDim * 0.1, 0.001);
    vec3 edgeDist = min(worldPos - shProbeGridBoundsMin, shProbeGridBoundsMax - worldPos);
    edgeWeight = clamp(min(min(edgeDist.x, edgeDist.y), edgeDist.z) / fadeDist, 0.0, 1.0);

    vec3 uvw = clamp((worldPos - shProbeGridBoundsMin) / extent, vec3(0.0), vec3(1.0));
    vec3 gridPos = uvw * vec3(max(shProbeGridDim - ivec3(1), ivec3(0)));
    ivec3 p0 = ivec3(floor(gridPos));
    ivec3 p1 = min(p0 + ivec3(1), max(shProbeGridDim - ivec3(1), ivec3(0)));
    vec3 f = fract(gridPos);

    int strideY = shProbeGridDim.x;
    int strideZ = shProbeGridDim.x * shProbeGridDim.y;

    // Accumulate weighted SH coefficients across valid corners ONLY (skips dead probe SSBO fetches).
    vec3 s0 = vec3(0.0);
    vec3 s1 = vec3(0.0);
    vec3 s2 = vec3(0.0);
    vec3 s3 = vec3(0.0);
    vec3 s4 = vec3(0.0);
    vec3 s5 = vec3(0.0);
    vec3 s6 = vec3(0.0);
    vec3 s7 = vec3(0.0);
    vec3 s8 = vec3(0.0);
    float weightSum = 0.0;

    for (int cz = 0; cz <= 1; ++cz) {
        float wz = (cz == 0) ? (1.0 - f.z) : f.z;
        int zOff = ((cz == 0) ? p0.z : p1.z) * strideZ;
        for (int cy = 0; cy <= 1; ++cy) {
            float wyz = ((cy == 0) ? (1.0 - f.y) : f.y) * wz;
            int yzOff = zOff + ((cy == 0) ? p0.y : p1.y) * strideY;
            for (int cx = 0; cx <= 1; ++cx) {
                int base = (yzOff + ((cx == 0) ? p0.x : p1.x)) * 9;
                vec4 c0 = shProbeData[base + 0];
                if (c0.w <= 0.0) {
                    continue;
                }
                float w = ((cx == 0) ? (1.0 - f.x) : f.x) * wyz * c0.w;
                s0 += c0.xyz * w;
                s1 += shProbeData[base + 1].xyz * w;
                s2 += shProbeData[base + 2].xyz * w;
                s3 += shProbeData[base + 3].xyz * w;
                s4 += shProbeData[base + 4].xyz * w;
                s5 += shProbeData[base + 5].xyz * w;
                s6 += shProbeData[base + 6].xyz * w;
                s7 += shProbeData[base + 7].xyz * w;
                s8 += shProbeData[base + 8].xyz * w;
                weightSum += w;
            }
        }
    }

    if (weightSum <= 0.0001) {
        // Fallback: evaluate single nearest corner (already repaired from 26-neighbors during bake).
        int nearBase = ((p0.z * strideZ) + (p0.y * strideY) + p0.x) * 9;
        s0 = shProbeData[nearBase + 0].xyz;
        s1 = shProbeData[nearBase + 1].xyz;
        s2 = shProbeData[nearBase + 2].xyz;
        s3 = shProbeData[nearBase + 3].xyz;
        s4 = shProbeData[nearBase + 4].xyz;
        s5 = shProbeData[nearBase + 5].xyz;
        s6 = shProbeData[nearBase + 6].xyz;
        s7 = shProbeData[nearBase + 7].xyz;
        s8 = shProbeData[nearBase + 8].xyz;
        weightSum = 1.0;
    }

    // Evaluate L2 SH basis ONCE per fragment after blending.
    vec3 irr = s0 * 0.28209479 + s1 * (0.48860251 * normal.y) + s2 * (0.48860251 * normal.z) + s3 * (0.48860251 * normal.x) +
               s4 * (1.09254843 * normal.x * normal.y) + s5 * (1.09254843 * normal.y * normal.z) +
               s6 * (0.31539157 * (3.0 * normal.z * normal.z - 1.0)) + s7 * (1.09254843 * normal.x * normal.z) +
               s8 * (0.54627422 * (normal.x * normal.x - normal.y * normal.y));
    return max(irr / weightSum, vec3(0.0));
}

vec3 calcPbrLight(vec3 N, vec3 V, vec3 L, vec3 lightColor, vec3 albedo, float metalness, float roughness, vec3 F0, float shadowFactor) {
    if (shadowFactor >= 1.0)
        return vec3(0.0);

    float NdotL = max(dot(N, L), 0.0);
    if (NdotL <= 0.0)
        return vec3(0.0);

    float NdotV = max(dot(N, V), 0.0001);
    vec3 halfVector = V + L;
    float halfVectorLength = length(halfVector);
    if (halfVectorLength < 0.0001)
        return vec3(0.0);
    vec3 H = halfVector / halfVectorLength;
    float HdotV = max(dot(H, V), 0.0);

    float D = computeMicrofacetDistribution(N, H, roughness);
    float G = computeCombinedShadowMask(NdotV, NdotL, roughness);
    vec3 F = computeFresnelResponse(HdotV, F0);

    vec3 specNumerator = D * G * F;
    float specDenominator = 4.0 * NdotV * NdotL + 0.0001;
    vec3 specular = specNumerator / specDenominator;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metalness);

    return (kD * (albedo / PI) + specular) * lightColor * NdotL * (1.0 - shadowFactor);
}

#include "pbr_shadows.glsl"

void main() {
    // Alpha Clipping Pass
    vec4 albedoSample = texture(material.albedoMap, TexCoords);
    float surfaceAlpha = albedoSample.a * materialOpacity;
    if (surfaceAlpha <= 0.0 || (alphaPass == 1 && surfaceAlpha < 1.0) || (alphaPass == 2 && surfaceAlpha >= 1.0)) {
        discard;
    }

    vec3 V = normalize(cameraPos - FragPos);

    // Texture Sampling & sRGB to Linear conversion
    vec3 albedo = albedoMapIsLinear ? albedoSample.rgb : pow(albedoSample.rgb, vec3(2.2));
    float metallic = clamp(texture(material.metallicMap, TexCoords).r, 0.0, 1.0);
    float roughness = clamp(texture(material.roughnessMap, TexCoords).r, 0.045, 1.0);
    float sampledAO = clamp(texture(material.aoMap, TexCoords).r, 0.0, 1.0);
    float ao = mix(1.0, sampledAO, clamp(aoStrength, 0.0, 1.0));

    // Normal Mapping
    vec3 normalMap = texture(material.normalMap, TexCoords).rgb;
    vec3 N = normalize(TBN * (normalMap * 2.0 - 1.0));
    vec3 geometricNormal = normalize(Normal);

    // Base Reflectivity (F0)
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // Directional Light
    vec3 L_dir = normalize(-dirLight.direction);
    float dirNdotL = dot(N, L_dir);
    float dirShadow = shadowsEnabled ? calcDirShadow(geometricNormal, L_dir, dirNdotL) : 0.0;
    vec3 directLighting = (dirNdotL > 0.0) ? calcPbrLight(N, V, L_dir, dirLight.diffuse, albedo, metallic, roughness, F0, dirShadow) : vec3(0.0);

    // Point Lights
    for (int i = 0; i < activePointLightCount; ++i) {
        vec4 lightPosAndLayer = pointLights[i].position;
        float radius = pointLights[i].radius;
        if (radius <= 0.0)
            continue;

        vec3 L_point = lightPosAndLayer.xyz - FragPos;
        float distSq = dot(L_point, L_point);
        if (distSq <= 1e-8 || distSq >= radius * radius)
            continue;

        // Sign of dot(N, L) is scale-invariant; skip sqrt/attenuation/shadow for back-facing lights.
        if (dot(N, L_point) <= 0.0)
            continue;

        float invDist = inversesqrt(distSq);
        float dist = distSq * invDist;
        L_point *= invDist;

        float attenuation = 1.0 / (distSq + 0.01);
        float factor = dist / radius;
        float f2 = factor * factor;
        float windowing = clamp(1.0 - f2 * f2, 0.0, 1.0);
        attenuation *= windowing * windowing;

        vec3 lightColor = pointLights[i].color.rgb * (pointLights[i].color.a * attenuation);

        float pointShadow = 0.0;
        if (shadowsEnabled && lightPosAndLayer.w >= 0.0 && attenuation > 0.001) {
            pointShadow = calcPointShadow(i, geometricNormal, L_point);
        }

        directLighting += calcPbrLight(N, V, L_point, lightColor, albedo, metallic, roughness, F0, pointShadow);
    }

    // IBL Ambient Lighting
    float NoV = max(dot(N, V), 0.0);
    vec3 F_ibl = computeFresnelWithRoughness(NoV, F0, roughness);
    vec3 kD_ibl = (vec3(1.0) - F_ibl) * (1.0 - metallic);

    float probeWeight = 0.0;
    if (reflectionProbeEnabled && all(greaterThanEqual(FragPos, reflectionProbeBoundsMin)) && all(lessThanEqual(FragPos, reflectionProbeBoundsMax))) {
        vec3 edgeDistance = min(FragPos - reflectionProbeBoundsMin, reflectionProbeBoundsMax - FragPos);
        float fadeDistance =
            max(min(min(reflectionProbeBoundsMax.x - reflectionProbeBoundsMin.x, reflectionProbeBoundsMax.y - reflectionProbeBoundsMin.y),
                    reflectionProbeBoundsMax.z - reflectionProbeBoundsMin.z) *
                    0.1,
                0.001);
        probeWeight = clamp(min(min(edgeDistance.x, edgeDistance.y), edgeDistance.z) / fadeDistance, 0.0, 1.0);
    }

    vec3 irradiance = texture(irradianceMap, N).rgb * skyIblIntensity;
    if (atmosphericSkyEnabled) {
        float up = clamp(N.y, -1.0, 1.0);
        vec3 atmoIrr = (up >= 0.0) ? mix(atmosphericHorizonColor, atmosphericZenithColor, pow(up, 0.6))
                                   : mix(atmosphericHorizonColor, atmosphericGroundColor, clamp(-up, 0.0, 1.0));
        irradiance = atmoIrr * skyIblIntensity;
    }
    if (shProbeGridEnabled) {
        float shEdgeWeight = 0.0;
        vec3 shIrradiance = sampleDiffuseGI(FragPos, N, shEdgeWeight) * shProbeGridIntensity;
        irradiance = mix(irradiance, shIrradiance, shEdgeWeight);
    } else if (probeWeight > 0.0) {
        // Legacy fallback when no 3D SH probe grid is active.
        vec3 probeIrradiance = texture(reflectionProbeIrradianceMap, N).rgb * reflectionProbeIntensity;
        irradiance = mix(irradiance, probeIrradiance, probeWeight);
    }
    vec3 diffuseIBL = irradiance * albedo;

    vec3 R = reflect(-V, N);
    vec3 prefilteredColor = textureLod(prefilterMap, R, roughness * maxReflectionLOD).rgb * skyIblIntensity;
    if (atmosphericSkyEnabled) {
        float rUp = clamp(R.y, -1.0, 1.0);
        vec3 atmoSpec = (rUp >= 0.0) ? mix(atmosphericHorizonColor, atmosphericZenithColor, pow(rUp, 0.5))
                                     : mix(atmosphericHorizonColor, atmosphericGroundColor, clamp(-rUp, 0.0, 1.0));
        prefilteredColor = atmoSpec * skyIblIntensity;
    }
    if (probeWeight > 0.0) {
        vec3 localReflectionDirection = boxProjectedDirection(FragPos, R);
        vec3 probePrefiltered =
            textureLod(reflectionProbePrefilterMap, localReflectionDirection, roughness * maxReflectionLOD).rgb * reflectionProbeIntensity;
        prefilteredColor = mix(prefilteredColor, probePrefiltered, probeWeight);
    }
    vec2 brdf = texture(brdfLUT, vec2(NoV, roughness)).rg;

    vec3 specularIBL = prefilteredColor * (F_ibl * brdf.x + brdf.y);

    // Use the full-resolution SSAO target as the screen-space coordinate
    // reference. Dividing by the half-resolution SSGI texture size pushed
    // most full-resolution fragments beyond UV 1.0 and clamped them to edges.
    vec2 screenUV = gl_FragCoord.xy / vec2(textureSize(ssaoMap, 0));
    float ssao = ssaoEnabled ? texture(ssaoMap, screenUV).r : 1.0;
    vec3 diffuseSSGI = ssgiEnabled ? sampleEdgeAwareSSGI(screenUV) * albedo : vec3(0.0);
    vec4 ssr = ssrEnabled ? texture(ssrMap, screenUV) : vec4(0.0);
    float roughnessFade = 1.0 - smoothstep(0.4, 0.6, roughness);
    float ssrWeight = clamp(max(ssrIntensity, 0.0) * roughnessFade, 0.0, 1.0);
    float ssrMask = smoothstep(0.0, 1.0, ssr.a) * ssrWeight;
    vec3 brdfSpecular = F_ibl * brdf.x + brdf.y;
    vec3 finalSpecular = mix(specularIBL, ssr.rgb * brdfSpecular, ssrMask);
    float diffuseOcclusion = ao * ssao;
    float specularOcclusion = mix(1.0, diffuseOcclusion, 0.5);
    vec3 ambient = (kD_ibl * (diffuseIBL * diffuseOcclusion + diffuseSSGI * ssgiIntensity) + finalSpecular * specularOcclusion) * ambientIntensity;

    vec3 finalColor = ambient + directLighting;

    if (ssgiRadiancePass) {
        FragColor = vec4(finalColor, 1.0);
        return;
    }

    if (reflectionProbeCapture) {
        FragColor = vec4(finalColor, surfaceAlpha);
        return;
    }

    FragColor = vec4(finalColor, surfaceAlpha);
}
