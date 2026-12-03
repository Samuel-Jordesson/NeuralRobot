// Formas do editor (esfera, cubo, pirâmide) e modo de edição da malha no estilo do Blender:
// Tab entra/sai; 1/2/3 vértice/aresta/face; G move, S escala, E extruda, Ctrl+B chanfra (bevel);
// X/Y/Z travam o eixo; clique confirma; botão direito ou Esc cancela.
#include "free_editor.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace {
bool kd(GLFWwindow* w, int k) { return glfwGetKey(w, k) == GLFW_PRESS; }
float segD(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    glm::vec2 ab = b - a;
    float t = glm::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}
const char* kShapeNames[3] = {"Esfera", "Cubo", "Piramide"};
} // namespace

bool FreeEditor::projW(const glm::vec3& p, glm::vec2& out) const {
    glm::vec4 cl = proj_ * view_ * glm::vec4(p, 1.0f);
    if (cl.w < 0.05f) return false;
    out = glm::vec2((cl.x / cl.w * 0.5f + 0.5f) * winW_, (0.5f - cl.y / cl.w * 0.5f) * winH_);
    return true;
}

void FreeEditor::addShape(Context& c, int type, const glm::vec3& at) {
    ShapePlace s;
    s.mesh = type == 0 ? EditMesh::sphere() : type == 1 ? EditMesh::cube() : EditMesh::pyramid();
    s.smooth = type == 0;
    s.pos = at;
    int n = 1;
    auto taken = [&](const std::string& nm) {
        for (auto& o : c.layout.shapes) if (o.name == nm) return true;
        return false;
    };
    do s.name = std::string(kShapeNames[type]) + "_" + std::to_string(n++);
    while (taken(s.name));
    c.layout.shapes.push_back(s);
    kind_ = Shape;
    idx_ = (int)c.layout.shapes.size() - 1;
    extra_.clear();
    editMesh_ = false;
    dirty_ = true;
    status_ = "Adicionado: " + s.name + " (G mover, R girar, S escala; Tab edita vértices, arestas e faces)";
}

std::vector<int> FreeEditor::selVerts(Context& c) const {
    std::set<int> s;
    if (selMode_ == 0) s.insert(selV_.begin(), selV_.end());
    else if (selMode_ == 1) for (auto [a, b] : selE_) { s.insert(a); s.insert(b); }
    else {
        const EditMesh& m = c.layout.shapes[idx_].mesh;
        for (int fi : selF_) if (fi < (int)m.f.size()) s.insert(m.f[fi].begin(), m.f[fi].end());
    }
    return std::vector<int>(s.begin(), s.end());
}

std::vector<int> FreeEditor::selFacesAny(Context& c) const {
    if (selMode_ == 2) return selF_;
    return c.layout.shapes[idx_].mesh.facesOfVerts(selVerts(c));
}

void FreeEditor::shapeEditPick(GLFWwindow*, Context& c, float mx, float my, bool add) {
    ShapePlace& sp = c.layout.shapes[idx_];
    const glm::mat4 M = sp.matrix();
    const glm::vec2 m(mx, my);
    auto W = [&](int i) { return glm::vec3(M * glm::vec4(sp.mesh.v[i], 1.0f)); };
    if (selMode_ == 0) {
        int best = -1;
        float bd = 14.0f;
        for (int i = 0; i < (int)sp.mesh.v.size(); ++i) {
            glm::vec2 s;
            if (projW(W(i), s) && glm::length(s - m) < bd) { bd = glm::length(s - m); best = i; }
        }
        if (!add) selV_.clear();
        if (best >= 0) {
            auto it = std::find(selV_.begin(), selV_.end(), best);
            if (it != selV_.end()) selV_.erase(it); else selV_.push_back(best);
        }
    } else if (selMode_ == 1) {
        std::pair<int, int> best{-1, -1};
        float bd = 9.0f;
        for (auto e : sp.mesh.edges()) {
            glm::vec2 a, b;
            if (!projW(W(e.first), a) || !projW(W(e.second), b)) continue;
            float d = segD(m, a, b);
            if (d < bd) { bd = d; best = e; }
        }
        if (!add) selE_.clear();
        if (best.first >= 0) {
            auto it = std::find(selE_.begin(), selE_.end(), best);
            if (it != selE_.end()) selE_.erase(it); else selE_.push_back(best);
        }
    } else {
        Ray r = rayAt(mx, my);
        int best = -1;
        float bt = 1e30f;
        for (int fi = 0; fi < (int)sp.mesh.f.size(); ++fi) {
            const auto& fc = sp.mesh.f[fi];
            for (size_t k = 1; k + 1 < fc.size(); ++k) {
                glm::vec3 a = W(fc[0]), b = W(fc[k]), cc = W(fc[k + 1]);
                glm::vec3 e1 = b - a, e2 = cc - a, pv = glm::cross(r.d, e2);
                float det = glm::dot(e1, pv);
                if (std::fabs(det) < 1e-9f) continue;
                glm::vec3 tv = r.o - a;
                float u = glm::dot(tv, pv) / det;
                if (u < 0 || u > 1) continue;
                glm::vec3 qv = glm::cross(tv, e1);
                float w = glm::dot(r.d, qv) / det;
                if (w < 0 || u + w > 1) continue;
                float t = glm::dot(e2, qv) / det;
                if (t > 0 && t < bt) { bt = t; best = fi; }
            }
        }
        if (!add) selF_.clear();
        if (best >= 0) {
            auto it = std::find(selF_.begin(), selF_.end(), best);
            if (it != selF_.end()) selF_.erase(it); else selF_.push_back(best);
        }
    }
}

void FreeEditor::startEditOp(Context& c, int op) {
    if (kind_ != Shape || idx_ < 0) return;
    EditMesh& m = c.layout.shapes[idx_].mesh;
    opOrig_ = m;
    opAxis_ = -1;
    opMx0_ = lastMx_;
    opMy0_ = lastMy_;
    if (op == 4) { // bevel: arestas escolhidas (ou as que ligam vértices escolhidos)
        opEdges_.clear();
        std::vector<std::pair<int, int>> es;
        if (selMode_ == 1) es = selE_;
        else {
            std::vector<int> vs = selVerts(c);
            std::set<int> in(vs.begin(), vs.end());
            for (auto e : m.edges()) if (in.count(e.first) && in.count(e.second)) es.push_back(e);
        }
        for (auto [a, b] : es) opEdges_.push_back({m.v[a], m.v[b]});
        if (opEdges_.empty()) { status_ = "Bevel: escolha uma aresta (tecla 2 e clique na linha)"; return; }
        editOp_ = 4;
        applyBevel(c, bevelWidth_);
        status_ = "Bevel: mova o mouse para a largura, rodinha não; clique confirma, botão direito cancela";
        return;
    }
    if (op == 3) { // extrudar
        std::vector<int> faces = selFacesAny(c);
        if (!faces.empty()) {
            glm::vec3 n(0.0f);
            for (int fi : faces) n += m.faceNormal(fi);
            opNormal_ = glm::length(n) > 1e-6f ? glm::normalize(n) : glm::vec3(0, 1, 0);
            opVerts_ = m.extrudeFaces(faces, 0.0f);
            if (selMode_ == 0) selV_ = opVerts_;
            else if (selMode_ == 1) { // arestas das faces extrudadas
                selE_.clear();
                std::set<int> in(opVerts_.begin(), opVerts_.end());
                for (auto e : m.edges()) if (in.count(e.first) && in.count(e.second)) selE_.push_back(e);
            }
        } else { // vértice sozinho: puxa para fora pela normal (vira ponta)
            opVerts_ = selVerts(c);
            if (opVerts_.empty()) { status_ = "Extrudar: escolha vértices ou faces"; return; }
            glm::vec3 n(0.0f);
            std::set<int> in(opVerts_.begin(), opVerts_.end());
            for (int fi = 0; fi < (int)m.f.size(); ++fi)
                for (int k : m.f[fi]) if (in.count(k)) { n += m.faceNormal(fi); break; }
            opNormal_ = glm::length(n) > 1e-6f ? glm::normalize(n) : glm::vec3(0, 1, 0);
        }
        opBase_ = m;
        editOp_ = 3;
        status_ = "Extrudar: mova o mouse; clique confirma, botão direito cancela";
        return;
    }
    opVerts_ = selVerts(c);
    if (opVerts_.empty()) { status_ = "Escolha vértices, arestas ou faces primeiro"; return; }
    opBase_ = m;
    editOp_ = op;
    status_ = std::string(op == 1 ? "Mover" : "Escala") + ": X/Y/Z trava o eixo; clique confirma, botão direito cancela";
}

bool FreeEditor::applyBevel(Context& c, float width) {
    EditMesh m = opOrig_;
    int done = 0;
    auto findV = [&](const glm::vec3& p) {
        for (int i = 0; i < (int)m.v.size(); ++i) if (glm::length(m.v[i] - p) < 1e-5f) return i;
        return -1;
    };
    for (auto& [pa, pb] : opEdges_) {
        int a = findV(pa), b = findV(pb);
        if (a < 0 || b < 0) continue;
        if (m.bevelEdge(a, b, width, bevelSeg_) || m.bevelEdge(b, a, width, bevelSeg_)) ++done;
    }
    c.layout.shapes[idx_].mesh = m;
    return done > 0;
}

FreeEditor::Result FreeEditor::shapeEditUpdate(GLFWwindow* win, Context& c, bool inView, bool lmbPress, bool rmbPress, double mx,
                                               double my, const std::function<bool(int)>& pressed) {
    Result res = Result::None;
    if (idx_ < 0 || idx_ >= (int)c.layout.shapes.size()) { editMesh_ = false; return res; }
    ShapePlace& sp = c.layout.shapes[idx_];
    const glm::mat4 M = sp.matrix(), Mi = glm::inverse(M);
    const bool rmb = kd(win, GLFW_MOUSE_BUTTON_RIGHT) || glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    const bool ctrl = kd(win, GLFW_KEY_LEFT_CONTROL) || kd(win, GLFW_KEY_RIGHT_CONTROL);
    const bool shift = kd(win, GLFW_KEY_LEFT_SHIFT) || kd(win, GLFW_KEY_RIGHT_SHIFT);

    if (editOp_ != 0) {
        if (pressed(GLFW_KEY_X)) opAxis_ = opAxis_ == 0 ? -1 : 0;
        if (pressed(GLFW_KEY_Y)) opAxis_ = opAxis_ == 1 ? -1 : 1;
        if (pressed(GLFW_KEY_Z)) opAxis_ = opAxis_ == 2 ? -1 : 2;
        // centro dos vértices que se mexem (mundo) e escala pixel -> metro nessa distância
        glm::vec3 C(0.0f);
        const std::vector<int>& vs = opVerts_;
        if (editOp_ != 4) {
            for (int k : vs) C += opBase_.v[k];
            C /= (float)std::max<size_t>(1, vs.size());
        }
        const glm::vec3 Cw = glm::vec3(M * glm::vec4(C, 1.0f));
        const float dist = std::max(0.3f, glm::length(cam_ - Cw));
        const float pxm = 2.0f * dist * std::tan(glm::radians(30.0f)) / std::max(1.0f, winH_);
        const float dx = (float)(mx - opMx0_), dy = (float)(my - opMy0_);
        const glm::mat3 iv = glm::inverse(glm::mat3(view_));
        EditMesh& m = sp.mesh;
        if (editOp_ == 1) {
            glm::vec3 dw = iv * glm::vec3(dx * pxm, -dy * pxm, 0.0f);
            if (opAxis_ >= 0) { // eixo do mundo: ponto do eixo mais perto do raio do mouse
                glm::vec3 ax(0.0f);
                ax[opAxis_] = 1.0f;
                Ray r = rayAt((float)mx, (float)my);
                Ray r0 = rayAt((float)opMx0_, (float)opMy0_);
                auto along = [&](const Ray& rr) {
                    glm::vec3 w0 = Cw - rr.o;
                    float b = glm::dot(ax, rr.d), den = 1.0f - b * b;
                    if (den < 1e-4f) return 0.0f;
                    return (b * glm::dot(rr.d, w0) - glm::dot(ax, w0)) / den;
                };
                dw = ax * (along(r) - along(r0));
            }
            glm::vec3 dl = glm::mat3(Mi) * dw;
            m = opBase_;
            for (int k : vs) m.v[k] += dl;
        } else if (editOp_ == 2) {
            glm::vec2 cs;
            float f = 1.0f;
            if (projW(Cw, cs)) {
                float d0 = glm::length(glm::vec2((float)opMx0_, (float)opMy0_) - cs), d1 = glm::length(glm::vec2((float)mx, (float)my) - cs);
                f = d0 > 4.0f ? d1 / d0 : 1.0f + dx * 0.01f;
            }
            glm::vec3 k3(opAxis_ < 0 || opAxis_ == 0 ? f : 1.0f, opAxis_ < 0 || opAxis_ == 1 ? f : 1.0f, opAxis_ < 0 || opAxis_ == 2 ? f : 1.0f);
            m = opBase_;
            for (int k : vs) m.v[k] = C + (opBase_.v[k] - C) * k3;
        } else if (editOp_ == 3) {
            glm::vec2 a, b;
            float t = 0.0f;
            const glm::vec3 nw = glm::mat3(M) * opNormal_;
            if (projW(Cw, a) && projW(Cw + nw, b) && glm::length(b - a) > 1.0f) {
                glm::vec2 d = b - a;
                t = glm::dot(glm::vec2(dx, dy), d) / glm::dot(d, d);
            } else t = -dy * pxm;
            m = opBase_;
            for (int k : vs) m.v[k] += opNormal_ * t;
        } else if (editOp_ == 4) {
            float w = std::clamp(bevelWidth_ + dx * pxm * 0.5f, 0.002f, 5.0f);
            applyBevel(c, w);
            opMx0_ = mx; // largura acumula no valor guardado
            bevelWidth_ = w;
        }
        const bool lmbDown = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        if ((lmbPress && inView) || (opDrag_ && !lmbDown)) {
            opDrag_ = false;
            editOp_ = 0;
            dirty_ = true;
            if (selMode_ == 0) selV_.erase(std::remove_if(selV_.begin(), selV_.end(), [&](int k) { return k >= (int)m.v.size(); }), selV_.end());
            selF_.erase(std::remove_if(selF_.begin(), selF_.end(), [&](int k) { return k >= (int)m.f.size(); }), selF_.end());
            if (selMode_ == 1 && opEdges_.size()) selE_.clear();
            status_ = "Pronto (lembre de salvar)";
            res = Result::Rebuild;
        } else if (rmbPress || pressed(GLFW_KEY_ESCAPE)) {
            m = opOrig_;
            editOp_ = 0;
            opDrag_ = false;
            status_ = "Cancelado";
        }
        return res;
    }

    if (!rmb) {
        if (pressed(GLFW_KEY_1)) { selMode_ = 0; status_ = "Vértices"; }
        if (pressed(GLFW_KEY_2)) { selMode_ = 1; status_ = "Arestas (clique na linha; Ctrl+B faz bevel)"; }
        if (pressed(GLFW_KEY_3)) { selMode_ = 2; status_ = "Faces (E extruda)"; }
        if (pressed(GLFW_KEY_A)) { // tudo / nada
            bool any = !selV_.empty() || !selE_.empty() || !selF_.empty();
            selV_.clear(); selE_.clear(); selF_.clear();
            if (!any) {
                if (selMode_ == 0) for (int i = 0; i < (int)sp.mesh.v.size(); ++i) selV_.push_back(i);
                else if (selMode_ == 1) selE_ = sp.mesh.edges();
                else for (int i = 0; i < (int)sp.mesh.f.size(); ++i) selF_.push_back(i);
            }
        }
        if (pressed(GLFW_KEY_G)) startEditOp(c, 1);
        if (pressed(GLFW_KEY_S)) startEditOp(c, 2);
        if (pressed(GLFW_KEY_E)) startEditOp(c, 3);
        if (pressed(GLFW_KEY_B) && ctrl) startEditOp(c, 4);
        if (pressed(GLFW_KEY_DELETE) || (pressed(GLFW_KEY_X) && !ctrl)) {
            std::vector<int> fs = selFacesAny(c);
            if (!fs.empty() && fs.size() < sp.mesh.f.size()) {
                std::sort(fs.rbegin(), fs.rend());
                for (int fi : fs) sp.mesh.f.erase(sp.mesh.f.begin() + fi);
                sp.mesh.removeUnused();
                selV_.clear(); selE_.clear(); selF_.clear();
                dirty_ = true;
                res = Result::Rebuild;
                status_ = "Faces apagadas";
            }
        }
        if (pressed(GLFW_KEY_ESCAPE)) { editMesh_ = false; status_ = "Modo objeto"; }
    }
    if (lmbPress && inView && !rmb) {
        // clique na seta do gizmo: move o que está selecionado (vértice/aresta/face) nesse eixo, sem desmarcar
        const bool anySel = !selV_.empty() || !selE_.empty() || !selF_.empty();
        const int ax = anySel ? gizmoPick((float)mx, (float)my, c) : -1;
        if (ax >= 0) {
            startEditOp(c, 1);
            if (editOp_ == 1) {
                opAxis_ = ax < 3 ? ax : -1;
                opDrag_ = true;
            }
        } else shapeEditPick(win, c, (float)mx, (float)my, shift);
    }
    (void)M;
    return res;
}

void FreeEditor::shapeEditOverlay(ImDrawList* dl, Context& c) {
    if (kind_ != Shape || idx_ < 0 || idx_ >= (int)c.layout.shapes.size()) return;
    const ShapePlace& sp = c.layout.shapes[idx_];
    const glm::mat4 M = sp.matrix();
    std::vector<glm::vec2> s(sp.mesh.v.size());
    std::vector<char> ok(sp.mesh.v.size());
    for (size_t i = 0; i < sp.mesh.v.size(); ++i) ok[i] = projW(glm::vec3(M * glm::vec4(sp.mesh.v[i], 1.0f)), s[i]);
    const ImU32 orange = IM_COL32(255, 160, 40, 255);
    if (!editMesh_) { // só o contorno da forma escolhida
        for (auto [a, b] : sp.mesh.edges())
            if (ok[a] && ok[b]) dl->AddLine(ImVec2(s[a].x, s[a].y), ImVec2(s[b].x, s[b].y), IM_COL32(255, 160, 40, 150), 1.2f);
        return;
    }
    // faces escolhidas
    if (selMode_ == 2)
        for (int fi : selF_) {
            if (fi >= (int)sp.mesh.f.size()) continue;
            std::vector<ImVec2> pts;
            bool all = true;
            for (int k : sp.mesh.f[fi]) { all &= ok[k] != 0; pts.push_back(ImVec2(s[k].x, s[k].y)); }
            if (all && pts.size() >= 3) dl->AddConvexPolyFilled(pts.data(), (int)pts.size(), IM_COL32(255, 150, 30, 70));
        }
    std::set<int> sv;
    if (selMode_ == 0) sv.insert(selV_.begin(), selV_.end());
    std::set<std::pair<int, int>> se(selE_.begin(), selE_.end());
    if (selMode_ == 2)
        for (int fi : selF_) if (fi < (int)sp.mesh.f.size()) {
            const auto& fc = sp.mesh.f[fi];
            for (size_t i = 0; i < fc.size(); ++i) {
                int a = fc[i], b = fc[(i + 1) % fc.size()];
                se.insert({std::min(a, b), std::max(a, b)});
            }
        }
    for (auto e : sp.mesh.edges()) {
        if (!ok[e.first] || !ok[e.second]) continue;
        bool sel = se.count(e) || (sv.count(e.first) && sv.count(e.second));
        dl->AddLine(ImVec2(s[e.first].x, s[e.first].y), ImVec2(s[e.second].x, s[e.second].y),
                    sel ? orange : IM_COL32(20, 20, 24, 220), sel ? 2.4f : 1.2f);
    }
    if (selMode_ == 0)
        for (size_t i = 0; i < s.size(); ++i)
            if (ok[i]) dl->AddCircleFilled(ImVec2(s[i].x, s[i].y), sv.count((int)i) ? 4.5f : 3.0f,
                                           sv.count((int)i) ? orange : IM_COL32(15, 15, 15, 230));
}

void FreeEditor::shapeSideMenu(Context& c) {
    if (kind_ != Shape || idx_ < 0 || idx_ >= (int)c.layout.shapes.size() || playing_) return;
    ImGuiIO& io = ImGui::GetIO();
    const Rect vr = viewRect(io.DisplaySize.x, io.DisplaySize.y);
    ImGui::SetNextWindowPos(ImVec2(vr.x0 + 8, vr.y0 + 46));
    ImGui::SetNextWindowBgAlpha(0.82f);
    ImGui::Begin("##menuforma", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing);
    const ImVec2 bs(112, 0);
    auto modeBtn = [&](const char* t, bool on) {
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.5f, 0.12f, 0.9f));
        bool r = ImGui::Button(t, bs);
        if (on) ImGui::PopStyleColor();
        return r;
    };
    ImGui::TextDisabled("Modo");
    if (modeBtn("Objeto", !editMesh_)) { editMesh_ = false; editOp_ = 0; }
    if (modeBtn("Vértice  1", editMesh_ && selMode_ == 0)) { editMesh_ = true; selMode_ = 0; }
    if (modeBtn("Aresta   2", editMesh_ && selMode_ == 1)) { editMesh_ = true; selMode_ = 1; }
    if (modeBtn("Face     3", editMesh_ && selMode_ == 2)) { editMesh_ = true; selMode_ = 2; }
    if (editMesh_) {
        ImGui::Separator();
        ImGui::TextDisabled("Ferramentas");
        if (modeBtn("Mover  G", editOp_ == 1)) startEditOp(c, 1);
        if (modeBtn("Escala  S", editOp_ == 2)) startEditOp(c, 2);
        if (modeBtn("Extrudar  E", editOp_ == 3)) startEditOp(c, 3);
        if (modeBtn("Bevel  Ctrl+B", editOp_ == 4)) startEditOp(c, 4);
        if (ImGui::Button("Apagar faces  X", bs)) {
            std::vector<int> fs = selFacesAny(c);
            EditMesh& m = c.layout.shapes[idx_].mesh;
            if (!fs.empty() && fs.size() < m.f.size()) {
                std::sort(fs.rbegin(), fs.rend());
                for (int fi : fs) m.f.erase(m.f.begin() + fi);
                m.removeUnused();
                selV_.clear(); selE_.clear(); selF_.clear();
                dirty_ = true;
            }
        }
        if (ImGui::Button("Tudo / nada  A", bs)) {
            bool any = !selV_.empty() || !selE_.empty() || !selF_.empty();
            selV_.clear(); selE_.clear(); selF_.clear();
            const EditMesh& m = c.layout.shapes[idx_].mesh;
            if (!any) {
                if (selMode_ == 0) for (int i = 0; i < (int)m.v.size(); ++i) selV_.push_back(i);
                else if (selMode_ == 1) selE_ = m.edges();
                else for (int i = 0; i < (int)m.f.size(); ++i) selF_.push_back(i);
            }
        }
    }
    ImGui::End();
}

void FreeEditor::shapeDetails(Context& c, bool& edited, bool& finished) {
    ShapePlace& s = c.layout.shapes[idx_];
    auto track = [&](bool changed) {
        edited |= changed;
        finished |= ImGui::IsItemDeactivatedAfterEdit();
    };
    auto section = [](const char* t) {
        ImGui::Spacing();
        return ImGui::CollapsingHeader(t, ImGuiTreeNodeFlags_DefaultOpen);
    };
    if (section("Transformação")) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s", s.name.c_str());
        if (ImGui::InputText("Nome", buf, sizeof buf)) { s.name = buf; edited = true; }
        track(ImGui::DragFloat3("Posição", &s.pos.x, 0.01f));
        track(ImGui::DragFloat3("Rotação (°)", &s.rot.x, 0.5f));
        glm::vec3 lo, hi;
        s.mesh.bounds(lo, hi);
        glm::vec3 base = glm::max(hi - lo, glm::vec3(1e-4f)), size = base * s.scale;
        const char* nm[3] = {"Largura (m)", "Altura (m)", "Profundidade (m)"};
        for (int k = 0; k < 3; ++k) {
            float v = size[k];
            bool ch = ImGui::DragFloat(nm[k], &v, 0.01f, 0.01f, 500.0f, "%.3f");
            track(ch);
            if (ch) s.scale[k] = std::max(0.01f, v) / base[k];
        }
        float uni = 1.0f;
        ImGui::SetNextItemWidth(-90.0f);
        if (ImGui::DragFloat("Escala geral", &uni, 0.005f, 0.1f, 10.0f, "x%.2f") && uni > 0.0f) { s.scale *= uni; edited = true; }
        finished |= ImGui::IsItemDeactivatedAfterEdit();
    }
    if (section("Material")) {
        track(ImGui::ColorEdit3("Cor", &s.color.x));
        track(ImGui::SliderFloat("Aspereza", &s.rough, 0.02f, 1.0f));
        track(ImGui::SliderFloat("Metal", &s.metal, 0.0f, 1.0f));
        if (ImGui::Checkbox("Sombreamento suave", &s.smooth)) edited = true;
        if (ImGui::Checkbox("Colisão (sólido)", &s.collide)) finished = true;
    }
    if (section("Malha (como no Blender)")) {
        ImGui::TextDisabled("%zu vértices, %zu faces", s.mesh.v.size(), s.mesh.f.size());
        if (ImGui::Button(editMesh_ ? "Sair da edição (Tab)" : "Editar malha (Tab)", ImVec2(-1, 0))) {
            editMesh_ = !editMesh_;
            editOp_ = 0;
        }
        if (editMesh_) {
            ImGui::RadioButton("Vértice", &selMode_, 0); ImGui::SameLine();
            ImGui::RadioButton("Aresta", &selMode_, 1); ImGui::SameLine();
            ImGui::RadioButton("Face", &selMode_, 2);
            ImGui::TextDisabled("Selecionados: %zu", selMode_ == 0 ? selV_.size() : selMode_ == 1 ? selE_.size() : selF_.size());
            ImGui::TextWrapped("Clique na vista para escolher (Shift junta). G move, S escala, E extruda, X/Y/Z trava o eixo.");
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("Bevel (chanfro)");
        ImGui::DragFloat("Largura##bev", &bevelWidth_, 0.002f, 0.002f, 5.0f, "%.3f m");
        ImGui::SliderInt("Segmentos", &bevelSeg_, 1, 8);
        if (ImGui::Button("Aplicar bevel nas arestas escolhidas", ImVec2(-1, 0))) {
            if (!editMesh_ || selMode_ != 1 || selE_.empty()) status_ = "Entre na edição (Tab), tecla 2 e clique na aresta";
            else {
                startEditOp(c, 4);
                editOp_ = 0;
                selE_.clear();
                finished = true;
            }
        }
        if (ImGui::Button("Extrudar seleção 0,25 m", ImVec2(-1, 0)) && editMesh_) {
            std::vector<int> fs = selFacesAny(c);
            if (!fs.empty()) { s.mesh.extrudeFaces(fs, 0.25f); finished = true; }
        }
        if (ImGui::Button("Voltar ao formato original", ImVec2(-1, 0))) {
            std::string b = s.name.substr(0, s.name.find('_'));
            s.mesh = b == "Esfera" ? EditMesh::sphere() : b == "Piramide" ? EditMesh::pyramid() : EditMesh::cube();
            selV_.clear(); selE_.clear(); selF_.clear();
            finished = true;
        }
    }
    ImGui::Spacing();
    if (ImGui::Button("Duplicar (Shift+D)")) { duplicateGroup(c); finished = true; }
    ImGui::SameLine();
    if (ImGui::Button("Remover (Delete)") && removeSelected(c)) finished = true;
    if (edited) dirty_ = true;
}

// Botões da barra: esfera, cubo e pirâmide. Clique põe na frente da câmera; arrastar para a vista solta no mouse.
void FreeEditor::shapeToolbar(Context& c, Result& res, float bh) {
    ImGuiIO& io = ImGui::GetIO();
    for (int t = 0; t < 3; ++t) {
        ImGui::SameLine(0, t == 0 ? 0 : 4);
        ImGui::PushID(100 + t);
        const float w = bh * 0.95f;
        ImVec2 p = ImGui::GetCursorScreenPos();
        bool clicked = ImGui::InvisibleButton("forma", ImVec2(w, bh));
        bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hov || act) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + bh), IM_COL32(255, 255, 255, act ? 34 : 20), 8.0f);
        const ImVec2 cc(p.x + w * 0.5f, p.y + bh * 0.40f);
        const float r = bh * 0.19f;
        const ImU32 wcol = IM_COL32(240, 240, 240, 255);
        if (t == 0) {
            dl->AddCircle(cc, r, wcol, 32, 1.6f);
            dl->AddEllipse(cc, ImVec2(r, r * 0.35f), wcol, 0.0f, 32, 1.0f);
        } else if (t == 1) {
            dl->AddRect(ImVec2(cc.x - r, cc.y - r * 0.7f), ImVec2(cc.x + r * 0.7f, cc.y + r), wcol, 0.0f, 0, 1.6f);
            dl->AddLine(ImVec2(cc.x - r, cc.y - r * 0.7f), ImVec2(cc.x - r * 0.7f, cc.y - r), wcol, 1.4f);
            dl->AddLine(ImVec2(cc.x + r * 0.7f, cc.y - r * 0.7f), ImVec2(cc.x + r, cc.y - r), wcol, 1.4f);
            dl->AddLine(ImVec2(cc.x + r * 0.7f, cc.y + r), ImVec2(cc.x + r, cc.y + r * 0.7f), wcol, 1.4f);
            dl->AddLine(ImVec2(cc.x - r * 0.7f, cc.y - r), ImVec2(cc.x + r, cc.y - r), wcol, 1.4f);
            dl->AddLine(ImVec2(cc.x + r, cc.y - r), ImVec2(cc.x + r, cc.y + r * 0.7f), wcol, 1.4f);
        } else {
            dl->AddTriangle(ImVec2(cc.x, cc.y - r), ImVec2(cc.x - r, cc.y + r * 0.8f), ImVec2(cc.x + r, cc.y + r * 0.8f), wcol, 1.6f);
            dl->AddLine(ImVec2(cc.x, cc.y - r), ImVec2(cc.x + r * 0.25f, cc.y + r * 0.8f), wcol, 1.0f);
        }
        const char* lb = t == 0 ? "Esfera" : t == 1 ? "Cubo" : "Pirâmide";
        ImVec2 ts = ImGui::CalcTextSize(lb);
        dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, p.y + bh * 0.68f), IM_COL32(200, 200, 200, 255), lb);
        if (hov) ImGui::SetTooltip("%s: clique põe na frente da câmera, ou segure e arraste para a vista", lb);
        if (act && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) dragShape_ = t;
        if (clicked && dragShape_ < 0) {
            glm::vec3 f(std::sin(yaw_), 0.0f, std::cos(yaw_)), at;
            Ray ray{cam_, glm::normalize(f * 3.0f + glm::vec3(0.0f, -1.2f, 0.0f))};
            if (!groundHit(ray, c, at)) at = glm::vec3(cam_.x, 0.0f, cam_.z) + f * 3.0f;
            addShape(c, t, at);
            res = Result::Rebuild;
        }
        ImGui::PopID();
    }
    if (dragShape_ >= 0) { // arrastando: mostra onde cai; solta na vista
        const Rect vr = viewRect(io.DisplaySize.x, io.DisplaySize.y);
        const bool overView = io.MousePos.x > vr.x0 && io.MousePos.x < vr.x1 && io.MousePos.y > vr.y0 && io.MousePos.y < vr.y1;
        Ray ray = rayAt(io.MousePos.x, io.MousePos.y);
        glm::vec3 at, n;
        bool hit = surfaceHit(ray, c, at, n) || groundHit(ray, c, at);
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddCircleFilled(io.MousePos, 7.0f, IM_COL32(255, 160, 40, 200));
        fg->AddText(ImVec2(io.MousePos.x + 12, io.MousePos.y - 6), IM_COL32(255, 255, 255, 255), kShapeNames[dragShape_]);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (overView && hit) { addShape(c, dragShape_, at); res = Result::Rebuild; }
            dragShape_ = -1;
        }
    }
}
