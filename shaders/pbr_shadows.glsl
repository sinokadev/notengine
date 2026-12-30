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

    float shadow = 0.0;
    int sampleCount = 0;
    for (int x = -pcfSteps; x <= pcfSteps; ++x) {
        vec3 offsetX = tangent * (float(x) * tapSpread);
        for (int y = -pcfSteps; y <= pcfSteps; ++y) {
            vec3 sampleDir = normalize(direction + offsetX + bitangent * (float(y) * tapSpread));

            float denom = dot(sampleDir, normal);
            float sampleDist = distanceToLight;
            if (denom < -0.001 && planeNumerator < 0.0) {
                float projectedDist = planeNumerator / denom;
                // Keep (sampleDist - worldBias) <= distanceToLight so taps never self-occlude
                sampleDist = clamp(projectedDist, minSampleDist, maxSampleDist);
            }

            float sampleCompareDepth = clamp((sampleDist - worldBias) * invFarPlane, 0.0, 1.0);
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

float findBlocker(int cascade, vec2 uv, float currentDepth, vec2 dz_duv, float bias, float searchRadius, int sampleCount, float randomAngle,
                   ivec2 mapSize) {
    int blockerCount = 0;
    float blockerSum = 0.0;

    const float goldenAngle = 2.39996323;
    float cosRot = cos(randomAngle);
    float sinRot = sin(randomAngle);
    float cosStep = cos(goldenAngle);
    float sinStep = sin(goldenAngle);
    float cosA = 1.0;
    float sinA = 0.0;

    for (int i = 0; i < sampleCount; ++i) {
        float r = sqrt((float(i) + 0.5) / float(sampleCount));
        vec2 dir = vec2(cosA * cosRot - sinA * sinRot, sinA * cosRot + cosA * sinRot);
        vec2 offset = dir * (r * searchRadius);

        // Advance golden-angle rotation by a fixed step (no per-sample trig).
        float nextCosA = cosA * cosStep - sinA * sinStep;
        float nextSinA = sinA * cosStep + cosA * sinStep;
        cosA = nextCosA;
        sinA = nextSinA;

        vec2 sampleUV = uv + offset;
        if (any(lessThan(sampleUV, vec2(0.0))) || any(greaterThan(sampleUV, vec2(1.0))))
            continue;

        ivec2 texelCoord = clamp(ivec2(sampleUV * vec2(mapSize)), ivec2(0), mapSize - 1);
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
float sampleShadowDepthNearest(int cascade, vec2 uv, float receiverDepth, ivec2 mapSize) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
        return 1.0;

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
    // Keep search compact to reduce cache misses (0.5 covered large map regions); 0.1 preserves local penumbra.
    float maxSearchRadius = 0.1;
    searchRadius = clamp(searchRadius, min(texelSize.x * 0.5, maxSearchRadius), maxSearchRadius);
    float avgBlockerDepth =
        findBlocker(cascade, projCoords.xy, currentDepth, dz_duv, bias, searchRadius, blockerSamples, randomAngle, mapSize);

    // No occluder found -> fully lit
    if (avgBlockerDepth < 0.0)
        return 0.0;

    // Step 2: Penumbra Estimation (Fernando PCSS formula)
    float blockerDistance = cascadeNear + avgBlockerDepth * depthRange;
    float penumbraWorld = lightWorldSize * max(receiverDistance - blockerDistance, 0.0) / max(blockerDistance, 0.001);
    float penumbraRadius = penumbraWorld / cascadeWidth;
    penumbraRadius = clamp(penumbraRadius, 0.0, 0.5);

    if (penumbraRadius <= texelSize.x * 0.5) {
        float centerDepth = sampleShadowDepthNearest(cascade, projCoords.xy, currentDepth - bias, mapSize);
        return 1.0 - centerDepth;
    }

    // Step 3: Variable-radius PCF over single-texel depth comparisons
    float shadow = 0.0;
    int pcfSamples = clamp(pcssPCFSamples, 4, 64);

    const float goldenAngle = 2.39996323;
    float cosRot = cos(randomAngle);
    float sinRot = sin(randomAngle);
    float cosStep = cos(goldenAngle);
    float sinStep = sin(goldenAngle);
    float cosA = 1.0;
    float sinA = 0.0;

    for (int i = 0; i < pcfSamples; ++i) {
        float r = sqrt((float(i) + 0.5) / float(pcfSamples));
        vec2 dir = vec2(cosA * cosRot - sinA * sinRot, sinA * cosRot + cosA * sinRot);
        vec2 offset = dir * (r * penumbraRadius);

        float nextCosA = cosA * cosStep - sinA * sinStep;
        float nextSinA = sinA * cosStep + cosA * sinStep;
        cosA = nextCosA;
        sinA = nextSinA;

        float receiverDepth = currentDepth + receiverPlaneDepthOffset(dz_duv, offset, bias) - bias;
        float lightFactor = sampleShadowDepthNearest(cascade, projCoords.xy + offset, receiverDepth, mapSize);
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
        float viewDistance = -((csmViewMatrix * vec4(FragPos, 1.0)).z);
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
    }

    return shadow;
}
