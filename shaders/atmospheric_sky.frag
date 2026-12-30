#version 330 core
out vec4 FragColor;

in vec3 TexCoords;

uniform vec3 u_SunDirection;
uniform vec3 u_SunColor;
uniform float u_SunIntensity;
uniform float u_RayleighScale;
uniform float u_MieScale;
uniform float u_AmbientIntensity;
uniform bool u_CaptureRadiance;

const float PI = 3.14159265359;
const float EARTH_RADIUS = 6360e3;
const float ATMO_RADIUS = 6420e3;
const float RAYLEIGH_HEIGHT = 8000.0;
const float MIE_HEIGHT = 1200.0;
const vec3 BETA_RAYLEIGH = vec3(5.8e-6, 13.5e-6, 33.1e-6);
const vec3 BETA_MIE = vec3(21e-6);
const float MIE_G = 0.76;

vec2 raySphereIntersect(vec3 ro, vec3 rd, float radius) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float d = b * b - c;
    if (d < 0.0) {
        return vec2(-1.0);
    }
    float sqrtD = sqrt(d);
    return vec2(-b - sqrtD, -b + sqrtD);
}

vec3 computeAtmosphericSky(vec3 rayDir, vec3 sunDir) {
    vec3 ro = vec3(0.0, EARTH_RADIUS + 1.0, 0.0);
    vec2 hit = raySphereIntersect(ro, rayDir, ATMO_RADIUS);
    if (hit.y <= 0.0) {
        return vec3(0.0);
    }

    const int PRIMARY_STEPS = 12;
    const int LIGHT_STEPS = 6;

    float rayLen = hit.y;
    float stepLen = rayLen / float(PRIMARY_STEPS);

    vec3 betaR = BETA_RAYLEIGH * max(u_RayleighScale, 0.0);
    vec3 betaM = BETA_MIE * max(u_MieScale, 0.0);

    float mu = dot(rayDir, sunDir);
    float phaseR = 3.0 / (16.0 * PI) * (1.0 + mu * mu);
    float g2 = MIE_G * MIE_G;
    float phaseM = 3.0 / (8.0 * PI) * ((1.0 - g2) * (1.0 + mu * mu)) / ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * MIE_G * mu, 1e-4), 1.5));

    vec3 sumR = vec3(0.0);
    vec3 sumM = vec3(0.0);
    float optDepthR = 0.0;
    float optDepthM = 0.0;

    for (int i = 0; i < PRIMARY_STEPS; ++i) {
        vec3 samplePos = ro + rayDir * ((float(i) + 0.5) * stepLen);
        float height = max(length(samplePos) - EARTH_RADIUS, 0.0);

        float hr = exp(-height / RAYLEIGH_HEIGHT) * stepLen;
        float hm = exp(-height / MIE_HEIGHT) * stepLen;
        optDepthR += hr;
        optDepthM += hm;

        vec2 sunHit = raySphereIntersect(samplePos, sunDir, ATMO_RADIUS);
        float sunStepLen = max(sunHit.y, 0.0) / float(LIGHT_STEPS);
        float sunOptR = 0.0;
        float sunOptM = 0.0;
        bool occluded = false;

        for (int j = 0; j < LIGHT_STEPS; ++j) {
            vec3 sunSamplePos = samplePos + sunDir * ((float(j) + 0.5) * sunStepLen);
            float sunHeight = length(sunSamplePos) - EARTH_RADIUS;
            if (sunHeight < 0.0) {
                occluded = true;
                break;
            }
            sunOptR += exp(-sunHeight / RAYLEIGH_HEIGHT) * sunStepLen;
            sunOptM += exp(-sunHeight / MIE_HEIGHT) * sunStepLen;
        }

        if (!occluded) {
            vec3 tau = betaR * (optDepthR + sunOptR) + betaM * 1.1 * (optDepthM + sunOptM);
            vec3 attenuation = exp(-tau);
            sumR += hr * attenuation;
            sumM += hm * attenuation;
        }
    }

    vec3 sky = u_SunIntensity * u_SunColor * (phaseR * betaR * sumR + phaseM * betaM * sumM);

    // Subtle solar disc when looking directly at the sun above the horizon.
    float sunDisc = smoothstep(0.99945, 0.99985, mu);
    float aboveHorizon = smoothstep(-0.04, 0.04, sunDir.y);
    sky += u_SunColor * u_SunIntensity * 4.0 * sunDisc * aboveHorizon * exp(-betaR * optDepthR);

    // Gentle night-sky floor when the sun sets well below the horizon.
    float nightFactor = smoothstep(0.05, -0.25, sunDir.y);
    sky += vec3(0.008, 0.012, 0.025) * nightFactor;

    return max(sky, vec3(0.0));
}

void main() {
    vec3 dir = normalize(TexCoords);
    vec3 sunDir = normalize(u_SunDirection);

    // Smoothly blend below-horizon directions toward a darkened horizon ground tone.
    vec3 evalDir = vec3(dir.x, max(dir.y, 0.002), dir.z);
    evalDir = normalize(evalDir);
    vec3 color = computeAtmosphericSky(evalDir, sunDir);

    if (dir.y < 0.0) {
        float groundFade = smoothstep(0.0, -0.25, dir.y);
        vec3 groundTint = color * vec3(0.28, 0.25, 0.22);
        color = mix(color, groundTint, groundFade);
    }

    if (u_CaptureRadiance) {
        FragColor = vec4(color, 1.0);
        return;
    }

    FragColor = vec4(color * u_AmbientIntensity, 1.0);
}
