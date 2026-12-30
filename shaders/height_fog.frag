#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_SceneColorTex;
uniform sampler2D gNormalDepth;
uniform mat4 inverseProjection;
uniform mat4 inverseView;
uniform bool orthographicProjection;
uniform vec3 cameraPosition;
uniform vec3 sunDirection;
uniform vec3 fogColor;
uniform vec3 fogSunColor;
uniform float fogDensity;
uniform float fogHeight;
uniform float fogHeightFalloff;
uniform float maxFogDistance;

vec3 reconstructViewPosition(vec2 uv, float depth) {
    vec4 clipPosition = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec4 viewRay = inverseProjection * clipPosition;
    vec3 viewPoint = viewRay.xyz / max(abs(viewRay.w), 0.00001);
    if (orthographicProjection) {
        viewPoint.z = -depth;
        return viewPoint;
    }
    return viewPoint * (depth / max(-viewPoint.z, 0.00001));
}

void main() {
    vec4 scene = texture(u_SceneColorTex, v_TexCoord);
    if (fogDensity <= 0.0) {
        FragColor = scene;
        return;
    }

    float surfaceDepth = texture(gNormalDepth, v_TexCoord).a;

    vec3 worldPosition;
    float rayDistance;
    if (surfaceDepth > 0.0) {
        vec3 viewPosition = reconstructViewPosition(v_TexCoord, surfaceDepth);
        worldPosition = (inverseView * vec4(viewPosition, 1.0)).xyz;
        rayDistance = length(worldPosition - cameraPosition);
    } else {
        vec4 clipPosition = vec4(v_TexCoord * 2.0 - 1.0, 1.0, 1.0);
        vec4 viewFar = inverseProjection * clipPosition;
        vec3 viewDirection = orthographicProjection ? vec3(0.0, 0.0, -1.0) : normalize(viewFar.xyz / max(abs(viewFar.w), 0.00001));
        vec3 worldDirection = normalize(mat3(inverseView) * viewDirection);
        rayDistance = maxFogDistance;
        worldPosition = cameraPosition + worldDirection * rayDistance;
    }

    float falloff = max(fogHeightFalloff, 0.0);
    float verticalDelta = worldPosition.y - cameraPosition.y;
    float falloffDistance = falloff * verticalDelta;
    float heightIntegral =
        abs(falloffDistance) < 0.0001 ? rayDistance : rayDistance * (1.0 - exp(clamp(-falloffDistance, -50.0, 50.0))) / falloffDistance;
    float cameraHeightDensity = fogDensity * exp(clamp(-falloff * (cameraPosition.y - fogHeight), -50.0, 50.0));
    float opticalDepth = max(cameraHeightDensity * heightIntegral, 0.0);
    float fogFactor = clamp(1.0 - exp(-opticalDepth), 0.0, 1.0);

    vec3 viewDirection = normalize(worldPosition - cameraPosition);
    float sunAlignment = max(dot(viewDirection, normalize(sunDirection)), 0.0);
    float sunScatter = 0.25 * pow(sunAlignment, 16.0);
    vec3 scatteringColor = mix(fogColor, fogSunColor, sunScatter);
    FragColor = vec4(mix(scene.rgb, scatteringColor, fogFactor), scene.a);
}
