#version 430 core

out float BlurredAO;

in vec2 TexCoords;

uniform sampler2D ssaoInput;
uniform sampler2D gNormalDepth;
uniform vec2 screenSize;

void main() {
    vec2 texel = 1.0 / screenSize;
    vec4 centerData = texture(gNormalDepth, TexCoords);
    float centerDepth = centerData.a;
    float centerNormalLength = length(centerData.rgb);
    if (centerDepth <= 0.0 || centerNormalLength < 0.5) {
        BlurredAO = 1.0;
        return;
    }
    vec3 centerNormal = centerData.rgb / centerNormalLength;
    float weightedAO = 0.0;
    float totalWeight = 0.0;

    float depthThreshold = max(0.025, centerDepth * 0.0125);
    float invTwoSigmaSq = -0.5 / (depthThreshold * depthThreshold);

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 uv = TexCoords + vec2(x, y) * texel;
            if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
                continue;
            }

            vec4 sampleData = texture(gNormalDepth, uv);
            float sampleNormalLength = length(sampleData.rgb);
            if (sampleData.a <= 0.0 || sampleNormalLength < 0.5) {
                continue;
            }

            float depthDelta = sampleData.a - centerDepth;
            float depthWeight = exp((depthDelta * depthDelta) * invTwoSigmaSq);

            // Avoid pow(x, 16.0) transcendents by squaring 4 times.
            float nw = max(dot(sampleData.rgb / sampleNormalLength, centerNormal), 0.0);
            nw *= nw;
            nw *= nw;
            nw *= nw;
            nw *= nw;

            // Precomputed exp(-0.25 * (x*x + y*y)) for 3x3 taps.
            float spatialWeight = (x == 0 && y == 0) ? 1.0 : ((x == 0 || y == 0) ? 0.77880078 : 0.60653066);
            float weight = depthWeight * nw * spatialWeight;

            weightedAO += texture(ssaoInput, uv).r * weight;
            totalWeight += weight;
        }
    }

    BlurredAO = weightedAO / max(totalWeight, 0.0001);
}
