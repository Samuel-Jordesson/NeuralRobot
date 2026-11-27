#version 330 core
#include "octo_common.glsl"
// Quadrado virado para a câmera; escolhe as 3 fotos mais perto da direção de onde se olha e, para
// cada uma, onde o raio da câmera cruza o plano da foto (as 3 são misturadas no fragment).
layout(location = 0) in vec2 aCorner; // -1..1
uniform mat4 uModel;
uniform mat4 uInvModel;
uniform mat4 uViewProj;
uniform vec3 uViewPos;   // câmera (perspectiva)
uniform vec3 uSunDirO;  // sombra: direção PARA o sol (projeção paralela)
uniform int uOrtho;
uniform vec3 uCenter;
uniform float uRadius;
uniform int uOctoN;
out vec2 vUV0, vUV1, vUV2;
flat out vec2 vFrame0, vFrame1, vFrame2;
flat out vec3 vW;
out vec3 vWorld;
flat out vec3 vToView; // mundo, da árvore para quem olha

void main() {
    vec3 viewL = uOrtho == 1 ? normalize(mat3(uInvModel) * uSunDirO)
                             : normalize((uInvModel * vec4(uViewPos, 1.0)).xyz - uCenter);
    // quadrado em volta da esfera do modelo, de frente para quem olha
    vec3 R, U;
    octoBasis(viewL, R, U);
    vec3 pL = uCenter + (R * aCorner.x + U * aCorner.y) * uRadius * 1.08;
    // 3 fotos: triângulo da grade que contém a direção
    float n1 = float(uOctoN - 1);
    vec2 g = octoEncode(viewL) * n1;
    vec2 b = clamp(floor(g), vec2(0.0), vec2(n1 - 1.0));
    vec2 f = g - b;
    vec2 f0, f1, f2;
    if (f.x + f.y < 1.0) { f0 = b; f1 = b + vec2(1, 0); f2 = b + vec2(0, 1); vW = vec3(1.0 - f.x - f.y, f.x, f.y); }
    else { f0 = b + vec2(1, 1); f1 = b + vec2(0, 1); f2 = b + vec2(1, 0); vW = vec3(f.x + f.y - 1.0, 1.0 - f.x, 1.0 - f.y); }
    vW = max(vW, 0.0);
    vFrame0 = f0; vFrame1 = f1; vFrame2 = f2;
    // raio de quem olha passando por este canto -> ponto no plano de cada foto
    vec3 camL = (uInvModel * vec4(uViewPos, 1.0)).xyz;
    vec3 rd = uOrtho == 1 ? -viewL : normalize(pL - camL);
    vec2 uv[3];
    vec2 fr[3] = vec2[3](f0, f1, f2);
    for (int k = 0; k < 3; ++k) {
        vec3 D = octoDecode(fr[k] / n1), Rk, Uk;
        octoBasis(D, Rk, Uk);
        float den = dot(rd, D);
        float t = abs(den) > 1e-4 ? dot(uCenter - pL, D) / den : 0.0;
        vec3 h = pL + rd * t - uCenter;
        uv[k] = vec2(dot(h, Rk), dot(h, Uk)) / uRadius * 0.5 + 0.5;
    }
    vUV0 = uv[0]; vUV1 = uv[1]; vUV2 = uv[2];
    vec4 wp = uModel * vec4(pL, 1.0);
    vWorld = wp.xyz;
    vToView = normalize(mat3(uModel) * viewL);
    gl_Position = uViewProj * wp;
}
