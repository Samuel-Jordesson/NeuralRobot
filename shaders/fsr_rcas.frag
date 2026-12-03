#version 330 core
// FSR 1 - RCAS (nitidez adaptativa por contraste) na resolução da tela.
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uSrc;
uniform float uSharp; // 0 = máximo, 2 = pouco (em "stops", como no FSR)
void main() {
    ivec2 ip = ivec2(gl_FragCoord.xy);
    vec3 b = texelFetch(uSrc, ip + ivec2(0, -1), 0).rgb;
    vec3 d = texelFetch(uSrc, ip + ivec2(-1, 0), 0).rgb;
    vec3 e = texelFetch(uSrc, ip, 0).rgb;
    vec3 f = texelFetch(uSrc, ip + ivec2(1, 0), 0).rgb;
    vec3 h = texelFetch(uSrc, ip + ivec2(0, 1), 0).rgb;
    vec3 mn4 = min(min(b, d), min(f, h));
    vec3 mx4 = max(max(b, d), max(f, h));
    vec3 hitMin = mn4 / (4.0 * mx4 + 1e-5);
    vec3 hitMax = (1.0 - mx4) / (4.0 * mn4 - 4.0 - 1e-5);
    vec3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * exp2(-uSharp);
    vec3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
