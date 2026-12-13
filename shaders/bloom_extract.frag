#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform vec2 u_TexelSize;
uniform float u_Threshold;
uniform float u_SoftKnee;

float luminance(vec3 color) {
    return dot(color, vec3(0.2126, 0.7152, 0.0722));
}

float karisWeight(vec3 color) {
    return 1.0 / (1.0 + luminance(color));
}

vec3 prefilter(vec3 color) {
    color = max(color, vec3(0.0));
    float brightness = max(color.r, max(color.g, color.b));
    float knee = max(u_Threshold * u_SoftKnee, 0.0);
    float soft = brightness - u_Threshold + knee;
    soft = clamp(soft, 0.0, 2.0 * knee);
    soft = (knee > 0.00001) ? (soft * soft) / (4.0 * knee) : 0.0;
    float contribution = max(soft, brightness - u_Threshold);
    contribution /= max(brightness, 0.00001);
    return color * max(contribution, 0.0);
}

void main() {
    // Sample the 2x2 full-resolution footprint mapped to each half-resolution texel
    // and combine with Karis weights to suppress single-pixel HDR fireflies.
    vec2 halfTexel = 0.5 * u_TexelSize;
    vec3 s0 = prefilter(texture(u_InputTex, v_TexCoord + vec2(-halfTexel.x, -halfTexel.y)).rgb);
    vec3 s1 = prefilter(texture(u_InputTex, v_TexCoord + vec2(halfTexel.x, -halfTexel.y)).rgb);
    vec3 s2 = prefilter(texture(u_InputTex, v_TexCoord + vec2(-halfTexel.x, halfTexel.y)).rgb);
    vec3 s3 = prefilter(texture(u_InputTex, v_TexCoord + vec2(halfTexel.x, halfTexel.y)).rgb);

    float w0 = karisWeight(s0);
    float w1 = karisWeight(s1);
    float w2 = karisWeight(s2);
    float w3 = karisWeight(s3);

    vec3 result = (s0 * w0 + s1 * w1 + s2 * w2 + s3 * w3) / max(w0 + w1 + w2 + w3, 0.00001);
    FragColor = vec4(result, 1.0);
}
