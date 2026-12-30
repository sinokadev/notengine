#version 430 core

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aTexCoords;
layout(location = 2) in vec3 aNormal;
layout(location = 3) in vec4 aTangent;

// Instance transform
layout(location = 4) in mat4 instanceModel;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
uniform bool isInstanced;

out vec3 FragPos;
out vec2 TexCoords;
out vec3 Normal;
out mat3 TBN;

void main() {
    mat4 modelMatrix = isInstanced ? instanceModel : model;

    mat3 normalMatrix = mat3(transpose(inverse(modelMatrix)));

    // World-space position
    FragPos = vec3(modelMatrix * vec4(aPos, 1.0));

    // World-space normal
    vec3 N = normalize(normalMatrix * aNormal);

    // Tangents transform with the model matrix; normals use its inverse
    // transpose. Re-orthogonalize after non-uniform scaling.
    vec3 tangentCandidate = mat3(modelMatrix) * aTangent.xyz;
    tangentCandidate -= dot(tangentCandidate, N) * N;
    if (dot(tangentCandidate, tangentCandidate) < 0.000001) {
        vec3 helper = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        tangentCandidate = cross(helper, N);
    }
    vec3 T = normalize(tangentCandidate);

    // Bitangent (preserve tangent handedness from glTF/calculated tangents for mirrored UVs)
    float tangentSign = aTangent.w < 0.0 ? -1.0 : 1.0;
    vec3 B = normalize(cross(N, T)) * tangentSign;

    Normal = N;
    TBN = mat3(T, B, N);

    TexCoords = aTexCoords;

    gl_Position = projection * view * modelMatrix * vec4(aPos, 1.0);
}
