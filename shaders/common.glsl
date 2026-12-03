// Iluminação compartilhada: PBR (GGX), sombras do sol em cascata (CSM) com PCF,
// luz do céu por IBL (irradiância + reflexo pré-filtrado), SSAO e sombra das nuvens.
uniform vec3 uSunDir;      // direção PARA o sol
uniform vec3 uSunColor;    // iluminância do sol já atenuada pela atmosfera
uniform vec3 uCamPos;
uniform vec3 uCamFwd;
uniform float uTime;

uniform sampler2DArrayShadow uShadowMap;
uniform sampler2DArray uShadowRaw; // a mesma sombra sem comparação (busca do bloqueador: penumbra que cresce com a distância)
uniform float uCascadeDepth[4];      // profundidade (m) que cada cascata cobre
uniform mat4 uCascadeVP[4];
uniform vec4 uCascadeSplits;  // distância final de cada cascata
uniform vec4 uCascadeTexel;   // tamanho de um texel da cascata no mundo (m)
uniform int uCascadeCount;
uniform float uShadowSoftness;
uniform float uShadowDistance;

uniform samplerCube uIrradiance; // radiância média cosseno-ponderada (E/pi)
uniform samplerCube uEnvMap;     // céu pré-filtrado por rugosidade nos mips
uniform float uEnvMaxLod;

uniform sampler2D uAOTex;
uniform int uUseSSAO;
uniform vec2 uRenderSize;

uniform vec3 uCharPos;     // sombra de contato (só sem SSAO)
uniform vec3 uFlashPos;    // luz pontual do clarão do tiro
uniform vec3 uFlashColor;  // zero quando não há tiro

uniform sampler2D uNoise; // R fbm grande, G médio, B fino, A fbm (repete sem emenda)

uniform int uClouds;
uniform float uCloudCoverage;
uniform int uCloudShadows;

// lado de dentro: mapa de teto do cenário (onde tem teto a luz do céu quase não chega)
uniform sampler2D uRoofMap; // R = altura do teto, G = quanto do entorno tem teto (suavizado)
uniform int uRoofOn;
uniform vec4 uRoofRect;     // x0, z0, 1/largura, 1/profundidade
uniform float uIndoorSky; // luz do céu que sobra dentro (configurações: escuridão de lugar fechado)

// luzes postas no editor: 0 pontual, 1 spot, 2 ambiente, 3 sol (direcional), 4 área
#define MAX_LIGHTS 16
uniform int uLightCount;
uniform vec4 uLightPos[MAX_LIGHTS];   // xyz, alcance
uniform vec4 uLightColor[MAX_LIGHTS]; // rgb já com o brilho, tipo
uniform vec4 uLightDir[MAX_LIGHTS];   // xyz direção do spot, cosseno do cone interno
uniform float uLightOuter[MAX_LIGHTS]; // cosseno do cone externo (área: tamanho do painel)
uniform int uLightShadow[MAX_LIGHTS];  // cubo de sombra da luz (0..3) ou -1 sem sombra
uniform samplerCube uLShadow0, uLShadow1, uLShadow2, uLShadow3; // distância até a luz

float lightShadowDist(int s, vec3 v) {
    if (s == 0) return texture(uLShadow0, v).r;
    if (s == 1) return texture(uLShadow1, v).r;
    if (s == 2) return texture(uLShadow2, v).r;
    return texture(uLShadow3, v).r;
}
// 1 = iluminado, 0 = na sombra (borda suave com 5 amostras)
float lightShadow(int s, vec3 P, vec3 N, vec3 lp) {
    vec3 v = P + N * 0.02 - lp;
    float d = length(v);
    vec3 dir = v / d;
    vec3 t1 = normalize(cross(dir, abs(dir.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0)));
    vec3 t2 = cross(dir, t1);
    const vec2 k[5] = vec2[](vec2(0.0), vec2(1.0, 0.3), vec2(-0.3, 1.0), vec2(-1.0, -0.3), vec2(0.3, -1.0));
    float sum = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec3 q = dir + (t1 * k[i].x + t2 * k[i].y) * 0.006;
        sum += d - 0.04 <= lightShadowDist(s, q) ? 1.0 : 0.0;
    }
    return sum / 5.0;
}

const float PI = 3.14159265;

// ---------------------------------------------------------------- ruído
float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
// ruído por pixel estável (interleaved gradient noise)
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

// ---------------------------------------------------------------- nuvens (camada a 1.8 km)
const float kCloudHeight = 1800.0;
const vec2 kWind = vec2(0.012, 0.005); // km/s

float cloudDensity(vec2 pKm, float lod) {
    vec2 p = pKm * 0.45 + kWind * uTime;
    float n = textureLod(uNoise, p * 0.25, lod).r * 0.72 + textureLod(uNoise, p * 0.93 + 0.37, lod).a * 0.28;
    float th = 1.0 - uCloudCoverage;
    return smoothstep(th - 0.1, th + 0.22, n);
}

// Sombra das nuvens no chão: projeta o ponto até a camada de nuvens na direção do sol.
float cloudShadow(vec3 P) {
    if (uClouds == 0 || uCloudShadows == 0 || uSunDir.y < 0.02) return 1.0;
    vec2 xz = P.xz + uSunDir.xz / uSunDir.y * (kCloudHeight - P.y);
    return 1.0 - 0.75 * cloudDensity(xz / 1000.0, 1.0);
}

// ---------------------------------------------------------------- sombras
const vec2 kPoisson[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2(0.94558609, -0.76890725), vec2(-0.09418410, -0.92938870),
    vec2(0.34495938, 0.29387760), vec2(-0.91588581, 0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543, 0.27676845), vec2(0.97484398, 0.75648379), vec2(0.44323325, -0.97511554),
    vec2(0.53742981, -0.47373420), vec2(-0.26496911, -0.41893023), vec2(0.79197514, 0.19090188),
    vec2(-0.24188840, 0.99706507), vec2(-0.81409955, 0.91437590), vec2(0.19984126, 0.78641367),
    vec2(0.14383161, -0.14100790));

int cascadeIndex(vec3 P, bool dither) {
    float d = dot(P - uCamPos, uCamFwd);
    int i = 0;
    while (i < uCascadeCount - 1 && d > uCascadeSplits[i]) ++i;
    if (dither && i < uCascadeCount - 1) {
        // transição pontilhada para a próxima cascata nos últimos 15% (sem costura visível)
        float start = i == 0 ? 0.0 : uCascadeSplits[i - 1];
        float f = (d - start) / (uCascadeSplits[i] - start);
        if (f > 0.85 && ign(gl_FragCoord.xy) < (f - 0.85) / 0.15) ++i;
    }
    return i;
}

float shadowFactor(vec3 P, vec3 N) {
    float d = dot(P - uCamPos, uCamFwd);
    if (d > uShadowDistance) return 1.0;
    int i = cascadeIndex(P, true);
    float ndl = clamp(dot(N, uSunDir), 0.0, 1.0);
    float texelW = uCascadeTexel[i];
    vec3 p = P + N * texelW * (1.5 + 2.5 * (1.0 - ndl));
    vec3 c = (uCascadeVP[i] * vec4(p, 1.0)).xyz * 0.5 + 0.5;
    if (c.z > 1.0) return 1.0;
    float texel = 1.0 / float(textureSize(uShadowMap, 0).x);
    // penumbra com tamanho constante no mundo (~4 cm), girada por pixel
    float a = ign(gl_FragCoord.xy) * 6.2831853;
    mat2 R = mat2(cos(a), sin(a), -sin(a), cos(a));
    // PCSS: acha a distância média de quem faz sombra; quanto mais longe, mais macia a borda
    // (como a sombra de verdade: dura no pé do objeto, suave longe dele)
    float uvPerM = texel / texelW;
    float search = 0.6 * uvPerM;
    float bsum = 0.0, bn = 0.0;
    for (int k = 0; k < 8; ++k) {
        float z = texture(uShadowRaw, vec3(c.xy + R * kPoisson[k * 2] * search, float(i))).r;
        if (z < c.z - 0.0003) { bsum += z; bn += 1.0; }
    }
    // sem bloqueador achado (peças finas): penumbra de antes, não "fura" a sombra
    float radius = clamp(uShadowSoftness * 0.035 / texelW, 1.0, 7.0) * texel;
    if (bn > 0.5) { // longe de quem faz a sombra (> ~1,5 m): a borda abre devagar
        float distM = (c.z - bsum / bn) * uCascadeDepth[i];
        float penM = uShadowSoftness * 0.025 * max(0.0, distM - 1.5);
        radius = clamp(radius + penM * uvPerM, radius, 7.0 * texel + radius);
    }
    float sum = 0.0;
    for (int k = 0; k < 16; ++k)
        sum += texture(uShadowMap, vec4(c.xy + R * kPoisson[k] * radius, float(i), c.z - 0.00015));
    float s = sum / 16.0;
    return mix(s, 1.0, smoothstep(uShadowDistance * 0.85, uShadowDistance, d));
}

// Uma amostra só (usada na luz volumétrica).
float shadowFast(vec3 P) {
    float d = dot(P - uCamPos, uCamFwd);
    if (d > uShadowDistance) return 1.0;
    int i = cascadeIndex(P, false);
    vec3 c = (uCascadeVP[i] * vec4(P, 1.0)).xyz * 0.5 + 0.5;
    if (c.z > 1.0 || any(lessThan(c.xy, vec2(0.0))) || any(greaterThan(c.xy, vec2(1.0)))) return 1.0;
    return texture(uShadowMap, vec4(c.xy, float(i), c.z - 0.0003));
}

// Sombra de contato suave sob o personagem (só quando o SSAO está desligado).
float contactShadow(vec3 P, vec3 N) {
    if (uUseSSAO == 1 || N.y < 0.5) return 1.0;
    float dy = uCharPos.y - P.y;
    if (dy < -0.05 || dy > 2.0) return 1.0;
    vec2 d = P.xz - uCharPos.xz;
    float r = 0.38 + dy * 0.3;
    float k = exp(-dot(d, d) / (r * r)) * clamp(1.0 - dy / 2.0, 0.0, 1.0);
    return 1.0 - 0.55 * k;
}

// ---------------------------------------------------------------- PBR
// Aproximação analítica do BRDF integrado (Karis, "Physically Based Shading on Mobile")
vec2 envBRDFApprox(float rough, float NdV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = rough * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// 0 = fora, 1 = dentro (embaixo de teto, longe das aberturas)
float indoorFactor(vec3 P) {
    return 0.0; // escuro em lugar fechado removido (pesava)
    if (uRoofOn == 0) return 0.0;
    vec2 uv = (P.xz - uRoofRect.xy) * uRoofRect.zw;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return 0.0;
    vec2 r = texture(uRoofMap, uv).rg;
    return P.y < r.x + 0.25 ? r.y : 0.0; // o próprio teto (de baixo) também é lado de dentro
}

// Luz direta de uma fonte na direção L (GGX + Lambert), já multiplicada por N·L.
vec3 directLight(vec3 albedo, float metal, float rough, vec3 N, vec3 V, vec3 L, vec3 F0) {
    float NdL = max(dot(N, L), 0.0);
    if (NdL <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NdV = max(dot(N, V), 1e-4), NdH = max(dot(N, H), 0.0), VdH = max(dot(V, H), 0.0);
    float a2 = pow(rough * rough, 2.0);
    float dd = NdH * NdH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdV / (NdV * (1.0 - k) + k)) * (NdL / (NdL * (1.0 - k) + k));
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdH, 5.0);
    vec3 spec = D * G * F / max(4.0 * NdV * NdL, 1e-4);
    return ((1.0 - F) * (1.0 - metal) * albedo / PI + spec) * NdL;
}

// Soma das luzes do editor no ponto P.
vec3 editorLights(vec3 albedo, float metal, float rough, float occl, vec3 N, vec3 V, vec3 P, vec3 F0) {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < MAX_LIGHTS; ++i) {
        if (i >= uLightCount) break;
        int type0 = int(uLightColor[i].w + 0.5);
        if (type0 == 3) { // sol: direcional, sem distância
            sum += directLight(albedo, metal, rough, N, V, -normalize(uLightDir[i].xyz), F0) * uLightColor[i].rgb;
            continue;
        }
        vec3 d = uLightPos[i].xyz - P;
        float range = uLightPos[i].w;
        float dist2 = dot(d, d);
        if (dist2 > range * range) continue;
        float x = dist2 / (range * range);
        float window = (1.0 - x * x) * (1.0 - x * x); // apaga suave no fim do alcance
        vec3 col = uLightColor[i].rgb;
        int type = int(uLightColor[i].w + 0.5);
        if (type == 2) { // ambiente: clareia por igual, sem direção
            sum += col * (1.0 - metal) * albedo * occl * window * (1.0 - 0.6 * x);
            continue;
        }
        vec3 L = d * inversesqrt(max(dist2, 1e-6));
        float att = window / (dist2 + 0.25);
        if (type == 1) att *= smoothstep(uLightOuter[i], uLightDir[i].w, dot(-L, uLightDir[i].xyz));
        if (type == 4) { // área: painel que emite para a frente; maior = luz mais macia e espalhada
            float sz = uLightOuter[i];
            att = window / (dist2 + sz * sz * 0.5) * max(dot(-L, uLightDir[i].xyz), 0.0) * (1.0 + sz);
        }
        if (att <= 0.0) continue;
        if (uLightShadow[i] >= 0) att *= lightShadow(uLightShadow[i], P, N, uLightPos[i].xyz);
        sum += directLight(albedo, metal, rough, N, V, L, F0) * col * att;
    }
    return sum;
}

vec3 shadePBR(vec3 albedo, float metal, float rough, float ao, vec3 N, vec3 P) {
    vec3 V = normalize(uCamPos - P);
    vec3 L = uSunDir;
    vec3 H = normalize(V + L);
    float NdL = max(dot(N, L), 0.0);
    float NdV = max(dot(N, V), 1e-4);
    float NdH = max(dot(N, H), 0.0);
    float VdH = max(dot(V, H), 0.0);

    vec3 F0 = mix(vec3(0.04), albedo, metal);
    float a = rough * rough;
    float a2 = a * a;
    float dd = NdH * NdH * (a2 - 1.0) + 1.0;
    float D = a2 / (PI * dd * dd);
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float G = (NdV / (NdV * (1.0 - k) + k)) * (NdL / (NdL * (1.0 - k) + k));
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdH, 5.0);
    vec3 spec = D * G * F / max(4.0 * NdV * NdL, 1e-4);
    vec3 kd = (1.0 - F) * (1.0 - metal);

    float sh = NdL > 0.0 ? shadowFactor(P, N) * cloudShadow(P) : 0.0;
    // dentro de lugar fechado: além do alcance das sombras o sol não entra
    // parede por dentro: olha um pouco para dentro do cômodo (ao longo da normal), não a célula da própria parede
    float indoor = indoorFactor(P + N * 0.45);
    float camDist = dot(P - uCamPos, uCamFwd);
    sh *= 1.0 - indoor * smoothstep(uShadowDistance * 0.8, uShadowDistance, camDist);
    vec3 direct = (kd * albedo / PI + spec) * uSunColor * NdL * sh;

    // clarão do tiro (difusa, queda 1/d²)
    vec3 Lf = uFlashPos - P;
    float d2 = dot(Lf, Lf);
    direct += (1.0 - metal) * albedo / PI * uFlashColor * max(dot(N, Lf * inversesqrt(d2)), 0.0) / (d2 + 0.04);

    // luz do céu (IBL)
    float ssao = uUseSSAO == 1 ? texture(uAOTex, gl_FragCoord.xy / uRenderSize).r : 1.0;
    float occl = ao * ssao * contactShadow(P, N);
    vec3 irr = texture(uIrradiance, N).rgb;
    vec3 R = reflect(-V, N);
    vec3 pref = textureLod(uEnvMap, R, rough * uEnvMaxLod).rgb;
    vec2 ab = envBRDFApprox(rough, NdV);
    vec3 Fa = F0 * ab.x + ab.y;
    float specOcc = clamp(pow(NdV + occl, exp2(-16.0 * rough - 1.0)) - 1.0 + occl, 0.0, 1.0);
    vec3 ambient = (1.0 - Fa) * (1.0 - metal) * albedo * irr * occl + pref * Fa * specOcc;
    ambient *= mix(1.0, uIndoorSky, indoor); // céu não ilumina lugar fechado
    return direct + ambient + editorLights(albedo, metal, rough, occl, N, V, P, F0);
}

// ---- pintura do chão (editor): até 4 camadas misturadas por um mapa de pesos em (x, z) e pela
// altura de cada material (relevo/displacement): onde um é mais alto ele aparece por cima, então a
// transição segue as pedras e frestas em vez de um degradê. O relevo também dá profundidade (parallax).
// Camada de água (uPaintWater): sem imagens; molha o que está embaixo e alaga as partes baixas.
uniform int uPaintOn;
uniform vec4 uPaintRect;            // x0, z0, 1/lado
uniform sampler2D uPaintWeights;    // RGBA = peso das camadas 1..4
uniform sampler2DArray uPaintAlbedo;
uniform sampler2DArray uPaintNormal;
uniform sampler2DArray uPaintMask;  // R rugosidade, G oclusão, B altura
uniform vec4 uPaintTile;            // repetição de cada camada (m)
uniform vec4 uPaintWater;           // 1 = camada de água
uniform vec4 uRipples[16];          // ondas na água: x, z, início (uTime), força
uniform int uRippleCount;
uniform int uPaintCount;

const float kParallax = 0.035; // profundidade aparente do relevo (m)

// Só em superfícies viradas para cima (chão); 'geoN' = normal da geometria.
uniform int uPaintOutside; // camada que cobre o chão fora da área pintada (-1 = nada)
void applyPaint(vec3 pos, vec3 geoN, inout vec3 albedo, inout vec3 N, inout float rough) {
    if (uPaintOn == 0 || geoN.y < 0.5) return;
    vec2 uv = (pos.xz - uPaintRect.xy) * uPaintRect.z;
    vec4 w;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
        // fora da área pintada: o campo em volta usa a mesma textura do chão da borda do mapa
        if (uPaintOutside < 0) return;
        w = vec4(0.0);
        w[uPaintOutside] = 1.0;
    } else w = texture(uPaintWeights, uv);
    w *= smoothstep(0.5, 0.75, geoN.y);
    float total = 0.0, water = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (i >= uPaintCount) break;
        if (uPaintWater[i] > 0.5) water += w[i];
        else total += w[i];
    }
    if (total + water < 0.004) return;
    // olho no espaço do chão (x, -z, cima) para o parallax
    vec3 V = normalize(uCamPos - pos);
    vec2 vt = vec2(V.x, -V.z) / max(V.y, 0.25);
    // pesos pela altura: peso + altura do material; só os perto do mais alto aparecem
    vec2 tc[4];
    vec4 mk[4];
    float hb[4];
    float hmax = -1.0;
    for (int i = 0; i < 4; ++i) {
        hb[i] = -1.0;
        if (i >= uPaintCount || uPaintWater[i] > 0.5 || w[i] < 0.004) continue;
        vec2 t = pos.xz / max(uPaintTile[i], 0.05);
        float h0 = texture(uPaintMask, vec3(t, float(i))).b;
        // parallax: as partes baixas do relevo ficam "para dentro"
        t -= vt * (0.5 - h0) * kParallax / max(uPaintTile[i], 0.05) * vec2(1.0, -1.0);
        tc[i] = t;
        mk[i] = texture(uPaintMask, vec3(t, float(i)));
        hb[i] = w[i] + mk[i].b * 0.6;
        hmax = max(hmax, hb[i]);
    }
    vec3 a = vec3(0.0), n = vec3(0.0);
    float r = 0.0, ao = 0.0, hgt = 0.0, sum = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (hb[i] < 0.0) continue;
        float bw = max(hb[i] - (hmax - 0.18), 0.0);
        if (bw <= 0.0) continue;
        a += texture(uPaintAlbedo, vec3(tc[i], float(i))).rgb * bw;
        vec3 tn = texture(uPaintNormal, vec3(tc[i], float(i))).xyz * 2.0 - 1.0;
        n += normalize(vec3(1, 0, 0) * tn.x + vec3(0, 0, -1) * tn.y + geoN * tn.z) * bw;
        r += mk[i].r * bw;
        ao += mk[i].g * bw;
        hgt += mk[i].b * bw;
        sum += bw;
    }
    float under = 0.5; // altura do relevo embaixo da água (0..1)
    if (sum > 0.0) {
        float k = min(total, 1.0);
        albedo = mix(albedo, a / sum * mix(1.0, ao / sum, 0.8), k);
        N = normalize(mix(N, normalize(n), k));
        rough = mix(rough, clamp(r / sum, 0.04, 1.0), k);
        under = hgt / sum;
    }
    if (water < 0.004) return;
    // água: enche primeiro as partes baixas; borda molhada e escura, meio liso e espelhado
    float level = water * 1.25 - under * 0.55;
    float wet = smoothstep(0.0, 0.28, level);
    float puddle = smoothstep(0.32, 0.5, level);
    albedo *= mix(1.0, 0.5, wet);                 // terra molhada escurece
    rough = mix(rough, 0.18, wet);
    vec3 muddy = vec3(0.02, 0.018, 0.015);        // água barrenta: escura, o reflexo domina
    albedo = mix(albedo, muddy, puddle * 0.92);
    // ondinhas leves (vento) na superfície da água
    vec2 rp = pos.xz * 0.9 + vec2(uTime * 0.05, uTime * 0.035);
    vec2 rip = vec2(texture(uNoise, rp).g, texture(uNoise, rp * 1.7 + 0.3).b) - 0.5;
    // ondas de pés e tiros: anéis que se abrem a partir do ponto e somem
    vec2 ring = vec2(0.0);
    for (int i = 0; i < 16; ++i) {
        if (i >= uRippleCount) break;
        vec4 rp = uRipples[i];
        float age = uTime - rp.z;
        if (age < 0.0 || age > 2.5) continue;
        vec2 d = pos.xz - rp.xy;
        float dist = length(d);
        float r = 0.04 + age * 0.42;                     // raio da frente da onda
        float env = exp(-pow((dist - r) / (0.07 + age * 0.05), 2.0)); // faixa da onda (alarga com o tempo)
        float amp = rp.w * pow(1.0 - age / 2.5, 2.0) / (1.0 + dist * 3.0);
        ring += d / max(dist, 1e-3) * sin((dist - r) * 55.0) * env * amp;
    }
    vec3 flatN = normalize(geoN + vec3(rip.x + ring.x, 0.0, rip.y + ring.y) * 0.06 + vec3(ring.x, 0.0, ring.y) * 0.5);
    N = normalize(mix(N, flatN, puddle));
    rough = mix(rough, 0.02, puddle);
}
