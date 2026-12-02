#include "gun_tuning.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

#if !GA_EDITOR
#include "weapons_baked.h"
#endif

namespace {

std::map<std::string, GunTuning>& table() {
    static std::map<std::string, GunTuning> t;
    return t;
}

const char* kKeys[] = {"aim", "carry", "slot0", "slot1", "slot2"};

GunOffset* field(GunTuning& t, const std::string& key) {
    if (key == "aim") return &t.aim;
    if (key == "carry") return &t.carry;
    for (int s = 0; s < kSlotCount; ++s)
        if (key == kKeys[2 + s]) return &t.body[s];
    return nullptr;
}

void parse(std::istream& in) {
    table().clear();
    armAimCfg() = ArmAimCfg();
    std::string line, section;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            section = line.substr(1, line.find(']') - 1);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos || section.empty()) continue;
        std::string key = line.substr(0, eq);
        while (!key.empty() && key.back() == ' ') key.pop_back();
        if (section == "braco") { // arm = ombro(2) cotovelo(2) pulso(3) dedos polegar esticar
            if (key != "arm") continue;
            ArmAimCfg& c = armAimCfg();
            std::istringstream v(line.substr(eq + 1));
            v >> c.shoulder.x >> c.shoulder.y >> c.elbow.x >> c.elbow.y >> c.wrist.x >> c.wrist.y >> c.wrist.z >> c.fingers >>
                c.thumb >> c.stretch;
            continue;
        }
        if (key.rfind("sway", 0) == 0 && key.size() == 5) { // swayN = ligado ponto deslocamento firmeza amortecimento força máx
            int sl = key[4] - '0';
            if (sl < 0 || sl >= kSlotCount) continue;
            GunSwayCfg& c = table()[section].sway[sl];
            int on = 1;
            std::istringstream v(line.substr(eq + 1));
            v >> on >> c.pivot >> c.along >> c.stiff >> c.damp >> c.force >> c.maxDeg;
            c.on = on != 0;
            continue;
        }
        GunOffset* o = field(table()[section], key);
        if (!o) continue;
        std::istringstream v(line.substr(eq + 1));
        v >> o->move.x >> o->move.y >> o->move.z >> o->turn.x >> o->turn.y >> o->turn.z;
    }
}

} // namespace

ArmAimCfg& armAimCfg() {
    static ArmAimCfg c;
    return c;
}

GunTuning& gunTuning(const GunDef& d) { return table()[d.name]; }

glm::mat4 applyGunOffset(const glm::mat4& gun, const GunDef& d, const GunOffset& o) {
    if (o.isZero()) return gun;
    // frente = -X (cano), direita = -Z no espaço canônico
    glm::vec3 t(-o.move.x, o.move.y, -o.move.z);
    glm::mat4 m = glm::translate(glm::mat4(1.0f), t * 0.01f) *
                  glm::rotate(glm::mat4(1.0f), glm::radians(o.turn.y), glm::vec3(0, 1, 0)) *
                  glm::rotate(glm::mat4(1.0f), glm::radians(o.turn.z), glm::vec3(0, 0, -1)) *
                  glm::rotate(glm::mat4(1.0f), glm::radians(o.turn.x), glm::vec3(-1, 0, 0));
    return gun * glm::translate(glm::mat4(1.0f), d.grip) * m * glm::translate(glm::mat4(1.0f), -d.grip);
}

void loadGunTuning(const std::string& path) {
#if GA_EDITOR
    std::ifstream f(path);
    if (f) parse(f);
#else
    (void)path;
    std::istringstream s(kBakedWeapons);
    parse(s);
#endif
}

bool saveGunTuning(const std::string& path) {
    std::ofstream f(path);
    if (!f) return false;
    f << "# Ajustes das armas (editor: menu > Editar arma)\n"
         "# chave = frente cima direita (cm)  rolar virar inclinar (graus)\n"
         "# swayN = ligado ponto(0 cima,1 cabo,2 cano,3 coronha) deslocamento(cm) firmeza amortecimento força máx(graus)\n";
    for (auto& [name, t] : table()) {
        f << "\n[" << name << "]\n";
        for (const char* k : kKeys) {
            const GunOffset& o = *field(t, k);
            char buf[160];
            std::snprintf(buf, sizeof(buf), "%s = %.2f %.2f %.2f %.1f %.1f %.1f\n", k, o.move.x, o.move.y, o.move.z,
                          o.turn.x, o.turn.y, o.turn.z);
            f << buf;
        }
        for (int sl = 0; sl < kSlotCount; ++sl) {
            const GunSwayCfg& c = t.sway[sl];
            char buf[160];
            std::snprintf(buf, sizeof(buf), "sway%d = %d %d %.1f %.1f %.2f %.3f %.1f\n", sl, c.on ? 1 : 0, c.pivot, c.along,
                          c.stiff, c.damp, c.force, c.maxDeg);
            f << buf;
        }
    }
    const ArmAimCfg& c = armAimCfg();
    char buf[200];
    std::snprintf(buf, sizeof(buf), "\n[braco]\narm = %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.2f %.2f %.1f\n", c.shoulder.x,
                  c.shoulder.y, c.elbow.x, c.elbow.y, c.wrist.x, c.wrist.y, c.wrist.z, c.fingers, c.thumb, c.stretch);
    f << buf;
    return (bool)f;
}
