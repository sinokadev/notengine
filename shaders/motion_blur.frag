#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform sampler2D u_DepthTex;
uniform mat4 u_InvViewProjection;
uniform mat4 u_PrevViewProjection;
uniform float u_Strength;
uniform int u_Samples;

void main() {
    vec4 centerColor = texture(u_InputTex, v_TexCoord);
    float depth = texture(u_DepthTex, v_TexCoord).r;

    vec4 clipPos = vec4(v_TexCoord * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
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

    // Clamp max streak length to keep fast camera snaps clean.
    const float maxVel = 0.04;
    float velLen = length(velocity);
    if (velLen > maxVel) {
        velocity *= (maxVel / velLen);
    }

    if (velLen < 0.0005) {
        FragColor = centerColor;
        return;
    }

    int samples = clamp(u_Samples, 4, 24);
    vec3 accum = centerColor.rgb;
    float weightSum = 1.0;

    for (int i = 1; i < samples; ++i) {
        float t = (float(i) / float(samples - 1)) - 0.5;
        vec2 sampleUV = clamp(v_TexCoord + velocity * t, vec2(0.001), vec2(0.999));
        accum += texture(u_InputTex, sampleUV).rgb;
        weightSum += 1.0;
    }

    FragColor = vec4(accum / weightSum, centerColor.a);
}
