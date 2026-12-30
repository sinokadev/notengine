#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_SceneColorTex;
uniform sampler2D u_VolumetricTex;
uniform sampler2D gNormalDepth;
uniform vec2 u_VolumetricTexelSize;

void main() {
    vec4 sceneColor = texture(u_SceneColorTex, v_TexCoord);
    float centerDepth = texture(gNormalDepth, v_TexCoord).a;

    // 3x3 depth-aware bilateral upsample/blur to remove raymarch dithering noise while preserving edges.
    vec4 accum = vec4(0.0);
    float weightSum = 0.0;

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 offset = vec2(float(x), float(y)) * u_VolumetricTexelSize;
            vec2 sampleUV = clamp(v_TexCoord + offset, vec2(0.001), vec2(0.999));

            vec4 vol = texture(u_VolumetricTex, sampleUV);
            float sampleDepth = texture(gNormalDepth, sampleUV).a;

            float spatialWeight = (x == 0 && y == 0) ? 0.25 : ((x == 0 || y == 0) ? 0.125 : 0.0625);
            float depthDiff = abs(centerDepth - sampleDepth);
            float depthScale = max(centerDepth * 0.12, 0.5);
            float depthWeight = (centerDepth <= 0.0 && sampleDepth <= 0.0) ? 1.0 : exp(-depthDiff / depthScale);

            float w = spatialWeight * depthWeight;
            accum += vol * w;
            weightSum += w;
        }
    }

    vec4 volumetric = (weightSum > 1e-5) ? (accum / weightSum) : texture(u_VolumetricTex, v_TexCoord);
    vec3 finalRgb = sceneColor.rgb * clamp(volumetric.a, 0.0, 1.0) + max(volumetric.rgb, vec3(0.0));
    FragColor = vec4(finalRgb, sceneColor.a);
}
