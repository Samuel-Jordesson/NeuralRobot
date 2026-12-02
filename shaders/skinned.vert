#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aTangent;
layout(location = 4) in uvec4 aBones;
layout(location = 5) in vec4 aWeights;

const int MAX_BONES = 27;
uniform mat4 uBones[MAX_BONES];
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform int uHideMask; // ossos cujas peças não são desenhadas (cobertas pela roupa)
// grama/plantas: quem passa (pés xyz, raio w) empurra as folhas para fora e para baixo
uniform int uBendCount;
uniform vec4 uPushers[8];
uniform float uTime;

out vec3 vPos;
out vec3 vNormal;
out vec4 vTangent;
out vec2 vUV;
out vec3 vDebug;

vec3 boneColor(uint b) {
    float h = float(b) * 0.61803398875;
    vec3 c = clamp(abs(fract(h + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    return mix(vec3(0.15), c, 0.9);
}

void main() {
    mat4 skin = uBones[aBones.x] * aWeights.x + uBones[aBones.y] * aWeights.y +
                uBones[aBones.z] * aWeights.z + uBones[aBones.w] * aWeights.w;
    vec4 wp = uModel * (skin * vec4(aPos, 1.0));
    if (uBendCount > 0) {
        vec3 base = uModel[3].xyz;
        float h = max(wp.y - base.y, 0.0);
        for (int i = 0; i < uBendCount; ++i) {
            vec3 c = uPushers[i].xyz;
            float r = uPushers[i].w;
            vec2 d = wp.xz - c.xz;
            float dist = length(d);
            float k = clamp(1.0 - dist / r, 0.0, 1.0);
            if (k <= 0.0 || wp.y < c.y - 0.3 || wp.y > c.y + 1.6) continue;
            k = k * k * (3.0 - 2.0 * k);
            vec2 dir = dist > 1e-3 ? d / dist : vec2(1.0, 0.0);
            float bend = k * min(h, 1.0);
            // treme um pouco enquanto encosta (folha mexendo)
            float wob = sin(uTime * 14.0 + dot(base.xz, vec2(3.1, 1.7)) + h * 6.0) * 0.25 * bend;
            wp.xz += (dir * 0.45 + vec2(-dir.y, dir.x) * wob * 0.4) * bend * r;
            wp.y -= bend * h * 0.45;
        }
    }
    mat3 nm = mat3(uModel) * mat3(skin);
    vPos = wp.xyz;
    vNormal = nm * aNormal;
    vTangent = vec4(nm * aTangent.xyz, aTangent.w);
    vUV = aUV;
    vDebug = boneColor(aBones.x) * aWeights.x + boneColor(aBones.y) * aWeights.y +
             boneColor(aBones.z) * aWeights.z + boneColor(aBones.w) * aWeights.w;
    gl_Position = uViewProj * wp;
    if (uHideMask != 0 && aWeights.x > 0.5 && ((uHideMask >> int(aBones.x)) & 1) != 0)
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // fora da tela: o triângulo some
}
