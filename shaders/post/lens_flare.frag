#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform vec2 u_TexelSize;
uniform float u_Intensity;
uniform float u_Threshold;
uniform int u_Ghosts;
uniform float u_GhostDispersal;
uniform float u_HaloWidth;

vec3 sampleThresholded(vec2 uv) {
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return vec3(0.0);
    }
    vec3 col = texture(u_InputTex, uv).rgb;
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    float soft = max(lum - u_Threshold, 0.0);
    return col * (soft / max(lum, 1e-4));
}

vec3 sampleChromatic(vec2 uv, vec2 direction, float distortion) {
    vec3 r = sampleThresholded(uv + direction * distortion);
    vec3 g = sampleThresholded(uv);
    vec3 b = sampleThresholded(uv - direction * distortion);
    return vec3(r.r, g.g, b.b);
}

void main() {
    vec4 baseColor = texture(u_InputTex, v_TexCoord);
    if (u_Intensity <= 0.0) {
        FragColor = baseColor;
        return;
    }

    // u_TexelSize = (1/width, 1/height) 이므로 y / x = width / height
    float aspect = u_TexelSize.y / max(u_TexelSize.x, 1e-6);
    vec2 aspectScale = vec2(aspect, 1.0);
    vec2 invAspectScale = vec2(1.0 / aspect, 1.0);

    vec2 flippedUV = vec2(1.0) - v_TexCoord;
    vec2 toCenterUV = vec2(0.5) - flippedUV;

    // 화면 비율이 보정된 정원 공간(aspect-corrected space)으로 변환해 방향 계산
    vec2 toCenterAspect = toCenterUV * aspectScale;
    vec2 ghostDirAspect = (length(toCenterAspect) > 1e-5) ? normalize(toCenterAspect) : vec2(0.0);
    vec2 ghostDirUV = ghostDirAspect * invAspectScale;

    vec2 ghostVec = toCenterUV * u_GhostDispersal;
    float chromaticOffset = length(u_TexelSize) * 4.5;
    // 거리 정규화 기준 (모서리까지의 거리)
    float maxRadius = length(vec2(0.5) * aspectScale);

    vec3 flare = vec3(0.0);
    int ghostCount = clamp(u_Ghosts, 1, 8);

    for (int i = 0; i < ghostCount; ++i) {
        vec2 offset = fract(flippedUV + ghostVec * float(i));
        float distFromCenter = length((vec2(0.5) - offset) * aspectScale);
        float weight = pow(max(1.0 - distFromCenter / maxRadius, 0.0), 6.0);
        // Subtle spectral tint across consecutive ghosts.
        vec3 tint = mix(vec3(1.0, 0.85, 0.7), vec3(0.65, 0.85, 1.0), float(i) / max(float(ghostCount - 1), 1.0));
        flare += sampleChromatic(offset, ghostDirUV, chromaticOffset) * weight * tint;
    }

    // Circular halo ring around the screen center (aspect corrected).
    vec2 haloVec = ghostDirAspect * u_HaloWidth * invAspectScale;
    vec2 haloUV = flippedUV + haloVec;
    float haloDist = length((vec2(0.5) - haloUV) * aspectScale) / maxRadius;
    float haloWeight = pow(max(1.0 - haloDist, 0.0), 5.0);
    flare += sampleChromatic(haloUV, ghostDirUV, chromaticOffset * 1.5) * haloWeight * vec3(1.0, 0.92, 0.82);

    // Vignette radial falloff so edges stay subtle (aspect corrected).
    float edgeDist = length((v_TexCoord - vec2(0.5)) * aspectScale);
    float edgeFade = smoothstep(maxRadius * 1.25, maxRadius * 0.35, edgeDist);
    flare *= u_Intensity * mix(0.35, 1.0, edgeFade);

    FragColor = vec4(baseColor.rgb + flare, baseColor.a);
}
