#version 430 core
in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform float u_Exposure;
uniform int u_TonemapMode;

// 0: ACES
vec3 toneMapACES(vec3 color) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

// 1: AgX (Minimal)
vec3 toneMapAgX(vec3 color) {
    const mat3 agxTransform = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336,
                                   0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 agxInverse = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417,
                                 -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);

    color = max(agxTransform * color, vec3(1e-10));
    const float minEv = -12.47393;
    const float maxEv = 4.026069;
    color = clamp((log2(color) - minEv) / (maxEv - minEv), 0.0, 1.0);

    // 6th-order polynomial contrast curve
    vec3 x2 = color * color;
    vec3 x4 = x2 * x2;
    color = +15.5 * x4 * x2 - 40.14 * x4 * color + 31.96 * x4 - 6.868 * x2 * color + 0.4298 * x2 + 0.1191 * color - 0.00232;

    color = clamp(agxInverse * color, 0.0, 1.0);
    // AgX curve already includes display-like shoulder, linearize before final 1/2.2
    return pow(color, vec3(2.2));
}

// 2: Khronos PBR Neutral
vec3 toneMapNeutral(vec3 color) {
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;

    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) {
        return color;
    }

    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(color, vec3(newPeak), g);
}

// 3: Reinhard
vec3 toneMapReinhard(vec3 color) {
    return color / (color + vec3(1.0));
}

void main() {
    vec4 hdr = texture(u_InputTex, v_TexCoord);
    vec3 exposed = max(hdr.rgb * u_Exposure, vec3(0.0));

    vec3 mapped;
    if (u_TonemapMode == 1) {
        mapped = toneMapAgX(exposed);
    } else if (u_TonemapMode == 2) {
        mapped = toneMapNeutral(exposed);
    } else if (u_TonemapMode == 3) {
        mapped = toneMapReinhard(exposed);
    } else {
        mapped = toneMapACES(exposed);
    }

    FragColor = vec4(pow(clamp(mapped, 0.0, 1.0), vec3(1.0 / 2.2)), hdr.a);
}
