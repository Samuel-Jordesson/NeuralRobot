#include "anim_editor.h"

#include "aim_ik.h"
#include "foot_ik.h"
#include "guns.h"
#include "mocap_video.h"
#include "gl_util.h"

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

glm::quat rotOf(const glm::mat4& m) { return glm::normalize(glm::quat_cast(glm::mat3(m))); }
float ease(float f) { return f * f * (3.0f - 2.0f * f); } // entra e sai devagar entre as chaves

// Chaves vizinhas de t numa lista ordenada: índices (i, j) e fração entre elas.
template <class K> bool around(const std::vector<K>& ks, float t, size_t& i, size_t& j, float& f, bool linear = false) {
    if (ks.empty()) return false;
    if (t <= ks.front().t) { i = j = 0; f = 0.0f; return true; }
    if (t >= ks.back().t) { i = j = ks.size() - 1; f = 0.0f; return true; }
    for (j = 1; j < ks.size() && ks[j].t < t; ++j) {}
    i = j - 1;
    f = (t - ks[i].t) / std::max(1e-4f, ks[j].t - ks[i].t);
    if (!linear) f = ease(f);
    return true;
}

template <class K, class V> void upsert(std::vector<K>& ks, float t, const V& make) {
    for (K& k : ks)
        if (std::fabs(k.t - t) < 1e-3f) { k = make(t); return; }
    ks.push_back(make(t));
    std::sort(ks.begin(), ks.end(), [](const K& a, const K& b) { return a.t < b.t; });
}

const ImU32 kAccent = IM_COL32(240, 160, 40, 255);

} // namespace

// ---------------------------------------------------------------- clipe
Pose AnimClip::sample(float t) const {
    Pose p;
    for (int b = 0; b < BONE_COUNT; ++b) {
        size_t i, j;
        float f;
        if (around(bones[b], t, i, j, f, linear)) p.rot[b] = glm::normalize(glm::slerp(bones[b][i].q, bones[b][j].q, f));
    }
    size_t i, j;
    float f;
    if (around(root, t, i, j, f, linear)) p.rootOffset = glm::mix(root[i].p, root[j].p, f);
    return p;
}

bool AnimClip::hasAnyKey() const {
    for (int b = 0; b < BONE_COUNT; ++b)
        if (!bones[b].empty()) return true;
    return !root.empty();
}

bool AnimClip::save(const std::string& path) const {
    std::ofstream o(path);
    if (!o) return false;
    o << "# animacao do editor (GA)\n";
    o << "len " << length << "\nloop " << (loop ? 1 : 0) << "\nprop " << prop << "\nlinear " << (linear ? 1 : 0) << "\n";
    for (int b = 0; b < BONE_COUNT; ++b)
        for (const BoneKey& k : bones[b]) o << "key " << b << " " << k.t << " " << k.q.x << " " << k.q.y << " " << k.q.z << " " << k.q.w << "\n";
    for (const CamKey& k : camKeys)
        o << "cam " << k.t << " " << k.p.x << " " << k.p.y << " " << k.p.z << " " << k.q.x << " " << k.q.y << " " << k.q.z << " "
          << k.q.w << " " << k.focal << " " << k.focus << "\n";
    for (const DevKey& k : device) o << "dev " << k.t << " " << k.ori.x << " " << k.ori.y << " " << k.ori.z << "\n";
    for (const RootKey& k : root) o << "root " << k.t << " " << k.p.x << " " << k.p.y << " " << k.p.z << "\n";
    for (const PropKey& k : propKeys)
        o << "pkey " << k.t << " " << (k.hand ? 1 : 0) << " " << k.p.x << " " << k.p.y << " " << k.p.z << " " << k.q.x << " " << k.q.y
          << " " << k.q.z << " " << k.q.w << "\n";
    return (bool)o;
}

bool AnimClip::load(const std::string& path) {
    std::ifstream in(path);
    if (!in) return false;
    *this = AnimClip();
    name = std::filesystem::path(path).stem().string();
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string k;
        if (!(l >> k) || k[0] == '#') continue;
        if (k == "len") l >> length;
        else if (k == "loop") { int v; l >> v; loop = v != 0; }
        else if (k == "prop") l >> prop;
        else if (k == "linear") { int v; l >> v; linear = v != 0; }
        else if (k == "cam") {
            CamKey c;
            l >> c.t >> c.p.x >> c.p.y >> c.p.z >> c.q.x >> c.q.y >> c.q.z >> c.q.w >> c.focal >> c.focus;
            camKeys.push_back(c);
        } else if (k == "dev") { DevKey d; l >> d.t >> d.ori.x >> d.ori.y >> d.ori.z; device.push_back(d); }
        else if (k == "key") {
            int b;
            BoneKey bk;
            l >> b >> bk.t >> bk.q.x >> bk.q.y >> bk.q.z >> bk.q.w;
            if (b >= 0 && b < BONE_COUNT) bones[b].push_back(bk);
        } else if (k == "root") {
            RootKey rk;
            l >> rk.t >> rk.p.x >> rk.p.y >> rk.p.z;
            root.push_back(rk);
        } else if (k == "pkey") {
            PropKey pk;
            int h;
            l >> pk.t >> h >> pk.p.x >> pk.p.y >> pk.p.z >> pk.q.x >> pk.q.y >> pk.q.z >> pk.q.w;
            pk.hand = h != 0;
            propKeys.push_back(pk);
        }
    }
    auto byT = [](const auto& a, const auto& b) { return a.t < b.t; };
    for (auto& v : bones) std::sort(v.begin(), v.end(), byT);
    std::sort(root.begin(), root.end(), byT);
    std::sort(propKeys.begin(), propKeys.end(), byT);
    std::sort(camKeys.begin(), camKeys.end(), byT);
    return true;
}

// ---------------------------------------------------------------- editor
void AnimEditor::begin(const std::string& root, const glm::vec3& stagePos, float stageYaw) {
    if (const char* r = std::getenv("GA_RIG")) { // depuração: "tipo modo" (0 osso, 1 IK mão dir, 2 COG)
        int k = 0, m = 1;
        std::sscanf(r, "%d %d", &k, &m);
        selKind_ = k; ik_ = 1; gizmoMode_ = m; if (k == 0) selBone_ = FARM_L;
    }
    active_ = true;
    root_ = root;
    layout_.init(root + "/editor_animacao.ini", 0.18f, 0.22f, 0.28f);
    stagePos_ = stagePos;
    stageYaw_ = stageYaw;
    playing_ = false;
    poseEdited_ = false;
    std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", clip_.name.c_str());
    scanLibrary();
    status_ = "Clique num osso (bolinha) e arraste para girar. Shift + arrastar o quadril move o corpo.";
    if (std::getenv("GA_MOCAP")) serverOk_ = serverTried_ = mocap_.startServer(root_); // depuração: já escuta a câmera
}

glm::mat4 AnimEditor::stageMatrix() const {
    return glm::translate(glm::mat4(1.0f), stagePos_) * glm::rotate(glm::mat4(1.0f), stageYaw_, glm::vec3(0, 1, 0));
}

AnimEditor::Rect AnimEditor::viewRect() const {
    return {layout_.l * winW_, 56.0f, winW_ * (1.0f - layout_.r), winH_ * (1.0f - layout_.b)};
}

bool AnimEditor::project(const glm::vec3& p, float& sx, float& sy) const {
    glm::vec4 c = proj_ * view_ * glm::vec4(p, 1.0f);
    if (c.w < 0.05f) return false;
    sx = (c.x / c.w * 0.5f + 0.5f) * winW_;
    sy = (0.5f - c.y / c.w * 0.5f) * winH_;
    return true;
}

void AnimEditor::scanLibrary() {
    namespace fs = std::filesystem;
    library_.clear();
    std::error_code ec;
    fs::create_directories(fs::path(root_) / "anims", ec);
    for (auto& e : fs::directory_iterator(fs::path(root_) / "anims", ec))
        if (e.path().extension() == ".anim") library_.push_back(e.path().stem().string());
    std::sort(library_.begin(), library_.end());
}

void AnimEditor::setBoneKey(int b, float t, const glm::quat& q) {
    upsert(clip_.bones[b], t, [&](float tt) { return AnimClip::BoneKey{tt, q}; });
    dirty_ = true;
}

void AnimEditor::setRootKey(float t, const glm::vec3& p) {
    upsert(clip_.root, t, [&](float tt) { return AnimClip::RootKey{tt, p}; });
    dirty_ = true;
}

// Deslocamento pelos pés: o pé que está apoiado (o mais baixo, perto do chão) não escorrega no
// mundo, então o corpo anda o contrário do que esse pé andou em relação a ele.
void AnimEditor::setInPlace(bool on) {
    if (!sk_) return;
    const Skeleton& sk = *sk_;
    if (on) {
        for (auto& k : clip_.root) { k.p.x = 0.0f; k.p.z = 0.0f; }
        inPlace_ = true;
        dirty_ = true;
        status_ = "In place: a animação fica parada no lugar";
        return;
    }
    // Animação de vídeo: usa o esqueleto verde (o que a IA viu na imagem). O quadril parado na imagem
    // = personagem parado; andou para o lado na imagem = anda para o lado; ficou maior = chegou perto.
    if (root2D(sk)) return;
    const float fps = 30.0f;
    const int n = std::max(2, (int)std::ceil(clip_.length * fps) + 1);
    std::vector<float> ts(n), ys(n), low[2];
    std::vector<glm::vec2> foot[2];
    for (int s = 0; s < 2; ++s) { low[s].resize(n); foot[s].resize(n); }
    for (int i = 0; i < n; ++i) {
        ts[i] = std::min(clip_.length, i / fps);
        Pose p = clip_.sample(ts[i]);
        ys[i] = p.rootOffset.y;
        p.rootOffset = glm::vec3(0.0f, p.rootOffset.y, 0.0f);
        glm::mat4 G[BONE_COUNT];
        computeGlobals(sk, p, G);
        for (int s = 0; s < 2; ++s) {
            const int fb = s == 0 ? FOOT_L : FOOT_R;
            glm::vec3 a = glm::vec3(G[fb][3]), tip = glm::vec3(G[fb] * glm::vec4(sk.tail[fb] - sk.joint[fb], 1.0f));
            low[s][i] = std::min(a.y, tip.y) + p.rootOffset.y;
            foot[s][i] = glm::vec2((a.x + tip.x) * 0.5f, (a.z + tip.z) * 0.5f);
        }
    }
    float ground = 1e9f;
    for (int i = 0; i < n; ++i) ground = std::min({ground, low[0][i], low[1][i]});
    std::vector<glm::vec2> R(n, glm::vec2(0.0f));
    float travelled = 0.0f;
    for (int i = 1; i < n; ++i) {
        // peso de apoio: o pé mais baixo leva; os dois no chão dividem; no ar (pulo) segue a velocidade de antes
        float hl = low[0][i] - ground, hr = low[1][i] - ground;
        float wl = glm::clamp(0.5f + (hr - hl) / 0.04f, 0.0f, 1.0f);
        float onGround = glm::clamp(1.0f - (std::min(hl, hr) - 0.06f) / 0.06f, 0.0f, 1.0f);
        glm::vec2 dl = foot[0][i] - foot[0][i - 1], dr = foot[1][i] - foot[1][i - 1];
        glm::vec2 d = -(dl * wl + dr * (1.0f - wl));
        glm::vec2 prev = i >= 2 ? R[i - 1] - R[i - 2] : glm::vec2(0.0f);
        d = d * onGround + prev * (1.0f - onGround);
        R[i] = R[i - 1] + d;
        travelled += glm::length(d);
    }
    // suaviza um pouco (tira o tremido da detecção)
    std::vector<glm::vec2> S = R;
    for (int i = 1; i + 1 < n; ++i) S[i] = (R[i - 1] + R[i] * 2.0f + R[i + 1]) * 0.25f;
    clip_.root.clear();
    for (int i = 0; i < n; ++i) clip_.root.push_back({ts[i], glm::vec3(S[i].x, ys[i], S[i].y)});
    inPlace_ = false;
    dirty_ = true;
    char buf[160];
    std::snprintf(buf, sizeof buf, "Deslocamento pelos pés: %.2f m para a frente, %.2f m para o lado (andou %.2f m no total)",
                  S.back().y, S.back().x, travelled);
    status_ = buf;
}

bool AnimEditor::root2D(const Skeleton& sk) {
    std::vector<std::vector<glm::vec3>> ov;
    float ovFps = 0.0f;
    {
        std::ifstream in(root_ + "/anims/video/" + clip_.name + ".txt.2d");
        int n = 0;
        if (!(in >> ovFps >> n) || ovFps <= 0.0f) return false;
        std::string rest;
        std::getline(in, rest);
        for (int i = 0; i < n; ++i) {
            std::vector<glm::vec3> P(33);
            for (auto& q : P) in >> q.x >> q.y >> q.z;
            if (!in) break;
            ov.push_back(std::move(P));
        }
    }
    const int N = (int)ov.size();
    if (N < 4) return false;
    float aspect = 16.0f / 9.0f; // largura / altura do vídeo
    if (float a = vidAspect(); a > 0.0f) aspect = a;
    // tamanho do corpo na imagem (em alturas de quadro): tronco e pernas, o que estiver mais visível
    glm::mat4 G0[BONE_COUNT];
    computeGlobals(sk, Pose(), G0);
    const float torsoM = glm::length(glm::vec3(G0[NECK][3]) - glm::vec3(G0[HIPS][3]));
    const float legM = glm::length(glm::vec3(G0[THIGH_L][3]) - glm::vec3(G0[SHIN_L][3])) +
                       glm::length(glm::vec3(G0[SHIN_L][3]) - glm::vec3(G0[FOOT_L][3]));
    auto img = [&](const glm::vec3& q) { return glm::vec2(q.x * aspect, q.y); }; // unidades = altura do quadro
    std::vector<glm::vec2> hip(N);
    std::vector<float> mPerUnit(N), ok(N);
    for (int i = 0; i < N; ++i) {
        const auto& P = ov[i];
        glm::vec2 h = (img(P[23]) + img(P[24])) * 0.5f, sh = (img(P[11]) + img(P[12])) * 0.5f;
        hip[i] = h;
        float vis = std::min({P[23].z, P[24].z, P[11].z, P[12].z});
        float torso = glm::length(sh - h);
        float est = torso > 1e-3f ? torsoM / torso : 0.0f;
        // pernas inteiras visíveis: média com a medida delas (mais estável)
        float lv = std::min({P[23].z, P[25].z, P[27].z, P[24].z, P[26].z, P[28].z});
        float leg = 0.5f * (glm::length(img(P[25]) - img(P[23])) + glm::length(img(P[27]) - img(P[25])) +
                            glm::length(img(P[26]) - img(P[24])) + glm::length(img(P[28]) - img(P[26])));
        if (lv > 0.6f && leg > 1e-3f) est = est > 0.0f ? 0.5f * (est + legM / leg) : legM / leg;
        mPerUnit[i] = est;
        ok[i] = vis > 0.5f && est > 0.0f ? 1.0f : 0.0f;
    }
    // buracos: repete o último bom
    int first = -1;
    for (int i = 0; i < N; ++i) if (ok[i]) { first = i; break; }
    if (first < 0) return false;
    for (int i = 0; i < N; ++i) {
        int j = ok[i] ? i : (i < first ? first : i - 1);
        if (!ok[i]) { hip[i] = hip[j]; mPerUnit[i] = mPerUnit[j]; }
    }
    // escala muda devagar (mediana em ~1 s): é a distância até a câmera
    auto median = [&](const std::vector<float>& v, int r) {
        std::vector<float> o(v.size());
        for (int i = 0; i < (int)v.size(); ++i) {
            std::vector<float> w;
            for (int k = std::max(0, i - r); k <= std::min((int)v.size() - 1, i + r); ++k) w.push_back(v[k]);
            std::nth_element(w.begin(), w.begin() + w.size() / 2, w.end());
            o[i] = w[w.size() / 2];
        }
        return o;
    };
    const int R1 = std::max(2, (int)std::lround(ovFps * 0.5f));
    std::vector<float> mpu = median(mPerUnit, R1);
    std::vector<float> hx(N), hy(N);
    for (int i = 0; i < N; ++i) { hx[i] = hip[i].x; hy[i] = hip[i].y; }
    hx = median(hx, 2);
    // distância até a câmera ~ metros por unidade / (2 tan(fov/2)); fov vertical ~ 45°
    const float k = 1.0f / (2.0f * std::tan(glm::radians(22.5f)));
    std::vector<glm::vec2> R(N);
    for (int i = 0; i < N; ++i) {
        float dist = mpu[i] * k;
        R[i] = glm::vec2((hx[i] - hx[first]) * mpu[i], -(dist - mpu[first] * k));
    }
    // zona morta: mexidinhas menores que 3 cm (tremido da detecção) não andam
    std::vector<glm::vec2> S(N);
    S[0] = R[0];
    for (int i = 1; i < N; ++i) {
        glm::vec2 d = R[i] - S[i - 1];
        float l = glm::length(d);
        S[i] = l > 0.03f ? S[i - 1] + d * ((l - 0.03f) / l) : S[i - 1];
    }
    for (int it = 0; it < 2; ++it) {
        std::vector<glm::vec2> T = S;
        for (int i = 1; i + 1 < N; ++i) T[i] = (S[i - 1] + S[i] * 2.0f + S[i + 1]) * 0.25f;
        S = T;
    }
    // chaves: no tempo da animação (quadro i do 2D = i / fps)
    std::vector<AnimClip::RootKey> keys;
    for (int i = 0; i < N; ++i) {
        float t = i / ovFps;
        if (t > clip_.length + 1e-3f) break;
        Pose p = clip_.sample(t);
        keys.push_back({t, glm::vec3(S[i].x, p.rootOffset.y, S[i].y)});
    }
    if (keys.size() < 2) return false;
    clip_.root = keys;
    inPlace_ = false;
    dirty_ = true;
    char buf[200];
    std::snprintf(buf, sizeof buf, "Deslocamento pelo esqueleto do vídeo: %.2f m para o lado, %.2f m para a frente/trás (câmera parada)",
                  keys.back().p.x, keys.back().p.z);
    status_ = buf;
    return true;
}

void AnimEditor::keyAll(const Skeleton&) {
    for (int b = 0; b < BONE_COUNT; ++b) setBoneKey(b, time_, pose_.rot[b]);
    setRootKey(time_, pose_.rootOffset);
    poseEdited_ = false;
    status_ = "Keyframe inserido em " + std::to_string(time_).substr(0, 4) + " s (todos os ossos)";
}

void AnimEditor::deleteKeysAt(float t, bool onlySelected) {
    auto near = [&](float kt) { return std::fabs(kt - t) < 0.02f; };
    int n = 0;
    for (int b = 0; b < BONE_COUNT; ++b) {
        if (onlySelected && b != selBone_) continue;
        auto& v = clip_.bones[b];
        size_t s = v.size();
        v.erase(std::remove_if(v.begin(), v.end(), [&](const AnimClip::BoneKey& k) { return near(k.t); }), v.end());
        n += (int)(s - v.size());
    }
    if (!onlySelected || selBone_ == HIPS)
        clip_.root.erase(std::remove_if(clip_.root.begin(), clip_.root.end(), [&](const AnimClip::RootKey& k) { return near(k.t); }),
                         clip_.root.end());
    dirty_ = true;
    poseEdited_ = false;
    status_ = n ? "Keyframe apagado" : "Nenhum keyframe neste ponto";
}

glm::mat4 AnimEditor::propMatrix(const glm::mat4 globals[BONE_COUNT], const GunDef& def) const {
    const glm::mat4 M = stageMatrix();
    auto keyM = [&](const AnimClip::PropKey& k) {
        if (k.hand) return M * gunInHand(globals[HAND_R], def);
        glm::mat4 m = glm::mat4_cast(k.q);
        m[3] = glm::vec4(k.p, 1.0f);
        return M * m;
    };
    size_t i, j;
    float f;
    if (!around(clip_.propKeys, time_, i, j, f)) return M * gunInHand(globals[HAND_R], def);
    return blendRigid(keyM(clip_.propKeys[i]), keyM(clip_.propKeys[j]), f);
}

void AnimEditor::update(GLFWwindow* win, float dt, const Skeleton& sk, glm::mat4& view, glm::mat4& proj, glm::vec3& eye) {
    ImGuiIO& io = ImGui::GetIO();
    int ww, wh;
    glfwGetWindowSize(win, &ww, &wh);
    winW_ = (float)std::max(1, ww);
    winH_ = (float)std::max(1, wh);
    const Rect vr = viewRect();
    double mx, my;
    glfwGetCursorPos(win, &mx, &my);
    const bool inView = mx >= vr.x0 + 6 && mx <= vr.x1 - 6 && my >= vr.y0 && my <= vr.y1 - 6 && !io.WantCaptureMouse &&
                        !layout_.dragging();
    const bool lmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    const bool rmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    const bool mmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    const float dx = (float)(mx - lastMx_), dy = (float)(my - lastMy_);
    lastMx_ = mx;
    lastMy_ = my;

    // câmera como no Blender: botão do meio gira em volta, Shift + meio arrasta, Ctrl + meio aproxima,
    // rodinha aproxima; Alt + esquerdo também gira (notebook). Botão direito segurado: voa com WASD/QE
    // (Shift rápido). Teclado numérico 1/3/7 frente/lado/cima (Ctrl = do outro lado), 4/6/8/2 giram,
    // F ou . do teclado numérico foca no personagem, Home volta ao começo.
    static bool orbiting = false, panning = false, zooming = false;
    const bool shiftK = glfwGetKey(win, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
    const bool ctrlK = glfwGetKey(win, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
    const bool altK = glfwGetKey(win, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;
    static bool altLmb = false;
    if (lmb && altK && inView && !altLmb) altLmb = true;
    if (!lmb) altLmb = false;
    if (mmb && !mmbWas_ && inView) {
        panning = shiftK;
        zooming = ctrlK && !shiftK;
        orbiting = !panning && !zooming;
    }
    if (rmb && !rmbWas_ && inView) orbiting = true;
    if (!mmb && !rmb) orbiting = panning = zooming = false;
    if (altLmb) orbiting = true;
    if (orbiting) {
        camYaw_ -= dx * 0.006f;
        camPitch_ = std::clamp(camPitch_ + dy * 0.006f, -1.55f, 1.55f);
    }
    if (zooming) camDist_ = std::clamp(camDist_ * std::pow(1.01f, dy), 0.2f, 60.0f);
    if (inView && io.MouseWheel != 0.0f && !rmb) camDist_ = std::clamp(camDist_ * std::pow(0.88f, io.MouseWheel), 0.2f, 60.0f);
    glm::vec3 fwd(std::cos(camPitch_) * std::sin(camYaw_), -std::sin(camPitch_), std::cos(camPitch_) * std::cos(camYaw_));
    glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0, 1, 0))), up = glm::cross(right, fwd);
    if (panning) target_ += (-right * dx + up * dy) * camDist_ * 0.0016f;
    static float flySpeed = 2.5f;
    if (rmb && !io.WantTextInput) { // voar (como o modo de navegação do Blender/Unreal)
        if (inView && io.MouseWheel != 0.0f) flySpeed = std::clamp(flySpeed * std::pow(1.25f, io.MouseWheel), 0.3f, 30.0f);
        float v = flySpeed * dt * (shiftK ? 3.0f : 1.0f);
        auto k = [&](int key) { return glfwGetKey(win, key) == GLFW_PRESS; };
        glm::vec3 mv(0.0f);
        if (k(GLFW_KEY_W)) mv += fwd;
        if (k(GLFW_KEY_S)) mv -= fwd;
        if (k(GLFW_KEY_D)) mv += right;
        if (k(GLFW_KEY_A)) mv -= right;
        if (k(GLFW_KEY_E)) mv.y += 1.0f;
        if (k(GLFW_KEY_Q)) mv.y -= 1.0f;
        target_ += mv * v;
    }
    if (!io.WantTextInput && !rmb) {
        static bool was[400] = {};
        auto hit = [&](int key) {
            bool d = glfwGetKey(win, key) == GLFW_PRESS, p = d && !was[key];
            was[key] = d;
            return p;
        };
        const float H = 1.5707963f;
        if (hit(GLFW_KEY_KP_1)) { camYaw_ = ctrlK ? 0.0f : 3.14159f; camPitch_ = 0.0f; }
        if (hit(GLFW_KEY_KP_3)) { camYaw_ = ctrlK ? H : -H; camPitch_ = 0.0f; }
        if (hit(GLFW_KEY_KP_7)) { camPitch_ = ctrlK ? -1.55f : 1.55f; }
        if (hit(GLFW_KEY_KP_4)) camYaw_ += 0.2618f;
        if (hit(GLFW_KEY_KP_6)) camYaw_ -= 0.2618f;
        if (hit(GLFW_KEY_KP_8)) camPitch_ = std::clamp(camPitch_ - 0.2618f, -1.55f, 1.55f);
        if (hit(GLFW_KEY_KP_2)) camPitch_ = std::clamp(camPitch_ + 0.2618f, -1.55f, 1.55f);
        if (hit(GLFW_KEY_KP_ADD)) camDist_ = std::max(0.2f, camDist_ * 0.8f);
        if (hit(GLFW_KEY_KP_SUBTRACT)) camDist_ = std::min(60.0f, camDist_ * 1.25f);
        if (hit(GLFW_KEY_F) | hit(GLFW_KEY_KP_DECIMAL)) { // foca no personagem (onde ele está agora)
            target_ = glm::vec3(pose_.rootOffset.x, 1.0f, pose_.rootOffset.z);
            camDist_ = 3.2f;
        }
        if (hit(GLFW_KEY_HOME)) { target_ = glm::vec3(0, 1, 0); camYaw_ = 3.14159f * 0.8f; camPitch_ = 0.25f; camDist_ = 3.2f; }
        fwd = glm::vec3(std::cos(camPitch_) * std::sin(camYaw_), -std::sin(camPitch_), std::cos(camPitch_) * std::cos(camYaw_));
        right = glm::normalize(glm::cross(fwd, glm::vec3(0, 1, 0)));
        up = glm::cross(right, fwd);
    }
    const glm::vec3 center = stagePos_ + target_;
    eye = center - fwd * camDist_;
    view_ = glm::lookAt(eye, center, glm::vec3(0, 1, 0));
    const float rw = vr.x1 - vr.x0, rh = vr.y1 - vr.y0;
    const glm::vec3 shift((vr.x0 + vr.x1) / winW_ - 1.0f, 1.0f - (vr.y0 + vr.y1) / winH_, 0.0f);
    proj_ = glm::translate(glm::mat4(1.0f), shift) * glm::scale(glm::mat4(1.0f), glm::vec3(rw / winW_, rh / winH_, 1.0f)) *
            glm::perspective(glm::radians(45.0f), rw / std::max(1.0f, rh), 0.05f, 500.0f);
    if (pilot_) {
        // vista pela câmera de cena: botão direito gira, botão do meio desloca, rodinha anda para a frente
        static bool rot = false, pan = false, wasEditing = false;
        if (rmb && !rmbWas_ && inView) rot = true;
        if (!rmb) rot = false;
        if (mmb && !mmbWas_ && inView) pan = true;
        if (!mmb) pan = false;
        orbiting = panning = false;
        const glm::vec3 r = camRot_ * glm::vec3(1, 0, 0), u = camRot_ * glm::vec3(0, 1, 0), f = camRot_ * glm::vec3(0, 0, -1);
        bool editing = rot || pan;
        if (rot) camRot_ = glm::normalize(glm::angleAxis(-dx * 0.004f, glm::vec3(0, 1, 0)) * glm::angleAxis(-dy * 0.004f, r) * camRot_);
        if (pan) camPos_ += (-r * dx + u * dy) * 0.004f;
        if (inView && io.MouseWheel != 0.0f) { camPos_ += f * io.MouseWheel * 0.25f; editing = true; camEdited_ = true; if (autoKey_) setCamKey(); }
        if (rot || pan) camEdited_ = true;
        if (wasEditing && !editing && autoKey_) setCamKey();
        wasEditing = rot || pan;
        view_ = cineView();
        eye = cineEye();
        proj_ = glm::translate(glm::mat4(1.0f), shift) * glm::scale(glm::mat4(1.0f), glm::vec3(rw / winW_, rh / winH_, 1.0f)) *
                cineProj(rw / std::max(1.0f, rh));
    }
    view = view_;
    proj = proj_;

    // atalhos: espaço toca/pausa, K insere keyframe, setas andam quadro a quadro
    if (!io.WantTextInput) {
        static bool spaceWas = false, kWas = false, lWas = false, rWas = false, delWas = false;
        bool sp = glfwGetKey(win, GLFW_KEY_SPACE) == GLFW_PRESS, k = glfwGetKey(win, GLFW_KEY_K) == GLFW_PRESS;
        bool l = glfwGetKey(win, GLFW_KEY_LEFT) == GLFW_PRESS, r = glfwGetKey(win, GLFW_KEY_RIGHT) == GLFW_PRESS;
        bool del = glfwGetKey(win, GLFW_KEY_DELETE) == GLFW_PRESS;
        if (sp && !spaceWas) playing_ = !playing_;
        if (k && !kWas) keyAll(sk);
        if (l && !lWas) { time_ = std::max(0.0f, time_ - 1.0f / 30.0f); poseEdited_ = false; }
        if (r && !rWas) { time_ = std::min(clip_.length, time_ + 1.0f / 30.0f); poseEdited_ = false; }
        if (del && !delWas) deleteKeysAt(time_, false);
        spaceWas = sp; kWas = k; lWas = l; rWas = r; delWas = del;
    }
    if (playing_) {
        time_ += dt;
        if (time_ > clip_.length) {
            if (clip_.loop) time_ = std::fmod(time_, std::max(0.01f, clip_.length));
            else { time_ = clip_.length; playing_ = false; }
        }
        poseEdited_ = false;
    }
    if (!poseEdited_) pose_ = clip_.sample(time_);
    // câmera ao vivo: o boneco copia a pessoa (gravando ou só olhando)
    mocap_.poll(sk, dt);
    if (mocapFollow_ && mocap_.live() && !playing_) pose_ = mocap_.pose();
    // câmera de cena: segue as chaves (tocando ou parado num ponto), a não ser que esteja sendo mexida
    if (playing_) camEdited_ = false;
    if (!camEdited_ && !clip_.camKeys.empty()) {
        size_t i, j;
        float f;
        if (around(clip_.camKeys, time_, i, j, f, clip_.linear)) {
            const auto &a = clip_.camKeys[i], &b = clip_.camKeys[j];
            camPos_ = glm::mix(a.p, b.p, f);
            camRot_ = glm::normalize(glm::slerp(a.q, b.q, f));
            focal_ = a.focal + (b.focal - a.focal) * f;
            focus_ = a.focus + (b.focus - a.focus) * f;
        }
    }
    // celular como câmera (AR): o giro do aparelho no mundo vira o giro da câmera de cena
    if (arCam_ && mocap_.oriLive()) {
        const glm::vec3 o = glm::radians(mocap_.orientation());
        const glm::quat dev = glm::angleAxis(o.x, glm::vec3(0, 0, 1)) * glm::angleAxis(o.y, glm::vec3(1, 0, 0)) *
                              glm::angleAxis(o.z, glm::vec3(0, 1, 0)); // W3C: Z(alpha) X(beta) Y(gamma), terra = leste/norte/cima
        if (!arInit_) { arRef_ = dev; arBase_ = camRot_; arInit_ = true; }
        // terra (leste, norte, cima) -> nosso mundo (X, -Z, Y); depois para o espaço do palco
        static const glm::quat toWorld = glm::quat_cast(glm::mat3(glm::vec3(1, 0, 0), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0)));
        glm::quat d = toWorld * (dev * glm::inverse(arRef_)) * glm::inverse(toWorld);
        d = glm::inverse(stageRot()) * d * stageRot();
        camRot_ = glm::normalize(glm::slerp(camRot_, glm::normalize(d * arBase_), 0.6f));
        camEdited_ = true;
    } else if (!arCam_) arInit_ = false;
    if (mocap_.recording()) recCam_.push_back({mocap_.recordedTime(), camPos_, camRot_, focal_, focus_});

    // ossos na tela
    const glm::mat4 M = stageMatrix();
    computeGlobals(sk, pose_, globals_);
    for (int b = 0; b < BONE_COUNT; ++b) {
        float sx, sy;
        bool ok = project(glm::vec3(M * globals_[b][3]), sx, sy);
        jointScreen_[b] = glm::vec3(sx, sy, ok ? 1.0f : 0.0f);
    }
    // câmera de cena na vista: arrastar o ícone move a câmera
    {
        float sx, sy;
        bool ok = !pilot_ && project(cineEye(), sx, sy);
        camScreen_ = glm::vec3(sx, sy, ok ? 1.0f : 0.0f);
        if (ok && lmb && !lmbWas_ && inView && !altK && glm::length(glm::vec2(sx, sy) - glm::vec2((float)mx, (float)my)) < 16.0f) {
            camGrab_ = true;
            playing_ = false;
            status_ = "Movendo a câmera de cena (solte para marcar a chave, se Auto-chave estiver ligado)";
        }
        if (camGrab_ && lmb && (dx != 0.0f || dy != 0.0f)) {
            const glm::mat3 inv = glm::transpose(glm::mat3(stageMatrix()));
            camPos_ += (inv * right * dx - inv * up * dy) * camDist_ * 0.0016f;
            camEdited_ = true;
        }
        if (camGrab_ && !lmb) {
            camGrab_ = false;
            if (autoKey_) setCamKey();
        }
    }
    // ---- rig: W mover, E girar; manipulador do que está selecionado
    if (!io.WantTextInput && !rmb) {
        if (glfwGetKey(win, GLFW_KEY_W) == GLFW_PRESS) gizmoMode_ = 0;
        if (glfwGetKey(win, GLFW_KEY_E) == GLFW_PRESS) gizmoMode_ = 1;
    }
    {
        const glm::vec2 m((float)mx, (float)my);
        const glm::vec3 c = gizmoCenter();
        const glm::mat3 A = gizmoAxes();
        const float L = gizmoLen();
        glm::vec2 cs;
        const bool cOk = projC(c, cs);
        auto segDist = [](glm::vec2 p, glm::vec2 a, glm::vec2 b) {
            glm::vec2 ab = b - a;
            float t = glm::clamp(glm::dot(p - a, ab) / std::max(1e-4f, glm::dot(ab, ab)), 0.0f, 1.0f);
            return glm::length(p - (a + ab * t));
        };
        // pegar uma alça do manipulador (tem prioridade sobre clicar nos ossos)
        if (lmb && !lmbWas_ && inView && !camGrab_ && cOk) {
            int best = -1;
            float bestD = 9.0f;
            if (gizmoKind() == 0) {
                if (glm::length(m - cs) < 9.0f) { best = 3; bestD = 0.0f; }
                for (int i = 0; i < 3; ++i) {
                    glm::vec2 e;
                    if (!projC(c + A[i] * L, e)) continue;
                    float d = segDist(m, cs + (e - cs) * 0.2f, e);
                    if (d < bestD) { bestD = d; best = i; }
                }
            } else {
                for (int i = 0; i < 3; ++i) {
                    const glm::vec3 u = A[(i + 1) % 3], v = A[(i + 2) % 3];
                    glm::vec2 prev;
                    bool pOk = projC(c + u * L, prev);
                    for (int k = 1; k <= 48; ++k) {
                        float t = k / 48.0f * 6.2831853f;
                        glm::vec2 cur;
                        bool ok = projC(c + (u * std::cos(t) + v * std::sin(t)) * L, cur);
                        if (ok && pOk) { float d = segDist(m, prev, cur); if (d < bestD) { bestD = d; best = i; } }
                        prev = cur; pOk = ok;
                    }
                }
            }
            if (best >= 0) {
                gAxis_ = best;
                gDrag_ = true;
                playing_ = false;
                if (selKind_ == 1) ikTarget_ = ikCtlPos(ik_);
            }
        }
        if (gDrag_ && lmb && (dx != 0.0f || dy != 0.0f) && cOk) {
            const glm::vec2 d(dx, dy);
            glm::vec3 delta(0.0f), axis(0.0f);
            float ang = 0.0f;
            if (gizmoKind() == 0) {
                if (gAxis_ == 3) {
                    const glm::mat3 inv = glm::transpose(glm::mat3(stageMatrix()));
                    delta = (inv * right * dx - inv * up * dy) * camDist_ * 0.0016f;
                } else {
                    glm::vec2 e;
                    if (projC(c + A[gAxis_] * L, e)) {
                        glm::vec2 sa = e - cs;
                        delta = A[gAxis_] * (glm::dot(d, sa) / std::max(1.0f, glm::dot(sa, sa)) * L);
                    }
                }
            } else {
                const glm::vec2 p0 = m - d - cs, p1 = m - cs;
                ang = std::atan2(p1.y, p1.x) - std::atan2(p0.y, p0.x);
                if (ang > 3.14159f) ang -= 6.2831853f;
                if (ang < -3.14159f) ang += 6.2831853f;
                axis = A[gAxis_];
                const glm::vec3 camC = glm::vec3(glm::inverse(stageMatrix()) * glm::vec4(eye, 1.0f));
                if (glm::dot(axis, camC - c) > 0.0f) ang = -ang; // anel visto de frente: horário na tela = negativo
            }
            if (selKind_ == 1) {
                ikTarget_ += delta;
                ikSolve(sk, ikTarget_);
            } else if (selKind_ == 2 && gizmoKind() == 0) {
                pose_.rootOffset += delta;
            } else if (gizmoKind() == 1) {
                const int b = selKind_ == 2 ? HIPS : selBone_;
                glm::quat q = glm::angleAxis(ang, glm::normalize(axis));
                glm::quat g = rotOf(globals_[b]);
                glm::quat pg = sk.parent[b] >= 0 ? rotOf(globals_[sk.parent[b]]) : glm::quat(1, 0, 0, 0);
                pose_.rot[b] = glm::normalize(glm::inverse(pg) * q * g);
            }
            poseEdited_ = true;
            computeGlobals(sk, pose_, globals_);
        }
        if (gDrag_ && !lmb) {
            gDrag_ = false;
            gAxis_ = -1;
            if (poseEdited_ && autoKey_) {
                if (selKind_ == 1) ikKey();
                else if (selKind_ == 2 && gizmoKind() == 0) setRootKey(time_, pose_.rootOffset);
                else { int b = selKind_ == 2 ? HIPS : selBone_; setBoneKey(b, time_, pose_.rot[b]); }
                poseEdited_ = false;
            }
        }
    }
    // clicar num controle IK (caixa na mão / no chão embaixo do pé) ou no anel do corpo (COG)
    if (lmb && !lmbWas_ && inView && !camGrab_ && !gDrag_ && !altK) {
        const glm::vec2 m((float)mx, (float)my);
        int pick = -1;
        float bestD = 11.0f;
        for (int k = 0; k < 4; ++k) {
            glm::vec2 s;
            if (projC(ikCtlPos(k), s) && glm::length(s - m) < bestD) { bestD = glm::length(s - m); pick = k; }
        }
        bool cog = false;
        if (pick < 0) { // anel do COG: círculo no chão em volta do quadril
            glm::vec3 h = glm::vec3(globals_[HIPS][3]);
            for (int k = 0; k < 48 && !cog; ++k) {
                float t = k / 48.0f * 6.2831853f;
                glm::vec2 s;
                if (projC(glm::vec3(h.x + std::cos(t) * 0.42f, h.y, h.z + std::sin(t) * 0.42f), s) && glm::length(s - m) < 7.0f) cog = true;
            }
        }
        if (pick >= 0) {
            selKind_ = 1; ik_ = pick; ikTarget_ = ikCtlPos(pick); gizmoMode_ = 0;
            static const char* nm[4] = {"IK mão esquerda", "IK mão direita", "IK pé esquerdo", "IK pé direito"};
            status_ = std::string("Controle ") + nm[pick] + ": arraste as setas";
            lmbWas_ = true; // não deixa o clique cair nos ossos
        } else if (cog) {
            selKind_ = 2;
            status_ = "Corpo inteiro (COG): W move, E gira";
            lmbWas_ = true;
        }
    }
    // clicar num osso seleciona e começa a girar (Shift no quadril: move o corpo)
    if (lmb && !lmbWas_ && inView && !camGrab_ && !gDrag_ && !altK) {
        int best = -1;
        float bestD = 14.0f;
        for (int b = 0; b < BONE_COUNT; ++b) {
            if (jointScreen_[b].z < 0.5f) continue;
            float d = glm::length(glm::vec2(jointScreen_[b]) - glm::vec2((float)mx, (float)my));
            if (d < bestD) { bestD = d; best = b; }
        }
        if (best >= 0) {
            selBone_ = best;
            selKind_ = 0;
            dragging_ = true;
            draggingRoot_ = best == HIPS && (glfwGetKey(win, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
            playing_ = false;
            status_ = std::string(draggingRoot_ ? "Movendo " : "Girando ") + sk.name[best];
        }
    }
    if (dragging_ && lmb && (dx != 0.0f || dy != 0.0f)) {
        // eixos da câmera no espaço do personagem
        const glm::mat3 inv = glm::transpose(glm::mat3(M));
        const glm::vec3 camR = inv * right, camU = inv * up;
        if (draggingRoot_) {
            pose_.rootOffset += (camR * dx - camU * dy) * camDist_ * 0.0016f;
        } else {
            const int b = selBone_;
            glm::quat q = glm::angleAxis(dx * 0.012f, camU) * glm::angleAxis(dy * 0.012f, camR);
            glm::quat g = rotOf(globals_[b]);
            glm::quat pg = sk.parent[b] >= 0 ? rotOf(globals_[sk.parent[b]]) : glm::quat(1, 0, 0, 0);
            pose_.rot[b] = glm::normalize(glm::inverse(pg) * q * g);
        }
        poseEdited_ = true;
    }
    if (dragging_ && !lmb) {
        dragging_ = false;
        if (poseEdited_ && autoKey_) {
            if (draggingRoot_) setRootKey(time_, pose_.rootOffset);
            else setBoneKey(selBone_, time_, pose_.rot[selBone_]);
            poseEdited_ = false;
        }
    }
    lmbWas_ = lmb;
    rmbWas_ = rmb;
    mmbWas_ = mmb;
}

void AnimEditor::timelineUi(float x0, float y0, float w, float h) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float len = std::max(0.05f, clip_.length);
    auto tx = [&](float t) { return x0 + t / len * w; };
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), IM_COL32(28, 28, 31, 255), 4.0f);
    // régua: marca a cada 0,1 s, número a cada segundo
    for (float t = 0.0f; t <= len + 1e-3f; t += 0.1f) {
        bool sec = std::fabs(t - std::round(t)) < 1e-3f;
        dl->AddLine(ImVec2(tx(t), y0), ImVec2(tx(t), y0 + (sec ? 14.0f : 7.0f)), IM_COL32(110, 110, 120, 255));
        if (sec) dl->AddText(ImVec2(tx(t) + 3, y0 + 1), IM_COL32(160, 160, 170, 255), (std::to_string((int)std::round(t)) + "s").c_str());
    }
    // linha "todos os ossos" e linha do osso escolhido
    const float rowAll = y0 + 30, rowSel = y0 + 58;
    dl->AddText(ImVec2(x0 + 4, rowAll - 22), IM_COL32(150, 150, 160, 255), "");
    std::vector<float> all;
    for (int b = 0; b < BONE_COUNT; ++b)
        for (auto& k : clip_.bones[b]) all.push_back(k.t);
    for (auto& k : clip_.root) all.push_back(k.t);
    auto diamond = [&](float x, float y, float r, ImU32 c) {
        dl->AddQuadFilled(ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImVec2(x - r, y), c);
    };
    for (float t : all) diamond(tx(t), rowAll, 5.0f, IM_COL32(170, 170, 180, 255));
    for (auto& k : clip_.bones[selBone_]) diamond(tx(k.t), rowSel, 7.0f, IM_COL32(255, 205, 80, 255));
    if (selBone_ == HIPS)
        for (auto& k : clip_.root) diamond(tx(k.t), rowSel, 5.0f, IM_COL32(120, 200, 255, 255));
    for (auto& k : clip_.propKeys) diamond(tx(k.t), y0 + h - 12, 6.0f, k.hand ? IM_COL32(120, 220, 120, 255) : IM_COL32(220, 120, 220, 255));
    // cabeça de leitura
    dl->AddLine(ImVec2(tx(time_), y0), ImVec2(tx(time_), y0 + h), kAccent, 2.0f);
    dl->AddTriangleFilled(ImVec2(tx(time_) - 6, y0), ImVec2(tx(time_) + 6, y0), ImVec2(tx(time_), y0 + 8), kAccent);
    // clicar/arrastar na régua: muda o tempo
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::InvisibleButton("##linha", ImVec2(w, h));
    if (ImGui::IsItemActive()) {
        float t = (ImGui::GetIO().MousePos.x - x0) / w * len;
        // perto de uma chave: gruda nela
        for (float kt : all)
            if (std::fabs(tx(kt) - ImGui::GetIO().MousePos.x) < 6.0f) t = kt;
        time_ = std::clamp(t, 0.0f, len);
        playing_ = false;
        poseEdited_ = false;
    }
}

bool AnimEditor::drawUi(const Skeleton& sk, const std::vector<std::string>& gunNames) {
    layout_.handle(56.0f, winW_, winH_); // divisórias arrastáveis entre os painéis
    bool back = false;
    sk_ = &sk;
    videoPoll();
    const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    const Rect vr = viewRect();
    namespace fs = std::filesystem;

    // ---- barra de cima
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(winW_, vr.y0));
    ImGui::Begin("##anim_barra", nullptr, fixed | ImGuiWindowFlags_NoTitleBar);
    if (ImGui::Button("< Voltar ao cenário")) back = true;
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Criar animação");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    if (ImGui::InputText("##nome", nameBuf_, sizeof(nameBuf_))) { clip_.name = nameBuf_; dirty_ = true; }
    ImGui::SameLine();
    if (ImGui::Button(dirty_ ? "Salvar *" : "Salvar")) {
        std::string n = clip_.name.empty() ? "animacao" : clip_.name;
        for (char& ch : n) if (ch == ' ' || ch == '/' || ch == '\\') ch = '_';
        clip_.name = n;
        std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", n.c_str());
        file_ = (fs::path(root_) / "anims" / (n + ".anim")).string();
        if (clip_.save(file_)) { dirty_ = false; status_ = "Salvo em anims/" + n + ".anim"; scanLibrary(); }
        else status_ = "Erro ao salvar";
    }
    ImGui::SameLine();
    {
        const bool vm = videoMode_;
        if (vm) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.45f, 0.10f, 1.0f));
        if (ImGui::Button(vm ? "Modo: gerar por vídeo" : "Gerar por vídeo")) videoMode_ = !videoMode_;
        if (vm) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button(studio_ ? "Fundo: estúdio" : "Fundo: cenário")) studio_ = !studio_;
        ImGui::SameLine();
        inPlace_ = true; // vale para qualquer animação aberta: tem deslocamento salvo?
        for (const auto& k : clip_.root) if (std::fabs(k.p.x) > 1e-4f || std::fabs(k.p.z) > 1e-4f) { inPlace_ = false; break; }
        if (!inPlace_) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.30f, 1.0f));
        if (ImGui::Button(inPlace_ ? "In place: ligado" : "In place: desligado (anda)")) setInPlace(!inPlace_);
        if (!inPlace_) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Ligado: a animação acontece parada no lugar.\n"
                              "Desligado: calcula pelos pés apoiados no chão quanto o corpo foi para a frente,\n"
                              "para trás ou para os lados (como no vídeo) e o personagem anda de verdade.");
        ImGui::SameLine();
        for (int m = 0; m < 2; ++m) {
            const bool on = gizmoMode_ == m;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.30f, 0.45f, 0.85f, 1.0f));
            if (ImGui::Button(m == 0 ? "Mover (W)" : "Girar (E)")) gizmoMode_ = m;
            if (on) ImGui::PopStyleColor();
            ImGui::SameLine();
        }
        if (ImGui::Button("Corpo (COG)")) selKind_ = 2;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", status_.c_str());
    ImGui::End();

    // ---- esquerda: biblioteca e ossos
    ImGui::SetNextWindowPos(ImVec2(0, vr.y0));
    ImGui::SetNextWindowSize(ImVec2(vr.x0, winH_ - vr.y0));
    ImGui::Begin("Biblioteca de animações", nullptr, fixed);
    if (ImGui::Button("+ Nova animação", ImVec2(-1, 0))) {
        clip_ = AnimClip();
        int n = 1;
        do clip_.name = "animacao_" + std::to_string(n++);
        while (std::find(library_.begin(), library_.end(), clip_.name) != library_.end());
        std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", clip_.name.c_str());
        file_.clear();
        time_ = 0.0f;
        dirty_ = true;
        poseEdited_ = false;
    }
    ImGui::BeginChild("lib", ImVec2(0, 200), true);
    for (const std::string& n : library_) {
        if (ImGui::Selectable(n.c_str(), n == clip_.name)) {
            AnimClip c;
            if (c.load((fs::path(root_) / "anims" / (n + ".anim")).string())) {
                clip_ = c;
                std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", n.c_str());
                time_ = 0.0f;
                dirty_ = false;
                poseEdited_ = false;
                status_ = "Aberta: " + n;
            }
        }
    }
    if (library_.empty()) ImGui::TextDisabled("Nenhuma animação salva ainda.");
    ImGui::EndChild();
    if (!clip_.name.empty() && std::find(library_.begin(), library_.end(), clip_.name) != library_.end()) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.14f, 1.0f));
        if (ImGui::Button(("Apagar \"" + clip_.name + "\"").c_str(), ImVec2(-1, 0))) { delAsk_ = clip_.name; ImGui::OpenPopup("Apagar animação?"); }
        ImGui::PopStyleColor();
    }
    if (ImGui::BeginPopupModal("Apagar animação?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Apagar \"%s\" de vez? Não dá para desfazer.", delAsk_.c_str());
        if (ImGui::Button("Apagar", ImVec2(120, 0))) {
            std::error_code ec;
            const fs::path a = fs::path(root_) / "anims";
            fs::remove(a / (delAsk_ + ".anim"), ec);
            fs::remove(a / (delAsk_ + ".ajustes"), ec);
            for (const char* ext : {".txt", ".txt.2d", ".txt.deteccao.json"}) fs::remove(a / "video" / (delAsk_ + ext), ec);
            if (clip_.name == delAsk_) {
                clip_ = AnimClip();
                clip_.name = "nova_animacao";
                std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", clip_.name.c_str());
                file_.clear();
                time_ = 0.0f;
                dirty_ = false;
            }
            if (vidAnim_ == delAsk_) { vidAnim_.clear(); overlay_.clear(); }
            status_ = "Apagada: " + delAsk_;
            scanLibrary();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::Separator();
    ImGui::TextUnformatted("Ossos do personagem");
    ImGui::BeginChild("ossos", ImVec2(0, 0), true);
    for (int b = 0; b < BONE_COUNT; ++b) {
        std::string label = std::string(sk.name[b]) + (clip_.bones[b].empty() ? "" : "  *");
        if (ImGui::Selectable(label.c_str(), selBone_ == b)) selBone_ = b;
    }
    ImGui::EndChild();
    ImGui::End();

    // ---- direita: osso escolhido e objeto da cena
    ImGui::SetNextWindowPos(ImVec2(vr.x1, vr.y0));
    ImGui::SetNextWindowSize(ImVec2(winW_ - vr.x1, winH_ - vr.y0));
    ImGui::Begin("Detalhes##anim", nullptr, fixed);
    if (videoMode_) { videoUi(); ImGui::Separator(); }
    else if (vid_ && clip_.name == vidAnim_) { videoPreview(); ImGui::Separator(); }
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Osso: %s", sk.name[selBone_]);
    {
        glm::vec3 e = glm::degrees(glm::eulerAngles(pose_.rot[selBone_]));
        ImGui::PushItemWidth(-60);
        bool ch = ImGui::DragFloat("Giro X", &e.x, 0.5f, -180.0f, 180.0f, "%.1f°");
        bool done = ImGui::IsItemDeactivatedAfterEdit();
        ch |= ImGui::DragFloat("Giro Y", &e.y, 0.5f, -180.0f, 180.0f, "%.1f°");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ch |= ImGui::DragFloat("Giro Z", &e.z, 0.5f, -180.0f, 180.0f, "%.1f°");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        if (ch) { pose_.rot[selBone_] = glm::normalize(glm::quat(glm::radians(e))); poseEdited_ = true; playing_ = false; }
        if (selBone_ == HIPS) {
            ch = ImGui::DragFloat3("Posição do corpo", &pose_.rootOffset.x, 0.005f);
            if (ch) { poseEdited_ = true; playing_ = false; }
            if (ImGui::IsItemDeactivatedAfterEdit() && autoKey_) { setRootKey(time_, pose_.rootOffset); poseEdited_ = false; }
        }
        ImGui::PopItemWidth();
        if (done && autoKey_) { setBoneKey(selBone_, time_, pose_.rot[selBone_]); poseEdited_ = false; }
        if (ImGui::Button("Zerar este osso")) {
            pose_.rot[selBone_] = glm::quat(1, 0, 0, 0);
            if (autoKey_) setBoneKey(selBone_, time_, pose_.rot[selBone_]);
            else poseEdited_ = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Chave só deste osso")) { setBoneKey(selBone_, time_, pose_.rot[selBone_]); poseEdited_ = false; }
    }
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Objeto na cena");
    {
        std::string cur = clip_.prop < 0 || clip_.prop >= (int)gunNames.size() ? "(nenhum)" : gunNames[clip_.prop];
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##prop", cur.c_str())) {
            if (ImGui::Selectable("(nenhum)", clip_.prop < 0)) { clip_.prop = -1; dirty_ = true; }
            for (int i = 0; i < (int)gunNames.size(); ++i)
                if (ImGui::Selectable(gunNames[i].c_str(), clip_.prop == i)) { clip_.prop = i; dirty_ = true; }
            ImGui::EndCombo();
        }
        if (clip_.prop >= 0) {
            AnimClip::PropKey* k = nullptr;
            for (auto& pk : clip_.propKeys)
                if (std::fabs(pk.t - time_) < 0.02f) k = &pk;
            if (!k) {
                ImGui::TextWrapped("Sem chave do objeto neste ponto. Sem chaves ele fica na mão direita.");
                if (ImGui::Button("Chave: na mão", ImVec2(-1, 0))) {
                    upsert(clip_.propKeys, time_, [&](float tt) { return AnimClip::PropKey{tt, true, glm::vec3(0.0f), glm::quat(1, 0, 0, 0)}; });
                    dirty_ = true;
                }
                if (ImGui::Button("Chave: solto (a partir da mão)", ImVec2(-1, 0))) {
                    // começa onde a mão está agora (no espaço do personagem)
                    glm::mat4 h = globals_[HAND_R];
                    upsert(clip_.propKeys, time_, [&](float tt) { return AnimClip::PropKey{tt, false, glm::vec3(h[3]) + glm::vec3(0.0f, 0.0f, 0.2f), rotOf(h)}; });
                    dirty_ = true;
                }
            } else {
                if (ImGui::Checkbox("Na mão direita", &k->hand)) dirty_ = true;
                if (!k->hand) {
                    ImGui::PushItemWidth(-60);
                    if (ImGui::DragFloat3("Posição", &k->p.x, 0.01f)) dirty_ = true;
                    glm::vec3 e = glm::degrees(glm::eulerAngles(k->q));
                    if (ImGui::DragFloat3("Giro", &e.x, 0.5f)) { k->q = glm::normalize(glm::quat(glm::radians(e))); dirty_ = true; }
                    ImGui::PopItemWidth();
                    ImGui::TextDisabled("Solto: o objeto voa até essa posição\n(ex.: arma jogada para outra pessoa).");
                }
                if (ImGui::Button("Apagar chave do objeto", ImVec2(-1, 0))) {
                    float t0 = k->t;
                    clip_.propKeys.erase(std::remove_if(clip_.propKeys.begin(), clip_.propKeys.end(),
                                                        [&](const AnimClip::PropKey& p) { return std::fabs(p.t - t0) < 0.02f; }),
                                         clip_.propKeys.end());
                    dirty_ = true;
                }
            }
        }
    }
    ImGui::Separator();
    cameraUi();
    ImGui::Separator();
    mocapUi();
    ImGui::Separator();
    ImGui::TextWrapped("Vista: botão direito gira a câmera, rodinha aproxima, botão do meio arrasta. "
                       "Atalhos: Espaço toca/pausa, K insere keyframe, setas andam quadro a quadro, Delete apaga keyframe.");
    ImGui::End();

    // ---- embaixo: linha do tempo
    ImGui::SetNextWindowPos(ImVec2(vr.x0, vr.y1));
    ImGui::SetNextWindowSize(ImVec2(vr.x1 - vr.x0, winH_ - vr.y1));
    ImGui::Begin("Linha do tempo", nullptr, fixed);
    if (ImGui::Button("|<")) { time_ = 0.0f; poseEdited_ = false; }
    ImGui::SameLine();
    if (ImGui::Button("< chave")) {
        float best = -1.0f;
        for (int b = 0; b < BONE_COUNT; ++b)
            for (auto& k : clip_.bones[b]) if (k.t < time_ - 1e-3f) best = std::max(best, k.t);
        if (best >= 0.0f) { time_ = best; poseEdited_ = false; }
    }
    ImGui::SameLine();
    if (ImGui::Button(playing_ ? "Pausar" : "Tocar", ImVec2(70, 0))) playing_ = !playing_;
    ImGui::SameLine();
    if (ImGui::Button("chave >")) {
        float best = 1e9f;
        for (int b = 0; b < BONE_COUNT; ++b)
            for (auto& k : clip_.bones[b]) if (k.t > time_ + 1e-3f) best = std::min(best, k.t);
        if (best < 1e8f) { time_ = best; poseEdited_ = false; }
    }
    ImGui::SameLine();
    ImGui::Text("%.2f s", time_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    if (ImGui::DragFloat("Duração", &clip_.length, 0.05f, 0.1f, 120.0f, "%.2f s")) dirty_ = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Repetir", &clip_.loop)) dirty_ = true;
    ImGui::SameLine();
    ImGui::Checkbox("Auto-chave", &autoKey_);
    ImGui::SameLine();
    if (ImGui::Button("Inserir keyframe (K)")) keyAll(sk);
    ImGui::SameLine();
    if (ImGui::Button("Apagar keyframe")) deleteKeysAt(time_, false);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = std::max(60.0f, ImGui::GetContentRegionAvail().y - 4.0f);
    // prévia da câmera de cena (16:9) à direita da linha do tempo
    float pw = 0.0f;
    if (preview_ && previewTex_) {
        pw = std::min(h * 16.0f / 9.0f, w * 0.5f);
        float ph = pw * 9.0f / 16.0f;
        ImVec2 a(p.x + w - pw, p.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddImage((ImTextureID)(intptr_t)previewTex_, a, ImVec2(a.x + pw, a.y + ph), ImVec2(0, 1), ImVec2(1, 0));
        dl->AddRect(a, ImVec2(a.x + pw, a.y + ph), IM_COL32(240, 160, 40, 255));
        char cap[64];
        std::snprintf(cap, sizeof(cap), "Câmera  %.0f mm  f/%.1f  foco %.1f m", focal_, fstop_, focus_);
        dl->AddRectFilled(ImVec2(a.x, a.y), ImVec2(a.x + ImGui::CalcTextSize(cap).x + 10, a.y + ImGui::GetTextLineHeight() + 4),
                          IM_COL32(0, 0, 0, 150));
        dl->AddText(ImVec2(a.x + 5, a.y + 2), IM_COL32(255, 255, 255, 255), cap);
        pw += 10.0f;
    }
    timelineUi(p.x, p.y, w - pw, h);
    ImGui::End();

    // ---- câmera de cena na vista: corpo e cone de visão (o que aparece na prévia)
    ImDrawList* fg = ImGui::GetBackgroundDrawList();
    if (!pilot_) {
        const glm::vec3 e = cineEye();
        const glm::quat q = stageRot() * camRot_;
        const float tx = 18.0f / focal_, ty = tx * 9.0f / 16.0f, d = 0.6f;
        glm::vec3 c[4];
        for (int i = 0; i < 4; ++i) c[i] = e + q * glm::vec3((i & 1 ? 1 : -1) * tx * d, (i & 2 ? 1 : -1) * ty * d, -d);
        float ex, ey;
        ImVec2 cs[4];
        bool ok = project(e, ex, ey);
        for (int i = 0; i < 4; ++i) { float x, y; ok = ok && project(c[i], x, y); cs[i] = ImVec2(x, y); }
        const ImU32 col = camGrab_ ? IM_COL32(255, 210, 90, 255) : IM_COL32(240, 160, 40, 230);
        if (ok) {
            for (int i = 0; i < 4; ++i) fg->AddLine(ImVec2(ex, ey), cs[i], col, 1.5f);
            fg->AddLine(cs[0], cs[1], col, 1.5f);
            fg->AddLine(cs[1], cs[3], col, 1.5f);
            fg->AddLine(cs[3], cs[2], col, 1.5f);
            fg->AddLine(cs[2], cs[0], col, 1.5f);
            fg->AddCircleFilled(ImVec2(ex, ey), 7.0f, col);
            fg->AddText(ImVec2(ex + 10, ey - 8), col, "Câmera");
        }
    }
    drawRig(fg, sk);
    for (int b = 0; b < BONE_COUNT; ++b) {
        int pb = sk.parent[b];
        if (pb >= 0 && jointScreen_[b].z > 0.5f && jointScreen_[pb].z > 0.5f)
            fg->AddLine(ImVec2(jointScreen_[pb].x, jointScreen_[pb].y), ImVec2(jointScreen_[b].x, jointScreen_[b].y), IM_COL32(90, 200, 255, 200), 2.0f);
    }
    for (int b = 0; b < BONE_COUNT; ++b) {
        if (jointScreen_[b].z < 0.5f) continue;
        bool sel = b == selBone_;
        bool finger = b >= FING1_L;
        fg->AddCircleFilled(ImVec2(jointScreen_[b].x, jointScreen_[b].y), sel ? 7.0f : finger ? 3.0f : 5.0f,
                            sel ? kAccent : clip_.bones[b].empty() ? IM_COL32(230, 230, 235, 230) : IM_COL32(255, 215, 110, 240));
        if (sel) fg->AddText(ImVec2(jointScreen_[b].x + 10, jointScreen_[b].y - 8), kAccent, sk.name[b]);
    }
    return back;
}

// ---------------------------------------------------------------- captura de movimento (câmera)
void AnimEditor::bakeRecording() {
    const auto& fr = mocap_.frames();
    if (fr.size() < 2) { status_ = "Gravação curta demais"; return; }
    for (int b = 0; b < kBodyBones; ++b) clip_.bones[b].clear(); // os dedos continuam como estavam
    clip_.root.clear();
    clip_.device.clear();
    float last = -1.0f;
    for (const MocapLive::Frame& f : fr) {
        if (f.t - last < 1.0f / 60.0f) continue; // no máximo 60 chaves por segundo
        last = f.t;
        for (int b = 0; b < kBodyBones; ++b) clip_.bones[b].push_back({f.t, f.pose.rot[b]});
        clip_.root.push_back({f.t, f.pose.rootOffset});
        if (f.hasOri) clip_.device.push_back({f.t, f.ori});
    }
    if (arCam_ && recCam_.size() > 1) { // câmera mexida pelo celular durante a gravação
        clip_.camKeys.clear();
        float lastC = -1.0f;
        for (const auto& k : recCam_)
            if (k.t - lastC >= 1.0f / 60.0f) { clip_.camKeys.push_back(k); lastC = k.t; }
    }
    clip_.length = std::max(0.1f, fr.back().t);
    clip_.loop = false;
    clip_.linear = true;
    time_ = 0.0f;
    playing_ = false;
    poseEdited_ = false;
    dirty_ = true;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Gravado: %.1f s (%zu quadros%s). Salve para guardar a animação.", clip_.length,
                  clip_.root.size(), clip_.device.empty() ? "" : ", com giroscópio");
    status_ = buf;
}

void AnimEditor::mocapUi() {
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Captura de movimento (câmera)");
    auto ensureServer = [&]() {
        if (!serverOk_) {
            serverOk_ = mocap_.startServer(root_);
            serverTried_ = true;
            if (!serverOk_) status_ = "Não deu para iniciar o servidor (o Node.js está instalado?)";
        }
        return serverOk_;
    };
    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Câmera do PC", ImVec2(bw, 0)) && ensureServer()) {
        mocap_.openPcCamera();
        showQr_ = false;
        status_ = "Abrindo a câmera no navegador: clique em \"Ativar câmera\" e permita o acesso.";
    }
    ImGui::SameLine();
    if (ImGui::Button(showQr_ ? "Esconder QR" : "Câmera do celular", ImVec2(bw, 0)) && (showQr_ || ensureServer())) showQr_ = !showQr_;

    if (showQr_) {
        const QrCode& qr = mocap_.phoneQr();
        ImGui::TextWrapped("Leia com a câmera do celular (mesma rede wi-fi):");
        const float side = std::min(ImGui::GetContentRegionAvail().x, 260.0f);
        const float cell = side / (qr.size + 8);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + side, p.y + side), IM_COL32(255, 255, 255, 255));
        for (int y = 0; y < qr.size; ++y)
            for (int x = 0; x < qr.size; ++x)
                if (qr.at(x, y)) {
                    ImVec2 a(p.x + (x + 4) * cell, p.y + (y + 4) * cell);
                    dl->AddRectFilled(a, ImVec2(a.x + cell, a.y + cell), IM_COL32(0, 0, 0, 255));
                }
        ImGui::Dummy(ImVec2(side, side));
        ImGui::TextDisabled("%s", mocap_.phoneUrl().c_str());
        ImGui::TextWrapped("O navegador vai avisar que a conexão não é particular (o certificado é deste PC): "
                           "toque em Avançado > Continuar. Depois toque em Ativar câmera e permita câmera e movimento.");
    }

    if (serverTried_) {
        if (mocap_.live())
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "Ao vivo: %s, %.0f quadros/s", mocap_.source(), mocap_.fps());
        else
            ImGui::TextDisabled("%s", serverOk_ ? "Esperando a câmera..." : "Servidor desligado");
    }
    ImGui::Checkbox("Boneco copia a câmera ao vivo", &mocapFollow_);
    ImGui::Checkbox("Compensar o giro do celular", &mocap_.useGyro);
    ImGui::Checkbox("Andar pelo palco (experimental)", &mocap_.moveRoot);
    ImGui::SetNextItemWidth(-90);
    ImGui::SliderFloat("Suavizar", &mocap_.smoothing, 0.0f, 0.9f, "%.2f");
    if (ImGui::Button("Calibrar (posição e giro atuais = frente)", ImVec2(-1, 0))) mocap_.calibrate();

    // gravar / parar
    const bool rec = mocap_.recording();
    ImGui::PushStyleColor(ImGuiCol_Button, rec ? ImVec4(0.75f, 0.18f, 0.15f, 1) : ImVec4(0.55f, 0.12f, 0.1f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.25f, 0.2f, 1));
    char label[64];
    if (rec) std::snprintf(label, sizeof(label), "Parar gravação (%.1f s)", mocap_.recordedTime());
    else std::snprintf(label, sizeof(label), "Gravar movimento");
    if (ImGui::Button(label, ImVec2(-1, 36))) {
        if (rec) {
            mocap_.stopRecording();
            bakeRecording();
        } else if (!mocap_.live()) {
            status_ = "Ative uma câmera primeiro (nenhum quadro chegando)";
        } else {
            mocap_.startRecording();
            recCam_.clear();
            status_ = "Gravando: faça os movimentos e clique em Parar.";
        }
    }
    ImGui::PopStyleColor(2);
    if (rec) {
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 c(viewRect().x0 + 24, viewRect().y0 + 24);
        if (std::fmod(ImGui::GetTime(), 1.0) < 0.6) dl->AddCircleFilled(c, 9, IM_COL32(230, 40, 30, 255));
        dl->AddText(ImVec2(c.x + 16, c.y - 8), IM_COL32(255, 255, 255, 255), "GRAVANDO");
    }
}

// ---------------------------------------------------------------- câmera de cena (filmagem)
glm::quat AnimEditor::stageRot() const { return glm::angleAxis(stageYaw_, glm::vec3(0, 1, 0)); }

glm::vec3 AnimEditor::cineEye() const { return glm::vec3(stageMatrix() * glm::vec4(camPos_, 1.0f)); }

glm::mat4 AnimEditor::cineView() const {
    glm::mat4 w = glm::translate(glm::mat4(1.0f), cineEye()) * glm::mat4_cast(stageRot() * camRot_);
    return glm::inverse(w);
}

// Lente de cinema: sensor de 36 mm de largura (super 35 / full frame) e imagem 16:9.
glm::mat4 AnimEditor::cineProj(float aspect) const {
    const float halfW = 18.0f / std::max(5.0f, focal_);          // tan(meio campo horizontal) da imagem 16:9
    const float halfH = halfW * 9.0f / 16.0f;
    // aspecto diferente de 16:9: mostra pelo menos todo o quadro 16:9
    const float fovY = 2.0f * std::atan(std::max(halfH, halfW / std::max(0.1f, aspect)));
    return glm::perspective(fovY, aspect, 0.05f, 500.0f);
}

void AnimEditor::setCamKey() {
    upsert(clip_.camKeys, time_, [&](float tt) { return AnimClip::CamKey{tt, camPos_, camRot_, focal_, focus_}; });
    for (auto& k : clip_.camKeys)
        if (std::fabs(k.t - time_) < 0.02f) { k.p = camPos_; k.q = camRot_; k.focal = focal_; k.focus = focus_; }
    camEdited_ = false;
    dirty_ = true;
}

void AnimEditor::cameraUi() {
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Câmera de cena");
    ImGui::Checkbox("Prévia embaixo", &preview_);
    ImGui::SameLine();
    if (ImGui::Checkbox("Ver pela câmera", &pilot_) && pilot_)
        status_ = "Vendo pela câmera: botão direito gira, botão do meio desloca, rodinha anda para a frente.";
    ImGui::PushItemWidth(-110);
    bool ch = false, done = false;
    ch |= ImGui::DragFloat3("Posição##cam", &camPos_.x, 0.01f);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    glm::vec3 e = glm::degrees(glm::eulerAngles(camRot_));
    if (ImGui::DragFloat3("Giro##cam", &e.x, 0.3f)) { camRot_ = glm::normalize(glm::quat(glm::radians(e))); ch = true; }
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ch |= ImGui::SliderFloat("Lente (mm)", &focal_, 12.0f, 200.0f, "%.0f mm", ImGuiSliderFlags_Logarithmic);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    // lentes comuns
    for (int mm : {18, 24, 35, 50, 85, 135}) {
        if (mm != 18) ImGui::SameLine();
        if (ImGui::SmallButton((std::to_string(mm) + "##lente").c_str())) { focal_ = (float)mm; ch = done = true; }
    }
    ImGui::Checkbox("Desfoque (profundidade de campo)", &dof_);
    if (dof_) {
        ch |= ImGui::SliderFloat("Foco (m)", &focus_, 0.2f, 60.0f, "%.2f m", ImGuiSliderFlags_Logarithmic);
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat("Abertura f/", &fstop_, 1.2f, 22.0f, "f/%.1f", ImGuiSliderFlags_Logarithmic);
        if (ImGui::Button("Focar no personagem", ImVec2(-1, 0))) {
            focus_ = glm::length(camPos_ - glm::vec3(globals_[CHEST][3]));
            ch = done = true;
        }
    }
    ImGui::PopItemWidth();
    if (ch) camEdited_ = true;
    if (done && autoKey_) setCamKey();
    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Câmera = minha vista", ImVec2(bw, 0))) {
        // põe a câmera de cena onde a vista do editor está
        glm::mat4 inv = glm::inverse(view_);
        const glm::mat4 toStage = glm::inverse(stageMatrix());
        camPos_ = glm::vec3(toStage * inv[3]);
        camRot_ = glm::normalize(glm::inverse(stageRot()) * glm::quat_cast(glm::mat3(inv)));
        camEdited_ = true;
        if (autoKey_) setCamKey();
    }
    ImGui::SameLine();
    if (ImGui::Button("Chave da câmera", ImVec2(bw, 0))) setCamKey();
    if (!clip_.camKeys.empty()) {
        ImGui::TextDisabled("%zu chaves de câmera", clip_.camKeys.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("Apagar todas")) { clip_.camKeys.clear(); dirty_ = true; }
    }
    if (ImGui::Checkbox("Celular move a câmera (AR)", &arCam_)) {
        arInit_ = false;
        if (arCam_) status_ = mocap_.oriLive() ? "Gire o celular: a câmera gira junto (o giro atual é o de agora)."
                                                : "Abra a página no celular (Câmera do celular) para usar o giroscópio.";
    }
    if (arCam_) {
        ImGui::TextDisabled("%s", mocap_.oriLive() ? "Giroscópio chegando" : "Esperando o giroscópio do celular...");
        if (ImGui::SmallButton("Recentrar")) arInit_ = false;
    }
}

// ---------------------------------------------------------------------------------------------
// Gerar animação a partir de um vídeo: escolhe o arquivo, o MediaPipe acha corpo, mãos e cabeça
// em cada quadro (segundo plano, com progresso) e o resultado vira uma animação normal do editor,
// com chaves em todos os ossos: dá para mexer, apagar e acrescentar chaves e salvar.
struct AnimEditor::VideoJob {
    std::thread th;
    std::atomic<int> done{0}, total{0};
    std::atomic<bool> finished{false};
    std::atomic<int> pid{0};
    bool ok = false;
    std::mutex m;
    std::string log, points, anim, name;
    bool standing = true;
    float qa = -1.0f, qb = -1.0f, qc = 0.0f;
    int qd = 0;
    ~VideoJob() { if (th.joinable()) th.join(); }
};

namespace fs = std::filesystem;
namespace {
std::string shq(const std::string& s) { // aspas simples para o shell
    std::string r = "'";
    for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
    return r + "'";
}
} // namespace

void AnimEditor::videoUi() {
    ImGui::TextColored(ImVec4(0.95f, 0.62f, 0.16f, 1), "Gerar animação por vídeo");
    ImGui::TextWrapped("Grave a pessoa inteira no quadro, câmera parada, boa luz. "
                       "O vídeo é analisado aqui no PC (pode levar alguns minutos).");
    const bool busy = job_ && !job_->finished;
    ImGui::BeginDisabled(busy);
    if (ImGui::Button("Escolher vídeo...", ImVec2(-1, 0))) {
        FILE* p = popen("zenity --file-selection --title='Escolher vídeo para a animação' "
                        "--file-filter='Vídeos | *.mp4 *.MP4 *.mov *.MOV *.avi *.mkv *.webm *.m4v' 2>/dev/null", "r");
        if (p) {
            char buf[4096] = {};
            if (std::fgets(buf, sizeof(buf), p)) {
                std::string f(buf);
                while (!f.empty() && (f.back() == '\n' || f.back() == '\r')) f.pop_back();
                if (!f.empty()) { videoPath_ = f; loadVideoPreview(f); }
            }
            pclose(p);
        }
    }
    ImGui::EndDisabled();
    videoPreview();
    ImGui::BeginDisabled(busy);
    ImGui::TextDisabled("%s", videoPath_.empty() ? "Nenhum vídeo escolhido" : fs::path(videoPath_).filename().string().c_str());
    ImGui::Checkbox("Pessoa em pé (usar as pernas do vídeo)", &videoStanding_);
    if (!videoStanding_) ImGui::TextDisabled("Sentado: pernas ficam na pose de quem está sentado.");
    ImGui::BeginDisabled(videoPath_.empty());
    if (ImGui::Button("Gerar animação", ImVec2(-1, 32))) {
        std::string n = fs::path(videoPath_).stem().string();
        for (char& ch : n) if (!std::isalnum((unsigned char)ch)) ch = '_';
        if (n.empty()) n = "video";
        n = "video_" + n;
        fs::path dir = fs::path(root_) / "anims" / "video";
        std::error_code ec;
        fs::create_directories(dir, ec);
        auto j = std::make_shared<VideoJob>();
        j->name = n;
        j->standing = videoStanding_;
        j->points = (dir / (n + ".txt")).string();
        j->anim = (fs::path(root_) / "anims" / (n + ".anim")).string();
        const char* home = std::getenv("HOME");
        std::string base = std::string(home ? home : ".") + "/.local/share/ga-mocap";
        std::string py = fs::exists(base + "/venv/bin/python") ? base + "/venv/bin/python" : "python3";
        std::string cmd = shq(py) + " -u " + shq((fs::path(root_) / "tools/mocap/video_mocap.py").string()) + " " +
                          shq(videoPath_) + " " + shq(base + "/models") + " " + shq(j->points) + " 2>&1";
        VideoJob* jp = j.get();
        j->th = std::thread([jp, cmd]() {
            FILE* p = popen(cmd.c_str(), "r");
            if (!p) { std::lock_guard<std::mutex> l(jp->m); jp->log = "não deu para rodar o Python"; jp->finished = true; return; }
            char line[1024];
            while (std::fgets(line, sizeof(line), p)) {
                int a = 0, b = 0;
                float qa = 0, qb = 0, qc = 0;
                int qd = 0;
                if (std::sscanf(line, "PROG %d %d", &a, &b) == 2) { jp->done = a; jp->total = b; continue; }
                if (std::sscanf(line, "QUAL %f %f %f %d", &qa, &qb, &qc, &qd) >= 2) { jp->qa = qa; jp->qb = qb; jp->qc = qc; jp->qd = qd; continue; }
                std::lock_guard<std::mutex> l(jp->m);
                jp->log = line;
            }
            int rc = pclose(p);
            jp->ok = rc == 0 && fs::exists(jp->points);
            jp->finished = true;
        });
        job_ = j;
        status_ = "Analisando o vídeo...";
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (job_) {
        if (!job_->finished) {
            int d = job_->done, t = job_->total;
            char buf[64];
            std::snprintf(buf, sizeof(buf), t > 0 ? "quadro %d de %d" : "começando...", d, t);
            ImGui::ProgressBar(t > 0 ? (float)d / t : 0.0f, ImVec2(-1, 0), buf);
        } else {
            std::lock_guard<std::mutex> l(job_->m);
            ImGui::TextWrapped("%s", job_->log.c_str());
        }
    }
}

void AnimEditor::videoPoll() {
    if (!job_ || !job_->finished || !sk_) return;
    auto j = job_;
    job_.reset();
    if (j->th.joinable()) j->th.join();
    if (!j->ok) {
        status_ = "Falhou a análise do vídeo: " + j->log;
        while (!status_.empty() && status_.back() == '\n') status_.pop_back();
        job_ = j; // mantém a mensagem no painel
        return;
    }
    std::string msg;
    if (!bakeVideoMocap(*sk_, j->points, j->anim, !j->standing, msg)) { status_ = "Erro ao gerar: " + msg; return; }
    AnimClip c;
    if (!c.load(j->anim)) { status_ = "Erro ao abrir a animação gerada"; return; }
    clip_ = c;
    clip_.name = j->name;
    std::snprintf(nameBuf_, sizeof(nameBuf_), "%s", j->name.c_str());
    file_ = j->anim;
    time_ = 0.0f;
    dirty_ = false;
    poseEdited_ = false;
    playing_ = true;
    videoMode_ = false;
    vidAnim_ = j->name;
    loadOverlay(j->points + ".2d");
    qualDetect_ = j->qa;
    qualVis_ = j->qb;
    qualGuess_ = j->qc;
    qualCalib_ = j->qd;
    scanLibrary();
    status_ = "Animação do vídeo pronta (anims/" + j->name + ".anim): edite as chaves e salve";
}

struct AnimEditor::VideoFrames {
    std::thread th;
    std::atomic<bool> ready{false};
    int w = 0, h = 0;
    float fps = 15.0f;
    std::vector<std::vector<unsigned char>> frames;
    ~VideoFrames() { if (th.joinable()) th.join(); }
};

float AnimEditor::vidAspect() const { return vid_ && vid_->ready && vid_->h > 0 ? (float)vid_->w / vid_->h : 0.0f; }

void AnimEditor::loadVideoPreview(const std::string& path) {
    auto v = std::make_shared<VideoFrames>();
    VideoFrames* vp = v.get();
    v->th = std::thread([vp, path]() {
        // tamanho original -> quadros de 320 px de altura no máximo, 15 por segundo
        int W = 0, H = 0;
        if (FILE* p = popen(("ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0:s=x " + shq(path)).c_str(), "r")) {
            if (std::fscanf(p, "%dx%d", &W, &H) != 2) W = H = 0;
            pclose(p);
        }
        if (W <= 0 || H <= 0) { vp->ready = true; return; }
        int h = std::min(H, 320), w = (int)std::lround((float)W * h / H) & ~1;
        std::string cmd = "ffmpeg -v error -i " + shq(path) + " -vf fps=15,scale=" + std::to_string(w) + ":" + std::to_string(h) +
                          " -f rawvideo -pix_fmt rgba - 2>/dev/null";
        FILE* p = popen(cmd.c_str(), "r");
        if (!p) { vp->ready = true; return; }
        const size_t sz = (size_t)w * h * 4;
        std::vector<std::vector<unsigned char>> fr;
        for (int n = 0; n < 15 * 120; ++n) { // até 2 minutos
            std::vector<unsigned char> buf(sz);
            if (std::fread(buf.data(), 1, sz, p) != sz) break;
            fr.push_back(std::move(buf));
        }
        pclose(p);
        vp->w = w; vp->h = h;
        vp->frames = std::move(fr);
        vp->ready = true;
    });
    vid_ = v;
    vidShown_ = -1;
    vidClock_ = 0.0f;
}

void AnimEditor::videoPreview() {
    if (!vid_) return;
    if (!vid_->ready) { ImGui::TextDisabled("Carregando o vídeo..."); return; }
    if (vid_->frames.empty()) { ImGui::TextDisabled("Não deu para abrir o vídeo (ffmpeg instalado?)"); return; }
    const int n = (int)vid_->frames.size();
    float t;
    if (clip_.name == vidAnim_ && !vidAnim_.empty()) t = time_ + vidOffset_; // segue a linha do tempo (pula a calibração)
    else { vidClock_ += ImGui::GetIO().DeltaTime; t = std::fmod(vidClock_, n / vid_->fps); }
    int f = std::clamp((int)(t * vid_->fps), 0, n - 1);
    if (!vidTex_) {
        glGenTextures(1, &vidTex_);
        glBindTexture(GL_TEXTURE_2D, vidTex_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        vidShown_ = -1;
    }
    if (f != vidShown_) {
        glBindTexture(GL_TEXTURE_2D, vidTex_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, vid_->w, vid_->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, vid_->frames[f].data());
        vidShown_ = f;
    }
    float aw = ImGui::GetContentRegionAvail().x;
    float hh = std::min(aw * vid_->h / vid_->w, 260.0f);
    float ww = hh * vid_->w / vid_->h;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (aw - ww) * 0.5f));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Image((ImTextureID)(intptr_t)vidTex_, ImVec2(ww, hh));
    if (showOverlay_ && !overlay_.empty()) {
        // esqueleto que a IA achou neste instante: verde = bem visto, vermelho = chutado (escondido)
        int k = std::clamp((int)std::lround((t - vidOffset_) * ovFps_), 0, (int)overlay_.size() - 1);
        const auto& P = overlay_[k];
        static const int E[][2] = {{11, 12}, {11, 13}, {13, 15}, {12, 14}, {14, 16}, {11, 23}, {12, 24}, {23, 24},
                                   {23, 25}, {25, 27}, {27, 29}, {29, 31}, {27, 31}, {24, 26}, {26, 28}, {28, 30}, {30, 32}, {28, 32}, {0, 11}, {0, 12}};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        auto S = [&](int j) { return ImVec2(p0.x + P[j].x * ww, p0.y + P[j].y * hh); };
        auto col = [](float v) { v = std::clamp((v - 0.3f) / 0.5f, 0.0f, 1.0f); return IM_COL32((int)(255 * (1 - v)), (int)(220 * v + 35), 60, 230); };
        for (auto& e : E) dl->AddLine(S(e[0]), S(e[1]), col(std::min(P[e[0]].z, P[e[1]].z)), 2.0f);
        for (int j : {0, 11, 12, 13, 14, 15, 16, 23, 24, 25, 26, 27, 28}) dl->AddCircleFilled(S(j), 2.5f, col(P[j].z));
    }
    ImGui::TextDisabled("Vídeo: %.1f s / %.1f s", f / vid_->fps, n / vid_->fps);
    if (!overlay_.empty()) {
        ImGui::Checkbox("Mostrar o que a IA viu", &showOverlay_);
        if (qualDetect_ >= 0.0f) {
            float q = qualDetect_ * qualVis_;
            ImVec4 c = q > 0.8f ? ImVec4(0.4f, 0.9f, 0.4f, 1) : q > 0.55f ? ImVec4(0.95f, 0.8f, 0.3f, 1) : ImVec4(0.95f, 0.4f, 0.3f, 1);
            ImGui::TextColored(c, "Confiança: %.0f%% (pessoa achada em %.0f%% dos quadros)", q * 100.0f, qualDetect_ * 100.0f);
            if (qualGuess_ > 0.005f)
                ImGui::TextWrapped("Deduzido (partes que a câmera não viu): %.0f%% — completado pelo movimento antes/depois, "
                                   "pelo outro lado do corpo ou por uma pose relaxada.", qualGuess_ * 100.0f);
            if (qualCalib_ > 0) ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1), "Calibrado pela pose T: %d medidas do corpo", qualCalib_);
            else ImGui::TextDisabled("Dica: comece o vídeo em pose T (girando a câmera em volta) para calibrar o corpo.");
            if (q <= 0.8f) ImGui::TextWrapped("Partes vermelhas foram chutadas (fora do quadro ou escondidas): confira e corrija essas chaves.");
        }
    }
}

void AnimEditor::loadOverlay(const std::string& path) {
    overlay_.clear();
    std::ifstream in(path);
    int n = 0;
    if (!(in >> ovFps_ >> n)) return;
    vidOffset_ = 0.0f;
    std::string rest;
    std::getline(in, rest);
    std::sscanf(rest.c_str(), "%f", &vidOffset_);
    for (int i = 0; i < n; ++i) {
        std::vector<glm::vec3> P(33);
        for (auto& p : P) in >> p.x >> p.y >> p.z;
        if (!in) break;
        overlay_.push_back(std::move(P));
    }
}

// ---------------------------------------------------------------- rig (controles e manipulador)
bool AnimEditor::projC(const glm::vec3& p, glm::vec2& s) const {
    return project(glm::vec3(stageMatrix() * glm::vec4(p, 1.0f)), s.x, s.y);
}

glm::vec3 AnimEditor::ikCtlPos(int k) const {
    if (k < 2) { // mão: um pouco além do punho, na direção dos dedos
        const int h = k == 0 ? HAND_L : HAND_R, f = k == 0 ? FING1_L : FING1_R;
        glm::vec3 a = glm::vec3(globals_[h][3]), b = glm::vec3(globals_[f][3]);
        return a + (b - a) * 0.6f;
    }
    // pé: no chão, embaixo do tornozelo
    const int f = k == 2 ? FOOT_L : FOOT_R;
    glm::vec3 a = glm::vec3(globals_[f][3]);
    return a;
}

int AnimEditor::gizmoKind() const {
    if (selKind_ == 1) return 0;
    if (selKind_ == 2) return gizmoMode_;
    return 1; // osso: só gira (para mover use o controle IK ou o COG)
}

glm::vec3 AnimEditor::gizmoCenter() const {
    if (selKind_ == 1) return ikCtlPos(ik_);
    if (selKind_ == 2) return glm::vec3(globals_[HIPS][3]);
    return glm::vec3(globals_[selBone_][3]);
}

glm::mat3 AnimEditor::gizmoAxes() const {
    if (gizmoKind() == 0) return glm::mat3(1.0f); // mover: eixos do personagem (X lado, Y cima, Z frente)
    const int b = selKind_ == 2 ? HIPS : selBone_;
    glm::mat3 r(globals_[b]);
    for (int i = 0; i < 3; ++i) r[i] = glm::normalize(r[i]);
    return r;
}

float AnimEditor::gizmoLen() const {
    float base = selKind_ == 2 ? 0.32f : (selKind_ == 0 && selBone_ >= FING1_L) ? 0.06f : 0.18f;
    return base * std::clamp(camDist_ / 3.5f, 0.5f, 3.0f);
}

void AnimEditor::ikSolve(const Skeleton& sk, const glm::vec3& target) {
    if (ik_ < 2) {
        const bool right = ik_ == 1;
        const int h = right ? HAND_R : HAND_L, f = right ? FING1_R : FING1_L;
        // o controle fica entre o punho e os dedos: o punho vai para o alvo menos esse pedaço
        glm::vec3 off = (glm::vec3(globals_[f][3]) - glm::vec3(globals_[h][3])) * 0.6f;
        glm::mat4 hm = globals_[h];
        hm[3] = glm::vec4(target - off, 1.0f);
        applyHandTarget(sk, pose_, right, hm, 1.0f);
    } else {
        legTo(sk, pose_, ik_ - 2, target, 1.0f);
    }
}

void AnimEditor::ikKey() {
    static const int arm[2][4] = {{CLAV_L, UARM_L, FARM_L, HAND_L}, {CLAV_R, UARM_R, FARM_R, HAND_R}};
    static const int leg[2][3] = {{THIGH_L, SHIN_L, FOOT_L}, {THIGH_R, SHIN_R, FOOT_R}};
    if (ik_ < 2) for (int b : arm[ik_]) setBoneKey(b, time_, pose_.rot[b]);
    else for (int b : leg[ik_ - 2]) setBoneKey(b, time_, pose_.rot[b]);
}

void AnimEditor::drawRig(ImDrawList* dl, const Skeleton&) const {
    const ImU32 axC[3] = {IM_COL32(235, 60, 60, 255), IM_COL32(90, 220, 70, 255), IM_COL32(70, 130, 255, 255)};
    const ImU32 hot = IM_COL32(255, 230, 60, 255);
    auto P = [&](const glm::vec3& p, ImVec2& o) { glm::vec2 s; bool ok = projC(p, s); o = ImVec2(s.x, s.y); return ok; };
    // COG: anel laranja no chão do quadril
    {
        glm::vec3 h = glm::vec3(globals_[HIPS][3]);
        ImVec2 pts[49];
        bool ok = true;
        for (int k = 0; k <= 48; ++k) {
            float t = k / 48.0f * 6.2831853f;
            ok &= P(glm::vec3(h.x + std::cos(t) * 0.42f, h.y, h.z + std::sin(t) * 0.42f), pts[k]);
        }
        if (ok) dl->AddPolyline(pts, 49, selKind_ == 2 ? hot : IM_COL32(255, 140, 30, 220), 0, selKind_ == 2 ? 3.0f : 2.0f);
    }
    // controles IK: caixas (mãos azul/vermelho como no Maya: esquerda azul, direita vermelha)
    for (int k = 0; k < 4; ++k) {
        ImVec2 s;
        if (!P(ikCtlPos(k), s)) continue;
        const bool sel = selKind_ == 1 && ik_ == k;
        const ImU32 c = sel ? hot : (k % 2 == 0 ? IM_COL32(80, 160, 255, 230) : IM_COL32(255, 80, 80, 230));
        const float r = k < 2 ? 7.0f : 9.0f;
        dl->AddRect(ImVec2(s.x - r, s.y - r), ImVec2(s.x + r, s.y + r), c, 2.0f, 0, sel ? 3.0f : 2.0f);
    }
    // manipulador
    const glm::vec3 c = gizmoCenter();
    const glm::mat3 A = gizmoAxes();
    const float L = gizmoLen();
    ImVec2 cs;
    if (!P(c, cs)) return;
    if (gizmoKind() == 0) {
        for (int i = 0; i < 3; ++i) {
            ImVec2 e;
            if (!P(c + A[i] * L, e)) continue;
            const ImU32 col = gAxis_ == i ? hot : axC[i];
            dl->AddLine(cs, e, col, 3.0f);
            // ponta da seta
            ImVec2 d(e.x - cs.x, e.y - cs.y);
            float l = std::sqrt(d.x * d.x + d.y * d.y);
            if (l > 1.0f) {
                d.x /= l; d.y /= l;
                ImVec2 n(-d.y, d.x);
                dl->AddTriangleFilled(ImVec2(e.x + d.x * 12, e.y + d.y * 12), ImVec2(e.x + n.x * 6, e.y + n.y * 6),
                                      ImVec2(e.x - n.x * 6, e.y - n.y * 6), col);
            }
        }
        dl->AddRectFilled(ImVec2(cs.x - 5, cs.y - 5), ImVec2(cs.x + 5, cs.y + 5), gAxis_ == 3 ? hot : IM_COL32(255, 255, 120, 220));
    } else {
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 u = A[(i + 1) % 3], v = A[(i + 2) % 3];
            ImVec2 pts[49];
            bool ok = true;
            for (int k = 0; k <= 48; ++k) {
                float t = k / 48.0f * 6.2831853f;
                ok &= P(c + (u * std::cos(t) + v * std::sin(t)) * L, pts[k]);
            }
            if (ok) dl->AddPolyline(pts, 49, gAxis_ == i ? hot : axC[i], 0, gAxis_ == i ? 3.5f : 2.2f);
        }
    }
}
