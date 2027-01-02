#version 430 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D gNormalDepth;
uniform sampler2DArray csmShadowMapRaw;

uniform mat4 inverseProjection;
uniform mat4 inverseView;
uniform mat4 csmViewMatrix;
uniform mat4 dirLightSpaceMatrix[4];
uniform float dirShadowCascadeSplits[4];
uniform int csmCascadeCount;
uniform bool csmEnabled;
uniform bool shadowEnabled;
uniform bool orthographicProjection;

uniform vec3 cameraPosition;
uniform vec3 sunDirection;
uniform vec3 sunColor;
uniform vec3 fogColor;
uniform float fogDensity;
uniform float anisotropy;
uniform float maxDistance;
uniform int stepCount;
uniform int frameIndex;

const float PI = 3.14159265359;

float interleavedGradientNoise(vec2 pixel) {
    vec2 jitter = pixel + float(frameIndex & 63) * vec2(5.588238, 11.176476);
    return fract(52.9829189 * fract(dot(jitter, vec2(0.06711056, 0.00583715))));
}

float henyeyGreenstein(float cosTheta, float g) {
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
    return (1.0 - g2) / (4.0 * PI * pow(denom, 1.5));
}

vec3 reconstructViewPosition(vec2 uv, float depth) {
    vec4 clipPos = vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec4 viewRay = inverseProjection * clipPos;
    vec3 viewPoint = viewRay.xyz / max(abs(viewRay.w), 1e-5);
    if (orthographicProjection) {
        viewPoint.z = -depth;
        return viewPoint;
    }
    return viewPoint * (depth / max(-viewPoint.z, 1e-5));
}

float sampleDirectionalShadow(vec3 worldPos, float viewDepth, int cascadeCount) {
    int cascadeIndex = 0;
    if (csmEnabled) {
        cascadeIndex = cascadeCount - 1;
        for (int i = 0; i < cascadeCount; ++i) {
            if (viewDepth <= dirShadowCascadeSplits[i]) {
                cascadeIndex = i;
                break;
            }
        }
    }

    vec4 lightClip = dirLightSpaceMatrix[cascadeIndex] * vec4(worldPos, 1.0);
    if (abs(lightClip.w) < 1e-6) {
        return 1.0;
    }
    vec3 projCoords = lightClip.xyz / lightClip.w * 0.5 + 0.5;
    if (projCoords.x < 0.0 || projCoords.x > 1.0 || projCoords.y < 0.0 || projCoords.y > 1.0 || projCoords.z > 1.0) {
        return 1.0;
    }

    float closestDepth = texture(csmShadowMapRaw, vec3(projCoords.xy, float(cascadeIndex))).r;
    const float bias = 0.0025;
    return (projCoords.z - bias <= closestDepth) ? 1.0 : 0.0;
}

void main() {
    if (fogDensity <= 0.0) {
        FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    float surfaceDepth = texture(gNormalDepth, v_TexCoord).a;
    vec3 rayOrigin = cameraPosition;
    vec3 rayDir;
    float rayLength;

    if (surfaceDepth > 0.0) {
        vec3 viewPos = reconstructViewPosition(v_TexCoord, surfaceDepth);
        vec3 worldPos = (inverseView * vec4(viewPos, 1.0)).xyz;
        if (orthographicProjection) {
            rayDir = normalize(mat3(inverseView) * vec3(0.0, 0.0, -1.0));
            rayOrigin = worldPos - rayDir * surfaceDepth;
            rayLength = min(surfaceDepth, maxDistance);
        } else {
            vec3 toSurface = worldPos - cameraPosition;
            float dist = length(toSurface);
            rayDir = toSurface / max(dist, 1e-5);
            rayLength = min(dist, maxDistance);
        }
    } else {
        vec4 clipPos = vec4(v_TexCoord * 2.0 - 1.0, 1.0, 1.0);
        vec4 viewFar = inverseProjection * clipPos;
        vec3 viewDir = orthographicProjection ? vec3(0.0, 0.0, -1.0) : normalize(viewFar.xyz / max(abs(viewFar.w), 1e-5));
        rayDir = normalize(mat3(inverseView) * viewDir);
        rayLength = maxDistance;
    }

    int steps = clamp(stepCount, 8, 128);
    float stepLen = rayLength / float(steps);
    float dither = interleavedGradientNoise(gl_FragCoord.xy);

    vec3 lightDir = normalize(sunDirection);
    float cosTheta = dot(rayDir, lightDir);
    float phase = henyeyGreenstein(cosTheta, clamp(anisotropy, -0.95, 0.95));

    // Hoist loop-invariant extinction, transmittance, and scatter terms out of the raymarch.
    float stepExtinction = fogDensity * stepLen;
    float stepTransmittance = exp(-stepExtinction);
    float oneMinusStepTrans = 1.0 - stepTransmittance;
    vec3 sunScatterColor = sunColor * fogColor * (phase * 2.5);
    vec3 ambientScatter = fogColor * 0.08;

    // Fast analytic path when shadows are disabled (constant medium along ray).
    if (!shadowEnabled) {
        float totalTransmittance = exp(-fogDensity * rayLength);
        vec3 totalScatter = (sunScatterColor + ambientScatter) * (1.0 - totalTransmittance);
        FragColor = vec4(totalScatter, totalTransmittance);
        return;
    }

    int cascadeCount = clamp(csmCascadeCount, 1, 4);
    vec3 rayStep = rayDir * stepLen;
    vec3 samplePos = rayOrigin + rayStep * dither;
    float viewDepth = -(csmViewMatrix * vec4(samplePos, 1.0)).z;
    float viewDepthStep = -(csmViewMatrix * vec4(rayStep, 0.0)).z;

    // Precompute linear light-space ray origin/step per cascade so the inner loop
    // advances shadow UVs with a single vec3 add instead of a mat4*vec4 multiply.
    vec4 lsOrigin[4];
    vec4 lsStep[4];
    int activeCascades = csmEnabled ? cascadeCount : 1;
    for (int c = 0; c < activeCascades; ++c) {
        lsOrigin[c] = dirLightSpaceMatrix[c] * vec4(samplePos, 1.0);
        lsStep[c] = dirLightSpaceMatrix[c] * vec4(rayStep, 0.0);
    }

    vec3 inScatter = vec3(0.0);
    float transmittance = 1.0;

    for (int i = 0; i < steps; ++i) {
        int cascadeIndex = 0;
        if (csmEnabled) {
            cascadeIndex = cascadeCount - 1;
            for (int c = 0; c < cascadeCount; ++c) {
                if (viewDepth <= dirShadowCascadeSplits[c]) {
                    cascadeIndex = c;
                    break;
                }
            }
        }

        float visibility = 1.0;
        vec4 lightClip = lsOrigin[cascadeIndex] + lsStep[cascadeIndex] * float(i);
        if (abs(lightClip.w) >= 1e-6) {
            vec3 projCoords = lightClip.xyz / lightClip.w * 0.5 + 0.5;
            if (projCoords.x >= 0.0 && projCoords.x <= 1.0 && projCoords.y >= 0.0 && projCoords.y <= 1.0 && projCoords.z <= 1.0) {
                float closestDepth = texture(csmShadowMapRaw, vec3(projCoords.xy, float(cascadeIndex))).r;
                visibility = (projCoords.z - 0.0025 <= closestDepth) ? 1.0 : 0.0;
            }
        }

        vec3 stepLight = sunScatterColor * visibility + ambientScatter;

        inScatter += (transmittance * oneMinusStepTrans) * stepLight;
        transmittance *= stepTransmittance;

        if (transmittance < 0.01) {
            break;
        }

        viewDepth += viewDepthStep;
    }

    FragColor = vec4(inScatter, transmittance);
}
