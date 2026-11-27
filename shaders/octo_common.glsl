// Impostor octaédrico (meia esfera de cima): N x N fotos do modelo, cada uma de uma direção.
// A direção de cada foto vem da posição dela na grade (mapa octaédrico); a borda da grade é o horizonte.
vec3 octoDecode(vec2 uv) {
    vec2 a = uv * 2.0 - 1.0;
    vec3 d = vec3((a.x + a.y) * 0.5, 0.0, (a.y - a.x) * 0.5);
    d.y = 1.0 - abs(d.x) - abs(d.z);
    return normalize(d);
}
vec2 octoEncode(vec3 d) {
    d.y = max(d.y, 0.0); // de baixo: usa as fotos do horizonte
    d /= abs(d.x) + abs(d.y) + abs(d.z);
    return vec2(d.x - d.z, d.x + d.z) * 0.5 + 0.5;
}
// Eixos da foto tirada da direção D (câmera olhando para -D): direita e cima.
void octoBasis(vec3 D, out vec3 R, out vec3 U) {
    vec3 up = abs(D.y) > 0.999 ? vec3(0.0, 0.0, -1.0) : vec3(0.0, 1.0, 0.0);
    R = normalize(cross(up, D));
    U = cross(D, R);
}
