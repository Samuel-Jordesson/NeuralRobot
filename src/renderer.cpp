#include "renderer.h"
#include <stb_image_write.h>
#include "terrain.h"
#include "cloth.h"
#include "tree_wall.h"

#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

GLuint makeTex(GLenum internal, int w, int h, GLenum format, GLenum type, GLenum filter) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

GLuint makeFbo(GLuint color, GLuint depth = 0) {
    GLuint f;
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_FRAMEBUFFER, f);
    if (color) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    if (depth) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) std::fprintf(stderr, "[render] FBO incompleto\n");
    return f;
}

GLuint makeCubeTex(int res, bool mips) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_CUBE_MAP, t);
    int levels = mips ? (int)std::log2((float)res) + 1 : 1;
    for (int l = 0; l < levels; ++l)
        for (int f = 0; f < 6; ++f)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, GL_RGBA16F, std::max(1, res >> l), std::max(1, res >> l), 0,
                         GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, levels - 1);
    for (GLenum w : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(GL_TEXTURE_CUBE_MAP, w, GL_CLAMP_TO_EDGE);
    return t;
}

// Matrizes (proj * view)^-1 de cada face da cubemap, na convenção do OpenGL.
glm::mat4 faceInvViewProj(int f) {
    static const glm::vec3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const glm::vec3 ups[6] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
    glm::mat4 p = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    return glm::inverse(p * glm::lookAt(glm::vec3(0.0f), dirs[f], ups[f]));
}

// Transmitância da atmosfera do chão até o sol (mesmos coeficientes de atmosphere.glsl).
glm::vec3 sunTransmittance(const glm::vec3& dir) {
    const double R = 6371e3, A = 6471e3;
    const glm::dvec3 kR(5.5e-6, 13.0e-6, 22.4e-6);
    const glm::dvec3 kOzone = glm::dvec3(0.650e-6, 1.881e-6, 0.085e-6) * 1.9;
    const double kM = 21e-6, hR = 8e3, hM = 1.2e3;
    glm::dvec3 ro(0.0, R + 2.0, 0.0), rd(dir);
    auto sphere = [&](double r, double& t0, double& t1) {
        double b = glm::dot(ro, rd), c = glm::dot(ro, ro) - r * r, d = b * b - c;
        if (d < 0.0) return false;
        d = std::sqrt(d);
        t0 = -b - d;
        t1 = -b + d;
        return true;
    };
    double g0, g1, a0, a1;
    if (sphere(R, g0, g1) && g0 > 0.0) return glm::vec3(0.0f); // sol abaixo do horizonte
    sphere(A, a0, a1);
    const int n = 64;
    double ds = a1 / n, odR = 0.0, odM = 0.0;
    for (int i = 0; i < n; ++i) {
        double h = glm::length(ro + rd * (ds * (i + 0.5))) - R;
        odR += std::exp(-h / hR) * ds;
        odM += std::exp(-h / hM) * ds;
    }
    glm::dvec3 tau = (kR + kOzone) * odR + glm::dvec3(kM * 1.1 * odM);
    return glm::vec3(glm::exp(-tau));
}

// Quad genérico: centro c, eixos (já com meia-largura) ax/ay, uv de -1..1 (ou y 0..1 em rastros).
template <class V>
void pushQuad(std::vector<V>& out, const glm::vec3& c, const glm::vec3& ax, const glm::vec3& ay, const glm::vec4& col,
              float kind, bool streak) {
    float y0 = streak ? 0.0f : -1.0f;
    const glm::vec3 p[4] = {c - ax - ay, c + ax - ay, c + ax + ay, c - ax + ay};
    const glm::vec2 uv[4] = {{-1, y0}, {1, y0}, {1, 1}, {-1, 1}};
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    for (int i : idx) out.push_back({{p[i].x, p[i].y, p[i].z}, {uv[i].x, uv[i].y}, {col.r, col.g, col.b, col.a}, kind});
}

// Faixa voltada para a câmera indo de 'a' (cauda) até 'b' (cabeça).
template <class V>
void pushStreak(std::vector<V>& out, const glm::vec3& a, const glm::vec3& b, float width, const glm::vec3& camPos,
                const glm::vec4& col, float kind) {
    glm::vec3 axis = b - a;
    if (glm::length(axis) < 1e-5f) return;
    glm::vec3 side = glm::cross(axis, camPos - (a + b) * 0.5f);
    if (glm::length(side) < 1e-6f) return;
    side = glm::normalize(side) * width;
    pushQuad(out, (a + b) * 0.5f, side, axis * 0.5f, col, kind, true);
}

// Perfil de GPU por passo (GA_PROFILE=1): mede com timer queries e imprime médias de vez em quando.
struct GpuProfiler {
    bool on = std::getenv("GA_PROFILE") != nullptr;
    std::vector<const char*> names;
    std::vector<GLuint> queries;
    std::vector<double> sums;
    int frame = 0, used = 0;
    void mark(const char* name) {
        if (!on) return;
        if (used >= (int)queries.size()) {
            GLuint q;
            glGenQueries(1, &q);
            queries.push_back(q);
            names.push_back(name);
            sums.push_back(0.0);
        }
        names[used] = name;
        glQueryCounter(queries[used++], GL_TIMESTAMP);
    }
    void endFrame() {
        if (!on) return;
        GLuint64 prev = 0;
        for (int i = 0; i < used; ++i) {
            GLuint64 t;
            glGetQueryObjectui64v(queries[i], GL_QUERY_RESULT, &t);
            if (i > 0) sums[i] += (t - prev) / 1e6;
            prev = t;
        }
        if (++frame % 60 == 0) {
            std::printf("[gpu]");
            for (int i = 1; i < used; ++i) std::printf(" %s %.2f", names[i], sums[i] / 60.0);
            std::printf(" ms\n");
            std::fill(sums.begin(), sums.end(), 0.0);
        }
        used = 0;
    }
};
GpuProfiler g_prof;

// unidades de textura fixas usadas pela iluminação
enum TexUnit { kUnitIrradiance = 4, kUnitEnv = 5, kUnitAO = 6, kUnitShadow = 7, kUnitSkyCube = 8, kUnitNoise = 9,
               kUnitPaintW = 10, kUnitPaintA = 11, kUnitPaintN = 12, kUnitRoof = 13, kUnitPaintM = 14,
               kUnitLightShadow = 15 /* 15..18 */, kUnitShadowRaw = 19 };

// Textura de ruído que repete sem emenda (256x256), lida pelos shaders no lugar de ruído procedural:
// R = fbm grande (4 células), G = ruído médio (32), B = ruído fino (128), A = fbm (8 células).
GLuint makeNoiseTexture() {
    const int N = 256;
    auto lattice = [](int x, int y, int period, uint32_t seed) {
        x = ((x % period) + period) % period;
        y = ((y % period) + period) % period;
        uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
    };
    auto value = [&](float x, float y, int period, uint32_t seed) {
        int ix = (int)std::floor(x), iy = (int)std::floor(y);
        float fx = x - ix, fy = y - iy;
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        float a = lattice(ix, iy, period, seed), b = lattice(ix + 1, iy, period, seed);
        float c = lattice(ix, iy + 1, period, seed), d = lattice(ix + 1, iy + 1, period, seed);
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
    };
    auto fbm = [&](float u, float v, int cells, int octaves, uint32_t seed) {
        float f = 0.0f, amp = 0.5f;
        for (int o = 0; o < octaves; ++o) {
            int c = cells << o;
            f += amp * value(u * c, v * c, c, seed + o);
            amp *= 0.5f;
        }
        return f;
    };
    std::vector<float> ch[4];
    for (auto& c : ch) c.resize(N * N);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            float u = (float)x / N, v = (float)y / N;
            int i = y * N + x;
            ch[0][i] = fbm(u, v, 4, 6, 11u);
            ch[1][i] = value(u * 32, v * 32, 32, 23u);
            ch[2][i] = value(u * 128, v * 128, 128, 37u);
            ch[3][i] = fbm(u, v, 8, 5, 51u);
        }
    std::vector<unsigned char> px(N * N * 4);
    for (int c = 0; c < 4; ++c) {
        auto mm = std::minmax_element(ch[c].begin(), ch[c].end());
        float lo = *mm.first, hi = *mm.second;
        for (int i = 0; i < N * N; ++i) px[i * 4 + c] = (unsigned char)std::lround((ch[c][i] - lo) / (hi - lo) * 255.0f);
    }
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

} // namespace

bool Renderer::init(const std::string& dir, int width, int height) {
    shaderDir_ = dir;
    auto ld = [&](Shader& s, const char* vs, const char* fs) { return s.load(dir + "/" + vs, dir + "/" + fs); };
    bool ok = ld(impostor_, "skinned.vert", "impostor.frag") && ld(octoBake_, "skinned.vert", "octo_bake.frag") && ld(octoSh_, "octo.vert", "octo.frag") && ld(dist_, "skinned.vert", "dist.frag") && ld(distStatic_, "static.vert", "dist.frag") && ld(shadowMin_, "fullscreen.vert", "shadow_min.frag") && ld(skinned_, "skinned.vert", "character.frag") && ld(skinnedDepth_, "skinned.vert", "depth.frag") && ld(outlineMask_, "skinned.vert", "outline_mask.frag") && ld(outline_, "fullscreen.vert", "outline.frag") && ld(easu_, "fullscreen.vert", "fsr_easu.frag") && ld(rcas_, "fullscreen.vert", "fsr_rcas.frag") &&
              ld(skinnedPre_, "skinned.vert", "prepass.frag") && ld(world_, "static.vert", "world.frag") &&
              ld(worldDepth_, "static.vert", "depth.frag") && ld(worldPre_, "static.vert", "prepass.frag") &&
              ld(sky_, "fullscreen.vert", "sky.frag") && ld(skyAtmo_, "fullscreen.vert", "sky_atmo.frag") &&
              ld(prefilter_, "fullscreen.vert", "prefilter.frag") && ld(irradiance_, "fullscreen.vert", "irradiance.frag") &&
              ld(ssao_, "fullscreen.vert", "ssao.frag") && ld(ssaoBlur_, "fullscreen.vert", "ssao_blur.frag") &&
              ld(volumetric_, "fullscreen.vert", "volumetric.frag") && ld(fogComp_, "fullscreen.vert", "fog_composite.frag") &&
              ld(bloomDown_, "fullscreen.vert", "bloom_down.frag") && ld(bloomUp_, "fullscreen.vert", "bloom_up.frag") &&
              ld(lum_, "fullscreen.vert", "luminance.frag") && ld(adapt_, "fullscreen.vert", "adapt.frag") &&
              ld(post_, "fullscreen.vert", "post.frag") && ld(fxaa_, "fullscreen.vert", "fxaa.frag") &&
              ld(fx_, "fx.vert", "fx.frag") && ld(decal_, "fx.vert", "decal.frag") && ld(stain_, "static.vert", "stain.frag") && ld(grass_, "grass.vert", "grass.frag") && ld(glass_, "static.vert", "glass.frag") && ld(hud_, "hud.vert", "hud.frag");
    if (!ok) return false;

    // samplers da iluminação sempre nas mesmas unidades (tipos diferentes não podem dividir unidade)
    for (Shader* sh : {&skinned_, &world_, &sky_, &volumetric_, &fogComp_, &grass_, &glass_, &octoSh_}) {
        sh->use();
        sh->set("uIrradiance", (int)kUnitIrradiance);
        sh->set("uEnvMap", (int)kUnitEnv);
        sh->set("uAOTex", (int)kUnitAO);
        sh->set("uShadowMap", (int)kUnitShadow);
        sh->set("uShadowRaw", (int)kUnitShadowRaw);
        sh->set("uSkyCube", (int)kUnitSkyCube);
        sh->set("uNoise", (int)kUnitNoise);
        sh->set("uPaintWeights", (int)kUnitPaintW);
        sh->set("uPaintAlbedo", (int)kUnitPaintA);
        sh->set("uPaintNormal", (int)kUnitPaintN);
        sh->set("uPaintMask", (int)kUnitPaintM);
        sh->set("uPaintOn", 0);
        sh->set("uPaintOutside", -1);
        sh->set("uRoofMap", (int)kUnitRoof);
        sh->set("uRoofOn", 0);
        sh->set("uLightCount", 0);
        for (int k = 0; k < kLightShadows; ++k) sh->set(("uLShadow" + std::to_string(k)).c_str(), kUnitLightShadow + k);
    }
    // sombra das luzes: cubos de distância (R32F) e um cubo "longe" para quando não há sombra
    auto makeShadowCube = [](int res, float fill) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_CUBE_MAP, t);
        std::vector<float> px((size_t)res * res, fill);
        for (int f = 0; f < 6; ++f)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, GL_R32F, res, res, 0, GL_RED, GL_FLOAT, px.data());
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        for (GLenum w : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R}) glTexParameteri(GL_TEXTURE_CUBE_MAP, w, GL_CLAMP_TO_EDGE);
        return t;
    };
    for (int k = 0; k < kLightShadows; ++k) lsCube_[k] = makeShadowCube(kLightShadowRes, 1e9f);
    for (int k = 0; k < kLightShadows; ++k) lsStatic_[k] = makeShadowCube(kLightShadowRes, 1e9f);
    lsDummy_ = makeShadowCube(1, 1e9f);
    glGenFramebuffers(1, &lsReadFbo_);
    glGenFramebuffers(1, &lsFbo_);
    glGenRenderbuffers(1, &lsDepth_);
    glBindRenderbuffer(GL_RENDERBUFFER, lsDepth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kLightShadowRes, kLightShadowRes);
    glBindFramebuffer(GL_FRAMEBUFFER, lsFbo_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, lsDepth_);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    cube_ = makeCube();
    sphere_ = makeSphere(48, 24);
    plane_ = makePlane(600.0f);
    glGenVertexArrays(1, &emptyVao_);
    for (auto& m : identityBones_) m = glm::mat4(1.0f);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    noiseTex_ = makeNoiseTexture();
    glActiveTexture(GL_TEXTURE0 + kUnitNoise);
    glBindTexture(GL_TEXTURE_2D, noiseTex_);
    glActiveTexture(GL_TEXTURE0);

    // buffer dinâmico dos efeitos (quads montados na CPU a cada frame)
    glGenVertexArrays(1, &fxVao_);
    glGenBuffers(1, &fxVbo_);
    glBindVertexArray(fxVao_);
    glBindBuffer(GL_ARRAY_BUFFER, fxVbo_);
    const GLsizei st = sizeof(FxVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)offsetof(FxVertex, pos));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void*)offsetof(FxVertex, uv));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, (void*)offsetof(FxVertex, color));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, st, (void*)offsetof(FxVertex, kind));
    glBindVertexArray(0);

    // céu: atmosfera (128), ambiente bruto (64), reflexo pré-filtrado e irradiância
    skyCube_ = makeCubeTex(kSkyRes, true);
    envRaw_ = makeCubeTex(kEnvRes, true);
    envPref_ = makeCubeTex(kEnvRes, true);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envPref_);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, kEnvMips - 1);
    irrCube_ = makeCubeTex(kIrrRes, false);
    glGenFramebuffers(1, &captureFbo_);

    // exposição automática: log da luminância com mips + adaptação 1x1 (ping-pong)
    lumTex_ = makeTex(GL_RG16F, kLumRes, kLumRes, GL_RG, GL_FLOAT, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, lumTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glGenerateMipmap(GL_TEXTURE_2D);
    lumFbo_ = makeFbo(lumTex_);
    for (int i = 0; i < 2; ++i) {
        adaptTex_[i] = makeTex(GL_R32F, 1, 1, GL_RED, GL_FLOAT, GL_NEAREST);
        adaptFbo_[i] = makeFbo(adaptTex_[i]);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    gs_.applyPreset(gs_.preset);
    createShadowMap();
    w_ = width;
    h_ = height;
    createTargets();
    return true;
}

void Renderer::createShadowMap() {
    if (shadowTex_) {
        glDeleteTextures(1, &shadowTex_);
        glDeleteTextures(1, &shadowRaw_);
        glDeleteFramebuffers(1, &shadowFbo_);
        glDeleteFramebuffers(1, &shadowMinFbo_);
    }
    shadowRes_ = gs_.shadowRes;
    shadowLayers_ = gs_.shadowCascades;
    glGenTextures(1, &shadowTex_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT16, shadowRes_, shadowRes_, shadowLayers_, 0, GL_DEPTH_COMPONENT,
                 GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    float border[4] = {1, 1, 1, 1};
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, border);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    // profundidade como desenhada (lida texel a texel para engordar as sombras)
    glGenTextures(1, &shadowRaw_);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowRaw_);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT16, shadowRes_, shadowRes_, shadowLayers_, 0, GL_DEPTH_COMPONENT,
                 GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glGenFramebuffers(1, &shadowFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowRaw_, 0, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glGenFramebuffers(1, &shadowMinFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowMinFbo_);
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowTex_, 0, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::destroyTargets() {
    if (!preFbo_) return;
    GLuint fbos[] = {preFbo_, aoFbo_, aoBlurFbo_, msFbo_, hdrFbo_, volFbo_, fogFbo_, ldrFbo_};
    GLuint texs[] = {preNormal_, preDepth_, aoTex_, aoBlurTex_, hdrTex_, volTex_, fogTex_, ldrTex_};
    glDeleteFramebuffers(8, fbos);
    glDeleteTextures(8, texs);
    glDeleteRenderbuffers(1, &msColor_);
    glDeleteRenderbuffers(1, &msDepth_);
    glDeleteFramebuffers(kBloomMips, bloomFbo_);
    glDeleteTextures(kBloomMips, bloomTex_);
    preFbo_ = 0;
}

void Renderer::createTargets() {
    rw_ = std::max(1, (int)std::lround(w_ * gs_.renderScale));
    rh_ = std::max(1, (int)std::lround(h_ * gs_.renderScale));

    // pré-passo: normais + profundidade
    preNormal_ = makeTex(GL_RGBA16F, rw_, rh_, GL_RGBA, GL_FLOAT, GL_NEAREST);
    preDepth_ = makeTex(GL_DEPTH_COMPONENT24, rw_, rh_, GL_DEPTH_COMPONENT, GL_FLOAT, GL_NEAREST);
    preFbo_ = makeFbo(preNormal_, preDepth_);
    aoTex_ = makeTex(GL_R8, std::max(1, rw_ / 2), std::max(1, rh_ / 2), GL_RED, GL_UNSIGNED_BYTE, GL_LINEAR);
    aoFbo_ = makeFbo(aoTex_);
    aoBlurTex_ = makeTex(GL_R8, std::max(1, rw_ / 2), std::max(1, rh_ / 2), GL_RED, GL_UNSIGNED_BYTE, GL_LINEAR);
    aoBlurFbo_ = makeFbo(aoBlurTex_);

    // cena HDR com MSAA
    samples_ = gs_.msaa > 1 ? gs_.msaa : 0;
    GLint maxSamples = 4;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    samples_ = std::min(samples_, (int)maxSamples);
    glGenRenderbuffers(1, &msColor_);
    glBindRenderbuffer(GL_RENDERBUFFER, msColor_);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_R11F_G11F_B10F, rw_, rh_);
    glGenRenderbuffers(1, &msDepth_);
    glBindRenderbuffer(GL_RENDERBUFFER, msDepth_);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples_, GL_DEPTH_COMPONENT24, rw_, rh_);
    glGenFramebuffers(1, &msFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor_);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth_);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) std::fprintf(stderr, "[render] FBO MSAA incompleto\n");

    hdrTex_ = makeTex(GL_R11F_G11F_B10F, rw_, rh_, GL_RGB, GL_FLOAT, GL_LINEAR);
    hdrFbo_ = makeFbo(hdrTex_);
    volTex_ = makeTex(GL_RGBA16F, std::max(1, rw_ / 2), std::max(1, rh_ / 2), GL_RGBA, GL_FLOAT, GL_LINEAR);
    volFbo_ = makeFbo(volTex_);
    fogTex_ = makeTex(GL_R11F_G11F_B10F, rw_, rh_, GL_RGB, GL_FLOAT, GL_LINEAR);
    fogFbo_ = makeFbo(fogTex_);
    for (int i = 0; i < kBloomMips; ++i) {
        bloomW_[i] = std::max(1, rw_ >> (i + 1));
        bloomH_[i] = std::max(1, rh_ >> (i + 1));
        bloomTex_[i] = makeTex(GL_R11F_G11F_B10F, bloomW_[i], bloomH_[i], GL_RGB, GL_FLOAT, GL_LINEAR);
        bloomFbo_[i] = makeFbo(bloomTex_[i]);
    }
    ldrTex_ = makeTex(GL_RGBA8, rw_, rh_, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR);
    ldrFbo_ = makeFbo(ldrTex_);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::resize(int width, int height) {
    if (width <= 0 || height <= 0 || (width == w_ && height == h_)) return;
    w_ = width;
    h_ = height;
    destroyTargets();
    createTargets();
}

void Renderer::applySettings(const GraphicsSettings& gs) {
    octoNear_ = gs.treeDetailDist;
    octoFar_ = gs.treeDetailDist + 10.0f;
    grassNear_ = gs.grassDetailDist;
    grassFar_ = gs.grassDetailDist + 6.0f;
    bool targets = gs.msaa != gs_.msaa || gs.renderScale != gs_.renderScale;
    bool shadow = gs.shadowRes != shadowRes_ || gs.shadowCascades != shadowLayers_;
    bool env = gs.clouds != gs_.clouds || gs.cloudCoverage != gs_.cloudCoverage;
    gs_ = gs;
    if (targets) {
        destroyTargets();
        createTargets();
    }
    if (shadow) createShadowMap();
    if (env) envDirty_ = true;
}

// Sol pela hora do dia: nasce a leste, passa inclinado (latitude ~35°) e se põe a oeste.
void Renderer::updateSun() {
    float theta = (gs_.timeOfDay - 6.25f) / 12.5f * (float)M_PI;
    const float tilt = glm::radians(35.0f);
    glm::vec3 d(std::cos(theta), std::sin(theta) * std::cos(tilt), -std::sin(theta) * std::sin(tilt));
    float az = glm::radians(gs_.sunAzimuth);
    d = glm::vec3(d.x * std::cos(az) + d.z * std::sin(az), d.y, -d.x * std::sin(az) + d.z * std::cos(az));
    sunDir_ = glm::normalize(d);
    sunColor_ = 4.6f * sunTransmittance(sunDir_);
    // as nuvens (1.8 km) ainda pegam sol quando ele já está se pondo no chão: atravessa menos ar
    glm::vec3 up = glm::normalize(glm::vec3(sunDir_.x, std::max(sunDir_.y, -0.02f) + 0.045f, sunDir_.z));
    cloudSunColor_ = 4.6f * glm::mix(sunTransmittance(up), glm::vec3(1.0f, 0.75f, 0.6f), 0.05f);
}

void Renderer::fullscreen() {
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

// Recalcula a atmosfera (quando o sol muda) e a luz do céu com nuvens (algumas vezes por segundo).
void Renderer::updateEnvironment(float time) {
    bool sunMoved = glm::length(sunDir_ - skyCubeSun_) > 1e-4f;
    if (!sunMoved && !envDirty_ && std::fabs(time - envTime_) < 0.25f) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFbo_);
    auto renderFaces = [&](Shader& sh, GLuint tex, int res, int level) {
        glViewport(0, 0, res, res);
        for (int f = 0; f < 6; ++f) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, tex, level);
            sh.set("uInvViewProj", faceInvViewProj(f));
            fullscreen();
        }
    };

    if (sunMoved) {
        skyAtmo_.use();
        skyAtmo_.set("uSunDir", sunDir_);
        skyAtmo_.set("uSkyIntensity", skyIntensity_);
        renderFaces(skyAtmo_, skyCube_, kSkyRes, 0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, skyCube_);
        glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
        // média do céu (para a fumaça dos tiros)
        float px[4];
        glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, (int)std::log2((float)kSkyRes), GL_RGBA, GL_FLOAT, px);
        skyAmbient_ = glm::vec3(px[0], px[1], px[2]);
        skyCubeSun_ = sunDir_;
    }

    // ambiente com nuvens e chão
    glActiveTexture(GL_TEXTURE0 + kUnitSkyCube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, skyCube_);
    sky_.use();
    sky_.set("uCapture", 1);
    sky_.set("uSunDir", sunDir_);
    sky_.set("uSunColor", sunColor_);
    sky_.set("uCloudSunColor", cloudSunColor_);
    sky_.set("uTime", time);
    sky_.set("uClouds", gs_.clouds ? 1 : 0);
    sky_.set("uCloudCoverage", gs_.cloudCoverage);
    renderFaces(sky_, envRaw_, kEnvRes, 0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envRaw_);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envRaw_);
    prefilter_.use();
    prefilter_.set("uSrc", 0);
    prefilter_.set("uSrcRes", (float)kEnvRes);
    for (int m = 0; m < kEnvMips; ++m) {
        prefilter_.set("uRoughness", (float)m / (kEnvMips - 1));
        renderFaces(prefilter_, envPref_, kEnvRes >> m, m);
    }
    irradiance_.use();
    irradiance_.set("uSrc", 0);
    renderFaces(irradiance_, irrCube_, kIrrRes, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    envTime_ = time;
    envDirty_ = false;
}

// Cascatas: divisão "prática" (mistura log/linear), cada uma cobrindo a esfera do pedaço do frustum,
// com o centro preso à grade de texels para a sombra não tremer quando a câmera anda.
void Renderer::computeCascades(const RenderScene& s) {
    const int n = shadowLayers_;
    const float nearD = 0.1f, farD = gs_.shadowDistance, lambda = 0.85f;
    glm::mat4 inv = glm::inverse(s.view);
    glm::vec3 right(inv[0]), up(inv[1]), fwd = -glm::vec3(inv[2]);
    float tanY = 1.0f / s.proj[1][1], tanX = 1.0f / s.proj[0][0];
    // sol rente/abaixo do horizonte: segura a luz em ~2° para as sombras não ficarem infinitas
    glm::vec3 L = sunDir_;
    if (L.y < 0.035f) L = glm::normalize(glm::vec3(L.x, 0.0f, L.z) + glm::vec3(0.0f, 0.035f, 0.0f));
    glm::vec3 lightUp = std::fabs(L.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    glm::mat4 lv = glm::lookAt(glm::vec3(0.0f), -L, lightUp);
    float prev = nearD;
    for (int i = 0; i < n; ++i) {
        float k = (float)(i + 1) / n;
        float split = lambda * nearD * std::pow(farD / nearD, k) + (1.0f - lambda) * (nearD + (farD - nearD) * k);
        glm::vec3 corners[8];
        int c = 0;
        for (float d : {prev, split})
            for (float sx : {-1.0f, 1.0f})
                for (float sy : {-1.0f, 1.0f})
                    corners[c++] = s.camPos + fwd * d + right * (sx * d * tanX) + up * (sy * d * tanY);
        glm::vec3 center(0.0f);
        for (auto& p : corners) center += p / 8.0f;
        float radius = 0.0f;
        for (auto& p : corners) radius = std::max(radius, glm::length(p - center));
        radius = std::ceil(radius * 16.0f) / 16.0f;
        float texel = 2.0f * radius / shadowRes_;
        glm::vec4 cl = lv * glm::vec4(center, 1.0f);
        cl.x = std::floor(cl.x / texel) * texel;
        cl.y = std::floor(cl.y / texel) * texel;
        glm::mat4 lp = glm::ortho(cl.x - radius, cl.x + radius, cl.y - radius, cl.y + radius, -cl.z - radius - 80.0f,
                                  -cl.z + radius);
        cascadeVP_[i] = lp * lv;
        cascadeSplit_[i] = split;
        cascadeTexel_[i] = texel;
        cascadeDepth_[i] = 2.0f * radius + 80.0f;
        prev = split;
    }
}

void Renderer::setLightingUniforms(Shader& sh, const RenderScene& s) {
    glm::mat4 inv = glm::inverse(s.view);
    sh.set("uSunDir", sunDir_);
    sh.set("uSunColor", sunColor_);
    sh.set("uCamPos", s.camPos);
    sh.set("uCamFwd", -glm::vec3(inv[2]));
    sh.set("uTime", s.time);
    sh.setMat4Array("uCascadeVP", cascadeVP_, shadowLayers_);
    glm::vec4 splits(1e9f), texel(0.01f);
    for (int i = 0; i < shadowLayers_; ++i) {
        splits[i] = cascadeSplit_[i];
        texel[i] = cascadeTexel_[i];
    }
    sh.set("uCascadeSplits", splits);
    sh.set("uCascadeTexel", texel);
    sh.set("uCascadeCount", shadowLayers_);
    glUniform1fv(glGetUniformLocation(sh.id(), "uCascadeDepth"), 4, cascadeDepth_);
    sh.set("uShadowSoftness", gs_.shadowSoftness);
    sh.set("uShadowDistance", gs_.shadowDistance);
    sh.set("uEnvMaxLod", (float)(kEnvMips - 1));
    sh.set("uUseSSAO", gs_.ssao ? 1 : 0);
    sh.set("uRenderSize", glm::vec2((float)rw_, (float)rh_));
    // lado de dentro (mapa de teto) e luzes do editor
    sh.set("uRoofOn", roofTex_ && roofVersion_ > 0 ? 1 : 0);
    {
        const int n = std::min(16, (int)s.ripples.size());
        sh.set("uRippleCount", n);
        if (n) glUniform4fv(glGetUniformLocation(sh.id(), "uRipples"), n, &s.ripples[s.ripples.size() - n].x);
    }
    sh.set("uRoofRect", roofRect_);
    sh.set("uIndoorSky", 1.0f - std::clamp(gs_.indoorDark, 0.0f, 1.0f));
    {
        const int kMax = 16;
        // mais de 16: ficam as mais perto da câmera
        std::vector<const RenderScene::Light*> ls;
        // luzes locais longe da câmera não iluminam nada que apareça: ficam fora (menos conta por pixel)
        for (const RenderScene::Light& l : s.lights)
            if (l.type == 2 || l.type == 3 || glm::length(l.pos - s.camPos) - l.range < 25.0f) ls.push_back(&l);
        if ((int)ls.size() > kMax)
            std::partial_sort(ls.begin(), ls.begin() + kMax, ls.end(), [&](auto* a, auto* b) {
                return glm::length(a->pos - s.camPos) - a->range < glm::length(b->pos - s.camPos) - b->range;
            });
        const int n = std::min(kMax, (int)ls.size());
        glm::vec4 pos[kMax], col[kMax], dir[kMax];
        float outer[kMax];
        int shadowIdx[kMax];
        for (int i = 0; i < n; ++i) {
            shadowIdx[i] = -1;
            for (size_t k = 0; k < lsLights_.size(); ++k)
                if (lsLights_[k] == ls[i]) shadowIdx[i] = (int)k;
            pos[i] = glm::vec4(ls[i]->pos, ls[i]->range);
            col[i] = glm::vec4(ls[i]->color, (float)ls[i]->type);
            dir[i] = glm::vec4(glm::normalize(ls[i]->dir), ls[i]->cosInner);
            outer[i] = ls[i]->cosOuter;
        }
        sh.set("uLightCount", n);
        if (n) {
            glUniform4fv(glGetUniformLocation(sh.id(), "uLightPos"), n, &pos[0].x);
            glUniform4fv(glGetUniformLocation(sh.id(), "uLightColor"), n, &col[0].x);
            glUniform4fv(glGetUniformLocation(sh.id(), "uLightDir"), n, &dir[0].x);
            glUniform1fv(glGetUniformLocation(sh.id(), "uLightOuter"), n, outer);
            glUniform1iv(glGetUniformLocation(sh.id(), "uLightShadow"), n, shadowIdx);
        }
    }
    sh.set("uCharPos", s.characterPos);
    sh.set("uClouds", gs_.clouds ? 1 : 0);
    sh.set("uCloudCoverage", gs_.cloudCoverage);
    sh.set("uCloudShadows", gs_.cloudShadows ? 1 : 0);
    const Weapon* fw = s.weapon && s.weapon->flashTime > 0.0f                 ? s.weapon
                       : s.enemyWeapon && s.enemyWeapon->flashTime > 0.0f ? s.enemyWeapon
                                                                           : nullptr;
    bool flash = fw != nullptr;
    sh.set("uFlashPos", flash ? fw->flashPos : glm::vec3(0.0f, -1000.0f, 0.0f));
    sh.set("uFlashColor", flash ? glm::vec3(9.0f, 6.0f, 2.8f) : glm::vec3(0.0f));
    // névoa de altura
    sh.set("uFogDensity", 0.0022f * gs_.fogDensity);
    sh.set("uFogFalloff", 0.06f);
}

// Mapa de teto do cenário em textura: R = altura do teto, G = parte do entorno (~1,5 m) com teto.
// O borrado faz a luz do céu entrar um pouco pelas portas e janelas.
void Renderer::updateRoof(const World& w) {
    // teto = malha do cenário (mapa pronto) + blocos e formas postos no editor (o fundo da caixa, se está
    // acima de 1 m do chão). Refaz só quando algo muda.
    size_t key = (size_t)w.roof.version * 1000003u;
    auto mixf = [&](float v) { key = key * 31u + std::hash<float>()(v); };
    std::vector<const Box*> lids;
    for (const Box& b : w.boxes)
        if (b.min.y > w.groundY + 1.0f && b.max.x - b.min.x > 0.05f && b.max.z - b.min.z > 0.05f) {
            lids.push_back(&b);
            mixf(b.min.x); mixf(b.min.y); mixf(b.min.z); mixf(b.max.x); mixf(b.max.z);
        }
    if (key == roofKey_ && roofTex_) return;
    roofKey_ = key;
    RoofMap rm = w.roof;
    if (rm.nx == 0) { // sem mapa do cenário: grade só em volta dos blocos
        if (lids.empty()) { roofVersion_ = 0; return; }
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (const Box* b : lids) { lo = glm::min(lo, glm::vec2(b->min.x, b->min.z)); hi = glm::max(hi, glm::vec2(b->max.x, b->max.z)); }
        lo -= 3.0f; hi += 3.0f;
        rm.cell = std::max(0.2f, std::max(hi.x - lo.x, hi.y - lo.y) / 1024.0f);
        rm.origin = lo;
        rm.nx = std::max(1, (int)std::ceil((hi.x - lo.x) / rm.cell));
        rm.nz = std::max(1, (int)std::ceil((hi.y - lo.y) / rm.cell));
        rm.height.assign((size_t)rm.nx * rm.nz, RoofMap::kNoRoof);
    }
    roofUser_.assign((size_t)rm.nx * rm.nz, 0);
    for (const Box* b : lids) {
        // o teto avança 35 cm para os lados: cobre o encontro com as paredes (cantos não vazam luz)
        const float g = 0.2f;
        const int x0 = std::max(0, (int)std::floor((b->min.x - g - rm.origin.x) / rm.cell)), x1 = std::min(rm.nx - 1, (int)std::floor((b->max.x + g - rm.origin.x) / rm.cell));
        const int z0 = std::max(0, (int)std::floor((b->min.z - g - rm.origin.y) / rm.cell)), z1 = std::min(rm.nz - 1, (int)std::floor((b->max.z + g - rm.origin.y) / rm.cell));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) {
                const size_t k = (size_t)z * rm.nx + x;
                float& h = rm.height[k];
                // o teto mais alto vale (bloco baixo em cima da porta não "abaixa" o teto do cômodo)
                h = h >= RoofMap::kNoRoof ? b->min.y : std::max(h, b->min.y);
                roofUser_[k] = 1;
            }
    }
    roofVersion_ = 1;
    updateRoofTex(rm);
}

void Renderer::updateRoofTex(const RoofMap& roof) {
    struct { const RoofMap& roof; } w{roof};
    const int nx = w.roof.nx, nz = w.roof.nz;
    std::vector<float> cover(w.roof.height.size()), tmp(cover.size());
    const bool hasUser = roofUser_.size() == cover.size();
    // borda suavizada só no teto do cenário; o de blocos/formas é exato (não escurece o lado de fora)
    for (size_t k = 0; k < cover.size(); ++k) cover[k] = w.roof.height[k] < RoofMap::kNoRoof && !(hasUser && roofUser_[k]) ? 1.0f : 0.0f;
    const int r = std::max(1, (int)std::round(0.3f / w.roof.cell)); // borda curta: parede de dentro fica escura
    for (int pass = 0; pass < 2; ++pass) { // caixa separável duas vezes (quase gaussiano)
        for (int z = 0; z < nz; ++z) {
            float acc = 0.0f;
            for (int x = -r; x <= r; ++x) acc += cover[(size_t)z * nx + std::clamp(x, 0, nx - 1)];
            for (int x = 0; x < nx; ++x) {
                tmp[(size_t)z * nx + x] = acc / (2 * r + 1);
                acc += cover[(size_t)z * nx + std::min(x + r + 1, nx - 1)] - cover[(size_t)z * nx + std::max(x - r, 0)];
            }
        }
        for (int x = 0; x < nx; ++x) {
            float acc = 0.0f;
            for (int z = -r; z <= r; ++z) acc += tmp[(size_t)std::clamp(z, 0, nz - 1) * nx + x];
            for (int z = 0; z < nz; ++z) {
                cover[(size_t)z * nx + x] = acc / (2 * r + 1);
                acc += tmp[(size_t)std::min(z + r + 1, nz - 1) * nx + x] - tmp[(size_t)std::max(z - r, 0) * nx + x];
            }
        }
    }
    std::vector<float> px(cover.size() * 2);
    for (size_t k = 0; k < cover.size(); ++k) {
        px[k * 2] = w.roof.height[k];
        px[k * 2 + 1] = hasUser && roofUser_[k] ? 1.0f : w.roof.height[k] < RoofMap::kNoRoof ? std::min(1.0f, cover[k] * 1.6f) : 0.0f; // sem teto em cima: fora
    }
    if (!roofTex_) glGenTextures(1, &roofTex_);
    glActiveTexture(GL_TEXTURE0 + kUnitRoof);
    glBindTexture(GL_TEXTURE_2D, roofTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, nx, nz, 0, GL_RG, GL_FLOAT, px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glActiveTexture(GL_TEXTURE0);
    const float sx = nx * w.roof.cell, sz = nz * w.roof.cell;
    roofRect_ = glm::vec4(w.roof.origin.x, w.roof.origin.y, 1.0f / sx, 1.0f / sz);
}

GLuint Renderer::stainTexture(const std::string& path) {
    auto it = stainTex_.find(path);
    if (it != stainTex_.end()) return it->second;
    GLuint t = 0;
    int w, h, c;
    if (unsigned char* px = stbi_load(path.c_str(), &w, &h, &c, 4)) {
        t = makeTexture2D(px, w, h, true);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        stbi_image_free(px);
    } else
        std::fprintf(stderr, "[pintura] não abriu %s\n", path.c_str());
    stainTex_[path] = t;
    return t;
}

// Grama 3D nas camadas de pintura marcadas como grama: folhas em volta da câmera, no relevo.
void Renderer::drawGrass(const RenderScene& s) {
    if (!s.paint || !s.paint->active || !s.paint->weightTex) return;
    glm::vec4 grassCh(0.0f), waterCh(0.0f);
    bool any = false;
    for (int i = 0; i < (int)s.paint->layers.size() && i < 4; ++i) {
        if (s.paint->layers[i].grass) { grassCh[i] = 1.0f; any = true; }
        if (s.paint->layers[i].kind == 1) waterCh[i] = 1.0f;
    }
    if (!any) return;
    const float spacing = 0.07f, radius = 13.0f;
    const int side = (int)std::ceil(radius * 2.0f / spacing) | 1;
    grass_.use();
    grass_.set("uViewProj", s.proj * s.view);
    setLightingUniforms(grass_, s);
    grass_.set("uPaintRect", glm::vec4(s.paint->origin.x, s.paint->origin.y, 1.0f / s.paint->size, 0.0f));
    grass_.set("uGrassChan", grassCh);
    grass_.set("uWaterChan", waterCh);
    grass_.set("uGroundY", s.world ? s.world->groundY : 0.0f);
    grass_.set("uSide", side);
    grass_.set("uSpacing", spacing);
    grass_.set("uRadius", radius);
    const bool terr = s.terrain && s.terrain->active && s.terrain->heightTex;
    grass_.set("uTerrainRect", terr ? glm::vec4(s.terrain->origin.x, s.terrain->origin.y, s.terrain->size, 1.0f) : glm::vec4(0.0f));
    grass_.set("uTerrainH", 15);
    glActiveTexture(GL_TEXTURE0 + kUnitPaintW);
    glBindTexture(GL_TEXTURE_2D, s.paint->weightTex);
    glActiveTexture(GL_TEXTURE0 + 15);
    glBindTexture(GL_TEXTURE_2D, terr ? s.terrain->heightTex : 0);
    glActiveTexture(GL_TEXTURE0);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(emptyVao_);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 7, side * side);
}

// Pintura nos modelos: decalques projetados (caixa do carimbo sobre a profundidade do pré-passo).
void Renderer::drawStains(const RenderScene& s) {
    if (s.stains.empty()) return;
    const glm::mat4 vp = s.proj * s.view;
    glDisable(GL_DEPTH_TEST); // a profundidade vem do pré-passo (funciona com a câmera dentro da caixa)
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT); // faces de trás: cada pixel uma vez, mesmo de dentro
    stain_.use();
    stain_.set("uViewProj", vp);
    stain_.set("uInvViewProj", glm::inverse(vp));
    stain_.set("uScreen", glm::vec2((float)rw_, (float)rh_));
    stain_.set("uStainTex", 0);
    stain_.set("uNoise", (int)kUnitNoise);
    stain_.set("uDepth", 1); // unidades de material (livres neste passo)
    stain_.set("uNormalTex", 2);
    glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, preDepth_);
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, preNormal_);
    glActiveTexture(GL_TEXTURE0);
    for (size_t i = 0; i < s.stains.size(); ++i) {
        const RenderScene::Stain& st = s.stains[i];
        glm::vec3 n = glm::normalize(st.normal);
        glm::vec3 t = glm::normalize(glm::cross(n, std::fabs(n.y) < 0.95f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        glm::vec3 b = glm::cross(n, t);
        glm::vec3 ax = t * std::cos(st.angle) + b * std::sin(st.angle), ay = glm::cross(n, ax);
        // espessura: pega o relevo (telha ondulada, tijolo) sem atravessar para o outro lado da parede
        const float depth = std::clamp(st.size * 0.8f, 0.25f, 1.2f);
        glm::mat4 model(glm::vec4(ax * st.size * 2.0f, 0.0f), glm::vec4(ay * st.size * 2.0f, 0.0f), glm::vec4(n * depth, 0.0f),
                        glm::vec4(st.pos, 1.0f));
        GLuint tex = st.image.empty() ? 0 : stainTexture(st.image);
        glBindTexture(GL_TEXTURE_2D, tex);
        stain_.set("uModel", model);
        stain_.set("uInvModel", glm::inverse(model));
        stain_.set("uStainNormal", n);
        stain_.set("uHasTex", tex ? 1 : 0);
        stain_.set("uStrength", st.strength);
        stain_.set("uSoft", st.soft);
        stain_.set("uSeed", std::fmod(i * 0.137f, 1.0f));
        cube_.draw();
    }
    glCullFace(GL_BACK);
    glDisable(GL_CULL_FACE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}

// Vidro das portas: transparente, por cima da cena opaca (testa profundidade, não escreve).
void Renderer::drawGlass(const RenderScene& s) {
    bool any = false;
    for (const RenderScene::Panel& p : s.panels) any |= p.material == 6;
    if (!any) return;
    glass_.use();
    glass_.set("uViewProj", s.proj * s.view);
    setLightingUniforms(glass_, s);
    glass_.set("uPaintOn", 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_SRC1_COLOR); // reflexo + fundo tingido pela cor do vidro
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    for (const RenderScene::Panel& p : s.panels) {
        if (p.material != 6) continue;
        glass_.set("uModel", p.model);
        glass_.set("uColor", p.color);
        cube_.draw();
    }
    glDepthMask(GL_TRUE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_BLEND);
}

void Renderer::drawWorld(Shader& sh, const RenderScene& s, Pass pass) {
    bool color = pass == Pass::Color;
    if (pass != Pass::Shadow && !s.studio) {
        if (color) sh.set("uMaterial", s.vista ? 9 : 0); // com fundo de morros: chão de campo (a pintura vai por cima)
        sh.set("uModel", glm::mat4(1.0f));
        plane_.draw();
    }
    for (const Box& b : s.world->boxes) {
        if (b.hidden) continue;
        glm::mat4 m = glm::translate(glm::mat4(1.0f), (b.min + b.max) * 0.5f) * glm::scale(glm::mat4(1.0f), b.max - b.min);
        sh.set("uModel", m);
        if (color) {
            sh.set("uMaterial", 1);
            sh.set("uColor", b.color);
            sh.set("uBoxMin", b.min);
            sh.set("uBoxMax", b.max);
        }
        cube_.draw();
    }
    for (const Ball& b : s.world->balls) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), b.pos) * glm::mat4_cast(b.rot) * glm::scale(glm::mat4(1.0f), glm::vec3(b.radius));
        sh.set("uModel", m);
        if (color) { sh.set("uMaterial", 2); sh.set("uColor", b.color); }
        sphere_.draw();
    }
    for (const RenderScene::Panel& p : s.panels) {
        if (p.material == 6) continue; // vidro: passo transparente (drawGlass)
        sh.set("uModel", p.model);
        if (color) {
            GLuint tex = p.material == 7 ? stainTexture(p.image) : 0;
            sh.set("uMaterial", p.material == 7 && !tex ? 4 : p.material); // imagem não abriu: madeira
            sh.set("uColor", p.material == 7 && !tex ? glm::vec3(0.42f, 0.24f, 0.12f) : p.color);
            if (tex) {
                sh.set("uPanelTex", 1);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, tex);
                glActiveTexture(GL_TEXTURE0);
            }
        }
        cube_.draw();
    }
    if (color) {
        // cápsulas de latão (pequenas demais para fazer sombra)
        sh.set("uMaterial", 3);
        sh.set("uColor", glm::vec3(0.95f, 0.72f, 0.33f));
        for (const Weapon* w : {s.weapon, s.enemyWeapon}) {
            if (!w) continue;
            for (const Shell& sh2 : w->shells) {
                glm::mat4 m = glm::translate(glm::mat4(1.0f), sh2.pos) * glm::mat4_cast(sh2.rot) *
                              glm::scale(glm::mat4(1.0f), glm::vec3(0.022f, 0.009f, 0.009f) * sh2.scale);
                sh.set("uModel", m);
                cube_.draw();
            }
        }
    }
}

void Renderer::drawSkinned(Shader& sh, const CharacterModel& m, const glm::mat4& model, const glm::mat4* bones,
                           bool material) {
    sh.set("uModel", model);
    sh.set("uBendCount", m.grass ? pusherCount_ : 0);
    if (m.grass && pusherCount_ > 0) { // grama: dobra em volta de quem passa
        sh.set("uTime", time_);
        for (int i = 0; i < pusherCount_; ++i) sh.set(("uPushers[" + std::to_string(i) + "]").c_str(), pushers_[i]);
    }
    // objetos parados usam sempre os ossos identidade: só envia quando o shader estava com outros
    if (bones != identityBones_) {
        sh.setMat4Array("uBones", bones, BONE_COUNT);
        identityLoaded_.erase(&sh);
    } else if (identityLoaded_.insert(&sh).second) {
        sh.setMat4Array("uBones", bones, BONE_COUNT);
    }
    // modelos divididos em blocos (mapa): só o que cabe na visão deste passo
    const glm::mat4 mvp = cullVP_ * model;
    const glm::mat4* cull = m.chunks.empty() ? nullptr : &mvp;
    if (!material) {
        if (!m.hasAlphaCut) {
            m.draw(cull);
            return;
        }
        // sombra/profundidade de folhagem: só o recorte da textura
        sh.set("uBaseTex", 0);
        glActiveTexture(GL_TEXTURE0);
        for (size_t i = 0; i < m.parts.size(); ++i) {
            const CharacterModel::Material& mat = m.materials[m.parts[i].material];
            sh.set("uAlphaCut", mat.alphaCut ? 1 : 0);
            glBindTexture(GL_TEXTURE_2D, mat.texBase);
            m.drawPart(i, cull);
        }
        sh.set("uAlphaCut", 0);
        return;
    }
    sh.set("uBaseTex", 0);
    sh.set("uMRTex", 1);
    sh.set("uNormalTex", 2);
    sh.set("uEmissiveTex", 3);
    for (size_t i = 0; i < m.parts.size(); ++i) {
        const CharacterModel::Material& mat = m.materials[m.parts[i].material];
        sh.set("uMetallic", mat.metallicFactor);
        sh.set("uRoughness", mat.roughnessFactor);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, mat.texBase);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, mat.texMR);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, mat.texNormal);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, mat.texEmissive);
        sh.set("uEmissive", mat.emissiveFactor);
        sh.set("uUseAO", mat.useOcclusion ? 1 : 0);
        sh.set("uAlphaCut", mat.alphaCut && !noAlphaCut_ ? 1 : 0);
        m.drawPart(i, cull);
    }
}

// Mundo + personagem + arma com o par de shaders do passo.
void Renderer::drawScene(Shader& worldSh, Shader& skinSh, const RenderScene& s, Pass pass, const glm::mat4& vp) {
    cullVP_ = vp;
    bool color = pass == Pass::Color;
    if (color) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
    }
    // pintura do chão (só no passo de cor)
    const bool painted = color && s.paint && s.paint->active && s.paint->weightTex && s.paint->albedoArr;
    if (painted) {
        glActiveTexture(GL_TEXTURE0 + kUnitPaintW);
        glBindTexture(GL_TEXTURE_2D, s.paint->weightTex);
        glActiveTexture(GL_TEXTURE0 + kUnitPaintA);
        glBindTexture(GL_TEXTURE_2D_ARRAY, s.paint->albedoArr);
        glActiveTexture(GL_TEXTURE0 + kUnitPaintN);
        glBindTexture(GL_TEXTURE_2D_ARRAY, s.paint->normalArr);
        glActiveTexture(GL_TEXTURE0 + kUnitPaintM);
        glBindTexture(GL_TEXTURE_2D_ARRAY, s.paint->maskArr);
        glActiveTexture(GL_TEXTURE0);
    }
    auto paintUniforms = [&](Shader& sh) {
        sh.set("uPaintOn", painted ? 1 : 0);
        if (!painted) return;
        const GroundPaint& p = *s.paint;
        sh.set("uPaintRect", glm::vec4(p.origin.x, p.origin.y, 1.0f / p.size, 0.0f));
        glm::vec4 tile(2.0f);
        for (int i = 0; i < (int)p.layers.size() && i < 4; ++i) tile[i] = p.layers[i].tile;
        sh.set("uPaintTile", tile);
        glm::vec4 water(0.0f);
        for (int i = 0; i < (int)p.layers.size() && i < 4; ++i) water[i] = p.layers[i].kind == 1 ? 1.0f : 0.0f;
        sh.set("uPaintWater", water);
        sh.set("uPaintCount", (int)std::min<size_t>(p.layers.size(), 4));
        // com fundo de morros: o campo em volta do mapa usa a camada de grama (a cor média mais verde)
        static GLuint greenFor = 0;
        static int greenest = -1;
        int outside = -1;
        if (s.vista && p.albedoArr) {
            if (greenFor != p.albedoArr) { // cor média de cada camada: o menor mipmap (1x1)
                greenFor = p.albedoArr;
                greenest = -1;
                glBindTexture(GL_TEXTURE_2D_ARRAY, p.albedoArr);
                int lvl = 0, w = 0;
                for (;; ++lvl) {
                    glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, lvl, GL_TEXTURE_WIDTH, &w);
                    if (w <= 1) break;
                    if (lvl > 16) break;
                }
                GLint layersN = 0;
                glGetTexLevelParameteriv(GL_TEXTURE_2D_ARRAY, lvl, GL_TEXTURE_DEPTH, &layersN);
                std::vector<unsigned char> px((size_t)std::max(layersN, 1) * 4 * 4);
                glGetTexImage(GL_TEXTURE_2D_ARRAY, lvl, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                float best = -1e9f;
                for (int c = 0; c < (int)std::min<size_t>(p.layers.size(), 4) && c < layersN; ++c) {
                    if (p.layers[c].kind == 1) continue;
                    const float r = px[c * 4], g = px[c * 4 + 1], b = px[c * 4 + 2];
                    const float green = g - 0.5f * (r + b);
                    if (green > best) { best = green; greenest = c; }
                }
            }
            outside = greenest;
        }
        sh.set("uPaintOutside", outside);
    };
    worldSh.use();
    worldSh.set("uViewProj", vp);
    if (color) { setLightingUniforms(worldSh, s); paintUniforms(worldSh); }
    drawWorld(worldSh, s, pass);
    if (s.vista && pass != Pass::Shadow) { // fundo: morros, serras e montanhas (não fazem sombra)
        if (!vista_.vao) vista_ = makeVista(125.0f, 960.0f, 7u);
        worldSh.set("uModel", glm::mat4(1.0f));
        if (color) worldSh.set("uMaterial", 8);
        glDisable(GL_CULL_FACE);
        vista_.draw();
        if (color) glEnable(GL_CULL_FACE);
    }
    if (s.terrain && s.terrain->active) { // relevo (na frente do chão plano)
        worldSh.set("uModel", glm::mat4(1.0f));
        if (color) worldSh.set("uMaterial", 5);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-1.0f, -2.0f);
        s.terrain->draw();
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    glDisable(GL_CULL_FACE); // materiais double-sided
    skinSh.use();
    skinSh.set("uViewProj", vp);
    if (color) {
        setLightingUniforms(skinSh, s);
        paintUniforms(skinSh);
        skinSh.set("uDebug", s.debugWeights ? 1 : 0);
    }
    if (color) skinSh.set("uDebug", 0);
    // corte dos objetos: fora da visão desta passada (câmera ou cascata de sombra), pequenos longe
    // da câmera e miudezas na sombra não são desenhados
    auto visible = [&](const RenderScene::Prop& p) {
        const glm::vec3 lo = p.mesh->boundsMin, hi = p.mesh->boundsMax;
        const glm::vec3 c = glm::vec3(p.model * glm::vec4((lo + hi) * 0.5f, 1.0f));
        const float r = glm::length(glm::vec3(p.model * glm::vec4(hi - lo, 0.0f))) * 0.5f;
        if (pass == Pass::Shadow) { // miudezas só na cascata de perto; objetos médios não fazem sombra longe
            if (r < 0.3f || (shadowCascade_ > 0 && r < 1.2f)) return false;
            if (r < 2.5f && glm::length(c - s.camPos) - r > 35.0f) return false;
        }
        const float d = glm::length(c - s.camPos);
        if (d - r > std::max(18.0f, r * 90.0f)) return false; // pequeno e longe: some
        int out[6] = {0, 0, 0, 0, 0, 0};
        for (int k = 0; k < 8; ++k) {
            glm::vec3 q((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z);
            glm::vec4 h = vp * p.model * glm::vec4(q, 1.0f);
            out[0] += h.x < -h.w; out[1] += h.x > h.w; out[2] += h.y < -h.w;
            out[3] += h.y > h.w; out[4] += pass != Pass::Shadow && h.z < -h.w; out[5] += h.z > h.w;
        }
        for (int k = 0; k < 6; ++k)
            if (out[k] == 8) return false;
        return true;
    };
    // do mais perto para o mais longe: a placa descarta cedo o que fica escondido atrás (menos pixels sombreados)
    propOrder_.clear();
    for (size_t i = 0; i < s.props.size(); ++i)
        if (s.props[i].mesh && visible(s.props[i])) {
            const RenderScene::Prop& p = s.props[i];
            glm::vec3 c = glm::vec3(p.model * glm::vec4((p.mesh->boundsMin + p.mesh->boundsMax) * 0.5f, 1.0f));
            propOrder_.push_back({glm::length(c - s.camPos), (int)i});
        }
    if (pass != Pass::Shadow) std::sort(propOrder_.begin(), propOrder_.end());
    // folhagem (recorte por alpha) no passo de cor: primeiro só a profundidade, depois a cor onde ela
    // bate, sem descarte -> cada pixel de folha passa pelo sombreamento caro uma vez só
    foliage_.clear();
    octoDraw_.clear();
    propFade_.assign(s.props.size(), 0.0f);
    for (const auto& [dist, idx] : propOrder_) {
        const RenderScene::Prop& p = s.props[idx];
        // árvore longe: impostor; na faixa de troca os dois, em pontilhado complementar
        if (octoOn_ && p.mesh->impostor && octo_.count(p.mesh)) {
            const float nr = p.mesh->grass ? grassNear_ : octoNear_, fr = p.mesh->grass ? grassFar_ : octoFar_;
            float f = fr > nr ? glm::clamp((dist - nr) / (fr - nr), 0.0f, 1.0f) : (dist >= nr ? 1.0f : 0.0f);
            f = f * f * (3.0f - 2.0f * f);
            if (pass == Pass::Shadow) f = f >= 0.5f ? 1.0f : 0.0f; // sombra: um ou outro
            propFade_[idx] = f;
            if (f > 0.0f) octoDraw_.push_back({idx, f});
            if (f >= 1.0f) continue;
        }
        if (color && p.mesh->hasAlphaCut) { foliage_.push_back(idx); continue; }
        // pintura do chão só no chão: modelos postos (casa, móveis) e folhagem ficam com a textura deles
        if (painted) skinSh.set("uPaintOn", p.groundPaint && !p.mesh->hasAlphaCut ? 1 : 0);
        if (propFade_[idx] > 0.0f) skinSh.set("uFadeOut", propFade_[idx]);
        drawSkinned(skinSh, *p.mesh, p.model, identityBones_, color);
        if (propFade_[idx] > 0.0f) skinSh.set("uFadeOut", 0.0f);
    }
    if (color && !foliage_.empty()) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        skinnedDepth_.use();
        skinnedDepth_.set("uViewProj", vp);
        for (int idx : foliage_) {
            skinnedDepth_.set("uFadeOut", propFade_[idx]);
            drawSkinned(skinnedDepth_, *s.props[idx].mesh, s.props[idx].model, identityBones_, false);
        }
        skinnedDepth_.set("uFadeOut", 0.0f);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_FALSE);
        skinSh.use();
        if (painted) skinSh.set("uPaintOn", 0);
        // o recorte continua valendo aqui: onde a folha é transparente o que está atrás é mais longe,
        // e o LEQUAL sozinho deixaria o retângulo inteiro aparecer
        for (int idx : foliage_) {
            skinSh.set("uFadeOut", propFade_[idx]);
            drawSkinned(skinSh, *s.props[idx].mesh, s.props[idx].model, identityBones_, true);
        }
        skinSh.set("uFadeOut", 0.0f);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
    }
    if (!octoDraw_.empty()) { // impostores das árvores: um quadrado cada
        if (!octoVao_) {
            const float q[8] = {-1, -1, 1, -1, -1, 1, 1, 1};
            glGenVertexArrays(1, &octoVao_);
            glGenBuffers(1, &octoVbo_);
            glBindVertexArray(octoVao_);
            glBindBuffer(GL_ARRAY_BUFFER, octoVbo_);
            glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        }
        octoSh_.use();
        octoSh_.set("uViewProj", vp);
        octoSh_.set("uViewPos", s.camPos);
        octoSh_.set("uSunDirO", sunDir_);
        octoSh_.set("uOrtho", pass == Pass::Shadow ? 1 : 0);
        octoSh_.set("uOctoN", kOctoN);
        octoSh_.set("uPass", color ? 0 : pass == Pass::Prepass ? 1 : 2);
        octoSh_.set("uOctoAlbedo", 0);
        octoSh_.set("uOctoNormal", 1);
        if (color) setLightingUniforms(octoSh_, s);
        glBindVertexArray(octoVao_);
        auto drawAll = [&]() {
        for (const auto& [idx, f] : octoDraw_) {
            const RenderScene::Prop& p = s.props[idx];
            const Octo& o = octo_[p.mesh];
            octoSh_.set("uModel", p.model);
            octoSh_.set("uInvModel", glm::inverse(p.model));
            octoSh_.set("uCenter", o.center);
            octoSh_.set("uRadius", o.radius);
            octoSh_.set("uFade", f);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, o.normal);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, o.albedo);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        };
        if (color) { // como a folhagem: primeiro só a profundidade, depois a luz uma vez por pixel
            octoSh_.set("uPass", 2);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            drawAll();
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            octoSh_.set("uPass", 0);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_FALSE);
            drawAll();
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_LESS);
        } else drawAll();
        glBindVertexArray(0);
        skinSh.use();
    }
    if (color) skinSh.set("uPaintOn", 0); // personagens e armas não recebem a pintura do chão
    // mata ao fundo (impostors: árvores em planos recortados), entre o mapa e os morros; não faz sombra
    if (s.vista && pass != Pass::Shadow && trees_.built()) {
        skinSh.set("uModel", glm::mat4(1.0f));
        skinSh.setMat4Array("uBones", identityBones_, BONE_COUNT);
        skinSh.set("uBaseTex", 0);
        skinSh.set("uAlphaCut", 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, trees_.texture());
        if (color) {
            skinSh.set("uMRTex", 1);
            skinSh.set("uNormalTex", 2);
            skinSh.set("uEmissiveTex", 3);
            skinSh.set("uMetallic", 0.0f);
            skinSh.set("uRoughness", 1.0f);
            skinSh.set("uEmissive", glm::vec3(0.0f));
            skinSh.set("uUseAO", 0);
            skinSh.set("uAerial", 1);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::mr());
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::normal());
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::black());
        }
        trees_.draw();
        skinSh.set("uAlphaCut", 0);
        if (color) skinSh.set("uAerial", 0);
    }
    // tecidos: malha já no mundo, desenhada com o material dos modelos (dupla face)
    for (const Cloth* cl : s.cloths) {
        skinSh.set("uModel", glm::mat4(1.0f));
        skinSh.setMat4Array("uBones", identityBones_, BONE_COUNT);
        skinSh.set("uBaseTex", 0);
        skinSh.set("uAlphaCut", cl->alphaCut() ? 1 : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, cl->texture());
        if (color) {
            skinSh.set("uBaseTex", 0);
            skinSh.set("uMRTex", 1);
            skinSh.set("uNormalTex", 2);
            skinSh.set("uEmissiveTex", 3);
            skinSh.set("uMetallic", 0.0f);
            skinSh.set("uRoughness", 1.0f);
            skinSh.set("uEmissive", glm::vec3(0.0f));
            skinSh.set("uUseAO", 0);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::mr());
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::normal());
            glActiveTexture(GL_TEXTURE3);
            glBindTexture(GL_TEXTURE_2D, ClothDefaults::black());
        }
        cl->draw();
    }
    skinSh.set("uAlphaCut", 0);
    if (color) skinSh.set("uDebug", s.debugWeights ? 1 : 0);
    skinSh.set("uHideMask", s.characterHide);
    drawSkinned(skinSh, *s.character, s.characterModel, s.bones, color);
    skinSh.set("uHideMask", 0);
    if (color) skinSh.set("uDebug", 0);
    for (const RenderScene::Actor& a : s.actors) {
        if (a.hide) skinSh.set("uHideMask", a.hide);
        drawSkinned(skinSh, *a.mesh, a.model, a.bones, color);
        if (a.hide) skinSh.set("uHideMask", 0);
    }
    for (const RenderScene::Prop& g : s.guns) drawSkinned(skinSh, *g.mesh, g.model, identityBones_, color);
}

void Renderer::drawFx(const std::vector<FxVertex>& v) {
    if (v.empty()) return;
    glBindVertexArray(fxVao_);
    glBindBuffer(GL_ARRAY_BUFFER, fxVbo_);
    glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(FxVertex), v.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)v.size());
}

void Renderer::drawEffects(const RenderScene& s) {
    if (s.studio) { // grade do chão: linha a cada metro, mais forte a cada 5; eixo X vermelho, Z verde
        std::vector<FxVertex> v;
        const glm::vec3 c = s.studioCenter + glm::vec3(0.0f, 0.004f, 0.0f);
        const int N = 20;
        for (int i = -N; i <= N; ++i) {
            if (i == 0) continue;
            float k = (i % 5 == 0) ? 0.11f : 0.05f, w = (i % 5 == 0) ? 0.008f : 0.005f;
            glm::vec4 col(k, k, k * 1.05f, 1.0f);
            pushStreak(v, c + glm::vec3(-N, 0, i), c + glm::vec3(N, 0, i), w, s.camPos, col, 5.0f);
            pushStreak(v, c + glm::vec3(i, 0, -N), c + glm::vec3(i, 0, N), w, s.camPos, col, 5.0f);
        }
        pushStreak(v, c + glm::vec3(-N, 0, 0), c + glm::vec3(N, 0, 0), 0.012f, s.camPos, glm::vec4(0.30f, 0.04f, 0.05f, 1), 5.0f);
        pushStreak(v, c + glm::vec3(0, 0, -N), c + glm::vec3(0, 0, N), 0.012f, s.camPos, glm::vec4(0.12f, 0.24f, 0.03f, 1), 5.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        fx_.use();
        fx_.set("uViewProj", s.proj * s.view);
        drawFx(v);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_BLEND);
    }
    if (s.weapon) drawWeaponFx(s, *s.weapon);
    if (s.enemyWeapon) drawWeaponFx(s, *s.enemyWeapon);
}

void Renderer::drawWeaponFx(const RenderScene& s, const Weapon& w) {
    const glm::mat4 vp = s.proj * s.view;
    glm::mat4 inv = glm::inverse(s.view);
    glm::vec3 camRight(inv[0]), camUp(inv[1]);

    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);

    // 1) marcas de tiro: multiplicam a cor da superfície
    std::vector<FxVertex> verts;
    for (size_t i = 0; i < w.decals.size(); ++i) {
        const Decal& d = w.decals[i];
        glm::vec3 b = glm::cross(d.normal, d.tangent);
        pushQuad(verts, d.pos + d.normal * 0.002f, d.tangent * d.size, b * d.size,
                 glm::vec4(1, 1, 1, (float)(i % 17) / 17.0f), 0.0f, false);
    }
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-2.0f, -2.0f);
    glBlendFunc(GL_DST_COLOR, GL_ZERO);
    decal_.use();
    decal_.set("uViewProj", vp);
    drawFx(verts);
    glDisable(GL_POLYGON_OFFSET_FILL);

    // 2) fumaça e poeira (alpha), da mais distante para a mais próxima
    verts.clear();
    std::vector<const Particle*> smoke;
    for (const Particle& p : w.particles) if (p.smoke) smoke.push_back(&p);
    std::sort(smoke.begin(), smoke.end(), [&](const Particle* a, const Particle* b) {
        return glm::length(a->pos - s.camPos) > glm::length(b->pos - s.camPos);
    });
    glm::vec3 ambient = skyAmbient_ + sunColor_ * 0.12f;
    for (const Particle* p : smoke) {
        float t = p->age / p->life;
        float a = 0.35f * (1.0f - t) * std::min(1.0f, p->age * 20.0f);
        pushQuad(verts, p->pos, camRight * p->size, camUp * p->size, glm::vec4(p->color * ambient, a), 1.0f, false);
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    fx_.use();
    fx_.set("uViewProj", vp);
    drawFx(verts);

    // 3) aditivos: faíscas, rastro da bala, clarão do cano
    verts.clear();
    for (const Particle& p : w.particles) {
        if (p.smoke) continue;
        float t = 1.0f - p.age / p.life;
        pushStreak(verts, p.pos - p.vel * 0.025f, p.pos, p.size, s.camPos, glm::vec4(p.color, t), 0.0f);
    }
    for (const Tracer& t : w.tracers) {
        float head = std::min(t.traveled, t.dist), tail = std::max(0.0f, t.traveled - 2.0f);
        if (head - tail < 0.01f) continue;
        pushStreak(verts, t.from + t.dir * tail, t.from + t.dir * head, 0.006f, s.camPos, glm::vec4(7.0f, 5.5f, 3.0f, 1.0f), 2.0f);
    }
    // raio do braço: relâmpago (deslocamento do ponto do meio + galhos), refeito ~30x/s para tremer
    for (size_t bi = 0; bi < w.beams.size(); ++bi) {
        const Beam& b = w.beams[bi];
        float life = 1.0f - b.age / 0.25f;
        uint32_t seed = (uint32_t)bi * 7919u + (uint32_t)(s.time * 30.0f) * 104729u + 17u;
        auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return ((seed >> 8) & 0xFFFF) / 65535.0f * 2.0f - 1.0f; };
        auto bolt = [&](glm::vec3 a, glm::vec3 c, float amp, int depth, float width, float bright, int branches, auto&& self) -> void {
            std::vector<glm::vec3> pts{a, c};
            glm::vec3 d = glm::normalize(c - a);
            glm::vec3 u = glm::normalize(glm::cross(d, std::fabs(d.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
            glm::vec3 v = glm::cross(d, u);
            for (int k = 0; k < depth; ++k, amp *= 0.55f) {
                std::vector<glm::vec3> n;
                for (size_t q = 0; q + 1 < pts.size(); ++q) {
                    n.push_back(pts[q]);
                    n.push_back((pts[q] + pts[q + 1]) * 0.5f + (u * rnd() + v * rnd()) * amp);
                }
                n.push_back(pts.back());
                pts.swap(n);
            }
            glm::vec4 col(1.4f * bright, 2.6f * bright, 7.0f * bright, life);
            for (size_t q = 0; q + 1 < pts.size(); ++q) pushStreak(verts, pts[q], pts[q + 1], width, s.camPos, col, 4.0f);
            for (int k = 0; k < branches; ++k) { // galhos: saem de um ponto do raio e somem
                size_t at = (size_t)((rnd() * 0.5f + 0.5f) * 0.85f * (pts.size() - 1));
                glm::vec3 from = pts[at];
                float len = glm::length(c - a) * (0.08f + 0.12f * (rnd() * 0.5f + 0.5f));
                glm::vec3 dir = glm::normalize(d + (u * rnd() + v * rnd()) * 0.5f);
                self(from, from + dir * len, len * 0.25f, std::max(2, depth - 2), width * 0.6f, bright * 0.45f, 0, self);
            }
        };
        float L = glm::length(b.to - b.from);
        bolt(b.from, b.to, std::min(L * 0.05f, 0.5f), 7, 0.09f, 1.0f, 3 + (int)(L / 6.0f), bolt);
        bolt(b.from, b.to, std::min(L * 0.05f, 0.6f), 6, 0.05f, 0.35f, 0, bolt); // segundo fio, mais fraco
        // clarão na mão e no impacto
        glm::vec3 rx = camRight, ry = camUp;
        pushQuad(verts, b.from, rx * 0.22f, ry * 0.22f, glm::vec4(2.0f, 4.0f, 10.0f, life), 3.0f, false);
        pushQuad(verts, b.to, rx * 0.45f, ry * 0.45f, glm::vec4(2.0f, 4.0f, 10.0f, life), 3.0f, false);
    }
    if (w.flashTime > 0.0f) {
        float k = w.flashTime / 0.05f;
        glm::vec3 rx = camRight * std::cos(w.flashAngle) + camUp * std::sin(w.flashAngle);
        glm::vec3 ry = glm::cross(glm::normalize(s.camPos - w.flashPos), rx);
        float size = 0.16f * (0.8f + 0.4f * k);
        pushQuad(verts, w.flashPos, rx * size, ry * size, glm::vec4(14.0f, 9.0f, 4.0f, k), 3.0f, false);
    }
    glBlendFunc(GL_ONE, GL_ONE);
    drawFx(verts);

    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

void Renderer::drawHud(const RenderScene& s) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    hud_.use();
    hud_.set("uScreen", glm::vec2((float)w_, (float)h_));
    glBindVertexArray(emptyVao_);
    if (s.crosshairAlpha > 0.01f) {
        hud_.set("uType", 0);
        hud_.set("uAlpha", s.crosshairAlpha);
        // mira acompanha o tamanho da janela (16 px numa janela de 900 de altura)
        float size = std::round(std::clamp(h_ / 900.0f * 16.0f, 10.0f, 40.0f));
        // centro da imagem (no editor o jogo fica na vista, fora do centro da janela)
        glm::vec4 cc = s.proj * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f);
        glm::vec2 ctr((cc.x / cc.w * 0.5f + 0.5f) * w_, (0.5f - cc.y / cc.w * 0.5f) * h_);
        hud_.set("uRect", glm::vec4(std::round(ctr.x - size * 0.5f), std::round(ctr.y - size * 0.5f), size, size));
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
    if (s.promptAlpha > 0.01f) {
        glm::vec4 clip = s.proj * s.view * glm::vec4(s.promptWorld, 1.0f);
        if (clip.w > 0.05f) {
            glm::vec2 ndc = glm::vec2(clip) / clip.w;
            float size = std::round(std::max(30.0f, h_ * 0.042f));
            glm::vec2 px((ndc.x * 0.5f + 0.5f) * w_, (0.5f - ndc.y * 0.5f) * h_);
            int type = 1 + std::clamp(s.promptStyle, 0, 2); // 1 E, 2 X do Xbox, 3 quadrado do PS
            // tecla E: imagem textures/ui/botao_e.png (feita do BotaoE.svg)
            if (type == 1) {
                if (GLuint t = stainTexture(shaderDir_ + "/../textures/ui/botao_e.png")) {
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, t);
                    hud_.set("uTex", 0);
                    type = 4;
                }
            }
            hud_.set("uType", type);
            hud_.set("uAlpha", s.promptAlpha);
            hud_.set("uRect", glm::vec4(std::round(px.x - size * 0.5f), std::round(px.y - size * 0.5f), size, size));
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }
    glDisable(GL_BLEND);
}

void Renderer::render(const RenderScene& s, float dt, GLuint targetFbo) {
    pusherCount_ = std::min((int)s.pushers.size(), 8);
    for (int i = 0; i < pusherCount_; ++i) pushers_[i] = s.pushers[i];
    time_ = s.time;
    const glm::mat4 vp = s.proj * s.view;
    const glm::mat4 invVP = glm::inverse(vp);
    const float skyFogDist = 700.0f;
    g_prof.mark("inicio");
    if (s.world) updateRoof(*s.world);
    if (s.vista && (s.vistaTree || !s.vistaAtlas.empty()) && !trees_.built()) {
        // mata ao fundo: foto pronta (árvores e coqueiros com sol) ou impostor do modelo de árvore do cenário
        float aspect = 0.5f, height = 1.0f;
        GLuint atlas = !s.vistaAtlas.empty() ? stainTexture(s.vistaAtlas) : 0;
        if (!atlas && s.vistaTree) atlas = bakeImpostor(*s.vistaTree, aspect, height);
        trees_.build(55.0f, 122.0f, 21u, atlas, aspect);
    }
    {   // árvores: fotografa cada tipo uma vez (impostor octaédrico)
        static bool envRead = false;
        if (!envRead) {
            envRead = true;
            if (const char* e = getenv("GA_OCTO")) {
                if (std::string(e) == "off") octoOn_ = false;
                else std::sscanf(e, "%f %f", &octoNear_, &octoFar_);
            }
        }
        if (octoOn_)
            for (const RenderScene::Prop& p : s.props)
                if (p.mesh && p.mesh->impostor && !octo_.count(p.mesh)) bakeOcto(*p.mesh, octo_[p.mesh]);
    }
    updateSun();
    updateEnvironment(s.time);
    g_prof.mark("ceu");

    // --- 1) sombras do sol em cascata
    computeCascades(s);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
    glViewport(0, 0, shadowRes_, shadowRes_);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, 0.0f);
    for (int i = 0; i < shadowLayers_; ++i) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowRaw_, 0, i);
        glClear(GL_DEPTH_BUFFER_BIT);
        shadowCascade_ = i;
        drawScene(worldDepth_, skinnedDepth_, s, Pass::Shadow, cascadeVP_[i]);
    }
    shadowCascade_ = -1;
    glDisable(GL_POLYGON_OFFSET_FILL);
    // engorda as sombras 1 texel (fecha frestas por onde a luz vazava em lugares fechados)
    glBindFramebuffer(GL_FRAMEBUFFER, shadowMinFbo_);
    glDepthFunc(GL_ALWAYS);
    shadowMin_.use();
    shadowMin_.set("uSrc", 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowRaw_);
    for (int i = 0; i < shadowLayers_; ++i) {
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, shadowTex_, 0, i);
        shadowMin_.set("uLayer", i);
        fullscreen();
    }
    glDepthFunc(GL_LESS);
    g_prof.mark("sol");
    renderLightShadows(s); // sombra das luzes do editor (personagens)
    g_prof.mark("sombras");

    // --- 2) pré-passo: normais e profundidade (SSAO, névoa e luz volumétrica)
    glBindFramebuffer(GL_FRAMEBUFFER, preFbo_);
    glViewport(0, 0, rw_, rh_);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_CULL_FACE);
    drawScene(worldPre_, skinnedPre_, s, Pass::Prepass, vp);
    glDisable(GL_DEPTH_TEST);
    g_prof.mark("prepasso");

    // --- 3) SSAO + desfoque que respeita bordas
    glm::mat4 invProj = glm::inverse(s.proj);
    if (gs_.ssao) {
        static glm::vec3 kernel[16];
        static bool kernelInit = false;
        if (!kernelInit) {
            uint32_t seed = 12345u;
            auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.0f; };
            for (int i = 0; i < 16; ++i) {
                glm::vec3 v(rnd() * 2.0f - 1.0f, rnd() * 2.0f - 1.0f, rnd() * 0.9f + 0.1f);
                v = glm::normalize(v) * rnd();
                float k = (float)i / 16.0f;
                kernel[i] = v * (0.1f + 0.9f * k * k);
            }
            kernelInit = true;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, aoFbo_);
        glViewport(0, 0, std::max(1, rw_ / 2), std::max(1, rh_ / 2));
        ssao_.use();
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, preDepth_);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, preNormal_);
        ssao_.set("uDepth", 0);
        ssao_.set("uNormal", 1);
        ssao_.set("uProj", s.proj);
        ssao_.set("uInvProj", invProj);
        ssao_.set("uView", s.view);
        glUniform3fv(glGetUniformLocation(ssao_.id(), "uKernel"), 16, &kernel[0].x);
        ssao_.set("uRadius", gs_.ssaoRadius);
        ssao_.set("uIntensity", gs_.ssaoIntensity);
        fullscreen();
        glBindFramebuffer(GL_FRAMEBUFFER, aoBlurFbo_);
        ssaoBlur_.use();
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, aoTex_);
        ssaoBlur_.set("uDepth", 0);
        ssaoBlur_.set("uAO", 1);
        ssaoBlur_.set("uProj", s.proj);
        fullscreen();
    }

    g_prof.mark("ssao");
    // texturas de iluminação usadas daqui em diante
    glActiveTexture(GL_TEXTURE0 + kUnitIrradiance);
    glBindTexture(GL_TEXTURE_CUBE_MAP, irrCube_);
    glActiveTexture(GL_TEXTURE0 + kUnitEnv);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envPref_);
    glActiveTexture(GL_TEXTURE0 + kUnitAO);
    glBindTexture(GL_TEXTURE_2D, aoBlurTex_);
    glActiveTexture(GL_TEXTURE0 + kUnitShadow);
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
    glActiveTexture(GL_TEXTURE0 + kUnitShadowRaw); // mesma textura, lida sem comparação
    glBindTexture(GL_TEXTURE_2D_ARRAY, shadowTex_);
    if (!shadowRawSampler_) {
        glGenSamplers(1, &shadowRawSampler_);
        glSamplerParameteri(shadowRawSampler_, GL_TEXTURE_COMPARE_MODE, GL_NONE);
        glSamplerParameteri(shadowRawSampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glSamplerParameteri(shadowRawSampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glSamplerParameteri(shadowRawSampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(shadowRawSampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindSampler(kUnitShadowRaw, shadowRawSampler_);
    for (int k = 0; k < kLightShadows; ++k) {
        glActiveTexture(GL_TEXTURE0 + kUnitLightShadow + k);
        glBindTexture(GL_TEXTURE_CUBE_MAP, k < (int)lsLights_.size() ? lsCube_[k] : lsDummy_);
    }
    glActiveTexture(GL_TEXTURE0 + kUnitSkyCube);
    glBindTexture(GL_TEXTURE_CUBE_MAP, skyCube_);

    // --- 4) cena em HDR com MSAA
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo_);
    glViewport(0, 0, rw_, rh_);
    if (s.studio) glClearColor(0.012f, 0.012f, 0.013f, 1.0f); // cinza escuro (como o Blender)
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glClearColor(0, 0, 0, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    drawScene(world_, skinned_, s, Pass::Color, vp);
    drawGrass(s);

    g_prof.mark("cena");
    // céu só onde não há geometria
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    if (!s.studio) {
        sky_.use();
        setLightingUniforms(sky_, s);
        sky_.set("uCapture", 0);
        sky_.set("uCloudSunColor", cloudSunColor_);
        sky_.set("uInvViewProj", invVP);
        sky_.set("uSunDisk", 45.0f);
        fullscreen();
    }
    glDepthMask(GL_TRUE);

    // pintura nos modelos, vidro (portas) e efeitos transparentes (testam profundidade, não escrevem)
    drawStains(s);
    drawGlass(s);
    drawEffects(s);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hdrFbo_);
    glBlitFramebuffer(0, 0, rw_, rh_, 0, 0, rw_, rh_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    g_prof.mark("ceu+fx");

    // --- 5) luz volumétrica (meia resolução) e névoa
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, preDepth_);
    if (gs_.volumetric && !s.studio) {
        glBindFramebuffer(GL_FRAMEBUFFER, volFbo_);
        glViewport(0, 0, std::max(1, rw_ / 2), std::max(1, rh_ / 2));
        volumetric_.use();
        setLightingUniforms(volumetric_, s);
        volumetric_.set("uDepth", 0);
        volumetric_.set("uInvViewProj", invVP);
        volumetric_.set("uSteps", gs_.volumetricSteps);
        volumetric_.set("uVolIntensity", gs_.volumetricIntensity);
        volumetric_.set("uMarchDist", std::min(gs_.shadowDistance, 80.0f));
        volumetric_.set("uSkyFogDist", skyFogDist);
        fullscreen();
    }
    g_prof.mark("volumetrica");
    glBindFramebuffer(GL_FRAMEBUFFER, fogFbo_);
    glViewport(0, 0, rw_, rh_);
    fogComp_.use();
    setLightingUniforms(fogComp_, s);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hdrTex_);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, volTex_);
    fogComp_.set("uDepth", 0);
    fogComp_.set("uScene", 1);
    fogComp_.set("uVol", 2);
    fogComp_.set("uUseVol", gs_.volumetric ? 1 : 0);
    fogComp_.set("uInvViewProj", invVP);
    fogComp_.set("uProj", s.proj);
    fogComp_.set("uSkyFogDist", skyFogDist);
    fogComp_.set("uStudio", s.studio ? 1 : 0);
    fullscreen();

    g_prof.mark("nevoa");
    // --- 6) bloom: reduz em 6 níveis e amplia somando
    if (gs_.bloom) {
        bloomDown_.use();
        bloomDown_.set("uSrc", 0);
        glActiveTexture(GL_TEXTURE0);
        for (int i = 0; i < kBloomMips; ++i) {
            glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo_[i]);
            glViewport(0, 0, bloomW_[i], bloomH_[i]);
            glBindTexture(GL_TEXTURE_2D, i == 0 ? fogTex_ : bloomTex_[i - 1]);
            bloomDown_.set("uFirst", i == 0 ? 1 : 0);
            fullscreen();
        }
        bloomUp_.use();
        bloomUp_.set("uSrc", 0);
        bloomUp_.set("uRadius", 1.0f);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        for (int i = kBloomMips - 1; i > 0; --i) {
            glBindFramebuffer(GL_FRAMEBUFFER, bloomFbo_[i - 1]);
            glViewport(0, 0, bloomW_[i - 1], bloomH_[i - 1]);
            glBindTexture(GL_TEXTURE_2D, bloomTex_[i]);
            fullscreen();
        }
        glDisable(GL_BLEND);
    }

    // --- 7) exposição automática
    if (gs_.autoExposure) {
        glBindFramebuffer(GL_FRAMEBUFFER, lumFbo_);
        glViewport(0, 0, kLumRes, kLumRes);
        lum_.use();
        lum_.set("uSrc", 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, fogTex_);
        fullscreen();
        glBindTexture(GL_TEXTURE_2D, lumTex_);
        glGenerateMipmap(GL_TEXTURE_2D);
        int next = 1 - adaptCur_;
        glBindFramebuffer(GL_FRAMEBUFFER, adaptFbo_[next]);
        glViewport(0, 0, 1, 1);
        adapt_.use();
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, adaptTex_[adaptCur_]);
        adapt_.set("uLum", 0);
        adapt_.set("uPrev", 1);
        adapt_.set("uMaxLod", std::log2((float)kLumRes));
        adapt_.set("uDt", dt);
        adapt_.set("uReset", exposureReset_ ? 1 : 0);
        fullscreen();
        adaptCur_ = next;
        exposureReset_ = false;
    } else {
        exposureReset_ = true;
    }

    g_prof.mark("bloom+exp");
    // --- 8) pós-processamento -> LDR
    glBindFramebuffer(GL_FRAMEBUFFER, ldrFbo_);
    glViewport(0, 0, rw_, rh_);
    post_.use();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, fogTex_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, bloomTex_[0]);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, adaptTex_[adaptCur_]);
    post_.set("uHDR", 0);
    post_.set("uBloom", 1);
    post_.set("uAdapt", 2);
    // desfoque fora do foco: círculo de confusão de uma lente de verdade (sensor de 24 mm de altura)
    post_.set("uDofOn", s.dof.on ? 1 : 0);
    if (s.dof.on) {
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, preDepth_);
        post_.set("uDepth", 3);
        const float f = s.dof.focalMm, S = std::max(s.dof.focus * 1000.0f, f + 1.0f);
        post_.set("uFocus", s.dof.focus);
        post_.set("uCocScale", f * f / (std::max(0.7f, s.dof.fstop) * (S - f)) / 24.0f * (float)rh_);
        post_.set("uProjZ", glm::vec2(s.proj[2][2], s.proj[3][2]));
        glActiveTexture(GL_TEXTURE0);
    }
    post_.set("uAutoExposure", gs_.autoExposure ? 1 : 0);
    post_.set("uExposureEV", gs_.exposure);
    post_.set("uBloomOn", gs_.bloom ? 1 : 0);
    post_.set("uBloomStrength", 0.045f * gs_.bloomIntensity);
    post_.set("uChromatic", gs_.chromaticAberration);
    post_.set("uContrast", gs_.contrast);
    post_.set("uSaturation", gs_.saturation);
    post_.set("uTemperature", gs_.temperature);
    post_.set("uVignette", gs_.vignette);
    post_.set("uGrain", gs_.filmGrain);
    post_.set("uTime", s.time);
    fullscreen();

    g_prof.mark("post");
    // --- 9) FXAA + escala para a janela, depois o HUD
    const bool fsr = gs_.fsr > 0 && (rw_ < w_ || rh_ < h_);
    if (fsr && (fsrW_ != w_ || fsrH_ != h_ || fsrRW_ != rw_ || fsrRH_ != rh_)) {
        if (fsrInFbo_) {
            GLuint f[] = {fsrInFbo_, fsrUpFbo_}, t[] = {fsrInTex_, fsrUpTex_};
            glDeleteFramebuffers(2, f);
            glDeleteTextures(2, t);
        }
        fsrInTex_ = makeTex(GL_RGBA8, rw_, rh_, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR);
        fsrInFbo_ = makeFbo(fsrInTex_);
        fsrUpTex_ = makeTex(GL_RGBA8, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST);
        fsrUpFbo_ = makeFbo(fsrUpTex_);
        fsrW_ = w_; fsrH_ = h_; fsrRW_ = rw_; fsrRH_ = rh_;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fsr ? fsrInFbo_ : targetFbo);
    glViewport(0, 0, fsr ? rw_ : w_, fsr ? rh_ : h_);
    fxaa_.use();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, ldrTex_);
    fxaa_.set("uSrc", 0);
    fxaa_.set("uFxaa", gs_.fxaa ? 1 : 0);
    fullscreen();
    if (fsr) { // AMD FSR 1: EASU aumenta para a tela, RCAS devolve a nitidez
        glBindFramebuffer(GL_FRAMEBUFFER, fsrUpFbo_);
        glViewport(0, 0, w_, h_);
        easu_.use();
        glBindTexture(GL_TEXTURE_2D, fsrInTex_);
        easu_.set("uSrc", 0);
        fullscreen();
        glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
        rcas_.use();
        glBindTexture(GL_TEXTURE_2D, fsrUpTex_);
        rcas_.set("uSrc", 0);
        rcas_.set("uSharp", gs_.fsrSharpness);
        fullscreen();
    }
    if (!s.outlines.empty()) drawOutlines(s, targetFbo);
    drawHud(s);
    glEnable(GL_DEPTH_TEST);
    g_prof.mark("pos+fxaa");
    g_prof.endFrame();
}

// Sombra das luzes do editor: para as até 4 luzes mais perto da câmera (que fazem sombra), um cubo com
// a distância até a luz, desenhando só quem se mexe (personagem, soldados, armas, tecidos): leve o
// bastante para a placa integrada, e o personagem projeta a sombra dele em tudo que a luz ilumina.
void Renderer::renderLightShadows(const RenderScene& s) {
    lsLights_.clear();
    std::vector<const RenderScene::Light*> cand;
    for (const RenderScene::Light& l : s.lights)
        if (l.shadow && (l.type == 0 || l.type == 1 || l.type == 4) && glm::length(l.pos - s.camPos) < l.range + 30.0f)
            cand.push_back(&l);
    std::sort(cand.begin(), cand.end(), [&](auto* a, auto* b) { return glm::length(a->pos - s.camPos) < glm::length(b->pos - s.camPos); });
    if ((int)cand.size() > kLightShadows) cand.resize(kLightShadows);
    if (cand.empty() || !s.character) return;
    static const glm::vec3 kDir[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const glm::vec3 kUp[6] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
    glBindFramebuffer(GL_FRAMEBUFFER, lsFbo_);
    glViewport(0, 0, kLightShadowRes, kLightShadowRes);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    for (size_t k = 0; k < cand.size(); ++k) {
        const RenderScene::Light& l = *cand[k];
        lsLights_.push_back(&l);
        const glm::mat4 proj = glm::perspective(glm::radians(90.0f), 1.0f, 0.05f, std::max(1.0f, l.range));
        // 1) cenário parado (objetos e blocos): só refaz quando a luz ou o cenário mudam
        size_t key = s.props.size() * 7919u + (s.world ? s.world->boxes.size() : 0) * 104729u;
        auto mixf = [&](float v) { key = key * 31u + std::hash<float>()(v); };
        mixf(l.pos.x); mixf(l.pos.y); mixf(l.pos.z); mixf(l.range);
        for (const RenderScene::Prop& p : s.props) { // posição e tamanho arredondados (ventilador girando não refaz)
            mixf(std::round(p.model[3][0] * 20.f)); mixf(std::round(p.model[3][1] * 20.f)); mixf(std::round(p.model[3][2] * 20.f));
            mixf(std::round(glm::length(glm::vec3(p.model[0])) * 20.f));
        }
        if (s.world) for (const Box& b : s.world->boxes) { mixf(b.min.x); mixf(b.min.y); mixf(b.max.z); mixf(b.hidden ? 1.f : 0.f); }
        if (key != lsStaticKey_[k]) {
            lsStaticKey_[k] = key;
            for (int f = 0; f < 6; ++f) {
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, lsStatic_[k], 0);
                glClearColor(1e9f, 1e9f, 1e9f, 1e9f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                const glm::mat4 vp = proj * glm::lookAt(l.pos, l.pos + kDir[f], kUp[f]);
                cullVP_ = vp;
                dist_.use();
                dist_.set("uLightPos", l.pos);
                dist_.set("uViewProj", vp);
                dist_.set("uHideMask", 0);
                for (const RenderScene::Prop& p : s.props) {
                    if (!p.mesh || p.mesh->grass) continue;
                    const glm::vec3 lo = glm::vec3(p.model * glm::vec4(p.mesh->boundsMin, 1.0f)), hi = glm::vec3(p.model * glm::vec4(p.mesh->boundsMax, 1.0f));
                    if (glm::length((lo + hi) * 0.5f - l.pos) > l.range + glm::length(hi - lo) * 0.5f) continue;
                    drawSkinned(dist_, *p.mesh, p.model, identityBones_, false);
                }
                if (s.world) {
                    distStatic_.use();
                    distStatic_.set("uViewProj", vp);
                    distStatic_.set("uLightPos", l.pos);
                    for (const Box& b : s.world->boxes) {
                        if (b.hidden) continue;
                        if (glm::length(glm::clamp(l.pos, b.min, b.max) - l.pos) > l.range) continue;
                        distStatic_.set("uModel", glm::translate(glm::mat4(1.0f), (b.min + b.max) * 0.5f) * glm::scale(glm::mat4(1.0f), b.max - b.min));
                        cube_.draw();
                    }
                }
            }
        }
        // 2) a cada quadro: copia o cenário e soma só o que se mexe (menor distância vence)
        dist_.use();
        dist_.set("uLightPos", l.pos);
        for (int f = 0; f < 6; ++f) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, lsCube_[k], 0);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, lsReadFbo_);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, lsStatic_[k], 0);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glBlitFramebuffer(0, 0, kLightShadowRes, kLightShadowRes, 0, 0, kLightShadowRes, kLightShadowRes, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, lsFbo_);
            glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_BLEND);
            glBlendEquation(GL_MIN);
            const glm::mat4 vp = proj * glm::lookAt(l.pos, l.pos + kDir[f], kUp[f]);
            dist_.set("uViewProj", vp);
            cullVP_ = vp;
            dist_.set("uHideMask", s.characterHide);
            drawSkinned(dist_, *s.character, s.characterModel, s.bones, false);
            dist_.set("uHideMask", 0);
            for (const RenderScene::Actor& a : s.actors) {
                if (a.hide) dist_.set("uHideMask", a.hide);
                drawSkinned(dist_, *a.mesh, a.model, a.bones, false);
                if (a.hide) dist_.set("uHideMask", 0);
            }
            for (const RenderScene::Prop& g : s.guns) drawSkinned(dist_, *g.mesh, g.model, identityBones_, false);
            for (const Cloth* cl : s.cloths) {
                dist_.set("uModel", glm::mat4(1.0f));
                dist_.setMat4Array("uBones", identityBones_, BONE_COUNT);
                cl->draw();
            }
            glBlendEquation(GL_FUNC_ADD);
            glDisable(GL_BLEND);
        }
    }
    glClearColor(0, 0, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Fotografa o modelo (só cor, recortada) de 4 lados em volta (0°, 45°, 90°, 135°), num atlas 2x2 de
// 512 px por foto, com câmera ortográfica justa na caixa do modelo. aspect = largura/altura da foto.
GLuint Renderer::bakeImpostor(const CharacterModel& m, float& aspect, float& height) {
    const int S = 512, W = 2 * S;
    GLuint tex, fbo, depth;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, W, W, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, W);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    // fundo transparente com o verde médio das folhas (os mipmaps não clareiam a borda)
    glClearColor(0.10f, 0.14f, 0.05f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    const glm::vec3 lo = m.boundsMin, hi = m.boundsMax, c = (lo + hi) * 0.5f;
    const float rx = std::max(hi.x - lo.x, hi.z - lo.z) * 0.5f * 1.05f, ry = (hi.y - lo.y) * 0.5f * 1.02f;
    aspect = rx / ry;
    height = hi.y - lo.y;
    impostor_.use();
    impostor_.set("uModel", glm::mat4(1.0f));
    impostor_.setMat4Array("uBones", identityBones_, BONE_COUNT);
    impostor_.set("uBaseTex", 0);
    impostor_.set("uHeightRange", glm::vec2(lo.y, hi.y));
    for (int k = 0; k < 4; ++k) {
        glViewport((k % 2) * S, (k / 2) * S, S, S);
        const float a = k * 0.7853982f;
        const glm::vec3 dir(std::sin(a), 0.0f, std::cos(a));
        const glm::mat4 view = glm::lookAt(c + dir * (rx * 4.0f + 10.0f), c, glm::vec3(0, 1, 0));
        const glm::mat4 proj = glm::ortho(-rx, rx, -ry, ry, 0.1f, rx * 8.0f + 30.0f);
        impostor_.set("uViewProj", proj * view);
        for (size_t i = 0; i < m.parts.size(); ++i) {
            const CharacterModel::Material& mat = m.materials[m.parts[i].material];
            impostor_.set("uAlphaCut", mat.alphaCut ? 1 : 0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, mat.texBase);
            m.drawPart(i);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &depth);
    glClearColor(0, 0, 0, 0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    std::printf("[fundo] impostor da árvore: %.1f m de altura\n", height);
    if (const char* dump = getenv("GA_IMPOSTOR_PNG")) { // depuração: salva o atlas
        std::vector<unsigned char> px((size_t)W * W * 4);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        stbi_write_png(dump, W, W, 4, px.data(), W * 4);
    }
    return tex;
}

// Impostor octaédrico: fotografa o modelo de kOctoN x kOctoN direções da meia esfera de cima
// (câmera ortográfica na esfera do modelo), guardando cor e normal+profundidade num atlas cada.
void Renderer::bakeOcto(const CharacterModel& m, Octo& o) {
    const int S = kOctoRes, N = kOctoN, W = S * N;
    const glm::vec3 lo = m.boundsMin, hi = m.boundsMax;
    o.center = (lo + hi) * 0.5f;
    o.radius = glm::length(hi - lo) * 0.5f;
    const float R = o.radius;
    auto mk = [&](GLenum fmt) {
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, fmt, W, W, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        return t;
    };
    o.albedo = mk(GL_SRGB8_ALPHA8);
    o.normal = mk(GL_RGBA8);
    GLuint fbo, depth;
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, W);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, o.albedo, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, o.normal, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, bufs);
    const GLboolean srgbWas = glIsEnabled(GL_FRAMEBUFFER_SRGB);
    glEnable(GL_FRAMEBUFFER_SRGB);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    octoBake_.use();
    octoBake_.set("uModel", glm::mat4(1.0f));
    octoBake_.setMat4Array("uBones", identityBones_, BONE_COUNT);
    identityLoaded_.erase(&octoBake_);
    octoBake_.set("uBaseTex", 0);
    octoBake_.set("uNormalTex", 1);
    octoBake_.set("uCenter", o.center);
    octoBake_.set("uRadius", R);
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const glm::vec2 a = glm::vec2(i, j) / float(N - 1) * 2.0f - 1.0f;
            glm::vec3 D((a.x + a.y) * 0.5f, 0.0f, (a.y - a.x) * 0.5f);
            D.y = 1.0f - std::fabs(D.x) - std::fabs(D.z);
            D = glm::normalize(D);
            const glm::vec3 up = std::fabs(D.y) > 0.999f ? glm::vec3(0, 0, -1) : glm::vec3(0, 1, 0);
            glViewport(i * S, j * S, S, S);
            const glm::mat4 view = glm::lookAt(o.center + D * R * 3.0f, o.center, up);
            const glm::mat4 proj = glm::ortho(-R, R, -R, R, 0.01f, R * 6.0f);
            octoBake_.set("uViewProj", proj * view);
            octoBake_.set("uDir", D);
            for (size_t k = 0; k < m.parts.size(); ++k) {
                const CharacterModel::Material& mat = m.materials[m.parts[k].material];
                octoBake_.set("uAlphaCut", mat.alphaCut ? 1 : 0);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, mat.texNormal);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, mat.texBase);
                m.drawPart(k);
            }
        }
    if (!srgbWas) glDisable(GL_FRAMEBUFFER_SRGB);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &depth);

    // borda: espalha a cor/normal das folhas para os pixels vazios em volta (os mipmaps não
    // escurecem nem clareiam o contorno); o alpha continua zero ali
    std::vector<unsigned char> ca((size_t)W * W * 4), cn((size_t)W * W * 4);
    glBindTexture(GL_TEXTURE_2D, o.albedo);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, ca.data());
    glBindTexture(GL_TEXTURE_2D, o.normal);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, cn.data());
    std::vector<unsigned char> filled((size_t)W * W);
    for (size_t i = 0; i < filled.size(); ++i) filled[i] = ca[i * 4 + 3] > 0;
    for (int it = 0; it < 8; ++it) {
        std::vector<unsigned char> next = filled;
        for (int y = 0; y < W; ++y)
            for (int x = 0; x < W; ++x) {
                const size_t i = (size_t)y * W + x;
                if (filled[i]) continue;
                int acc[8] = {0}, n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if ((dx | dy) == 0 || xx < 0 || yy < 0 || xx >= W || yy >= W) continue;
                        const size_t k = (size_t)yy * W + xx;
                        if (!filled[k]) continue;
                        for (int c = 0; c < 3; ++c) { acc[c] += ca[k * 4 + c]; acc[4 + c] += cn[k * 4 + c]; }
                        acc[7] += cn[k * 4 + 3];
                        ++n;
                    }
                if (!n) continue;
                for (int c = 0; c < 3; ++c) { ca[i * 4 + c] = acc[c] / n; cn[i * 4 + c] = acc[4 + c] / n; }
                cn[i * 4 + 3] = acc[7] / n;
                next[i] = 1;
            }
        filled.swap(next);
    }
    auto up = [&](GLuint t, GLenum fmt, const std::vector<unsigned char>& px) {
        glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, fmt, W, W, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 4); // não mistura fotos vizinhas
    };
    up(o.albedo, GL_SRGB8_ALPHA8, ca);
    up(o.normal, GL_RGBA8, cn);
    std::printf("[arvore] impostor octaedrico: %dx%d fotos, raio %.1f m\n", N, N, R);
    if (const char* dump = getenv("GA_OCTO_PNG")) {
        stbi_write_png((std::string(dump) + "_cor.png").c_str(), W, W, 4, ca.data(), W * 4);
        stbi_write_png((std::string(dump) + "_normal.png").c_str(), W, W, 4, cn.data(), W * 4);
    }
}

// Contorno de seleção do editor: desenha os modelos escolhidos numa máscara e pinta só a borda dela
void Renderer::drawOutlines(const RenderScene& s, GLuint targetFbo) {
    static int ow = 0, oh = 0;
    if (!olFbo_ || ow != w_ || oh != h_) {
        if (olFbo_) { glDeleteFramebuffers(1, &olFbo_); glDeleteTextures(1, &olTex_); glDeleteTextures(1, &olDepth_); }
        olTex_ = makeTex(GL_RGBA8, w_, h_, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST);
        olDepth_ = makeTex(GL_DEPTH_COMPONENT24, w_, h_, GL_DEPTH_COMPONENT, GL_FLOAT, GL_NEAREST);
        olFbo_ = makeFbo(olTex_, olDepth_);
        ow = w_; oh = h_;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, olFbo_);
    glViewport(0, 0, w_, h_);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    outlineMask_.use();
    const glm::mat4 vp = s.proj * s.view;
    outlineMask_.set("uViewProj", vp);
    outlineMask_.set("uAlphaCut", 0);
    outlineMask_.set("uBendCount", 0);
    const glm::mat4 savedCull = cullVP_;
    cullVP_ = vp;
    for (const RenderScene::Outline& o : s.outlines) {
        if (!o.mesh) continue;
        outlineMask_.set("uHideMask", o.hide);
        outlineMask_.set("uColor", o.color);
        drawSkinned(outlineMask_, *o.mesh, o.model, o.bones ? o.bones : identityBones_, false);
    }
    cullVP_ = savedCull;
    glBindFramebuffer(GL_FRAMEBUFFER, targetFbo);
    glViewport(0, 0, w_, h_);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    outline_.use();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, olTex_);
    outline_.set("uMask", 0);
    fullscreen();
    glDisable(GL_BLEND);
}
