#version 430 core

in vec3 FragPos;
in vec2 TexCoords;
in vec3 Normal;
in mat3 TBN;

out vec4 FragColor;

struct Material {
    sampler2D albedoMap;
    sampler2D metallicMap;
    sampler2D roughnessMap;
    sampler2D normalMap;
};

uniform Material material;
uniform bool albedoMapIsLinear;
uniform float materialOpacity;
uniform mat4 view;
uniform vec3 cameraPos;

uniform sampler2D refractionColorTex;
uniform sampler2D refractionDepthTex;
uniform vec2 refractionScreenSize;
uniform float refractionStrength;
uniform float refractionIOR;

uniform samplerCube prefilterMap;
uniform float skyIblIntensity;

void main() {
    vec4 albedoSample = texture(material.albedoMap, TexCoords);
    float surfaceAlpha = albedoSample.a * materialOpacity;
    if (surfaceAlpha <= 0.0 || surfaceAlpha >= 1.0) {
        discard;
    }

    vec3 albedo = albedoMapIsLinear ? albedoSample.rgb : pow(albedoSample.rgb, vec3(2.2));
    float metallic = clamp(texture(material.metallicMap, TexCoords).r, 0.0, 1.0);
    float roughness = clamp(texture(material.roughnessMap, TexCoords).r, 0.02, 1.0);

    vec3 normalMap = texture(material.normalMap, TexCoords).rgb;
    vec3 N = normalize(TBN * (normalMap * 2.0 - 1.0));
    if (!gl_FrontFacing) {
        N = -N;
    }

    vec3 V = normalize(cameraPos - FragPos);
    float NoV = max(dot(N, V), 0.0);

    vec2 baseUV = gl_FragCoord.xy / max(refractionScreenSize, vec2(1.0));

    // Compute view-space refracted ray direction and offset the background UV.
    vec3 viewNormal = normalize(mat3(view) * N);
    vec3 viewIncident = normalize(mat3(view) * (-V));
    float eta = 1.0 / max(refractionIOR, 1.0);
    vec3 refractedDir = refract(viewIncident, viewNormal, eta);
    vec2 uvOffset = refractedDir.xy * refractionStrength;
    vec2 refractedUV = clamp(baseUV + uvOffset, vec2(0.0), vec2(1.0));

    // Prevent foreground opaque geometry from bleeding into the refracted glass.
    float sampleDepth = texture(refractionDepthTex, refractedUV).r;
    if (sampleDepth < gl_FragCoord.z) {
        refractedUV = baseUV;
    }

    const float maxRefractionLOD = 6.0;
    float refractionLod = roughness * roughness * maxRefractionLOD;
    vec3 backgroundColor = textureLod(refractionColorTex, refractedUV, refractionLod).rgb;

    // Gentle tinting scaled by surface opacity so thin clear glass stays crisp.
    vec3 tint = mix(vec3(1.0), albedo, clamp(surfaceAlpha * 0.65, 0.0, 1.0));
    vec3 transmitted = backgroundColor * tint;

    // Schlick Fresnel reflection from the sky prefilter cubemap.
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float fresnel = clamp(F0.r + (1.0 - F0.r) * pow(1.0 - NoV, 5.0), 0.04, 0.95);
    vec3 R = reflect(-V, N);
    const float maxReflectionLOD = 4.0;
    vec3 reflection = textureLod(prefilterMap, R, roughness * maxReflectionLOD).rgb * skyIblIntensity;

    // Blend subtle tint + Fresnel reflection over the refracted background.
    float reflectionWeight = mix(fresnel, 1.0, metallic * 0.5) * mix(0.35, 1.0, surfaceAlpha);
    vec3 finalColor = mix(transmitted, reflection, clamp(reflectionWeight, 0.0, 0.85));

    FragColor = vec4(finalColor, 1.0);
}
