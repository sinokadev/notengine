#version 430 core

out vec4 IndirectLight;

in vec2 TexCoords;

uniform sampler2D gNormalDepth;
uniform sampler2D radianceMap;
uniform mat4 projection;
uniform mat4 inverseProjection;
uniform float radius;
uniform bool orthographicProjection;

#define PI 3.14159265359
const int RAY_COUNT = 6;
const int STEP_COUNT = 8;
const int BINARY_SEARCH_STEPS = 3;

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

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec4 centerData = texture(gNormalDepth, TexCoords);
    float centerDepth = centerData.a;
    if (centerDepth <= 0.0) {
        IndirectLight = vec4(0.0);
        return;
    }

    vec3 normal = centerData.rgb;
    float normalLength = length(normal);
    if (normalLength < 0.5) {
        IndirectLight = vec4(0.0);
        return;
    }
    normal /= normalLength;
    vec3 origin = reconstructViewPosition(TexCoords, centerDepth);

    vec3 helper = abs(normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    vec3 tangent = normalize(cross(helper, normal));
    vec3 bitangent = cross(normal, tangent);
    mat3 basis = mat3(tangent, bitangent, normal);

    float noise = interleavedGradientNoise(gl_FragCoord.xy);
    float invRayCount = 1.0 / float(RAY_COUNT);
    float invStepCount = 1.0 / float(STEP_COUNT);

    float stepSize = radius * invStepCount;
    // Hoist loop-invariant origin bias and clip-space origin outside both loops.
    float originBias = max(0.01, centerDepth * 0.001);
    float intersectionBias = max(0.004, centerDepth * 0.0004);
    float minHitDistance = originBias * 2.0;
    vec3 biasedOrigin = origin + normal * originBias;
    vec4 clipOrigin = projection * vec4(biasedOrigin, 1.0);

    vec3 radianceSum = vec3(0.0);
    float hitCount = 0.0;
    for (int ray = 0; ray < RAY_COUNT; ++ray) {
        float u = (float(ray) + 0.5) * invRayCount;
        float phi = 2.0 * PI * fract(float(ray) * 0.61803398875 + noise);
        float cosTheta = sqrt(1.0 - u);
        float sinTheta = sqrt(u);
        vec3 rayDirection = basis * vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);

        // Project ray endpoint delta once per ray instead of mat4*vec4 on every march step.
        vec3 raySpan = rayDirection * radius;
        vec4 clipDelta = projection * vec4(raySpan, 0.0);
        float stepJitter = fract(noise + float(ray) * 0.7548776662);
        vec3 rayRadiance = vec3(0.0);
        float prevT = 0.0;
        bool prevInFront = true;

        for (int step = 1; step <= STEP_COUNT; ++step) {
            float t = (float(step) - stepJitter) * invStepCount;
            vec4 projected = clipOrigin + clipDelta * t;
            if (projected.w <= 0.0)
                break;

            vec2 sampleUV = (projected.xy / projected.w) * 0.5 + 0.5;
            if (any(lessThan(sampleUV, vec2(0.0))) || any(greaterThan(sampleUV, vec2(1.0))))
                break;

            vec4 hitData = texture(gNormalDepth, sampleUV);
            float sceneDepth = hitData.a;
            if (sceneDepth <= 0.0) {
                prevT = t;
                prevInFront = true;
                continue;
            }

            float distanceAlongRay = radius * t;
            float rayDepth = -(biasedOrigin.z + raySpan.z * t);
            float depthDelta = rayDepth - sceneDepth;
            if (depthDelta <= intersectionBias) {
                prevT = t;
                prevInFront = true;
                continue;
            }

            float thickness = clamp(max(max(centerDepth * 0.015, distanceAlongRay * 0.15), stepSize * 0.5), 0.12, 0.75);
            if (!prevInFront && depthDelta > thickness) {
                prevT = t;
                continue;
            }

            // Refine the crossing interval [prevT, t] with binary search so coarse steps do not overshoot surfaces.
            float hitT = t;
            vec2 hitUV = sampleUV;
            vec4 refinedData = hitData;
            float refinedDelta = depthDelta;
            if (prevInFront) {
                float lo = prevT;
                float hi = t;
                for (int refine = 0; refine < BINARY_SEARCH_STEPS; ++refine) {
                    float mid = 0.5 * (lo + hi);
                    vec4 midProjected = clipOrigin + clipDelta * mid;
                    if (midProjected.w <= 0.0) {
                        lo = mid;
                        continue;
                    }
                    vec2 midUV = (midProjected.xy / midProjected.w) * 0.5 + 0.5;
                    vec4 midData = texture(gNormalDepth, midUV);
                    float midSceneDepth = midData.a;
                    float midRayDepth = -(biasedOrigin.z + raySpan.z * mid);
                    float midDelta = midRayDepth - midSceneDepth;
                    if (midSceneDepth > 0.0 && midDelta > intersectionBias) {
                        hi = mid;
                        hitUV = midUV;
                        refinedData = midData;
                        refinedDelta = midDelta;
                    } else {
                        lo = mid;
                    }
                }
                hitT = hi;
            }

            float hitDistance = radius * hitT;
            float refinedThickness = clamp(max(max(centerDepth * 0.015, hitDistance * 0.15), stepSize * 0.5), 0.12, 0.75);
            if (refinedData.a > 0.0 && refinedDelta > intersectionBias && refinedDelta <= refinedThickness && hitDistance > minHitDistance) {
                float hitNormalLength = length(refinedData.rgb);
                if (hitNormalLength > 0.5) {
                    vec3 hitNormal = refinedData.rgb / hitNormalLength;
                    float facing = dot(hitNormal, -rayDirection);
                    if (facing > -0.25) {
                        float facingWeight = smoothstep(-0.25, 0.1, facing);
                        float distFade = 1.0 - smoothstep(0.7, 1.0, hitT);
                        vec2 edgeDist = smoothstep(vec2(0.0), vec2(0.08), hitUV) * (1.0 - smoothstep(vec2(0.92), vec2(1.0), hitUV));
                        float edgeFade = edgeDist.x * edgeDist.y;

                        vec3 hitRadiance = max(texture(radianceMap, hitUV).rgb, vec3(0.0));
                        // Clamp extreme specular spikes in radianceMap to prevent diffuse bounce fireflies.
                        float hitLuma = dot(hitRadiance, vec3(0.2126, 0.7152, 0.0722));
                        const float maxHitLuma = 4.0;
                        if (hitLuma > maxHitLuma) {
                            hitRadiance *= maxHitLuma / hitLuma;
                        }
                        rayRadiance = hitRadiance * distFade * edgeFade * facingWeight;
                        hitCount += 1.0;
                        break;
                    }
                }
            }

            // Continue marching past thin foreground occluders rather than terminating the ray early.
            prevT = t;
            prevInFront = false;
        }

        radianceSum += rayRadiance;
    }

    IndirectLight = vec4(radianceSum * invRayCount, hitCount * invRayCount);
}
