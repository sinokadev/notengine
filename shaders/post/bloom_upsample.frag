#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform float u_FilterRadius;
uniform float u_AspectRatio;

void main() {
    float x = u_FilterRadius;
    float y = u_FilterRadius * max(u_AspectRatio, 0.0001);

    // 3x3 tent filter (weights 1-2-1 / 2-4-2 / 1-2-1 normalized by 16)
    vec3 a = texture(u_InputTex, vec2(v_TexCoord.x - x, v_TexCoord.y + y)).rgb;
    vec3 b = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y + y)).rgb;
    vec3 c = texture(u_InputTex, vec2(v_TexCoord.x + x, v_TexCoord.y + y)).rgb;

    vec3 d = texture(u_InputTex, vec2(v_TexCoord.x - x, v_TexCoord.y)).rgb;
    vec3 e = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y)).rgb;
    vec3 f = texture(u_InputTex, vec2(v_TexCoord.x + x, v_TexCoord.y)).rgb;

    vec3 g = texture(u_InputTex, vec2(v_TexCoord.x - x, v_TexCoord.y - y)).rgb;
    vec3 h = texture(u_InputTex, vec2(v_TexCoord.x, v_TexCoord.y - y)).rgb;
    vec3 i = texture(u_InputTex, vec2(v_TexCoord.x + x, v_TexCoord.y - y)).rgb;

    vec3 upsample = e * 4.0;
    upsample += (b + d + f + h) * 2.0;
    upsample += (a + c + g + i);
    upsample *= (1.0 / 16.0);

    FragColor = vec4(max(upsample, vec3(0.0)), 1.0);
}
