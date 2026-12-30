#version 430 core

in vec2 TexCoords;
out vec4 Reflection;

uniform sampler2D gNormalDepth;
uniform sampler2D radianceMap;
uniform mat4 projection;
uniform mat4 inverseProjection;
uniform float maxDistance;
uniform float nearPlane;
uniform bool orthographicProjection;
uniform bool radianceAvailable;

const int BINARY_SEARCH_STEPS = 5;

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

vec3 reconstructViewPosition(vec2 uv, float depth) {
    vec4 clipPosition = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec4 viewRay = inverseProjection * clipPosition;
    vec3 viewPoint = viewRay.xyz / max(abs(viewRay.w), 0.00001);
    if (orthographicProjection) {
        viewPoint.z = -depth;
        return viewPoint;
    }
    return viewPoint * (depth / max(-viewPoint.z, 0.00001));
}

void main() {
    if (!radianceAvailable) {
        Reflection = vec4(0.0);
        return;
    }

    vec4 surface = texture(gNormalDepth, TexCoords);
    float surfaceDepth = surface.a;
    float normalLength = length(surface.rgb);
    if (surfaceDepth <= 0.0 || normalLength < 0.5) {
        Reflection = vec4(0.0);
        return;
    }

    vec3 viewPos = reconstructViewPosition(TexCoords, surfaceDepth);
    vec3 viewNormal = surface.rgb / normalLength;
    vec3 I = orthographicProjection ? vec3(0.0, 0.0, -1.0) : normalize(viewPos);
    vec3 R = normalize(reflect(I, viewNormal));
    float viewNormalDot = max(dot(-I, viewNormal), 0.0);
    float grazingFade = smoothstep(0.02, 0.25, viewNormalDot);

    if (R.z > 0.0) {
        Reflection = vec4(0.0);
        return;
    }

    float startBias = max(0.08, surfaceDepth * 0.008);
    vec3 rayOrigin = viewPos + viewNormal * startBias;
    float maxRayDistance = max(maxDistance, 0.01);
    float rayEndDistance = maxRayDistance;
    float clipZ = -max(nearPlane, 0.0001);
    vec3 rayEnd = rayOrigin + R * rayEndDistance;
    if (rayEnd.z > clipZ && R.z > 0.0) {
        rayEndDistance = clamp((clipZ - rayOrigin.z) / R.z, 0.0, maxRayDistance);
        rayEnd = rayOrigin + R * rayEndDistance;
    }

    vec2 screenSize = vec2(textureSize(gNormalDepth, 0));
    vec4 startClip = projection * vec4(rayOrigin, 1.0);
    vec4 endClip = projection * vec4(rayEnd, 1.0);
    if (startClip.w <= 0.0 || endClip.w <= 0.0) {
        Reflection = vec4(0.0);
        return;
    }

    vec2 startUV = startClip.xy / startClip.w * 0.5 + 0.5;
    vec2 endUV = endClip.xy / endClip.w * 0.5 + 0.5;
    vec2 deltaUV = endUV - startUV;
    vec2 deltaPixel = deltaUV * screenSize;
    float maxAxisPixels = max(abs(deltaPixel.x), abs(deltaPixel.y));
    const int kMaxSsrSteps = 64;
    int stepCount = clamp(int(ceil(min(maxAxisPixels * 0.5, float(kMaxSsrSteps)))), 1, kMaxSsrSteps);

    float startDepth = -rayOrigin.z;
    float endDepth = -rayEnd.z;
    float invStartZ = 1.0 / max(startDepth, 0.0001);
    float invEndZ = 1.0 / max(endDepth, 0.0001);
    float invSteps = 1.0 / float(stepCount);
    float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    float thickness = clamp(surfaceDepth * 0.02, 0.08, 0.45);

    float previousT = 0.0;
    float hitDistance = 0.0;
    vec2 hitUV = vec2(0.0);
    bool hit = false;

    for (int step = 1; step <= stepCount; ++step) {
        float currentT = (float(step) - jitter) * invSteps;
        vec2 sampleUV = startUV + deltaUV * currentT;
        if (any(lessThanEqual(sampleUV, vec2(0.0))) || any(greaterThanEqual(sampleUV, vec2(1.0)))) {
            break;
        }

        float rayDepth = orthographicProjection ? mix(startDepth, endDepth, currentT) : 1.0 / max(mix(invStartZ, invEndZ, currentT), 0.000001);
        float sceneDepth = texture(gNormalDepth, sampleUV).a;
        float delta = rayDepth - sceneDepth;
        if (sceneDepth > 0.0 && delta > 0.0 && delta <= thickness) {
            float lowT = previousT;
            float highT = currentT;
            for (int refine = 0; refine < BINARY_SEARCH_STEPS; ++refine) {
                float middleT = (lowT + highT) * 0.5;
                vec2 middleUV = startUV + deltaUV * middleT;
                float middleDepth =
                    orthographicProjection ? mix(startDepth, endDepth, middleT) : 1.0 / max(mix(invStartZ, invEndZ, middleT), 0.000001);
                float middleSceneDepth = texture(gNormalDepth, middleUV).a;
                if (middleDepth - middleSceneDepth > 0.0) {
                    highT = middleT;
                } else {
                    lowT = middleT;
                }
            }

            float hitT = (lowT + highT) * 0.5;
            hitUV = startUV + deltaUV * hitT;
            float hitDepth = orthographicProjection ? mix(startDepth, endDepth, hitT) : 1.0 / max(mix(invStartZ, invEndZ, hitT), 0.000001);
            float refinedSceneDepth = texture(gNormalDepth, hitUV).a;
            float refinedDelta = hitDepth - refinedSceneDepth;
            hit = refinedSceneDepth > 0.0 && refinedDelta >= 0.0 && refinedDelta <= thickness;
            if (hit) {
                vec3 refinedPosition = reconstructViewPosition(hitUV, hitDepth);
                hitDistance = length(refinedPosition - rayOrigin);
                break;
            }
        }
        previousT = currentT;
    }

    if (!hit) {
        Reflection = vec4(0.0);
        return;
    }

    vec2 edgeDistance = min(hitUV, 1.0 - hitUV);
    float edgeFade = smoothstep(0.0, 0.08, edgeDistance.x) * smoothstep(0.0, 0.08, edgeDistance.y);
    float directionFade = smoothstep(0.0, 0.12, -R.z);
    float distanceFade = 1.0 - smoothstep(maxRayDistance * 0.65, maxRayDistance, hitDistance);
    float hitMask = clamp(edgeFade * directionFade * distanceFade * grazingFade, 0.0, 1.0);
    vec3 reflectedRadiance = texture(radianceMap, hitUV).rgb;
    Reflection = vec4(reflectedRadiance, hitMask);
}
