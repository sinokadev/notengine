#version 430 core

out float AmbientOcclusion;

in vec2 TexCoords;

uniform sampler2D gNormalDepth;
uniform sampler2D noiseTexture;
uniform vec3 samples[32];
uniform int sampleCount;
uniform mat4 projection;
uniform mat4 inverseProjection;
uniform vec2 screenSize;
uniform bool orthographicProjection;

const float SAMPLE_RADIUS = 0.6;
const float DEPTH_BIAS = 0.025;

vec3 reconstructViewPosition(vec2 uv, float depth) {
    vec4 clipPosition = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec4 viewRay = inverseProjection * clipPosition;
    viewRay.xyz /= max(abs(viewRay.w), 0.00001);
    if (orthographicProjection) {
        viewRay.z = -depth;
        return viewRay.xyz;
    }
    return viewRay.xyz * (depth / max(-viewRay.z, 0.00001));
}

void main() {
    vec4 packedData = texture(gNormalDepth, TexCoords);
    float depth = packedData.a;
    if (depth <= 0.0) {
        AmbientOcclusion = 1.0;
        return;
    }

    float normalLength = length(packedData.rgb);
    if (normalLength < 0.5) {
        AmbientOcclusion = 1.0;
        return;
    }
    vec3 position = reconstructViewPosition(TexCoords, depth);
    vec3 normal = packedData.rgb / normalLength;
    vec3 randomVector = texture(noiseTexture, TexCoords * screenSize * 0.25).xyz;
    vec3 tangentCandidate = randomVector - normal * dot(randomVector, normal);
    if (dot(tangentCandidate, tangentCandidate) < 0.0001) {
        vec3 helper = abs(normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        tangentCandidate = cross(helper, normal);
    }
    vec3 tangent = normalize(tangentCandidate);
    vec3 bitangent = cross(normal, tangent);

    // Pre-project the scaled TBN basis once per pixel so each sample avoids mat3 + mat4 multiplies.
    vec3 scaledT = tangent * SAMPLE_RADIUS;
    vec3 scaledB = bitangent * SAMPLE_RADIUS;
    vec3 scaledN = normal * SAMPLE_RADIUS;
    vec4 baseClip = projection * vec4(position, 1.0);
    vec4 clipT = projection * vec4(scaledT, 0.0);
    vec4 clipB = projection * vec4(scaledB, 0.0);
    vec4 clipN = projection * vec4(scaledN, 0.0);
    vec3 basisZ = vec3(scaledT.z, scaledB.z, scaledN.z);

    float occlusion = 0.0;
    for (int i = 0; i < sampleCount; ++i) {
        vec3 s = samples[i];
        vec4 projected = baseClip + clipT * s.x + clipB * s.y + clipN * s.z;
        if (projected.w <= 0.0) {
            continue;
        }
        vec2 sampleUV = (projected.xy / projected.w) * 0.5 + 0.5;
        if (any(lessThan(sampleUV, vec2(0.0))) || any(greaterThan(sampleUV, vec2(1.0)))) {
            continue;
        }

        float sampleDepth = texture(gNormalDepth, sampleUV).a;
        if (sampleDepth <= 0.0) {
            continue;
        }

        float sampleViewZ = position.z + dot(basisZ, s);
        float rangeWeight = smoothstep(0.0, 1.0, SAMPLE_RADIUS / max(abs(depth - sampleDepth), 0.0001));
        float blocked = sampleDepth < -sampleViewZ - DEPTH_BIAS ? 1.0 : 0.0;
        occlusion += blocked * rangeWeight;
    }

    AmbientOcclusion = clamp(1.0 - occlusion / float(sampleCount), 0.0, 1.0);
}
