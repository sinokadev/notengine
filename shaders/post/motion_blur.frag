#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform sampler2D u_DepthTex;
uniform mat4 u_InvViewProjection;
uniform mat4 u_PrevViewProjection;
uniform float u_Strength;
uniform int u_Samples;

float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec4 centerColor = texture(u_InputTex, v_TexCoord);
    float centerDepth = texture(u_DepthTex, v_TexCoord).r;

    vec4 clipPos = vec4(v_TexCoord * 2.0 - 1.0, centerDepth * 2.0 - 1.0, 1.0);
    vec4 worldPos = u_InvViewProjection * clipPos;
    if (abs(worldPos.w) < 1e-6) {
        FragColor = centerColor;
        return;
    }
    worldPos /= worldPos.w;

    vec4 prevClip = u_PrevViewProjection * worldPos;
    if (prevClip.w <= 1e-5) {
        FragColor = centerColor;
        return;
    }
    vec2 prevUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
    vec2 velocity = (v_TexCoord - prevUV) * u_Strength;

    const float maxVel = 0.035;
    float velLen = length(velocity);
    if (velLen > maxVel) {
        velocity *= (maxVel / velLen);
    }

    if (velLen < 0.0004) {
        FragColor = centerColor;
        return;
    }

    int samples = clamp(u_Samples, 4, 24);
    float jitter = (interleavedGradientNoise(gl_FragCoord.xy) - 0.5) / float(samples);

    vec3 accum = centerColor.rgb;
    float weightSum = 1.0;

    for (int i = 0; i < samples; ++i) {
        float t = ((float(i) + 0.5) / float(samples)) - 0.5 + jitter;
        vec2 sampleUV = clamp(v_TexCoord + velocity * t, vec2(0.001), vec2(0.999));

        float sampleDepth = texture(u_DepthTex, sampleUV).r;
        // Soft tent weight centered on the current pixel to prevent harsh double edges.
        float spatialW = max(1.0 - abs(t) * 1.8, 0.08);
        // Reduce bleeding from distant background across crisp foreground silhouettes.
        float depthW = (sampleDepth > centerDepth + 0.002) ? 0.35 : 1.0;

        float w = spatialW * depthW;
        accum += texture(u_InputTex, sampleUV).rgb * w;
        weightSum += w;
    }

    FragColor = vec4(accum / max(weightSum, 1e-5), centerColor.a);
}
