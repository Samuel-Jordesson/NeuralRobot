#version 330 core
// FSR 1 - EASU (aumento de resolução com borda preservada): Lanczos-2 numa janela 4x4,
// com o resultado preso entre o menor e o maior dos 4 texels mais perto (evita halos).
in vec2 vUV;
out vec4 FragColor;
uniform sampler2D uSrc;
float lanczos2(float x) {
    x = abs(x);
    if (x < 1e-4) return 1.0;
    if (x >= 2.0) return 0.0;
    float px = 3.14159265 * x;
    return 2.0 * sin(px) * sin(px * 0.5) / (px * px);
}
void main() {
    vec2 size = vec2(textureSize(uSrc, 0));
    vec2 p = vUV * size - 0.5;
    vec2 f = fract(p);
    vec2 base = floor(p);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    vec3 mn = vec3(1e9), mx = vec3(-1e9);
    for (int y = -1; y <= 2; ++y)
        for (int x = -1; x <= 2; ++x) {
            vec3 c = texelFetch(uSrc, ivec2(clamp(base + vec2(x, y), vec2(0.0), size - 1.0)), 0).rgb;
            float w = lanczos2(float(x) - f.x) * lanczos2(float(y) - f.y);
            sum += c * w;
            wsum += w;
            if (x >= 0 && x <= 1 && y >= 0 && y <= 1) { mn = min(mn, c); mx = max(mx, c); }
        }
    FragColor = vec4(clamp(sum / max(wsum, 1e-4), mn, mx), 1.0);
}
