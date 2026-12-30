#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform float u_Exposure;
uniform int u_TonemapMode;
uniform int u_AutoExposure;

// [Experimental] Color Grading uniforms
uniform bool u_ColorGradingEnabled;
uniform float u_CgExposure;
uniform float u_CgContrast;
uniform float u_CgSaturation;
uniform float u_CgTemperature;
uniform float u_CgTint;
uniform vec3 u_CgLift;
uniform vec3 u_CgGamma;
uniform vec3 u_CgGain;

layout(std430, binding = 2) readonly buffer ExposureBuffer {
    float adaptedExposure;
    float targetExposure;
    float averageLuminance;
    uint validPixelCount;
};

// 0: ACES (Narkowicz)
vec3 toneMapACES(vec3 color) {
    color = max(color, vec3(0.0));

    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;

    vec3 numerator = color * (a * color + b);
    vec3 denominator = color * (c * color + d) + e;

    return clamp(numerator / denominator, 0.0, 1.0);
}

// 1: AgX (Minimal)
vec3 toneMapAgX(vec3 color) {
    const mat3 agxTransform = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051, 0.0784335999999992, 0.878468636469772, 0.0784336,
                                   0.0792237451477643, 0.0791661274605434, 0.879142973793104);

    const mat3 agxInverse = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438, -0.0980208811401368, 1.15190312990417,
                                 -0.0980434501171241, -0.0990297440797205, -0.0989611768448433, 1.15107367264116);

    color = max(agxTransform * max(color, vec3(0.0)), vec3(1e-10));

    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    color = clamp((log2(color) - minEv) / (maxEv - minEv), 0.0, 1.0);

    vec3 x2 = color * color;
    vec3 x4 = x2 * x2;

    color = 15.5 * x4 * x2 - 40.14 * x4 * color + 31.96 * x4 - 6.868 * x2 * color + 0.4298 * x2 + 0.1191 * color - 0.00232;

    color = agxInverse * color;
    color = pow(max(color, vec3(0.0)), vec3(2.2));
    return clamp(color, 0.0, 1.0);
}

// 2: Khronos PBR Neutral
vec3 toneMapNeutral(vec3 color) {
    color = max(color, vec3(0.0));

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

    float newPeak = 1.0 - d * d / max(peak + d - startCompression, 1e-6);

    color *= newPeak / max(peak, 1e-6);

    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);

    return mix(color, vec3(newPeak), g);
}

// 3: Reinhard
vec3 toneMapReinhard(vec3 color) {
    color = max(color, vec3(0.0));

    return color / (color + vec3(1.0));
}

// 4: Hable Filmic (Uncharted 2)
vec3 hablefilmicPartial(vec3 x) {
    const float A = 0.15;
    const float B = 0.50;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.02;
    const float F = 0.30;

    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

vec3 toneMapHableFilmic(vec3 color) {
    color = max(color, vec3(0.0));

    const float exposureBias = 2.0;
    const float W = 11.2;

    vec3 curr = hablefilmicPartial(color * exposureBias);

    vec3 whiteScale = vec3(1.0) / max(hablefilmicPartial(vec3(W)), vec3(1e-6));

    return clamp(curr * whiteScale, 0.0, 1.0);
}

// 5: Timothy Lottes
vec3 toneMapLottes(vec3 color) {
    color = max(color, vec3(0.0));

    const vec3 a = vec3(1.6);
    const vec3 d = vec3(0.977);
    const vec3 hdrMax = vec3(8.0);
    const vec3 midIn = vec3(0.18);
    const vec3 midOut = vec3(0.267);

    vec3 midInA = pow(midIn, a);
    vec3 hdrMaxA = pow(hdrMax, a);

    vec3 midInAD = pow(midIn, a * d);
    vec3 hdrMaxAD = pow(hdrMax, a * d);

    vec3 denominator = (hdrMaxAD - midInAD) * midOut;

    vec3 b = (-midInA + hdrMaxA * midOut) / max(denominator, vec3(1e-6));

    vec3 c = (hdrMaxAD * midInA - hdrMaxA * midInAD * midOut) / max(denominator, vec3(1e-6));

    vec3 colorA = pow(color, a);
    vec3 colorAD = pow(color, a * d);

    return clamp(colorA / max(colorAD * b + c, vec3(1e-6)), 0.0, 1.0);
}

// 6: Uchimura (Gran Turismo)
vec3 uchimuraChannel(vec3 x) {
    x = max(x, vec3(0.0));

    const float P = 1.0;  // max display brightness
    const float a = 1.0;  // contrast
    const float m = 0.22; // linear section start
    const float l = 0.4;  // linear section length
    const float c = 1.33; // black tightness
    const float b = 0.0;  // pedestal

    float l0 = ((P - m) * l) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;

    float C2 = (a * P) / (P - S1);
    float CP = -C2 / P;

    vec3 w0 = vec3(1.0) - smoothstep(vec3(0.0), vec3(m), x);
    vec3 w2 = step(vec3(m + l0), x);
    vec3 w1 = clamp(vec3(1.0) - w0 - w2, 0.0, 1.0);

    vec3 T = vec3(m) * pow(x / vec3(m), vec3(c)) + vec3(b);
    vec3 S = vec3(P) - (vec3(P) - vec3(S1)) * exp(CP * (x - vec3(S0)));
    vec3 L = vec3(m) + vec3(a) * (x - vec3(m));

    return T * w0 + L * w1 + S * w2;
}

vec3 toneMapUchimura(vec3 color) {
    return clamp(uchimuraChannel(color), 0.0, 1.0);
}

// 8: SoftLegacy - Tonemap 도입 이전 색감 재현
vec3 toneMapSoftLegacy(vec3 color) {
    color = max(color, vec3(0.0));

    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = max(mix(vec3(luma), color, 1.18), vec3(0.0));

    color = pow(color, vec3(0.95));

    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;

    vec3 mapped = (color * (a * color + b)) / (color * (c * color + d) + e);

    mapped = clamp(mapped, 0.0, 1.0);

    float peak = max(mapped.r, max(mapped.g, mapped.b));
    float soft = smoothstep(0.68, 1.10, peak);

    vec3 reinhard = mapped / (mapped + vec3(0.35));

    mapped = mix(mapped, reinhard, soft * 0.50);

    return mapped;
}

vec3 applyColorGradingPreTonemap(vec3 color) {
    // Exposure offset in stops (EV)
    color *= exp2(u_CgExposure);

    // White balance (Temperature: cool/blue <-> warm/amber, Tint: green <-> magenta)
    float temp = clamp(u_CgTemperature, -1.0, 1.0);
    float tint = clamp(u_CgTint, -1.0, 1.0);
    vec3 wb = vec3(1.0 + temp * 0.25 + tint * 0.08, 1.0 - tint * 0.16, 1.0 - temp * 0.25 + tint * 0.08);
    color = max(color * wb, vec3(0.0));

    // Contrast around 18% mid-gray in linear space
    color = max((color - vec3(0.18)) * max(u_CgContrast, 0.0) + vec3(0.18), vec3(0.0));

    // Saturation
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = max(mix(vec3(luma), color, max(u_CgSaturation, 0.0)), vec3(0.0));

    return color;
}

vec3 applyColorGradingPostTonemap(vec3 color) {
    // Lift / Gamma / Gain in display [0, 1] space
    color = color * max(u_CgGain, vec3(0.0)) + u_CgLift * (vec3(1.0) - color);
    color = clamp(color, 0.0, 1.0);
    vec3 invGamma = vec3(1.0) / max(vec3(1.0) + u_CgGamma, vec3(0.05));
    color = pow(color, invGamma);
    return clamp(color, 0.0, 1.0);
}

void main() {
    vec4 hdr = texture(u_InputTex, v_TexCoord);

    float activeExposure = (u_AutoExposure != 0) ? adaptedExposure : u_Exposure;
    vec3 exposed = max(hdr.rgb * activeExposure, vec3(0.0));

    if (u_ColorGradingEnabled) {
        exposed = applyColorGradingPreTonemap(exposed);
    }

    vec3 mapped;

    switch (u_TonemapMode) {
    case 1:
        mapped = toneMapAgX(exposed);
        break;

    case 2:
        mapped = toneMapNeutral(exposed);
        break;

    case 3:
        mapped = toneMapReinhard(exposed);
        break;

    case 4:
        mapped = toneMapHableFilmic(exposed);
        break;

    case 5:
        mapped = toneMapLottes(exposed);
        break;

    case 6:
        mapped = toneMapUchimura(exposed);
        break;

    case 7:
        mapped = clamp(exposed, 0.0, 1.0);
        break;

    case 8:
        mapped = toneMapSoftLegacy(exposed);
        break;

    default:
        mapped = toneMapACES(exposed);
        break;
    }

    if (u_ColorGradingEnabled) {
        mapped = applyColorGradingPostTonemap(mapped);
    }

    FragColor = vec4(pow(clamp(mapped, 0.0, 1.0), vec3(1.0 / 2.2)), hdr.a);
}
