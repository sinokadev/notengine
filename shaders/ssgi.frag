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

    // Hoist loop-invariant origin bias and clip-space origin outside both loops.
    float originBias = max(0.005, centerDepth * 0.0005);
    float intersectionBias = max(0.002, centerDepth * 0.0002);
    float minHitDistance = originBias * 2.0;
    vec3 biasedOrigin = origin + normal * originBias;
    vec4 clipOrigin = projection * vec4(biasedOrigin, 1.0);

    vec3 radianceSum = vec3(0.0);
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
            if (sceneDepth <= 0.0)
                continue;

            float distanceAlongRay = radius * t;
            float rayDepth = -(biasedOrigin.z + raySpan.z * t);
            float depthDelta = rayDepth - sceneDepth;
            float thickness = clamp(max(centerDepth * 0.0015, distanceAlongRay * 0.025), 0.015, 0.12);
            if (depthDelta > thickness) {
                break;
            }
            if (depthDelta > intersectionBias && depthDelta <= thickness) {
                float hitNormalLength = length(hitData.rgb);
                if (hitNormalLength > 0.5 && distanceAlongRay > minHitDistance) {
                    vec3 hitNormal = hitData.rgb / hitNormalLength;
                    if (dot(hitNormal, -rayDirection) > 0.05) {
                        float distFade = 1.0 - smoothstep(0.35, 1.0, t);
                        vec2 edgeDist = smoothstep(vec2(0.0), vec2(0.08), sampleUV) * (1.0 - smoothstep(vec2(0.92), vec2(1.0), sampleUV));
                        float edgeFade = edgeDist.x * edgeDist.y;

                        rayRadiance = texture(radianceMap, sampleUV).rgb * distFade * edgeFade;
                        break;
                    }
                }
            }
        }

        radianceSum += rayRadiance;
    }

    IndirectLight = vec4(radianceSum * invRayCount, 1.0);
}
