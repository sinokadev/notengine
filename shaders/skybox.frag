#version 330 core
out vec4 FragColor;

in vec3 TexCoords;

uniform samplerCube skybox;
uniform float ambientIntensity;
uniform bool captureRadiance;

void main() {
    vec3 envColor = texture(skybox, TexCoords).rgb;

    if (captureRadiance) {
        FragColor = vec4(envColor, 1.0);
        return;
    }

    FragColor = vec4(envColor * ambientIntensity, 1.0);
}