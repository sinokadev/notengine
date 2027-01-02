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

vec3 evalShProbeIrradiance(int probeIdx, vec3 n, out float validity) {
    int base = probeIdx * 9;
    vec4 c0 = shProbeData[base + 0];
    validity = c0.w;

    const float y0 = 0.28209479;
    const float y1 = 0.48860251;
    const float y2a = 1.09254843;
    const float y2b = 0.31539157;
    const float y2c = 0.54627422;

    vec3 irr = c0.xyz * y0;
    irr += shProbeData[base + 1].xyz * (y1 * n.y);
    irr += shProbeData[base + 2].xyz * (y1 * n.z);
    irr += shProbeData[base + 3].xyz * (y1 * n.x);
    irr += shProbeData[base + 4].xyz * (y2a * n.x * n.y);
    irr += shProbeData[base + 5].xyz * (y2a * n.y * n.z);
    irr += shProbeData[base + 6].xyz * (y2b * (3.0 * n.z * n.z - 1.0));
    irr += shProbeData[base + 7].xyz * (y2a * n.x * n.z);
    irr += shProbeData[base + 8].xyz * (y2c * (n.x * n.x - n.y * n.y));
    return max(irr, vec3(0.0));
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

    vec3 validAccum = vec3(0.0);
    float validWeightSum = 0.0;
    vec3 fallbackAccum = vec3(0.0);
    float fallbackWeightSum = 0.0;

    for (int cz = 0; cz <= 1; ++cz) {
        float wz = (cz == 0) ? (1.0 - f.z) : f.z;
        int iz = (cz == 0) ? p0.z : p1.z;
        for (int cy = 0; cy <= 1; ++cy) {
            float wy = (cy == 0) ? (1.0 - f.y) : f.y;
            int iy = (cy == 0) ? p0.y : p1.y;
            for (int cx = 0; cx <= 1; ++cx) {
                float wx = (cx == 0) ? (1.0 - f.x) : f.x;
                int ix = (cx == 0) ? p0.x : p1.x;

                int idx = (iz * shProbeGridDim.y + iy) * shProbeGridDim.x + ix;
                float validity = 0.0;
                vec3 irr = evalShProbeIrradiance(idx, normal, validity);
                float trilinearW = wx * wy * wz;

                fallbackAccum += irr * trilinearW;
                fallbackWeightSum += trilinearW;
                if (validity > 0.0) {
                    float w = trilinearW * validity;
                    validAccum += irr * w;
                    validWeightSum += w;
                }
            }
        }
    }

    if (validWeightSum > 0.0001) {
        return validAccum / validWeightSum;
    }
    return (fallbackWeightSum > 0.0001) ? (fallbackAccum / fallbackWeightSum) : vec3(0.0);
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
    float dirShadow = shadowsEnabled ? calcDirShadow(geometricNormal, L_dir) : 0.0;
    vec3 directLighting = calcPbrLight(N, V, L_dir, dirLight.diffuse, albedo, metallic, roughness, F0, dirShadow);

    // Point Lights
    for (int i = 0; i < activePointLightCount; ++i) {
        vec3 lightPos = pointLights[i].position.xyz;
        vec3 L_point = lightPos - FragPos;
        float dist = length(L_point);
        float radius = pointLights[i].radius;

        if (dist <= 0.0001 || radius <= 0.0 || dist >= radius)
            continue;

        L_point /= dist;

        float NdotL = dot(N, L_point);
        if (NdotL <= 0.0)
            continue;

        float attenuation = 1.0 / (dist * dist + 0.01);
        float factor = dist / radius;
        float windowing = clamp(1.0 - factor * factor * factor * factor, 0.0, 1.0);
        attenuation *= windowing * windowing;

        vec3 lightColor = pointLights[i].color.rgb * pointLights[i].color.a * attenuation;

        float pointShadow = 0.0;
        if (shadowsEnabled && attenuation > 0.001) {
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
