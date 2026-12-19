#version 430 core

struct GpuParticle {
    vec4 positionSize;  // xyz = world position, w = billboard size
    vec4 velocityAge;   // xyz = world velocity, w = elapsed age (seconds)
    vec4 color;         // rgba = base color & opacity
    vec4 lifetimeAlive; // x = lifetime (seconds), y = alive flag (1.0 alive / 0.0 dead), zw = padding
};

layout(std430, binding = 3) readonly buffer ParticleBuffer {
    GpuParticle particles[];
};

uniform mat4 u_View;
uniform mat4 u_Projection;

out vec4 vColor;
out vec2 vCorner;
out vec2 vUv;
out float vNormalizedAge;

const vec2 kQuadCorners[4] = vec2[4](vec2(-0.5, -0.5), vec2(0.5, -0.5), vec2(-0.5, 0.5), vec2(0.5, 0.5));

void main() {
    GpuParticle p = particles[gl_InstanceID];

    if (p.lifetimeAlive.y < 0.5 || p.positionSize.w <= 0.0 || p.color.a <= 0.0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColor = vec4(0.0);
        vCorner = vec2(0.0);
        vUv = vec2(0.0);
        vNormalizedAge = 1.0;
        return;
    }

    vec2 corner = kQuadCorners[gl_VertexID & 3];
    float size = p.positionSize.w;

    vec3 cameraRight = vec3(u_View[0][0], u_View[1][0], u_View[2][0]);
    vec3 cameraUp = vec3(u_View[0][1], u_View[1][1], u_View[2][1]);

    vec3 worldPos = p.positionSize.xyz + cameraRight * (corner.x * size) + cameraUp * (corner.y * size);
    gl_Position = u_Projection * u_View * vec4(worldPos, 1.0);

    vNormalizedAge = clamp(p.velocityAge.w / max(p.lifetimeAlive.x, 1.0e-4), 0.0, 1.0);
    vColor = p.color;
    vCorner = corner;
    vUv = corner + vec2(0.5);
}
