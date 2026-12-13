#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform vec2 u_SrcResolution;
uniform bool u_UseKarisAverage;

float luminance(vec3 color) {
    return dot(color, vec3(0.2126, 0.7152, 0.0722));
}

float karisWeight(vec3 color) {
    return 1.0 / (1.0 + luminance(max(color, vec3(0.0))));
}

void main() {
    vec2 srcTexelSize = 1.0 / max(u_SrcResolution, vec2(1.0));
    float x = srcTexelSize.x;
    float y = srcTexelSize.y;

    // Jimenez (Call of Duty: Advanced Warfare) 13-tap downsample filter:
    // a - b - c
    // - j - k -
    // d - e - f
    // - l - m -
    // g - h - i
    vec3 a = texture(u_InputTex, vec2(v_TexCoord.x - 2.0 * x, v_TexCoord.y + 2.0 * y)).rgb;
    vec3 b = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y + 2.0 * y)).rgb;
    vec3 c = texture(u_InputTex, vec2(v_TexCoord.x + 2.0 * x, v_TexCoord.y + 2.0 * y)).rgb;

    vec3 d = texture(u_InputTex, vec2(v_TexCoord.x - 2.0 * x, v_TexCoord.y)).rgb;
    vec3 e = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y)).rgb;
    vec3 f = texture(u_InputTex, vec2(v_TexCoord.x + 2.0 * x, v_TexCoord.y)).rgb;

    vec3 g = texture(u_InputTex, vec2(v_TexCoord.x - 2.0 * x, v_TexCoord.y - 2.0 * y)).rgb;
    vec3 h = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y - 2.0 * y)).rgb;
    vec3 i = texture(u_InputTex, vec2(v_TexCoord.x + 2.0 * x, v_TexCoord.y - 2.0 * y)).rgb;

    vec3 j = texture(u_InputTex, vec2(v_TexCoord.x - x, v_TexCoord.y + y)).rgb;
    vec3 k = texture(u_InputTex, vec2(v_TexCoord.x + x, v_TexCoord.y + y)).rgb;
    vec3 l = texture(u_InputTex, vec2(v_TexCoord.x - x, v_TexCoord.y - y)).rgb;
    vec3 m = texture(u_InputTex, vec2(v_TexCoord.x + x, v_TexCoord.y - y)).rgb;

    vec3 downsample;
    if (u_UseKarisAverage) {
        vec3 g0 = (j + k + l + m) * 0.25;
        vec3 g1 = (a + b + d + e) * 0.25;
        vec3 g2 = (b + c + e + f) * 0.25;
        vec3 g3 = (d + e + g + h) * 0.25;
        vec3 g4 = (e + f + h + i) * 0.25;

        float w0 = karisWeight(g0) * 0.5;
        float w1 = karisWeight(g1) * 0.125;
        float w2 = karisWeight(g2) * 0.125;
        float w3 = karisWeight(g3) * 0.125;
        float w4 = karisWeight(g4) * 0.125;

        downsample = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 0.00001);
    } else {
        downsample = e * 0.125;
        downsample += (a + c + g + i) * 0.03125;
        downsample += (b + d + f + h) * 0.0625;
        downsample += (j + k + l + m) * 0.125;
    }

    FragColor = vec4(max(downsample, vec3(0.0)), 1.0);
}
