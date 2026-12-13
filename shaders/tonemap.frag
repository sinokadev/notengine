#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform float u_Exposure;

vec3 ACESFilm(vec3 color) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

void main() {
    vec4 hdr = texture(u_InputTex, v_TexCoord);
    vec3 mapped = ACESFilm(max(hdr.rgb * u_Exposure, vec3(0.0)));
    FragColor = vec4(pow(mapped, vec3(1.0 / 2.2)), hdr.a);
}
