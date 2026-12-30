#version 430 core

in vec3 FragPos;
in vec2 TexCoords;
in vec3 Normal;

out vec4 FragColor;

uniform vec3 cameraPos;
uniform float u_Time;
uniform int u_PortalMode;
uniform vec2 u_PlaneSize;

// --- SDF Helpers ---
float sdSphere(vec3 p, float r) {
    return length(p) - r;
}

float sdTorus(vec3 p, vec2 t) {
    vec2 q = vec2(length(p.xz) - t.x, p.y);
    return length(q) - t.y;
}

float sdBox(vec3 p, vec3 b) {
    vec3 q = abs(p) - b;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0);
}

float smin(float a, float b, float k) {
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

mat2 rot2(float a) {
    float s = sin(a);
    float c = cos(a);
    return mat2(c, -s, s, c);
}

vec3 palette(float t) {
    vec3 a = vec3(0.50, 0.50, 0.55);
    vec3 b = vec3(0.45, 0.45, 0.50);
    vec3 c = vec3(1.00, 1.00, 1.00);
    vec3 d = vec3(0.05, 0.25, 0.55);
    return a + b * cos(6.28318 * (c * t + d));
}

// Mode 0: Smooth metaball / torus-sphere fusion
float mapMetaballs(vec3 p) {
    vec3 q = p - vec3(0.0, 0.0, -3.2);
    q.xz *= rot2(u_Time * 0.45);
    q.yz *= rot2(u_Time * 0.25);

    float torus = sdTorus(q, vec2(0.85, 0.22));
    float s1 = sdSphere(q - vec3(sin(u_Time * 1.1) * 1.1, cos(u_Time * 0.8) * 0.55, 0.0), 0.48);
    float s2 = sdSphere(q - vec3(cos(u_Time * 0.9) * 0.95, sin(u_Time * 1.3) * 0.6, sin(u_Time * 0.7) * 0.7), 0.40);
    float s3 = sdSphere(q - vec3(0.0, sin(u_Time * 0.65) * 0.75, cos(u_Time * 1.2) * 0.95), 0.35);

    float d = smin(torus, s1, 0.45);
    d = smin(d, s2, 0.42);
    d = smin(d, s3, 0.38);

    // Subtle floor inside the portal universe
    float floorD = p.y + 1.55;
    return min(d, floorD);
}

// Mode 1: Infinite domain-repeated cyber pillars
float mapLattice(vec3 p) {
    vec3 q = p;
    q.z -= u_Time * 1.6;
    q.xy *= rot2(sin(q.z * 0.12) * 0.25);

    vec3 cell = mod(q + 2.0, 4.0) - 2.0;
    float pillar = sdBox(cell, vec3(0.32, 2.0, 0.32));
    float beamX = sdBox(cell, vec3(2.0, 0.16, 0.16));
    float beamZ = sdBox(cell, vec3(0.16, 0.16, 2.0));
    float sphere = sdSphere(cell, 0.48 + 0.12 * sin(u_Time * 2.5 + q.z * 0.7));

    float lattice = min(min(pillar, beamX), beamZ);
    return smin(lattice, sphere, 0.25);
}

// Mode 2: Twisted gyroid sculpture
float mapGyroid(vec3 p) {
    vec3 q = p - vec3(0.0, 0.0, -3.5);
    q.xz *= rot2(u_Time * 0.35);
    q.xy *= rot2(u_Time * 0.20);

    float bound = sdSphere(q, 1.55);
    float scale = 3.2;
    vec3 g = q * scale;
    float gyroid = (dot(sin(g), cos(g.yzx)) - 0.18) / scale;
    float shell = max(bound, abs(gyroid) - 0.09);

    return shell;
}

float mapScene(vec3 p) {
    if (u_PortalMode == 1) {
        return mapLattice(p);
    }
    if (u_PortalMode == 2) {
        return mapGyroid(p);
    }
    return mapMetaballs(p);
}

vec3 calcNormal(vec3 p) {
    const vec2 e = vec2(0.0015, -0.0015);
    return normalize(
        e.xyy * mapScene(p + e.xyy) +
        e.yyx * mapScene(p + e.yyx) +
        e.yxy * mapScene(p + e.yxy) +
        e.xxx * mapScene(p + e.xxx)
    );
}

float calcSoftShadow(vec3 ro, vec3 rd) {
    float res = 1.0;
    float t = 0.03;
    for (int i = 0; i < 24; ++i) {
        float h = mapScene(ro + rd * t);
        if (h < 0.001) {
            return 0.05;
        }
        res = min(res, 10.0 * h / t);
        t += clamp(h, 0.02, 0.45);
        if (t > 12.0) {
            break;
        }
    }
    return clamp(res, 0.05, 1.0);
}

float calcAO(vec3 p, vec3 n) {
    float occ = 0.0;
    float sca = 1.0;
    for (int i = 0; i < 5; ++i) {
        float h = 0.03 + 0.18 * float(i);
        float d = mapScene(p + h * n);
        occ += (h - d) * sca;
        sca *= 0.68;
    }
    return clamp(1.0 - 1.5 * occ, 0.0, 1.0);
}

void main() {
    // True 3D parallax ray from the FPS camera through the plane fragment!
    vec3 rd = normalize(FragPos - cameraPos);

    // Portal origin starts at the plane surface so we look into the virtual space behind it.
    vec3 portalOrigin = vec3((TexCoords - 0.5) * u_PlaneSize, 0.0);
    vec3 ro = portalOrigin + rd * 0.02;

    float t = 0.0;
    float maxDist = 28.0;
    bool hit = false;

    for (int i = 0; i < 96; ++i) {
        vec3 p = ro + rd * t;
        float d = mapScene(p);
        if (d < 0.002) {
            hit = true;
            break;
        }
        t += d * 0.9;
        if (t > maxDist) {
            break;
        }
    }

    // Background sky gradient inside the portal
    vec3 col = mix(vec3(0.03, 0.04, 0.09), vec3(0.08, 0.16, 0.30), clamp(rd.y * 0.5 + 0.5, 0.0, 1.0));
    col += vec3(0.25, 0.45, 0.85) * pow(max(dot(rd, normalize(vec3(0.3, 0.4, -1.0))), 0.0), 12.0) * 0.5;

    if (hit) {
        vec3 p = ro + rd * t;
        vec3 n = calcNormal(p);
        vec3 lightDir = normalize(vec3(0.55, 0.80, 0.45));
        vec3 viewDir = -rd;
        vec3 halfDir = normalize(lightDir + viewDir);

        float diff = max(dot(n, lightDir), 0.0);
        float spec = pow(max(dot(n, halfDir), 0.0), 48.0);
        float fresnel = pow(1.0 - max(dot(n, viewDir), 0.0), 4.0);
        float ao = calcAO(p, n);
        float shadow = (u_PortalMode == 1) ? 1.0 : calcSoftShadow(p + n * 0.01, lightDir);

        vec3 baseColor;
        if (u_PortalMode == 0 && p.y < -1.52) {
            float checker = mod(floor(p.x * 1.5) + floor(p.z * 1.5), 2.0);
            baseColor = mix(vec3(0.06, 0.07, 0.10), vec3(0.18, 0.22, 0.30), checker);
        } else if (u_PortalMode == 1) {
            baseColor = palette(length(p.xy) * 0.12 + p.z * 0.05 - u_Time * 0.15);
        } else if (u_PortalMode == 2) {
            baseColor = palette(dot(n, vec3(0.4, 0.7, 0.3)) * 0.6 + length(p) * 0.25 + u_Time * 0.1);
        } else {
            baseColor = palette(0.15 + 0.35 * dot(n, lightDir) + u_Time * 0.08);
        }

        vec3 rimColor = (u_PortalMode == 1) ? vec3(0.2, 0.9, 1.0) : vec3(0.95, 0.55, 0.25);
        col = baseColor * (0.14 * ao + 1.15 * diff * shadow);
        col += vec3(1.0, 0.95, 0.9) * spec * shadow * 0.85;
        col += rimColor * fresnel * 0.7;

        // Atmospheric distance fog inside the portal
        float fog = 1.0 - exp(-t * 0.075);
        col = mix(col, vec3(0.03, 0.05, 0.10), clamp(fog, 0.0, 1.0));
    }

    // Subtle glowing portal rim along the plane border
    vec2 edge = min(TexCoords, 1.0 - TexCoords);
    float borderDist = min(edge.x, edge.y);
    float rimGlow = exp(-borderDist * 28.0);
    vec3 rimTint = (u_PortalMode == 0) ? vec3(0.25, 0.65, 1.0)
                 : (u_PortalMode == 1) ? vec3(0.15, 1.0, 0.75)
                                       : vec3(1.0, 0.40, 0.75);
    col += rimTint * rimGlow * 0.9;

    FragColor = vec4(col, 1.0);
}
