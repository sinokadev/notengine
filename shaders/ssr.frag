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
uniform bool radianceDisplayEncoded;

const int BINARY_SEARCH_STEPS = 8;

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

float depthDifference(vec3 viewPosition, vec2 uv) {
    float sceneDepth = texture(gNormalDepth, uv).a;
    return -viewPosition.z - sceneDepth;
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
    vec3 I = normalize(viewPos);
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
    vec2 startPixel = (startClip.xy / startClip.w * 0.5 + 0.5) * screenSize;
    vec2 endPixel = (endClip.xy / endClip.w * 0.5 + 0.5) * screenSize;
    vec2 deltaPixel = endPixel - startPixel;
    float maxAxisPixels = max(abs(deltaPixel.x), abs(deltaPixel.y));
    int stepCount = max(1, int(ceil(maxAxisPixels * 1.5)));
    float startDepth = -rayOrigin.z;
    float endDepth = -rayEnd.z;
    float invStartZ = 1.0 / max(startDepth, 0.0001);
    float invEndZ = 1.0 / max(endDepth, 0.0001);
    float previousT = 0.0;
    float hitDistance = 0.0;
    vec2 hitUV = vec2(0.0);
    bool hit = false;

    for (int step = 1; step <= stepCount; ++step) {
        float currentT = float(step) / float(stepCount);
        vec2 currentPixel = mix(startPixel, endPixel, currentT);
        vec2 sampleUV = currentPixel / screenSize;
        if (any(lessThanEqual(sampleUV, vec2(0.0))) || any(greaterThanEqual(sampleUV, vec2(1.0)))) {
            break;
        }

        float inverseRayDepth = mix(invStartZ, invEndZ, currentT);
        float rayDepth = orthographicProjection ? mix(startDepth, endDepth, currentT) : 1.0 / max(inverseRayDepth, 0.000001);
        float sceneDepth = texture(gNormalDepth, sampleUV).a;
        float thickness = clamp(surfaceDepth * 0.02, 0.08, 0.45);
        float delta = rayDepth - sceneDepth;
        if (sceneDepth > 0.0 && delta > 0.0 && delta <= thickness) {
            float lowT = previousT;
            float highT = currentT;
            for (int refine = 0; refine < BINARY_SEARCH_STEPS; ++refine) {
                float middleT = (lowT + highT) * 0.5;
                vec2 middlePixel = mix(startPixel, endPixel, middleT);
                vec2 middleUV = middlePixel / screenSize;
                float inverseMiddleDepth = mix(invStartZ, invEndZ, middleT);
                float middleDepth = orthographicProjection ? mix(startDepth, endDepth, middleT) : 1.0 / max(inverseMiddleDepth, 0.000001);
                vec3 middlePosition = reconstructViewPosition(middleUV, middleDepth);
                float middleDelta = depthDifference(middlePosition, middleUV);
                if (middleDelta > 0.0) {
                    highT = middleT;
                } else {
                    lowT = middleT;
                }
            }

            float hitT = (lowT + highT) * 0.5;
            hitUV = mix(startPixel, endPixel, hitT) / screenSize;
            float inverseHitDepth = mix(invStartZ, invEndZ, hitT);
            float hitDepth = orthographicProjection ? mix(startDepth, endDepth, hitT) : 1.0 / max(inverseHitDepth, 0.000001);
            vec3 refinedPosition = reconstructViewPosition(hitUV, hitDepth);
            hitDistance = length(refinedPosition - rayOrigin);
            float refinedSceneDepth = texture(gNormalDepth, hitUV).a;
            float refinedDelta = -refinedPosition.z - refinedSceneDepth;
            hit = refinedSceneDepth > 0.0 && refinedDelta >= 0.0 && refinedDelta <= thickness;
            if (hit) {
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
    if (radianceDisplayEncoded) {
        reflectedRadiance = pow(max(reflectedRadiance, vec3(0.0)), vec3(2.2));
    }
    Reflection = vec4(reflectedRadiance, hitMask);
}
