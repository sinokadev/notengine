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

    float invFarPlane = 1.0 / farPlane;

    int pcfSteps = clamp(shadowPCFSteps, 0, 4);
    if (pcfSteps == 0) {
        float compareDepth = clamp((distanceToLight - worldBias) * invFarPlane, 0.0, 1.0);
        return 1.0 - texture(pointShadowMap, vec4(direction, float(shadowLayer)), compareDepth);
    }

    // PCF Sampling
    vec3 up = abs(direction.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, direction));
    vec3 bitangent = cross(direction, tangent);
    float planeNumerator = dot(fromLight, normal);
    float tapSpread = texelSize * 1.5;
    float minSampleDist = distanceToLight - worldBias * 2.0;
    float maxSampleDist = distanceToLight + worldBias;

    float baseCompareDepth = clamp((distanceToLight - worldBias) * invFarPlane, 0.0, 1.0);
    float shadow = 0.0;
    float layer = float(shadowLayer);
    int sampleCount = 0;
    if (planeNumerator < 0.0) {
        for (int x = -pcfSteps; x <= pcfSteps; ++x) {
            vec3 dirX = direction + tangent * (float(x) * tapSpread);
            for (int y = -pcfSteps; y <= pcfSteps; ++y) {
                vec3 sampleDir = dirX + bitangent * (float(y) * tapSpread);
                float invLen = inversesqrt(dot(sampleDir, sampleDir));
                float denom = dot(sampleDir, normal) * invLen;
                float sampleCompareDepth = baseCompareDepth;
                if (denom < -0.001) {
                    float projectedDist = clamp(planeNumerator / denom, minSampleDist, maxSampleDist);
                    sampleCompareDepth = clamp((projectedDist - worldBias) * invFarPlane, 0.0, 1.0);
                }
                shadow += (1.0 - texture(pointShadowMap, vec4(sampleDir, layer), sampleCompareDepth));
                ++sampleCount;
            }
        }
    } else {
        // Fast loop: compare depth is identical across all taps.
        for (int x = -pcfSteps; x <= pcfSteps; ++x) {
            vec3 dirX = direction + tangent * (float(x) * tapSpread);
            for (int y = -pcfSteps; y <= pcfSteps; ++y) {
                vec3 sampleDir = dirX + bitangent * (float(y) * tapSpread);
                shadow += (1.0 - texture(pointShadowMap, vec4(sampleDir, layer), baseCompareDepth));
                ++sampleCount;
            }
        }
    }
    return shadow / float(sampleCount);
}

// Interleaved Gradient Noise for sample rotation
float interleavedGradientNoise(vec2 screenPos) {
    vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
    return fract(magic.z * fract(dot(screenPos, magic.xy)));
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
int getDirCascade(float viewDistance) {
    if (!csmEnabled)
        return 0;
    int cascade = 0;
    int cascadeCount = clamp(dirShadowCascadeCount, 1, 4);
    for (int i = 0; i < cascadeCount - 1; ++i) {
        if (viewDistance > dirShadowCascadeSplits[i])
            cascade = i + 1;
    }
    return cascade;
}

const float kPCSSGoldenCos = -0.73736888; // cos(2.39996323)
const float kPCSSGoldenSin = 0.67549029;  // sin(2.39996323)

float sampleShadowDepthRaw(float layer, vec2 uv) {
    return csmEnabled ? texture(csmShadowMapRaw, vec3(uv, layer)).r : texture(legacyShadowMapRaw, uv).r;
}

float findBlocker(float layer, vec2 uv, float currentDepth, vec2 dz_duv, float bias, float searchRadius, int sampleCount, vec2 baseDir) {
    int blockerCount = 0;
    float blockerSum = 0.0;

    float invSamples = 1.0 / float(sampleCount);
    float rSq = 0.5 * invSamples;
    vec2 dir = baseDir;
    float expectedBase = currentDepth - bias;

    // Raw shadow views use GL_NEAREST + GL_CLAMP_TO_BORDER (1.0), so out-of-bounds
    // taps naturally return 1.0 and never satisfy (blockerDepth < expectedDepth)
    // without per-tap branches, float-to-int conversions, or coordinate clamps.
    for (int i = 0; i < sampleCount; ++i) {
        float r = sqrt(rSq);
        rSq += invSamples;
        vec2 offset = dir * (r * searchRadius);

        dir = vec2(dir.x * kPCSSGoldenCos - dir.y * kPCSSGoldenSin, dir.x * kPCSSGoldenSin + dir.y * kPCSSGoldenCos);

        float blockerDepth = sampleShadowDepthRaw(layer, uv + offset);
        float expectedDepth = expectedBase + receiverPlaneDepthOffset(dz_duv, offset, bias);

        if (blockerDepth < expectedDepth) {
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
// Raw views use GL_NEAREST + GL_CLAMP_TO_BORDER (1.0), returning lit outside [0, 1].
float sampleShadowDepthNearest(float layer, vec2 uv, float receiverDepth) {
    return receiverDepth <= sampleShadowDepthRaw(layer, uv) ? 1.0 : 0.0;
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

    ivec2 mapSize = csmEnabled ? textureSize(csmShadowMapRaw, 0).xy : textureSize(legacyShadowMapRaw, 0);
    vec2 texelSize = 1.0 / vec2(mapSize);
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
    // Directional lights are orthographic (sun at infinity): penumbra grows linearly with
    // receiver-to-blocker distance along the light ray, scaled by the sun's angular radius,
    // independent of the arbitrary light-camera pullback (cascadeNear).
    float layer = float(cascade);
    float randomAngle = interleavedGradientNoise(gl_FragCoord.xy) * 6.28318530718;
    vec2 baseDir = vec2(cos(randomAngle), sin(randomAngle));

    int blockerSamples = clamp(pcssBlockerSamples, 4, 64);
    float cascadeNear = csmEnabled ? dirShadowCascadeNear[cascade] : dirShadowNearPlane;
    float cascadeFar = csmEnabled ? dirShadowCascadeFar[cascade] : dirShadowFarPlane;
    float cascadeWidth = csmEnabled ? max(dirShadowCascadeWidth[cascade], 0.001) : max(dirShadowFrustumWidth, 0.001);
    float depthRange = max(cascadeFar - cascadeNear, 0.001);
    float lightWorldSize = max(pcssLightWorldSize, 0.0);
    // Convert configured emitter width (default ~0.4m) into an angular tangent (~0.032 rad -> ~1.8 deg).
    float lightAngularTan = lightWorldSize * 0.08;

    // Step 1: Blocker Search across a world-space footprint around the receiver.
    const float maxSearchRadius = 0.08;
    float searchRadiusWorld = max(lightWorldSize, lightAngularTan * 12.0);
    float searchRadius = clamp(searchRadiusWorld / cascadeWidth, texelSize.x * 1.5, maxSearchRadius);
    float avgBlockerDepth = findBlocker(layer, projCoords.xy, currentDepth, dz_duv, bias, searchRadius, blockerSamples, baseDir);

    // No occluder found -> fully lit
    if (avgBlockerDepth < 0.0)
        return 0.0;

    // Step 2: Orthographic Penumbra Estimation (contact hardening + linear growth with gap)
    float blockerGapWorld = max(currentDepth - avgBlockerDepth, 0.0) * depthRange;
    float penumbraWorld = blockerGapWorld * lightAngularTan;
    float penumbraRadius = clamp(penumbraWorld / cascadeWidth, 0.0, maxSearchRadius);

    if (penumbraRadius <= texelSize.x * 0.5) {
        float lightFactor = csmEnabled ? texture(csmShadowMap, vec4(projCoords.xy, layer, currentDepth - bias))
                                       : texture(legacyShadowMap, vec3(projCoords.xy, currentDepth - bias));
        return 1.0 - lightFactor;
    }

    // Step 3: Variable-radius PCF over single-texel depth comparisons
    float shadow = 0.0;
    int pcfSamples = clamp(pcssPCFSamples, 4, 64);

    float invSamples = 1.0 / float(pcfSamples);
    float rSq = 0.5 * invSamples;
    vec2 dir = baseDir;
    float receiverBase = currentDepth - bias;

    for (int i = 0; i < pcfSamples; ++i) {
        float r = sqrt(rSq);
        rSq += invSamples;
        vec2 offset = dir * (r * penumbraRadius);

        dir = vec2(dir.x * kPCSSGoldenCos - dir.y * kPCSSGoldenSin, dir.x * kPCSSGoldenSin + dir.y * kPCSSGoldenCos);

        float receiverDepth = receiverBase + receiverPlaneDepthOffset(dz_duv, offset, bias);
        float lightFactor = sampleShadowDepthNearest(layer, projCoords.xy + offset, receiverDepth);
        shadow += (1.0 - lightFactor);
    }

    return shadow * invSamples;
}

float calcDirShadow(vec3 normal, vec3 lightDir, float receiverNdotL) {
    float viewDistance = csmEnabled ? -((csmViewMatrix * vec4(FragPos, 1.0)).z) : 0.0;
    int cascadeCount = clamp(dirShadowCascadeCount, 1, 4);
    float maxShadowDist = dirShadowCascadeSplits[cascadeCount - 1];
    if (csmEnabled && viewDistance > maxShadowDist)
        return 0.0;

    int cascade = getDirCascade(viewDistance);
    vec3 projCoords = projectDirShadowCoords(cascade);
    // Keep dFdx/dFdy in uniform control flow, then skip expensive blocker/PCF taps for back-facing surfaces.
    vec2 dz_duv = getReceiverPlaneDepthBias(projCoords);
    if (receiverNdotL <= 0.0)
        return 0.0;

    float shadow = evalCascadeShadow(cascade, projCoords, dz_duv, normal, lightDir);

    if (csmEnabled) {
        if (cascade + 1 < cascadeCount) {
            float nearSplit = (cascade == 0) ? 0.0 : dirShadowCascadeSplits[cascade - 1];
            float farSplit = dirShadowCascadeSplits[cascade];
            float blendBand = max((farSplit - nearSplit) * 0.1, 0.001);
            float blendFactor = smoothstep(farSplit - blendBand, farSplit, viewDistance);

            // Compute next-cascade projection/derivatives unconditionally so dFdx/dFdy
            // stay in uniform control flow; evaluate the expensive PCF/PCSS only when blending.
            vec3 nextProjCoords = projectDirShadowCoords(cascade + 1);
            vec2 nextDzDuv = getReceiverPlaneDepthBias(nextProjCoords);

            if (blendFactor > 0.0) {
                float nextShadow = evalCascadeShadow(cascade + 1, nextProjCoords, nextDzDuv, normal, lightDir);
                shadow = mix(shadow, nextShadow, blendFactor);
            }
        } else {
            // Smoothly fade out directional shadows near the end of the farthest cascade.
            float fadeStart = maxShadowDist * 0.9;
            float fadeFactor = 1.0 - smoothstep(fadeStart, maxShadowDist, viewDistance);
            shadow *= fadeFactor;
        }
    }

    return shadow;
}
