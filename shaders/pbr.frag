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

uniform vec3 cameraPos;
uniform float maxReflectionLOD;
uniform float ambientIntensity;
uniform sampler2D brdfLUT;
uniform sampler2D ssaoMap;
uniform bool ssaoEnabled;
uniform sampler2D ssgiMap;
uniform sampler2D ssgiNormalDepth;
uniform bool ssgiEnabled;
uniform bool ssgiRadiancePass;
uniform float ssgiIntensity;
uniform sampler2D ssrMap;
uniform bool ssrEnabled;
uniform float ssrIntensity;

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
uniform mat4 legacyDirLightSpaceMatrix;
uniform mat4 dirLightSpaceMatrix[4];
uniform float dirShadowCascadeSplits[4];
uniform int dirShadowCascadeCount;
uniform mat4 csmViewMatrix;
uniform bool csmEnabled;
uniform samplerCubeArrayShadow pointShadowMap;
uniform bool shadowsEnabled;
uniform int pointShadowCount;
uniform float dirShadowBias;
uniform float dirShadowSlopeBias;
uniform float pointShadowBias;
uniform float pointShadowSlopeBias;
uniform int shadowPCFSteps;
uniform bool pcssEnabled;
uniform float pcssLightWorldSize;
uniform int pcssBlockerSamples;
uniform int pcssPCFSamples;
uniform float dirShadowNearPlane;
uniform float dirShadowFarPlane;
uniform float dirShadowFrustumWidth;
uniform float dirShadowCascadeNear[4];
uniform float dirShadowCascadeFar[4];
uniform float dirShadowCascadeWidth[4];
uniform samplerCube irradianceMap;
uniform samplerCube prefilterMap;
uniform samplerCube reflectionProbeIrradianceMap;
uniform samplerCube reflectionProbePrefilterMap;
uniform bool reflectionProbeEnabled;
uniform vec3 reflectionProbePosition;
uniform vec3 reflectionProbeBoundsMin;
uniform vec3 reflectionProbeBoundsMax;
uniform bool reflectionProbeCapture;

uniform float reflectionProbeIntensity;
uniform float skyIblIntensity;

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

float calcPointShadow(int index, vec3 normal, vec3 lightDir) {
    int shadowLayer = int(pointLights[index].position.w);
    if (shadowLayer < 0 || shadowLayer >= pointShadowCount)
        return 0.0;

    vec3 fromLight = FragPos - pointLights[index].position.xyz;
    float distanceToLight = length(fromLight);
    float farPlane = max(0.2, pointLights[index].radius);

    if (distanceToLight <= 0.000001 || distanceToLight >= farPlane)
        return 0.0;

    vec3 direction = fromLight / distanceToLight;

    // Slope-Scaled World-Space Bias + Cubemap Texel Footprint Bias
    float cosTheta = clamp(dot(normal, lightDir), 0.0, 1.0);
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    float texelSize = 1.0 / float(textureSize(pointShadowMap, 0).x);

    float baseBias = pointShadowBias;
    float slopeBias = pointShadowSlopeBias * (1.0 - cosTheta);
    // Cover the discrete depth step across 1 cubemap texel at grazing angles
    float texelDepthBias = distanceToLight * texelSize * 2.0 * (sinTheta / max(cosTheta, 0.08));
    float worldBias = baseBias + slopeBias + texelDepthBias;

    // PCF Sampling
    vec3 up = abs(direction.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, direction));
    vec3 bitangent = cross(direction, tangent);
    float planeNumerator = dot(fromLight, normal);

    float shadow = 0.0;
    int pcfSteps = clamp(shadowPCFSteps, 0, 4);
    int sampleCount = 0;
    for (int x = -pcfSteps; x <= pcfSteps; ++x) {
        for (int y = -pcfSteps; y <= pcfSteps; ++y) {
            vec3 sampleDir = normalize(direction + (tangent * float(x) + bitangent * float(y)) * (texelSize * 1.5));

            float denom = dot(sampleDir, normal);
            float sampleDist = distanceToLight;
            if (denom < -0.001 && planeNumerator < 0.0) {
                float projectedDist = planeNumerator / denom;
                // Keep (sampleDist - worldBias) <= distanceToLight so taps never self-occlude
                sampleDist = clamp(projectedDist, distanceToLight - worldBias * 2.0, distanceToLight + worldBias);
            }

            float sampleCompareDepth = clamp((sampleDist - worldBias) / farPlane, 0.0, 1.0);
            float lightFactor = texture(pointShadowMap, vec4(sampleDir, float(shadowLayer)), sampleCompareDepth);
            shadow += (1.0 - lightFactor);
            ++sampleCount;
        }
    }
    return shadow / float(sampleCount);
}

// Interleaved Gradient Noise for sample rotation
float interleavedGradientNoise(vec2 screenPos) {
    vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
    return fract(magic.z * fract(dot(screenPos, magic.xy)));
}

// Vogel Disk Sample generation in unit disk
vec2 vogelDiskSample(int sampleIndex, int sampleCount, float phi) {
    float goldenAngle = 2.39996323; // radians: PI * (3.0 - sqrt(5.0))
    float r = sqrt((float(sampleIndex) + 0.5) / float(sampleCount));
    float theta = float(sampleIndex) * goldenAngle + phi;
    return vec2(r * cos(theta), r * sin(theta));
}

// Receiver plane depth bias to avoid self-shadowing on slopes during wide-radius sampling
vec2 getReceiverPlaneDepthBias(vec3 projCoords) {
    vec3 dx = dFdx(projCoords);
    vec3 dy = dFdy(projCoords);
    float det = dx.x * dy.y - dx.y * dy.x;
    if (abs(det) < 0.0000001)
        return vec2(0.0);
    vec2 bias = vec2((dy.y * dx.z - dx.y * dy.z) / det, (dx.x * dy.z - dy.x * dx.z) / det);
    // Clamp to prevent light leaks on silhouette edges where dz/duv explodes
    // Large UV slopes amplify tiny screen-space derivatives across a wide PCSS
    // kernel and create visible bands/light leaks on grazing receivers.
    float maxSlope = 0.25;
    bias = clamp(bias, vec2(-maxSlope), vec2(maxSlope));
    return bias;
}

float receiverPlaneDepthOffset(vec2 dz_duv, vec2 sampleOffset, float bias) {
    // Keep derivative correction within the configured bias budget. This
    // suppresses extreme gradients at silhouettes without letting wide PCSS
    // kernels accumulate an unbounded receiver-depth shift.
    return clamp(dot(dz_duv, sampleOffset), -bias, bias);
}

// Blocker search: returns average blocker depth, or -1.0 if no blocker was found
int getDirCascade() {
    if (!csmEnabled)
        return 0;
    int cascade = 0;
    float viewDistance = -((csmViewMatrix * vec4(FragPos, 1.0)).z);
    int cascadeCount = clamp(dirShadowCascadeCount, 1, 4);
    for (int i = 0; i < cascadeCount - 1; ++i) {
        if (viewDistance > dirShadowCascadeSplits[i])
            cascade = i + 1;
    }
    return cascade;
}

float findBlocker(int cascade, vec2 uv, float currentDepth, vec2 dz_duv, float bias, float searchRadius, int sampleCount, float randomAngle) {
    int blockerCount = 0;
    float blockerSum = 0.0;
    ivec2 mapSize = csmEnabled ? textureSize(csmShadowMapRaw, 0).xy : textureSize(legacyShadowMapRaw, 0);

    for (int i = 0; i < sampleCount; ++i) {
        vec2 offset = vogelDiskSample(i, sampleCount, randomAngle) * searchRadius;
        vec2 sampleUV = uv + offset;
        if (sampleUV.x < 0.0 || sampleUV.x > 1.0 || sampleUV.y < 0.0 || sampleUV.y > 1.0)
            continue;
        ivec2 texelCoord = ivec2(sampleUV * vec2(mapSize));
        texelCoord = clamp(texelCoord, ivec2(0), mapSize - 1);
        float blockerDepth =
            csmEnabled ? texelFetch(csmShadowMapRaw, ivec3(texelCoord, cascade), 0).r : texelFetch(legacyShadowMapRaw, texelCoord, 0).r;
        float expectedDepth = currentDepth + receiverPlaneDepthOffset(dz_duv, offset, bias);

        if (blockerDepth < expectedDepth - bias) {
            // Blocker depth remains in the light projection's depth space;
            // only the receiver comparison follows the receiver plane.
            blockerSum += blockerDepth;
            blockerCount++;
        }
    }

    if (blockerCount == 0)
        return -1.0;

    return blockerSum / float(blockerCount);
}

// PCSS performs its own disk integration. Compare one depth texel per tap so
// the shadow-map's GL_LINEAR comparison filter does not blur every tap first.
float sampleShadowDepthNearest(int cascade, vec2 uv, float receiverDepth) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
        return 1.0;

    ivec2 mapSize = csmEnabled ? textureSize(csmShadowMapRaw, 0).xy : textureSize(legacyShadowMapRaw, 0);
    ivec2 texelCoord = clamp(ivec2(uv * vec2(mapSize)), ivec2(0), mapSize - 1);
    float storedDepth = csmEnabled ? texelFetch(csmShadowMapRaw, ivec3(texelCoord, cascade), 0).r : texelFetch(legacyShadowMapRaw, texelCoord, 0).r;
    return receiverDepth <= storedDepth ? 1.0 : 0.0;
}

vec3 projectDirShadowCoords(int cascade) {
    vec4 lightSpaceFragPos = csmEnabled ? dirLightSpaceMatrix[cascade] * vec4(FragPos, 1.0) : legacyDirLightSpaceMatrix * vec4(FragPos, 1.0);
    vec3 projCoords = lightSpaceFragPos.xyz / lightSpaceFragPos.w;
    return projCoords * 0.5 + 0.5;
}

float evalCascadeShadow(int cascade, vec3 projCoords, vec2 dz_duv, vec3 normal, vec3 lightDir) {
    if (projCoords.z < 0.0 || projCoords.z > 1.0 || projCoords.x < 0.0 || projCoords.x > 1.0 || projCoords.y < 0.0 || projCoords.y > 1.0)
        return 0.0;

    float currentDepth = projCoords.z;
    float normalLightAlignment = clamp(dot(normal, lightDir), 0.0, 1.0);

    vec2 texelSize = csmEnabled ? 1.0 / vec2(textureSize(csmShadowMap, 0).xy) : 1.0 / vec2(textureSize(legacyShadowMap, 0));
    float receiverTexelStep = dot(abs(dz_duv), texelSize) * 0.75;
    float bias = max(dirShadowSlopeBias * (1.0 - normalLightAlignment), dirShadowBias) + receiverTexelStep;

    if (!pcssEnabled) {
        // Classic grid PCF
        float shadow = 0.0;
        int pcfSteps = clamp(shadowPCFSteps, 0, 4);
        int sampleCount = 0;
        for (int x = -pcfSteps; x <= pcfSteps; ++x) {
            for (int y = -pcfSteps; y <= pcfSteps; ++y) {
                vec2 offset = vec2(x, y) * texelSize;
                float receiverDepth = currentDepth + dot(dz_duv, offset) - bias;
                float lightFactor = csmEnabled ? texture(csmShadowMap, vec4(projCoords.xy + offset, float(cascade), receiverDepth))
                                               : texture(legacyShadowMap, vec3(projCoords.xy + offset, receiverDepth));
                shadow += (1.0 - lightFactor);
                ++sampleCount;
            }
        }
        return shadow / float(sampleCount);
    }

    // --- PCSS (Percentage-Closer Soft Shadows) ---
    float randomAngle = interleavedGradientNoise(gl_FragCoord.xy) * 6.28318530718;

    // Step 1: Blocker Search across the light source footprint.
    int blockerSamples = clamp(pcssBlockerSamples, 4, 64);
    float cascadeNear = csmEnabled ? dirShadowCascadeNear[cascade] : dirShadowNearPlane;
    float cascadeFar = csmEnabled ? dirShadowCascadeFar[cascade] : dirShadowFarPlane;
    float cascadeWidth = csmEnabled ? max(dirShadowCascadeWidth[cascade], 0.001) : max(dirShadowFrustumWidth, 0.001);
    float depthRange = max(cascadeFar - cascadeNear, 0.001);
    float receiverDistance = cascadeNear + currentDepth * depthRange;
    float lightWorldSize = max(pcssLightWorldSize, 0.0);

    float searchRadiusWorld = lightWorldSize * max(receiverDistance - cascadeNear, 0.0) / max(receiverDistance, 0.001);
    float searchRadius = searchRadiusWorld / cascadeWidth;
    float maxSearchRadius = 0.5;
    searchRadius = clamp(searchRadius, min(texelSize.x * 0.5, maxSearchRadius), maxSearchRadius);
    float avgBlockerDepth = findBlocker(cascade, projCoords.xy, currentDepth, dz_duv, bias, searchRadius, blockerSamples, randomAngle);

    // No occluder found -> fully lit
    if (avgBlockerDepth < 0.0)
        return 0.0;

    // Step 2: Penumbra Estimation (Fernando PCSS formula)
    float blockerDistance = cascadeNear + avgBlockerDepth * depthRange;
    float penumbraWorld = lightWorldSize * max(receiverDistance - blockerDistance, 0.0) / max(blockerDistance, 0.001);
    float penumbraRadius = penumbraWorld / cascadeWidth;
    penumbraRadius = clamp(penumbraRadius, 0.0, 0.5);

    if (penumbraRadius <= texelSize.x * 0.5) {
        float centerDepth = sampleShadowDepthNearest(cascade, projCoords.xy, currentDepth - bias);
        return 1.0 - centerDepth;
    }

    // Step 3: Variable-radius PCF over single-texel depth comparisons
    float shadow = 0.0;
    int pcfSamples = clamp(pcssPCFSamples, 4, 64);
    for (int i = 0; i < pcfSamples; ++i) {
        vec2 offset = vogelDiskSample(i, pcfSamples, randomAngle) * penumbraRadius;
        float receiverDepth = currentDepth + receiverPlaneDepthOffset(dz_duv, offset, bias) - bias;
        float lightFactor = sampleShadowDepthNearest(cascade, projCoords.xy + offset, receiverDepth);
        shadow += (1.0 - lightFactor);
    }

    return shadow / float(pcfSamples);
}

float calcDirShadow(vec3 normal, vec3 lightDir) {
    int cascade = csmEnabled ? getDirCascade() : 0;
    vec3 projCoords = projectDirShadowCoords(cascade);
    vec2 dz_duv = getReceiverPlaneDepthBias(projCoords);

    float shadow = evalCascadeShadow(cascade, projCoords, dz_duv, normal, lightDir);

    int cascadeCount = clamp(dirShadowCascadeCount, 1, 4);
    if (csmEnabled && cascade + 1 < cascadeCount) {
        vec3 nextProjCoords = projectDirShadowCoords(cascade + 1);
        vec2 nextDzDuv = getReceiverPlaneDepthBias(nextProjCoords);

        float viewDistance = -((csmViewMatrix * vec4(FragPos, 1.0)).z);
        float nearSplit = (cascade == 0) ? 0.0 : dirShadowCascadeSplits[cascade - 1];
        float farSplit = dirShadowCascadeSplits[cascade];
        float blendBand = max((farSplit - nearSplit) * 0.1, 0.001);
        float blendFactor = smoothstep(farSplit - blendBand, farSplit, viewDistance);

        if (blendFactor > 0.0) {
            float nextShadow = evalCascadeShadow(cascade + 1, nextProjCoords, nextDzDuv, normal, lightDir);
            shadow = mix(shadow, nextShadow, blendFactor);
        }
    }

    return shadow;
}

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
    if (probeWeight > 0.0) {
        vec3 probeIrradiance = texture(reflectionProbeIrradianceMap, N).rgb * reflectionProbeIntensity;
        irradiance = mix(irradiance, probeIrradiance, probeWeight);
    }
    vec3 diffuseIBL = irradiance * albedo;

    vec3 R = reflect(-V, N);
    vec3 prefilteredColor = textureLod(prefilterMap, R, roughness * maxReflectionLOD).rgb * skyIblIntensity;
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
    vec3 ambient = (kD_ibl * (diffuseIBL + diffuseSSGI * ssgiIntensity) * diffuseOcclusion + finalSpecular * specularOcclusion) * ambientIntensity;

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
