#version 430 core

in vec2 TexCoords;
out vec4 BlurredReflection;

uniform sampler2D ssrInput;
uniform sampler2D gNormalDepth;
uniform sampler2D gRoughness;

void main() {
    vec4 centerGeometry = texture(gNormalDepth, TexCoords);
    if (centerGeometry.a <= 0.0 || length(centerGeometry.rgb) < 0.5) {
        BlurredReflection = vec4(0.0);
        return;
    }

    vec3 centerNormal = normalize(centerGeometry.rgb);
    float centerDepth = centerGeometry.a;
    float roughness = clamp(texture(gRoughness, TexCoords).r, 0.0, 1.0);
    vec4 centerReflection = texture(ssrInput, TexCoords);
    if (roughness <= 0.05) {
        BlurredReflection = centerReflection;
        return;
    }

    float blurRadius = smoothstep(0.05, 1.0, roughness) * 2.5;
    float grazingScale = mix(2.0, 1.0, clamp(centerNormal.z, 0.0, 1.0));
    vec2 texel = blurRadius * grazingScale / vec2(textureSize(ssrInput, 0));
    vec3 colorSum = vec3(0.0);
    float maskSum = 0.0;
    float totalWeight = 0.0;

    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            vec2 uv = TexCoords + vec2(x, y) * texel;
            if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
                continue;
            vec4 geometry = texture(gNormalDepth, uv);
            float normalLength = length(geometry.rgb);
            if (geometry.a <= 0.0 || normalLength < 0.5)
                continue;

            float depthDelta = abs(geometry.a - centerDepth);
            float depthWeight = exp(-depthDelta / max(0.03, centerDepth * 0.015));
            float normalWeight = pow(max(dot(centerNormal, geometry.rgb / normalLength), 0.0), 16.0);
            vec2 offset = vec2(x, y);
            float spatialWeight = exp(-dot(offset, offset) * 0.125);
            float weight = depthWeight * normalWeight * spatialWeight;
            vec4 sampleReflection = texture(ssrInput, uv);
            colorSum += sampleReflection.rgb * sampleReflection.a * weight;
            maskSum += sampleReflection.a * weight;
            totalWeight += weight;
        }
    }

    float hitMask = maskSum / max(totalWeight, 0.0001);
    vec3 reflectionColor = colorSum / max(maskSum, 0.0001);
    BlurredReflection = vec4(reflectionColor, hitMask);
}
