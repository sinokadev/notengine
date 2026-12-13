#version 330 core

in vec2 v_TexCoord;
out vec4 FragColor;

uniform sampler2D u_InputTex;
uniform vec2 u_TexelSize;
uniform float u_LumaThreshold;
uniform float u_RelativeThreshold;
uniform float u_EdgeThreshold;

float luma(vec3 color) {
    return dot(color, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec3 rgbNW = texture(u_InputTex, v_TexCoord + vec2(-1.0, -1.0) * u_TexelSize).rgb;
    vec3 rgbNE = texture(u_InputTex, v_TexCoord + vec2(1.0, -1.0) * u_TexelSize).rgb;
    vec3 rgbSW = texture(u_InputTex, v_TexCoord + vec2(-1.0, 1.0) * u_TexelSize).rgb;
    vec3 rgbSE = texture(u_InputTex, v_TexCoord + vec2(1.0, 1.0) * u_TexelSize).rgb;
    vec4 center = texture(u_InputTex, v_TexCoord);
    vec3 rgbM = center.rgb;

    float lumaNW = luma(rgbNW);
    float lumaNE = luma(rgbNE);
    float lumaSW = luma(rgbSW);
    float lumaSE = luma(rgbSE);
    float lumaM = luma(rgbM);
    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));

    // Fall back to the classic FXAA constants when a caller binds the shader
    // directly without supplying the optional tuning uniforms.
    float lumaThreshold = u_LumaThreshold > 0.0 ? u_LumaThreshold : 0.03125;
    float relativeThreshold = u_RelativeThreshold > 0.0 ? u_RelativeThreshold : 0.0078125;
    float edgeThreshold = u_EdgeThreshold > 0.0 ? u_EdgeThreshold : 8.0;

    vec2 direction = vec2(-((lumaNW + lumaNE) - (lumaSW + lumaSE)), (lumaNW + lumaSW) - (lumaNE + lumaSE));
    float directionReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * lumaThreshold, relativeThreshold);
    float inverseMinDirection = 1.0 / (min(abs(direction.x), abs(direction.y)) + directionReduce);
    direction = clamp(direction * inverseMinDirection, vec2(-edgeThreshold), vec2(edgeThreshold)) * u_TexelSize;

    vec3 rgbA = 0.5 * (texture(u_InputTex, v_TexCoord + direction * (1.0 / 3.0 - 0.5)).rgb +
                       texture(u_InputTex, v_TexCoord + direction * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (texture(u_InputTex, v_TexCoord + direction * -0.5).rgb + texture(u_InputTex, v_TexCoord + direction * 0.5).rgb);
    float lumaB = luma(rgbB);

    FragColor = vec4(lumaB < lumaMin || lumaB > lumaMax ? rgbA : rgbB, center.a);
}
