#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform sampler2D u_DepthTex;
uniform vec2 u_SunScreenPos;
uniform vec3 u_SunColor;
uniform float u_SunVisibility;
uniform float u_Density;
uniform float u_Decay;
uniform float u_Weight;
uniform float u_Exposure;
uniform float u_Threshold;

const int SAMPLE_COUNT = 64;
const vec3 LUMA_WEIGHTS = vec3(0.2126, 0.7152, 0.0722);

float luminance(vec3 color) {
    return dot(color, LUMA_WEIGHTS);
}

void main() {
    vec4 scene = texture(u_InputTex, v_TexCoord);
    if (u_SunVisibility <= 0.0001) {
        FragColor = scene;
        return;
    }

    // Radial occlusion sampling: march from the fragment toward the sun and
    // accumulate bright background pixels. Geometry closer than the sky
    // occludes the sample so foreground objects do not bleed into the rays.
    vec2 delta = (u_SunScreenPos - v_TexCoord) * (u_Density / float(SAMPLE_COUNT));
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec2 uv = v_TexCoord + delta * jitter;

    float illumination = 0.0;
    float attenuation = 1.0;

    for (int i = 0; i < SAMPLE_COUNT; ++i) {
        uv += delta;
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
            break;
        }

        float sampleDepth = texture(u_DepthTex, uv).r;
        float skyMask = smoothstep(0.9995, 1.0, sampleDepth);
        vec3 sampleColor = texture(u_InputTex, uv).rgb;
        float brightness = max(luminance(sampleColor) - u_Threshold, 0.0);

        illumination += brightness * attenuation * skyMask;
        attenuation *= u_Decay;
    }

    vec3 rays = u_SunColor * illumination * u_Weight * u_Exposure * u_SunVisibility;
    FragColor = vec4(scene.rgb + rays, scene.a);
}
