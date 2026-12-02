#include "edit_mesh.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <sstream>

namespace {
// Vira as faces para fora (formas convexas: a normal aponta para longe do centro).
void orientOut(EditMesh& m) {
    glm::vec3 c(0.0f);
    for (const glm::vec3& p : m.v) c += p;
    c /= (float)std::max<size_t>(1, m.v.size());
    for (size_t i = 0; i < m.f.size(); ++i)
        if (glm::dot(m.faceNormal((int)i), m.faceCenter((int)i) - c) < 0.0f) std::reverse(m.f[i].begin(), m.f[i].end());
}
int at(const std::vector<int>& f, int k) { int n = (int)f.size(); return f[((k % n) + n) % n]; }
int find(const std::vector<int>& f, int v) {
    for (size_t i = 0; i < f.size(); ++i) if (f[i] == v) return (int)i;
    return -1;
}
} // namespace

EditMesh EditMesh::cube() {
    EditMesh m;
    m.v = {{-.5f, 0, -.5f}, {.5f, 0, -.5f}, {.5f, 0, .5f}, {-.5f, 0, .5f},
           {-.5f, 1, -.5f}, {.5f, 1, -.5f}, {.5f, 1, .5f}, {-.5f, 1, .5f}};
    m.f = {{0, 1, 2, 3}, {4, 7, 6, 5}, {3, 2, 6, 7}, {1, 0, 4, 5}, {2, 1, 5, 6}, {0, 3, 7, 4}};
    return m;
}

EditMesh EditMesh::sphere() {
    EditMesh m;
    const int rings = 8, segs = 16;
    m.v.push_back({0, 1, 0});
    for (int r = 1; r < rings; ++r) {
        float th = 3.14159265f * r / rings;
        for (int s = 0; s < segs; ++s) {
            float ph = 6.2831853f * s / segs;
            m.v.push_back({0.5f * std::sin(th) * std::cos(ph), 0.5f + 0.5f * std::cos(th), 0.5f * std::sin(th) * std::sin(ph)});
        }
    }
    m.v.push_back({0, 0, 0});
    const int bot = (int)m.v.size() - 1;
    auto id = [&](int r, int s) { return 1 + (r - 1) * segs + (s % segs); };
    for (int s = 0; s < segs; ++s) m.f.push_back({0, id(1, s + 1), id(1, s)});
    for (int r = 1; r < rings - 1; ++r)
        for (int s = 0; s < segs; ++s) m.f.push_back({id(r, s), id(r, s + 1), id(r + 1, s + 1), id(r + 1, s)});
    for (int s = 0; s < segs; ++s) m.f.push_back({bot, id(rings - 1, s), id(rings - 1, s + 1)});
    orientOut(m);
    return m;
}

EditMesh EditMesh::pyramid() {
    EditMesh m;
    m.v = {{-.5f, 0, -.5f}, {.5f, 0, -.5f}, {.5f, 0, .5f}, {-.5f, 0, .5f}, {0, 1, 0}};
    m.f = {{0, 1, 2, 3}, {0, 1, 4}, {1, 2, 4}, {2, 3, 4}, {3, 0, 4}};
    orientOut(m);
    return m;
}

glm::vec3 EditMesh::faceNormal(int fi) const {
    const std::vector<int>& fc = f[fi];
    glm::vec3 n(0.0f);
    for (size_t i = 0; i < fc.size(); ++i) { // Newell
        const glm::vec3& a = v[fc[i]];
        const glm::vec3& b = v[fc[(i + 1) % fc.size()]];
        n += glm::vec3((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
    }
    float l = glm::length(n);
    return l > 1e-9f ? n / l : glm::vec3(0, 1, 0);
}

glm::vec3 EditMesh::faceCenter(int fi) const {
    glm::vec3 c(0.0f);
    for (int i : f[fi]) c += v[i];
    return c / (float)std::max<size_t>(1, f[fi].size());
}

void EditMesh::bounds(glm::vec3& lo, glm::vec3& hi) const {
    lo = glm::vec3(1e9f);
    hi = glm::vec3(-1e9f);
    for (const glm::vec3& p : v) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
    if (v.empty()) lo = hi = glm::vec3(0.0f);
}

void EditMesh::triangulate(std::vector<glm::vec3>& pos, std::vector<glm::vec3>& nrm, std::vector<glm::vec2>& uv,
                           std::vector<unsigned>& idx, bool smooth) const {
    pos.clear(); nrm.clear(); uv.clear(); idx.clear();
    std::vector<glm::vec3> vn;
    if (smooth) {
        vn.assign(v.size(), glm::vec3(0.0f));
        for (size_t i = 0; i < f.size(); ++i) for (int k : f[i]) vn[k] += faceNormal((int)i);
        for (glm::vec3& n : vn) n = glm::length(n) > 1e-9f ? glm::normalize(n) : glm::vec3(0, 1, 0);
    }
    for (size_t i = 0; i < f.size(); ++i) {
        const std::vector<int>& fc = f[i];
        if (fc.size() < 3) continue;
        const glm::vec3 n = faceNormal((int)i);
        // eixos da face para a uv (1 unidade = 1 m)
        glm::vec3 t = std::fabs(n.y) > 0.9f ? glm::vec3(1, 0, 0) : glm::normalize(glm::cross(glm::vec3(0, 1, 0), n));
        glm::vec3 bt = glm::cross(n, t);
        const unsigned base = (unsigned)pos.size();
        for (int k : fc) {
            pos.push_back(v[k]);
            nrm.push_back(smooth ? vn[k] : n);
            uv.push_back({glm::dot(v[k], t), glm::dot(v[k], bt)});
        }
        for (size_t k = 1; k + 1 < fc.size(); ++k) { idx.push_back(base); idx.push_back(base + (unsigned)k); idx.push_back(base + (unsigned)k + 1); }
    }
}

std::vector<std::pair<int, int>> EditMesh::edges() const {
    std::set<std::pair<int, int>> s;
    for (const auto& fc : f)
        for (size_t i = 0; i < fc.size(); ++i) {
            int a = fc[i], b = fc[(i + 1) % fc.size()];
            s.insert({std::min(a, b), std::max(a, b)});
        }
    return {s.begin(), s.end()};
}

std::vector<int> EditMesh::facesOfVerts(const std::vector<int>& verts) const {
    std::set<int> vs(verts.begin(), verts.end());
    std::vector<int> out;
    for (size_t i = 0; i < f.size(); ++i) {
        bool all = true;
        for (int k : f[i]) all &= vs.count(k) > 0;
        if (all) out.push_back((int)i);
    }
    return out;
}

std::vector<int> EditMesh::extrudeFaces(const std::vector<int>& faces, float dist) {
    std::set<int> sel(faces.begin(), faces.end());
    if (sel.empty()) return {};
    // arestas dirigidas das faces escolhidas; borda = a volta (b, a) não está na região
    std::set<std::pair<int, int>> dir;
    glm::vec3 nAvg(0.0f);
    for (int fi : sel) {
        const auto& fc = f[fi];
        for (size_t i = 0; i < fc.size(); ++i) dir.insert({fc[i], fc[(i + 1) % fc.size()]});
        nAvg += faceNormal(fi);
    }
    nAvg = glm::length(nAvg) > 1e-6f ? glm::normalize(nAvg) : glm::vec3(0, 1, 0);
    std::map<int, int> dup;
    for (int fi : sel)
        for (int k : f[fi])
            if (!dup.count(k)) { dup[k] = (int)v.size(); v.push_back(v[k] + nAvg * dist); }
    std::vector<std::vector<int>> walls;
    for (auto [a, b] : dir)
        if (!dir.count({b, a})) walls.push_back({a, b, dup[b], dup[a]});
    for (int fi : sel) for (int& k : f[fi]) k = dup[k];
    for (auto& w : walls) f.push_back(w);
    std::vector<int> out;
    for (auto [o, n] : dup) out.push_back(n);
    return out;
}

bool EditMesh::bevelEdge(int a, int b, float width, int segments) {
    segments = std::clamp(segments, 1, 12);
    int F1 = -1, F2 = -1; // F1 passa a->b, F2 passa b->a
    for (size_t i = 0; i < f.size(); ++i) {
        const auto& fc = f[i];
        int ia = find(fc, a);
        if (ia < 0) continue;
        if (at(fc, ia + 1) == b) F1 = (int)i;
        else if (at(fc, ia - 1) == b) F2 = (int)i;
    }
    if (F1 < 0 || F2 < 0) return false;
    const int c1 = at(f[F1], find(f[F1], a) - 1), d1 = at(f[F1], find(f[F1], b) + 1);
    const int c2 = at(f[F2], find(f[F2], a) + 1), d2 = at(f[F2], find(f[F2], b) - 1);
    const glm::vec3 A = v[a], B = v[b];
    auto off = [&](const glm::vec3& p, int to) {
        glm::vec3 d = v[to] - p;
        float l = glm::length(d);
        return l > 1e-6f ? p + d / l * std::min(width, l * 0.45f) : p;
    };
    const glm::vec3 a1 = off(A, c1), a2 = off(A, c2), b1 = off(B, d1), b2 = off(B, d2);
    std::vector<int> PA, PB; // perfis (de F1 até F2), curva que passa perto do canto
    for (int k = 0; k <= segments; ++k) {
        float t = (float)k / segments;
        auto bez = [&](glm::vec3 p0, glm::vec3 c, glm::vec3 p1) { return (1 - t) * (1 - t) * p0 + 2 * t * (1 - t) * c + t * t * p1; };
        PA.push_back((int)v.size()); v.push_back(bez(a1, A, a2));
        PB.push_back((int)v.size()); v.push_back(bez(b1, B, b2));
    }
    // faces vizinhas (não F1/F2) que tocam a ou b
    for (size_t i = 0; i < f.size(); ++i) {
        if ((int)i == F1 || (int)i == F2) continue;
        std::vector<int>& fc = f[i];
        for (int pass = 0; pass < 2; ++pass) {
            const int vtx = pass == 0 ? a : b;
            int k = find(fc, vtx);
            if (k < 0) continue;
            const int pv = at(fc, k - 1), nx = at(fc, k + 1);
            std::vector<int> rep;
            if (vtx == a) { // ... c2, [An..A0], c1 ...
                if (pv == c2 && nx == c1) rep.assign(PA.rbegin(), PA.rend());
                else if (nx == c1) rep = {PA.front()};
                else if (pv == c2) rep = {PA.back()};
            } else {        // ... d1, [B0..Bn], d2 ...
                if (pv == d1 && nx == d2) rep = PB;
                else if (pv == d1) rep = {PB.front()};
                else if (nx == d2) rep = {PB.back()};
            }
            if (rep.empty()) continue;
            fc.erase(fc.begin() + k);
            fc.insert(fc.begin() + k, rep.begin(), rep.end());
        }
    }
    for (int& k : f[F1]) { if (k == a) k = PA.front(); else if (k == b) k = PB.front(); }
    for (int& k : f[F2]) { if (k == a) k = PA.back(); else if (k == b) k = PB.back(); }
    for (int k = 0; k < segments; ++k) f.push_back({PB[k], PA[k], PA[k + 1], PB[k + 1]});
    removeUnused();
    return true;
}

void EditMesh::removeUnused() {
    std::vector<int> map(v.size(), -1);
    std::vector<glm::vec3> nv;
    for (auto& fc : f)
        for (int& k : fc) {
            if (map[k] < 0) { map[k] = (int)nv.size(); nv.push_back(v[k]); }
            k = map[k];
        }
    v = nv;
}

std::string EditMesh::serialize() const {
    std::ostringstream o;
    o << v.size();
    for (const glm::vec3& p : v) o << " " << p.x << " " << p.y << " " << p.z;
    o << " " << f.size();
    for (const auto& fc : f) {
        o << " " << fc.size();
        for (int k : fc) o << " " << k;
    }
    return o.str();
}

bool EditMesh::parse(const std::string& text) {
    std::istringstream in(text);
    size_t nv = 0, nf = 0;
    if (!(in >> nv) || nv > 200000) return false;
    v.resize(nv);
    for (glm::vec3& p : v) in >> p.x >> p.y >> p.z;
    if (!(in >> nf) || nf > 200000) return false;
    f.resize(nf);
    for (auto& fc : f) {
        size_t k = 0;
        in >> k;
        if (k > 64) return false;
        fc.resize(k);
        for (int& i : fc) { in >> i; if (i < 0 || i >= (int)nv) return false; }
    }
    return (bool)in || in.eof();
}
