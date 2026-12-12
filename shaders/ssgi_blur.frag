#version 430 core

out vec4 BlurredIndirectLight;

in vec2 TexCoords;

uniform sampler2D ssgiInput;
uniform sampler2D gNormalDepth;
uniform mat4 inverseProjection;
uniform bool orthographicProjection;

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
    vec4 centerData = texture(gNormalDepth, TexCoords);
    float centerDepth = centerData.a;
    if (centerDepth <= 0.0) {
        BlurredIndirectLight = vec4(0.0);
        return;
    }

    float centerNormalLength = length(centerData.rgb);
    if (centerNormalLength < 0.5) {
        BlurredIndirectLight = vec4(0.0);
        return;
    }
    vec3 centerNormal = centerData.rgb / centerNormalLength;
    vec3 centerPos = reconstructViewPosition(TexCoords, centerDepth);

    // Use the input texture's actual half-resolution dimensions.
    vec2 texel = 1.0 / vec2(textureSize(ssgiInput, 0));

    // Scale plane-distance tolerance with depth to reduce far-field quantization noise.
    float planeThreshold = max(0.03, centerDepth * 0.015);
    float invTwoSigmaSq = 1.0 / (2.0 * planeThreshold * planeThreshold);

    vec3 weightedLight = vec3(0.0);
    float totalWeight = 0.0;

    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            vec2 offset = vec2(x, y);
            vec2 sampleUV = TexCoords + offset * texel;
            if (any(lessThan(sampleUV, vec2(0.0))) || any(greaterThan(sampleUV, vec2(1.0))))
                continue;

            vec4 sampleData = texture(gNormalDepth, sampleUV);
            float sampleDepth = sampleData.a;
            if (sampleDepth <= 0.0)
                continue;

            float sampleNormalLength = length(sampleData.rgb);
            if (sampleNormalLength < 0.5)
                continue;
            vec3 sampleNormal = sampleData.rgb / sampleNormalLength;
            vec3 samplePos = reconstructViewPosition(sampleUV, sampleDepth);

            // Measure distance from the center pixel's tangent plane.
            float planeDist = abs(dot(samplePos - centerPos, centerNormal));
            float planeWeight = exp(-(planeDist * planeDist) * invTwoSigmaSq);

            float depthDifference = abs(sampleDepth - centerDepth);
            float depthThreshold = max(0.025, centerDepth * 0.0125);
            float depthWeight = exp(-(depthDifference * depthDifference) / (2.0 * depthThreshold * depthThreshold));

            float normalWeight = pow(max(dot(sampleNormal, centerNormal), 0.0), 16.0);
            float spatialWeight = exp(-dot(offset, offset) * 0.25);

            float weight = planeWeight * depthWeight * normalWeight * spatialWeight;
            weightedLight += texture(ssgiInput, sampleUV).rgb * weight;
            totalWeight += weight;
        }
    }

    BlurredIndirectLight = vec4(weightedLight / max(totalWeight, 0.0001), 1.0);
}
