#version 330 core
// contorno (estilo Blender): pinta só a borda da silhueta da máscara, com a cor de cada objeto
in vec2 vUV;
uniform sampler2D uMask;
out vec4 oColor;
void main() {
    vec2 px = 1.0 / vec2(textureSize(uMask, 0));
    float c = texture(uMask, vUV).a;
    vec4 m = vec4(0.0);
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            if (x * x + y * y <= 5) {
                vec4 s = texture(uMask, vUV + vec2(x, y) * px);
                if (s.a > m.a) m = s;
            }
    float edge = m.a * (1.0 - c);
    if (edge < 0.01) discard;
    oColor = vec4(m.rgb, edge);
}
