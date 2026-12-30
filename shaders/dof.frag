#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform sampler2D u_DepthTex;
uniform vec2 u_TexelSize;
uniform float u_NearPlane;
uniform float u_FarPlane;
uniform bool u_Orthographic;
uniform float u_FocusDistance;
uniform float u_FocusRange;
uniform float u_MaxBlur;

const float GOLDEN_ANGLE = 2.399963229728653;
const int SAMPLE_COUNT = 48;

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

float linearizeDepth(float depth) {
    if (u_Orthographic) {
        return mix(u_NearPlane, u_FarPlane, depth);
    }
    float z = depth * 2.0 - 1.0;
    return (2.0 * u_NearPlane * u_FarPlane) / max(u_FarPlane + u_NearPlane - z * (u_FarPlane - u_NearPlane), 1e-5);
}

float computeCoC(float linearDepth) {
    float halfRange = max(u_FocusRange * 0.5, 0.01);
    float dist = abs(linearDepth - u_FocusDistance);
    float coc = smoothstep(0.0, halfRange, max(dist - halfRange * 0.25, 0.0));
    return coc * coc * (3.0 - 2.0 * coc);
}

void main() {
    vec4 centerColor = texture(u_InputTex, v_TexCoord);
    float centerDepth = linearizeDepth(texture(u_DepthTex, v_TexCoord).r);
    float centerCoC = computeCoC(centerDepth);

    if (centerCoC <= 0.004 || u_MaxBlur <= 0.01) {
        FragColor = centerColor;
        return;
    }

    float maxRadius = centerCoC * u_MaxBlur;
    float baseAngle = interleavedGradientNoise(gl_FragCoord.xy) * 6.2831853;

    vec3 colorSum = centerColor.rgb;
    float weightSum = 1.0;

    // Golden-angle Vogel spiral with per-pixel rotation for smooth circular bokeh.
    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        float t = (float(i) + 0.5) / float(SAMPLE_COUNT);
        float r = sqrt(t) * maxRadius;
        float theta = float(i) * GOLDEN_ANGLE + baseAngle;
        vec2 offset = vec2(cos(theta), sin(theta)) * r * u_TexelSize;

        vec2 sampleUV = clamp(v_TexCoord + offset, vec2(0.001), vec2(0.999));
        vec3 sampleColor = texture(u_InputTex, sampleUV).rgb;
        float sampleDepth = linearizeDepth(texture(u_DepthTex, sampleUV).r);
        float sampleCoC = computeCoC(sampleDepth);

        // Allow out-of-focus foreground/background to spread cleanly without bleeding sharp edges.
        float cocWeight = (sampleDepth < centerDepth) ? smoothstep(0.0, 0.35, sampleCoC) : max(sampleCoC, centerCoC * 0.75);

        // Subtle bokeh highlight boost for bright HDR lights/reflections.
        float luma = dot(sampleColor, vec3(0.2126, 0.7152, 0.0722));
        float highlightBoost = 1.0 + clamp(luma - 0.85, 0.0, 4.0) * 0.45 * sampleCoC;

        // Soft disc edge falloff prevents harsh ringed borders.
        float radialFalloff = 1.0 - smoothstep(0.82, 1.0, sqrt(t));

        float w = cocWeight * highlightBoost * radialFalloff;
        colorSum += sampleColor * w;
        weightSum += w;
    }

    FragColor = vec4(colorSum / max(weightSum, 1e-5), centerColor.a);
}
