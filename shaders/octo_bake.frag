#version 330 core
// Fotografa o modelo para o impostor: cor (alpha = tem folha/tronco) e normal no espaço do modelo
// com a profundidade (distância até o plano da foto) no alpha.
in vec3 vPos;
in vec3 vNormal;
in vec4 vTangent;
in vec2 vUV;
uniform sampler2D uBaseTex;
uniform sampler2D uNormalTex;
uniform int uAlphaCut;
uniform vec3 uCenter;
uniform float uRadius;
uniform vec3 uDir; // da árvore para a câmera da foto
layout(location = 0) out vec4 oAlbedo;
layout(location = 1) out vec4 oNormal;
void main() {
    vec4 base = texture(uBaseTex, vUV);
    if (uAlphaCut == 1 && base.a < 0.5) discard;
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) N = -N;
    vec3 T = normalize(vTangent.xyz - N * dot(N, vTangent.xyz));
    vec3 B = cross(N, T) * vTangent.w;
    vec3 tn = texture(uNormalTex, vUV).xyz * 2.0 - 1.0;
    N = normalize(T * tn.x + B * tn.y + N * tn.z);
    float depth = clamp(dot(vPos - uCenter, uDir) / uRadius * 0.5 + 0.5, 0.0, 1.0);
    oAlbedo = vec4(base.rgb, 1.0);
    oNormal = vec4(N * 0.5 + 0.5, depth);
}
