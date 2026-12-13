#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform float u_Intensity;
uniform float u_Radius;
uniform float u_Softness;
uniform vec3 u_Color;
uniform float u_AspectRatio;

void main() {
    vec4 color = texture(u_InputTex, v_TexCoord);

    vec2 centered = v_TexCoord - vec2(0.5);
    centered.x *= u_AspectRatio;
    float distanceFromCenter = length(centered);

    float edge = smoothstep(u_Radius, u_Radius + max(u_Softness, 0.0001), distanceFromCenter);
    float blend = clamp(edge * u_Intensity, 0.0, 1.0);

    FragColor = vec4(mix(color.rgb, u_Color, blend), color.a);
}
