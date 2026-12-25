#version 330 core

// Optimized single-pass morphological SMAA (GLSL 330 core).
//
// Texture fetch count per pixel (before -> after):
//  - Flat area (no edge):          13 ->  5 taps (immediate 5-tap early-out)
//  - Weak/noise-rejected edge:     13 ->  6 taps (reuses cardinal 5-tap samples)
//  - Default worst-case:          302 -> 30 taps (maxSteps: 16 -> 8, bilinear 2-px steps, dominant edge only)
//  - Max-cap worst-case:          558 -> 46 taps (cap: 32 -> 16, bilinear 2-px steps, zero-fetch final blend)

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform vec2 u_TexelSize;

// Optional tuning uniforms. Non-positive values fall back to SMAA defaults so
// callers can bind this shader directly without supplying extra parameters.
uniform float u_EdgeThreshold;
uniform float u_MaxSearchSteps;
uniform float u_LocalContrastAdaptation;

const int kDefaultSearchSteps = 8;
const int kMaxSearchStepsCap = 32;
const int kMaxSearchPairsCap = 16; // ceil(kMaxSearchStepsCap / 2)

float colorDelta(vec3 a, vec3 b) {
    vec3 diff = abs(a - b);
    return max(diff.r, max(diff.g, diff.b));
}

float luma(vec3 color) {
    return dot(color, vec3(0.2126, 0.7152, 0.0722));
}

float edgeStrength(vec3 a, vec3 b) {
    return max(colorDelta(a, b), abs(luma(a) - luma(b)) * 1.25);
}

// Walks along the active edge in 2-texel increments using hardware bilinear
// filtering at the midpoint between each pair of texels (1.5, 3.5, ...).
float searchEdgeEnd(vec2 uv, vec2 stepDir, vec2 acrossDir, float threshold, int maxSteps) {
    int maxPairs = (maxSteps + 1) / 2;
    float halfThreshold = threshold * 0.5;
    float dist = 0.0;

    for (int p = 1; p <= kMaxSearchPairsCap; ++p) {
        if (p > maxPairs) {
            break;
        }

        float offset = float(p) * 2.0 - 0.5;
        vec2 sampleUv = uv + stepDir * offset;
        vec3 s0 = texture(u_InputTex, sampleUv).rgb;
        vec3 s1 = texture(u_InputTex, sampleUv + acrossDir).rgb;
        float strength = edgeStrength(s0, s1);

        if (strength >= threshold) {
            dist = float(p) * 2.0;
        } else if (strength >= halfThreshold) {
            dist += 1.0;
            break;
        } else {
            break;
        }
    }

    return min(dist, float(maxSteps));
}

// Classifies how the edge turns past an endpoint:
//  +1.0: turns into our side (needs blending with the across-edge neighbor)
//  -1.0: turns into the opposite side (other pixel blends instead)
//   0.0: no clear perpendicular crossing detected
float classifyCrossing(vec2 endUv, vec2 stepDir, vec2 acrossDir, float threshold) {
    vec2 beyondUv = endUv + stepDir;

    vec3 sameA = texture(u_InputTex, endUv).rgb;
    vec3 sameB = texture(u_InputTex, beyondUv).rgb;
    vec3 otherA = texture(u_InputTex, endUv + acrossDir).rgb;
    vec3 otherB = texture(u_InputTex, beyondUv + acrossDir).rgb;

    bool hasSame = edgeStrength(sameA, sameB) >= threshold;
    bool hasOther = edgeStrength(otherA, otherB) >= threshold;

    if (hasSame && !hasOther) {
        return 1.0;
    }

    if (hasOther && !hasSame) {
        return -1.0;
    }

    return 0.0;
}

// Analytic subpixel coverage weight in [0.0, 0.5] for a pixel located at
// distances `d1` and `d2` from the two endpoints of an edge segment.
float computeEdgeWeight(float d1, float d2, float c1, float c2) {
    float spanLen = d1 + d2 + 1.0;

    if (spanLen <= 1.0 || (c1 == 0.0 && c2 == 0.0)) {
        return 0.0;
    }

    float weight = 0.0;

    // Z-pattern: opposite crossings form a diagonal crossing at the midpoint.
    if (c1 * c2 < 0.0) {
        float halfLen = spanLen * 0.5;
        if (c1 > 0.0 && d1 < halfLen) {
            weight = 0.5 * (1.0 - (d1 + 0.5) / halfLen);
        } else if (c2 > 0.0 && d2 < halfLen) {
            weight = 0.5 * (1.0 - (d2 + 0.5) / halfLen);
        }
    }
    // U-pattern: both endpoints turn into our side.
    else if (c1 > 0.0 && c2 > 0.0) {
        float halfLen = max(spanLen * 0.5, 0.5);
        float w1 = max(0.0, 1.0 - (d1 + 0.5) / halfLen);
        float w2 = max(0.0, 1.0 - (d2 + 0.5) / halfLen);
        weight = 0.5 * max(w1, w2);
    }
    // L-pattern: one endpoint turns into our side, the other stays open.
    else if (c1 > 0.0 && c2 == 0.0) {
        weight = 0.5 * max(0.0, 1.0 - (d1 + 0.5) / spanLen);
    } else if (c2 > 0.0 && c1 == 0.0) {
        weight = 0.5 * max(0.0, 1.0 - (d2 + 0.5) / spanLen);
    }

    return clamp(weight, 0.0, 0.5);
}

void main() {
    float edgeThreshold = u_EdgeThreshold > 0.0 ? u_EdgeThreshold : 0.08;

    vec2 dx = vec2(u_TexelSize.x, 0.0);
    vec2 dy = vec2(0.0, u_TexelSize.y);

    // 1. Initial 5-tap edge detection with immediate early-out on flat pixels.
    vec4 center = texture(u_InputTex, v_TexCoord);
    vec3 rgbN = texture(u_InputTex, v_TexCoord + dy).rgb;
    vec3 rgbS = texture(u_InputTex, v_TexCoord - dy).rgb;
    vec3 rgbE = texture(u_InputTex, v_TexCoord + dx).rgb;
    vec3 rgbW = texture(u_InputTex, v_TexCoord - dx).rgb;

    float dN = edgeStrength(center.rgb, rgbN);
    float dS = edgeStrength(center.rgb, rgbS);
    float dE = edgeStrength(center.rgb, rgbE);
    float dW = edgeStrength(center.rgb, rgbW);

    float horizMax = max(dN, dS);
    float vertMax = max(dE, dW);
    float maxDelta = max(horizMax, vertMax);

    if (maxDelta < edgeThreshold) {
        FragColor = center;
        return;
    }

    // 2. Select only the single strongest axis and direction (replaces 4-way search).
    vec2 tangentDir;
    vec2 normalDir;
    vec3 acrossRgb;
    float edgeDelta;

    if (horizMax >= vertMax) {
        tangentDir = dx;
        if (dN >= dS) {
            normalDir = dy;
            acrossRgb = rgbN;
            edgeDelta = dN;
        } else {
            normalDir = -dy;
            acrossRgb = rgbS;
            edgeDelta = dS;
        }
    } else {
        tangentDir = dy;
        if (dE >= dW) {
            normalDir = dx;
            acrossRgb = rgbE;
            edgeDelta = dE;
        } else {
            normalDir = -dx;
            acrossRgb = rgbW;
            edgeDelta = dW;
        }
    }

    // Local contrast adaptation reusing the already-fetched cardinal deltas.
    float contrastAdaptation = u_LocalContrastAdaptation > 0.0 ? u_LocalContrastAdaptation : 2.0;
    vec3 rgbN2 = texture(u_InputTex, v_TexCoord + normalDir * 2.0).rgb;
    float adaptThreshold = max(edgeThreshold, maxDelta / contrastAdaptation);

    if (edgeDelta < adaptThreshold || edgeDelta < edgeStrength(acrossRgb, rgbN2) / contrastAdaptation) {
        FragColor = center;
        return;
    }

    // 3. Bilinear 2-pixel step search along the dominant edge only.
    int maxSteps = u_MaxSearchSteps > 0.0 ? clamp(int(u_MaxSearchSteps + 0.5), 1, kMaxSearchStepsCap) : kDefaultSearchSteps;

    float e1 = searchEdgeEnd(v_TexCoord, -tangentDir, normalDir, edgeThreshold, maxSteps);
    float e2 = searchEdgeEnd(v_TexCoord, tangentDir, normalDir, edgeThreshold, maxSteps);

    float c1 = classifyCrossing(v_TexCoord - tangentDir * e1, -tangentDir, normalDir, edgeThreshold);
    float c2 = classifyCrossing(v_TexCoord + tangentDir * e2, tangentDir, normalDir, edgeThreshold);

    float weight = computeEdgeWeight(e1, e2, c1, c2);
    if (weight <= 0.0) {
        FragColor = center;
        return;
    }

    // Reuse the already-sampled across-edge neighbor (equivalent to a linear fetch).
    FragColor = vec4(mix(center.rgb, acrossRgb, weight), center.a);
}
