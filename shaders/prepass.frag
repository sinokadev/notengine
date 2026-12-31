#version 430 core

layout(location = 0) out vec4 NormalDepth;
layout(location = 1) out float Roughness;

in vec2 TexCoords;
in vec3 ViewNormal;
in float ViewDepth;

struct Material {
    sampler2D albedoMap;
    sampler2D roughnessMap;
};
uniform Material material;
uniform int alphaPass;
uniform float materialOpacity;
uniform float materialRoughness;
uniform bool hasAlbedoMap;
uniform bool hasRoughnessMap;

void main() {
    float texAlpha = hasAlbedoMap ? texture(material.albedoMap, TexCoords).a : 1.0;
    float alpha = texAlpha * materialOpacity;
    if (alpha <= 0.0 || (alphaPass == 1 && alpha < 1.0)) {
        discard;
    }

    vec3 viewNormal = normalize(ViewNormal);
    if (!gl_FrontFacing) {
        viewNormal = -viewNormal;
    }
    NormalDepth = vec4(viewNormal, ViewDepth);
    float roughness = hasRoughnessMap ? texture(material.roughnessMap, TexCoords).r : materialRoughness;
    Roughness = clamp(roughness, 0.0, 1.0);
}
