#include "coat.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

namespace {
const Skeleton* g_sk = nullptr;
int boneByName(const std::string& n) {
    for (int b = 0; b < BONE_COUNT; ++b)
        if (g_sk->name[b] && n == g_sk->name[b]) return b;
    return HIPS;
}

// Cintura do casaco (pose do arquivo): elipse um pouco abaixo da barra do tronco, com a abertura da frente.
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

bool Coat::load(const std::string& root, const Skeleton& sk) {
    g_sk = &sk;
    CharacterModel::LoadOptions opt;
    opt.groundAtZero = false;
    opt.maxTextureSize = 1024;
    opt.boneMap = boneByName;
    if (!mesh_.load(root + "/assets/casaco/casaco.glb", nullptr, opt)) return false;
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
    tails_.build(pl, root);
    ok_ = true;
    return true;
}

void Coat::update(const Skeleton& sk, const glm::mat4& model, const glm::mat4* skin, const World& w, const Wind& wind,
                  float dt, float t) {
    if (!ok_ || !skin) return;
    auto P = [&](int b, const glm::vec3& bindPt) { return glm::vec3(model * skin[b] * glm::vec4(bindPt, 1.0f)); };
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

void Coat::addToScene(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin) {
    if (!ok_ || !skin) return;
    sc.actors.push_back({&mesh_, model, skin});
    if (std::find(sc.cloths.begin(), sc.cloths.end(), &tails_) == sc.cloths.end()) sc.cloths.push_back(&tails_);
}
