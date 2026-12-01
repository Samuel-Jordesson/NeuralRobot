#pragma once
#include "character_model.h"
#include "cloth.h"
#include "renderer.h"
#include "skeleton.h"

#include <string>
#include <vector>

// Casaco longo do personagem: a parte de cima (tronco, gola, mangas) é uma malha presa aos ossos
// (assets/casaco/casaco.glb, feita por tools/casaco/casaco.py); as abas compridas de baixo
// (atrás e as pontas da frente) são pano simulado, preso na cintura e batendo nas pernas.
class Coat {
public:
    bool load(const std::string& root, const Skeleton& sk);
    // Depois de posar o personagem: segue a cintura e simula as abas.
    void update(const Skeleton& sk, const glm::mat4& model, const glm::mat4* skin, const World& w, const Wind& wind,
                float dt, float t);
    void addToScene(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin); // casaco + chapéu no personagem
    // Só o casaco (hide recebe os ossos do corpo que ficam dentro das mangas) / só o chapéu.
    void addCoat(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin, int& hide);
    void addHat(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin);
    void resetSim() { skirtPlaced_ = false; } // trocou de dono: a saia começa de novo no corpo novo
    static int coveredBones();
    bool ok() const { return ok_; }

private:
    CharacterModel mesh_;
    CharacterModel hat_; // chapéu (assets/casaco/chapeu.glb, tools/casaco/chapeu.py), preso na cabeça
    bool hatOk_ = false;
    Cloth tails_;
    // saia simulada (assets/casaco/saia.txt): partículas na pose do arquivo e os pesos nos ossos
    Cloth skirt_;
    struct Particle { glm::vec3 bind; int bone[4]; float w[4]; };
    std::vector<Particle> parts_;
    std::vector<glm::vec3> targets_;
    bool skirtPlaced_ = false;
    glm::vec3 lastHip_{0.0f};
    bool loadSkirt(const std::string& root, const Skeleton& sk);
    bool ok_ = false, placed_ = false;
    glm::vec3 lastTop_{0.0f};
};
