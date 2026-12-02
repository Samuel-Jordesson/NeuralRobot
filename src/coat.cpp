#include "coat.h"

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace {
const Skeleton* g_sk = nullptr;
int boneByName(const std::string& n) {
    for (int b = 0; b < BONE_COUNT; ++b)
        if (g_sk->name[b] && n == g_sk->name[b]) return b;
    return HIPS;
}

// Cintura do casaco (pose do arquivo): elipse um pouco abaixo da barra do tronco, com a abertura da frente.
// Abas de pano simuladas: desligadas, o casaco do Sketchfab já tem a saia (pesada no quadril e nas coxas).
constexpr bool kTails = false;
constexpr float kGap = 0.42f;        // meio-ângulo da abertura (rad), igual ao do tronco
constexpr float kWaistY = 0.915f;
constexpr float kRx = 0.19f, kRz = 0.155f, kCz = -0.025f;
constexpr float kLength = 0.70f;     // comprimento das abas (até a canela)
float arcLength() {
    float L = 0.0f;
    glm::vec2 prev(0.0f);
    for (int i = 0; i <= 64; ++i) {
        float th = kGap + (2.0f * (float)M_PI - 2.0f * kGap) * i / 64.0f;
        glm::vec2 p(std::sin(th) * kRx, std::cos(th) * kRz);
        if (i) L += glm::length(p - prev);
        prev = p;
    }
    return L;
}
} // namespace

bool Coat::loadSkirt(const std::string& root, const Skeleton& sk) {
    std::ifstream f(root + "/assets/casaco/saia.txt");
    if (!f) return false;
    std::map<int, int> byVert; // vértice do casaco -> partícula
    std::vector<glm::vec3> pos;
    std::vector<float> follow;
    std::vector<int> rv2p;
    std::vector<glm::vec2> uv;
    std::vector<unsigned> idx;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream l(line);
        std::string k;
        if (!(l >> k) || k[0] == '#') continue;
        if (k == "v") {
            glm::vec3 p;
            glm::vec2 t;
            float pin;
            int vi;
            l >> p.x >> p.y >> p.z >> t.x >> t.y >> pin >> vi;
            auto it = byVert.find(vi);
            if (it == byVert.end()) {
                Particle q{p, {0, 0, 0, 0}, {0, 0, 0, 0}};
                std::string bn;
                float w;
                for (int b = 0; b < 4 && (l >> bn >> w); ++b) {
                    q.bone[b] = boneByName(bn);
                    q.w[b] = w;
                }
                it = byVert.emplace(vi, (int)parts_.size()).first;
                parts_.push_back(q);
                pos.push_back(p);
                // perto da cintura segue o corpo; embaixo fica solto (só volta devagar para a forma)
                follow.push_back(pin >= 0.99f ? 1.0f : 0.004f + 0.3f * pin * pin + 0.6f * pin * pin * pin * pin);
            }
            rv2p.push_back(it->second);
            uv.push_back(t);
        } else if (k == "f") {
            unsigned a, b, c;
            l >> a >> b >> c;
            idx.insert(idx.end(), {a, b, c});
        }
    }
    if (parts_.empty()) return false;
    skirt_.buildMesh(pos, follow, rv2p, uv, idx, "assets/casaco/casaco_cor.png", root);
    targets_.resize(parts_.size());
    std::printf("[casaco] saia: %zu particulas, %zu triangulos\n", parts_.size(), idx.size() / 3);
    (void)sk;
    return true;
}

bool Coat::load(const std::string& root, const Skeleton& sk) {
    g_sk = &sk;
    CharacterModel::LoadOptions opt;
    opt.groundAtZero = false;
    opt.maxTextureSize = 1024;
    opt.boneMap = boneByName;
    if (!mesh_.load(root + "/assets/casaco/casaco.glb", nullptr, opt)) return false;
    hatOk_ = hat_.load(root + "/assets/casaco/chapeu.glb", nullptr, opt);
    ClothPlace pl;
    pl.width = arcLength();
    pl.height = kLength;
    pl.stiffness = 0.97f;
    pl.bend = 0.35f;
    pl.mass = 0.8f;
    pl.damping = 0.035f;
    pl.windResponse = 1.6f;
    pl.texture = "assets/casaco/pano.png";
    pl.tile = -1.0f;
    if (kTails) tails_.build(pl, root);
    loadSkirt(root, sk);
    ok_ = true;
    return true;
}

void Coat::update(const Skeleton& sk, const glm::mat4& model, const glm::mat4* skin, const World& w, const Wind& wind,
                  float dt, float t) {
    if (!ok_ || !skin) return;
    auto P = [&](int b, const glm::vec3& bindPt) { return glm::vec3(model * skin[b] * glm::vec4(bindPt, 1.0f)); };
    if (!parts_.empty()) {
        for (size_t k = 0; k < parts_.size(); ++k) {
            const Particle& q = parts_[k];
            glm::mat4 m(0.0f);
            for (int b = 0; b < 4; ++b) m += skin[q.bone[b]] * q.w[b];
            targets_[k] = glm::vec3(model * m * glm::vec4(q.bind, 1.0f));
        }
        glm::vec3 hip = glm::vec3(model[3]);
        bool snap = !skirtPlaced_ || glm::length(hip - lastHip_) > 1.0f;
        skirtPlaced_ = true;
        lastHip_ = hip;
        skirt_.setTargets(targets_, snap);
        skirt_.capsules.clear();
        auto seg = [&](int b, float r) { skirt_.capsules.push_back({P(b, sk.bindJoint[b]), P(b, sk.bindTail[b]), r}); };
        seg(THIGH_L, 0.105f);
        seg(THIGH_R, 0.105f);
        seg(SHIN_L, 0.08f);
        seg(SHIN_R, 0.08f);
        skirt_.capsules.push_back({P(HIPS, {0.0f, 0.80f, -0.02f}), P(HIPS, {0.0f, 0.90f, -0.02f}), 0.12f});
        Wind air = wind;
        air.on = false;
        skirt_.step(dt, w, {}, {}, air, t);
        skirt_.upload();
    }
    if (!kTails) return;
    // fileira de cima: a volta da cintura, da borda esquerda da abertura por trás até a direita.
    // Os lados seguem um pouco as coxas para a barra acompanhar o passo.
    const int n = tails_.columns();
    std::vector<glm::vec3> top(n);
    for (int i = 0; i < n; ++i) {
        float th = kGap + (2.0f * (float)M_PI - 2.0f * kGap) * i / (n - 1);
        glm::vec3 p(std::sin(th) * kRx, kWaistY, std::cos(th) * kRz + kCz);
        top[i] = P(HIPS, p);
    }
    glm::vec3 c = top[n / 2];
    bool snap = !placed_ || glm::length(c - lastTop_) > 1.0f;
    lastTop_ = c;
    placed_ = true;
    tails_.attach(top, snap);
    // pernas e quadril
    tails_.capsules.clear();
    auto seg = [&](int b, float r) { tails_.capsules.push_back({P(b, sk.bindJoint[b]), P(b, sk.bindTail[b]), r}); };
    seg(THIGH_L, 0.10f);
    seg(THIGH_R, 0.10f);
    seg(SHIN_L, 0.075f);
    seg(SHIN_R, 0.075f);
    tails_.capsules.push_back({P(HIPS, {0.0f, 0.80f, -0.02f}), P(HIPS, {0.0f, 1.0f, -0.02f}), 0.15f});
    Wind air = wind;
    air.on = true; // resistência do ar mesmo sem vento
    if (!wind.on) air.strength = 0.0f;
    tails_.step(dt, w, {}, {}, air, t);
    tails_.upload();
}

int Coat::coveredBones() {
    int m = 0;
    for (int b : {CLAV_L, UARM_L, FARM_L, CLAV_R, UARM_R, FARM_R}) m |= 1 << b;
    return m;
}

void Coat::addCoat(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin, int& hide) {
    if (!ok_ || !skin) return;
    sc.actors.push_back({&mesh_, model, skin});
    // braços inteiros ficam dentro das mangas: as peças do boneco ali não são desenhadas (não vazam no tecido)
    hide |= coveredBones();
    if (skirt_.particles() && std::find(sc.cloths.begin(), sc.cloths.end(), &skirt_) == sc.cloths.end())
        sc.cloths.push_back(&skirt_);
    if (kTails && std::find(sc.cloths.begin(), sc.cloths.end(), &tails_) == sc.cloths.end()) sc.cloths.push_back(&tails_);
}

void Coat::addHat(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin) {
    if (hatOk_ && skin) sc.actors.push_back({&hat_, model, skin});
}

void Coat::addToScene(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin) {
    addCoat(sc, model, skin, sc.characterHide);
    addHat(sc, model, skin);
}
