#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D ssgiInput;
uniform float displayIntensity;

void main() {
    vec3 indirectLight = max(texture(ssgiInput, v_TexCoord).rgb, vec3(0.0)) * displayIntensity;
    vec3 displayColor = vec3(1.0) - exp(-indirectLight);
    FragColor = vec4(pow(displayColor, vec3(1.0 / 2.2)), 1.0);
}
