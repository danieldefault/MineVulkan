#version 450
// Cores e fatores em [0, 1] cabem em 16 bits. O UV não: dele saem o texel e o nível de mip.
precision mediump float;
precision highp int;
layout(set = 0, binding = 0) uniform mediump sampler2DArray uTex;

layout(push_constant) uniform PC {
    mat4 viewProj;
    vec4 chunkOrigin;
    vec4 camPos;
    vec4 fogColor;
} pc;

layout(location = 0) in highp vec3 vUV;
layout(location = 1) in float vShade;
layout(location = 2) in float vFog;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 t = texture(uTex, vUV);
    vec3 c = t.rgb * vShade;
    // Alpha só importa no passe da água (blend); na névoa ela fica opaca como o resto.
    outColor = vec4(mix(c, pc.fogColor.rgb, vFog), mix(t.a, 1.0, vFog));
}
