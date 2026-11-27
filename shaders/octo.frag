#version 330 core
#include "common.glsl"
// Impostor octaédrico: mistura as 3 fotos mais próximas da direção de onde se olha, com a normal
// das fotos para a luz do sol/céu como no modelo de verdade. uFade: parte dos pixels que já é
// impostor (o resto fica com o modelo 3D, pontilhado complementar -> troca sem salto).
in vec2 vUV0, vUV1, vUV2;
flat in vec2 vFrame0, vFrame1, vFrame2;
flat in vec3 vW;
in vec3 vWorld;
flat in vec3 vToView;
uniform sampler2D uOctoAlbedo;
uniform sampler2D uOctoNormal;
uniform int uOctoN;
uniform float uRadius;
uniform mat4 uModel;
uniform float uFade;
uniform int uPass; // 0 cor, 1 pré-passo (normal), 2 só profundidade
out vec4 FragColor;

void tap(vec2 uv, vec2 fr, float w, inout vec4 col, inout vec4 nrm, inout float a) {
    if (w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
    vec2 t = (fr + uv) / float(uOctoN);
    vec4 c = texture(uOctoAlbedo, t);
    float wa = w * c.a;
    col.rgb += c.rgb * wa;
    a += wa;
    if (uPass != 2) nrm += texture(uOctoNormal, t) * wa;
}

void main() {
    if (uFade < 1.0 && ign(gl_FragCoord.xy) >= uFade) discard;
    vec4 col = vec4(0.0), nrm = vec4(0.0);
    float a = 0.0;
    tap(vUV0, vFrame0, vW.x, col, nrm, a);
    tap(vUV1, vFrame1, vW.y, col, nrm, a);
    tap(vUV2, vFrame2, vW.z, col, nrm, a);
    if (a < 0.5) discard;
    if (uPass == 2) return;
    nrm /= a;
    vec3 N = normalize(mat3(uModel) * (nrm.xyz * 2.0 - 1.0));
    if (uPass == 1) { FragColor = vec4(N, 1.0); return; }
    vec3 albedo = col.rgb / a;
    // ponto de verdade na copa (profundidade da foto): a sombra cai certa por dentro da árvore
    float scale = length(mat3(uModel)[0]);
    vec3 P = vWorld + vToView * (nrm.a * 2.0 - 1.0) * uRadius * scale;
    FragColor = vec4(shadePBR(albedo, 0.0, 0.85, 1.0, N, P), 1.0);
}
