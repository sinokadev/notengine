#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D ssrInput;

void main() {
    vec3 reflection = max(texture(ssrInput, v_TexCoord).rgb, vec3(0.0));
    FragColor = vec4(pow(reflection, vec3(1.0 / 2.2)), 1.0);
}
