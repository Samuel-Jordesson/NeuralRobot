#version 330 core
// Pré-passo: normal no mundo (a profundidade vai no depth buffer). Usado por SSAO, névoa e luz volumétrica.
in vec3 vNormal;
in vec2 vUV;
uniform sampler2D uBaseTex;
uniform int uAlphaCut; // folhagem: recorte pelo alpha da textura
out vec4 FragColor;
uniform float uFadeOut; // árvore virando impostor: parte dos pixels que já é do impostor
float ignF(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
void main() {
    if (uFadeOut > 0.0 && ignF(gl_FragCoord.xy) < uFadeOut) discard;
    if (uAlphaCut == 1 && texture(uBaseTex, vUV).a < 0.5) discard;
    vec3 n = normalize(vNormal);
    FragColor = vec4(gl_FrontFacing ? n : -n, 1.0);
}
