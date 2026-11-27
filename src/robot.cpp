#include "robot.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace {

// Ossos do rig do robô (tools/robo/robo.py) -> nossos ossos.
int robotBone(const std::string& raw) {
    std::string n = raw;
    for (char& c : n) c = (char)std::tolower((unsigned char)c);
    auto has = [&](const char* k) { return n.find(k) != std::string::npos; };
    const bool right = has("right");
    auto side = [&](Bone l, Bone r) { return (int)(right ? r : l); };
    if (has("finger_a")) return side(FING1_L, FING1_R);
    if (has("finger_b")) return side(FING2_L, FING2_R);
    if (has("finger_c")) return side(FING3_L, FING3_R);
    if (has("thumb")) return side(THUMB_L, THUMB_R);
    if (has("hand")) return side(HAND_L, HAND_R);
    if (has("forearm")) return side(FARM_L, FARM_R);
    if (has("upperarm")) return side(UARM_L, UARM_R);
    if (has("clavicle")) return side(CLAV_L, CLAV_R);
    if (has("thigh")) return side(THIGH_L, THIGH_R);
    if (has("calf")) return side(SHIN_L, SHIN_R);
    if (has("foot") || has("toe")) return side(FOOT_L, FOOT_R);
    if (has("head")) return HEAD;
    if (has("neck")) return NECK;
    if (has("spine3")) return CHEST;
    if (has("spine")) return SPINE;
    return HIPS;
}

float wrapAngle(float a) {
    while (a > (float)M_PI) a -= 2.0f * (float)M_PI;
    while (a < -(float)M_PI) a += 2.0f * (float)M_PI;
    return a;
}

float sstep(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// sobe em 'in' segundos, fica, desce nos últimos 'out' segundos de 'dur'
float env(float t, float dur, float in, float out) { return sstep(0.0f, in, t) * (1.0f - sstep(dur - out, dur, t)); }

void rot(Pose& p, int b, const glm::vec3& axis, float a) {
    if (std::fabs(a) > 1e-5f) p.rot[b] = p.rot[b] * glm::angleAxis(a, axis);
}
const glm::vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);

constexpr float kWalk = 1.15f; // m/s, passo pesado
constexpr float kActDur[3] = {3.4f, 2.8f, 3.2f};

} // namespace

bool RobotAssets::load(const std::string& root) {
    std::map<std::string, glm::vec3> joints;
    CharacterModel::LoadOptions opt;
    opt.maxTextureSize = 512;
    opt.boneMap = robotBone;
    opt.joints = &joints;
    if (!model.load(root + "/assets/robo/robo.glb", nullptr, opt)) return false;
    bool ok = true;
    auto J = [&](const char* key) {
        auto it = joints.find(key);
        if (it != joints.end()) return it->second;
        std::fprintf(stderr, "[robo] junta '%s' nao encontrada\n", key);
        ok = false;
        return glm::vec3(0.0f);
    };
    RigJoints r;
    r.pelvis = J("rb_hips");
    r.spine = J("rb_spine");
    r.chest = J("rb_spine3");
    r.neck = J("rb_neck");
    r.head = J("rb_head");
    r.headTop = r.head + glm::vec3(0.0f, 0.33f, 0.02f);
    const char* sn[2] = {"left", "right"};
    for (int s = 0; s < 2; ++s) {
        auto k = [&](const char* part) { return std::string("rb_") + sn[s] + "_" + part; };
        r.clavicle[s] = J(k("clavicle").c_str());
        r.shoulder[s] = J(k("upperarm").c_str());
        r.elbow[s] = J(k("forearm").c_str());
        r.wrist[s] = J(k("hand").c_str());
        r.knuckles[s] = J(k("finger_a").c_str());
        r.hip[s] = J(k("thigh").c_str());
        r.knee[s] = J(k("calf").c_str());
        r.ankle[s] = J(k("foot").c_str());
        r.toe[s] = J(k("toe").c_str());
    }
    if (!ok) return false;
    skeleton = Skeleton::makeFromRig(r);
    loadMixamoClip(root + "/Walking.fbx", skeleton, walk);
    return true;
}

void RobotCrew::init(const RobotAssets* assets, const std::vector<glm::vec4>& places) {
    assets_ = assets;
    robots.clear();
    if (!assets) return;
    for (const glm::vec4& pl : places) {
        auto r = std::make_unique<Robot>(assets->skeleton);
        r->anim.setClips(assets->walk.valid() ? &assets->walk : nullptr, assets->walk.valid() ? &assets->walk : nullptr);
        r->yaw = glm::radians(pl.w);
        r->a = r->pos = glm::vec3(pl);
        r->b = r->a + glm::vec3(std::sin(r->yaw), 0.0f, std::cos(r->yaw)) * 7.0f;
        r->act = (int)robots.size() % 3;
        r->t = 0.0f;
        pose(*r, 0.0f);
        robots.push_back(std::move(r));
    }
}

void RobotCrew::update(float dt) {
    for (auto& rp : robots) {
        Robot& r = *rp;
        if (const char* e = std::getenv("GA_ROBO")) { // depuração: "número tempo rumo" congela o robô nessa pose
            float ft = 0.0f, fy = 0.0f;
            std::sscanf(e, "%d %f %f", &r.act, &ft, &fy);
            r.state = r.act < 0 ? 1 : 2;
            if (r.act < 0) r.act = 0;
            r.t = ft;
            r.yaw = glm::radians(fy);
            r.anim.update({});
            pose(r, dt);
            continue;
        }
        r.t += dt;
        r.clock += dt;
        float want = 0.0f;
        if (r.state == 0) {
            glm::vec3 to = (r.toB ? r.b : r.a) - r.pos;
            to.y = 0.0f;
            float d = glm::length(to);
            float face = std::atan2(to.x, to.z);
            float diff = wrapAngle(face - r.yaw);
            r.yaw += std::clamp(diff, -1.4f * dt, 1.4f * dt);
            if (std::fabs(diff) < 0.5f) want = kWalk * std::clamp(d / 0.8f, 0.0f, 1.0f);
            if (d < 0.25f) { r.state = 1; r.t = 0.0f; }
        } else if (r.state == 1 && r.t > 2.6f) {
            r.state = 2;
            r.t = 0.0f;
        } else if (r.state == 2 && r.t > kActDur[r.act]) {
            r.state = 0;
            r.t = 0.0f;
            r.toB = !r.toB;
            r.act = (r.act + 1) % 3;
        }
        float prevYaw = r.yaw;
        r.speed += (want - r.speed) * (1.0f - std::exp(-5.0f * dt));
        r.pos += glm::vec3(std::sin(r.yaw), 0.0f, std::cos(r.yaw)) * r.speed * dt;
        AnimInput ai;
        ai.dt = dt;
        ai.speed = r.speed;
        ai.turnRate = dt > 0 ? (r.yaw - prevYaw) / dt : 0.0f;
        r.anim.update(ai);
        pose(r, dt);
    }
}

void RobotCrew::pose(Robot& r, float) {
    const Skeleton& sk = assets_->skeleton;
    Pose p = r.anim.pose();
    const float t = r.t, T = r.clock;
    // sempre: corpo pesado meio curvado, respiração e punhos fechados
    rot(p, SPINE, X, 0.10f);
    rot(p, CHEST, X, 0.03f * std::sin(T * 1.7f));
    rot(p, NECK, X, -0.08f);
    if (r.state == 1) { // olha em volta
        float w = env(t, 2.6f, 0.4f, 0.5f);
        float s = std::sin(t * 2.4f);
        rot(p, HEAD, Y, 0.75f * s * w);
        rot(p, CHEST, Y, 0.22f * s * w);
        rot(p, HEAD, X, -0.12f * w);
    } else if (r.state == 2) {
        const float dur = kActDur[r.act];
        if (r.act == 0) { // bate no peito, alternando os punhos
            float w = env(t, dur, 0.45f, 0.5f);
            for (int s = 0; s < 2; ++s) {
                float sx = s == 0 ? 1.0f : -1.0f;
                float hit = 0.5f + 0.5f * std::sin(t * 10.0f + s * (float)M_PI);
                rot(p, s == 0 ? UARM_L : UARM_R, X, (-1.05f - 0.35f * hit) * w);
                rot(p, s == 0 ? UARM_L : UARM_R, Z, -0.25f * sx * w);
                rot(p, s == 0 ? FARM_L : FARM_R, X, (-1.9f + 0.3f * hit) * w);
            }
            rot(p, SPINE, X, -0.28f * w);
            rot(p, CHEST, Y, 0.08f * std::sin(t * 10.0f) * w);
            rot(p, HEAD, X, -0.35f * w);
        } else if (r.act == 1) { // levanta os braços e soca o chão
            float up = sstep(0.0f, 0.9f, t) * (1.0f - sstep(1.0f, 1.18f, t));
            float dn = sstep(1.0f, 1.18f, t) * (1.0f - sstep(dur - 0.75f, dur, t));
            for (int s = 0; s < 2; ++s) {
                rot(p, s == 0 ? UARM_L : UARM_R, X, -2.75f * up - 1.0f * dn);
                rot(p, s == 0 ? UARM_L : UARM_R, Z, (s == 0 ? -0.2f : 0.2f) * (up + dn));
                rot(p, s == 0 ? FARM_L : FARM_R, X, -0.5f * up - 0.15f * dn);
                rot(p, s == 0 ? THIGH_L : THIGH_R, X, -0.75f * dn);
                rot(p, s == 0 ? SHIN_L : SHIN_R, X, 1.3f * dn);
                rot(p, s == 0 ? FOOT_L : FOOT_R, X, -0.55f * dn);
            }
            rot(p, SPINE, X, -0.3f * up + 0.6f * dn);
            rot(p, CHEST, X, 0.2f * dn);
            rot(p, HEAD, X, -0.3f * up - 0.45f * dn);
            p.rootOffset.y -= 0.32f * dn;
            p.rootOffset.y += 0.03f * up;
        } else { // mostra os braços (duplo bíceps)
            float w = env(t, dur, 0.55f, 0.55f);
            float pump = 0.08f * std::sin(t * 7.0f) * sstep(0.6f, 1.0f, t);
            for (int s = 0; s < 2; ++s) {
                float sx = s == 0 ? 1.0f : -1.0f;
                rot(p, s == 0 ? UARM_L : UARM_R, Z, (1.3f + pump) * sx * w);
                rot(p, s == 0 ? UARM_L : UARM_R, X, -0.15f * w);
                rot(p, s == 0 ? FARM_L : FARM_R, Z, (1.75f - pump) * sx * w);
            }
            rot(p, SPINE, X, -0.18f * w);
            rot(p, HEAD, Y, 0.5f * std::sin(t * 1.6f) * sstep(0.8f, 1.4f, t) * w);
            p.rootOffset.y -= 0.06f * w;
        }
    }
    for (int s = 0; s < 2; ++s) setFingerCurl(sk, p, s, 1.0f, 1.0f);
    r.model = glm::translate(glm::mat4(1.0f), r.pos) * glm::rotate(glm::mat4(1.0f), r.yaw, glm::vec3(0, 1, 0));
    computeGlobals(sk, p, r.globals);
    computeSkinMatrices(sk, r.globals, r.skin);
}

void RobotCrew::addToScene(RenderScene& sc) const {
    if (!assets_) return;
    for (auto& r : robots) sc.actors.push_back({&assets_->model, r->model, r->skin});
}
