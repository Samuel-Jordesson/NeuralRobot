#version 330 core
in vec2 vUV;
uniform sampler2D uBaseTex;
uniform int uAlphaCut;
uniform vec3 uColor;
out vec4 oColor;
void main() {
    if (uAlphaCut == 1 && texture(uBaseTex, vUV).a < 0.5) discard;
    oColor = vec4(uColor, 1.0);
}
