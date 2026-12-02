#pragma once
#include "guns.h"

#include <string>

// Ajustes finos de onde cada arma fica em cada modo, feitos no editor de armas (menu > Editar arma)
// e salvos em weapons.ini. Na versão final compilada o arquivo vai embutido no executável.
//
// Cada ajuste move/gira a arma em volta da empunhadura, nos eixos da própria arma.
struct GunOffset {
    glm::vec3 move{0.0f}; // cm: frente (cano), cima, direita
    glm::vec3 turn{0.0f}; // graus: rolar (no eixo do cano), virar (esquerda/direita), inclinar (cano sobe)
    bool isZero() const { return move == glm::vec3(0.0f) && turn == glm::vec3(0.0f); }
};

// Balanço (física) da arma guardada no corpo: pendurada pelo ponto de fixação (como por uma corda);
// o centro da arma é uma massa solta que fica para trás quando o corpo se mexe e volta para o lugar.
struct GunSwayCfg {
    bool on = true;
    int pivot = 0;          // ponto de fixação: 0 ponta de cima, 1 cabo, 2 ponta do cano, 3 fim da coronha
    float along = 0.0f;     // cm: desloca o ponto ao longo do cano (+ para o cano)
    float stiff = 22.0f;    // firmeza: quanto puxa de volta para encostar nas costas
    float damp = 2.5f;      // amortecimento (para de balançar mais rápido)
    float force = 1.0f;     // solta: 1 = sente todo o movimento do corpo, 0 = presa
    float maxDeg = 35.0f;   // inclinação máxima
};

struct GunTuning {
    GunOffset aim;               // mirando
    GunOffset carry;             // segurando sem mirar
    GunOffset body[kSlotCount];  // guardada: 0 = cintura, 1 = costas baixo, 2 = costas alto
    GunSwayCfg sway[kSlotCount]{{true, 1, 0.0f, 90.0f, 8.0f, 0.6f, 10.0f}, {}, {}}; // cintura: firme, pelo cabo
};

// Braço robótico mirando (editor: Editar arma > Braço). Graus; esticar em %.
struct ArmAimCfg {
    glm::vec2 shoulder{0.0f};          // x = sobe/desce, y = esquerda/direita
    glm::vec2 elbow{0.0f};             // x = dobra para cima/baixo, y = para os lados
    glm::vec3 wrist{69.0f, 0.0f, 0.0f}; // x = levanta a mão, y = vira para os lados, z = gira
    float fingers = 0.05f, thumb = 0.1f; // dobra dos dedos (0 aberta .. 1 fechada)
    float stretch = 55.0f;             // quanto estica (%)
};
ArmAimCfg& armAimCfg();

GunTuning& gunTuning(const GunDef& d);
// Matriz da arma (espaço canônico -> qualquer) com o ajuste aplicado.
glm::mat4 applyGunOffset(const glm::mat4& gun, const GunDef& d, const GunOffset& o);

// weapons.ini: no editor lê/grava o arquivo; na versão final usa a cópia embutida.
void loadGunTuning(const std::string& path);
bool saveGunTuning(const std::string& path);
