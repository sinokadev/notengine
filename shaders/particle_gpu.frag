#version 430 core

in vec4 vColor;
in vec2 vCorner;
in vec2 vUv;
in float vNormalizedAge;

uniform sampler2D u_ParticleTex;
uniform int u_HasTexture;

out vec4 FragColor;

void main() {
    float fadeOut = 1.0 - smoothstep(0.5, 1.0, vNormalizedAge);

    vec3 rgb;
    float alpha;

    if (u_HasTexture == 1) {
        vec4 texColor = texture(u_ParticleTex, vUv);
        rgb = vColor.rgb * texColor.rgb;
        alpha = vColor.a * texColor.a * fadeOut;
    } else {
        float radial = length(vCorner * 2.0);
        float edge = 1.0 - smoothstep(0.55, 1.0, radial);
        rgb = vColor.rgb;
        alpha = vColor.a * edge * fadeOut;
    }

    if (alpha <= 0.001) {
        discard;
    }

    FragColor = vec4(rgb, alpha);
}
