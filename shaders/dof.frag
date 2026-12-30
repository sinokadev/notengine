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
    return clamp(coc, 0.0, 1.0);
}

const int SAMPLE_COUNT = 16;
const vec2 POISSON_DISC[16] =
    vec2[](vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725), vec2(-0.09418410, -0.92938870), vec2(0.34495938, 0.29387760),
           vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464), vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379),
           vec2(0.44323325, -0.97511554), vec2(0.53742981, -0.47373420), vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
           vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590), vec2(0.19984126, 0.78641367), vec2(0.14383161, -0.14100790));

void main() {
    vec4 centerColor = texture(u_InputTex, v_TexCoord);
    float centerDepth = linearizeDepth(texture(u_DepthTex, v_TexCoord).r);
    float centerCoC = computeCoC(centerDepth);

    if (centerCoC <= 0.005 || u_MaxBlur <= 0.01) {
        FragColor = centerColor;
        return;
    }

    float radius = centerCoC * u_MaxBlur;
    vec3 colorSum = centerColor.rgb;
    float weightSum = 1.0;

    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        vec2 sampleUV = clamp(v_TexCoord + POISSON_DISC[i] * radius * u_TexelSize, vec2(0.001), vec2(0.999));
        float sampleDepth = linearizeDepth(texture(u_DepthTex, sampleUV).r);
        float sampleCoC = computeCoC(sampleDepth);

        // Reduce bleeding from sharp foreground objects into blurred background.
        float w = (sampleDepth < centerDepth) ? sampleCoC : max(sampleCoC, centerCoC * 0.6);
        colorSum += texture(u_InputTex, sampleUV).rgb * w;
        weightSum += w;
    }

    FragColor = vec4(colorSum / max(weightSum, 1e-5), centerColor.a);
}
