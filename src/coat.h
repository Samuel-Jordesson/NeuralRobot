#pragma once
#include "character_model.h"
#include "cloth.h"
#include "renderer.h"
#include "skeleton.h"

#include <string>

// Casaco longo do personagem: a parte de cima (tronco, gola, mangas) é uma malha presa aos ossos
// (assets/casaco/casaco.glb, feita por tools/casaco/casaco.py); as abas compridas de baixo
// (atrás e as pontas da frente) são pano simulado, preso na cintura e batendo nas pernas.
class Coat {
public:
    bool load(const std::string& root, const Skeleton& sk);
    // Depois de posar o personagem: segue a cintura e simula as abas.
    void update(const Skeleton& sk, const glm::mat4& model, const glm::mat4* skin, const World& w, const Wind& wind,
                float dt, float t);
    void addToScene(RenderScene& sc, const glm::mat4& model, const glm::mat4* skin);
    bool ok() const { return ok_; }

private:
    CharacterModel mesh_;
    Cloth tails_;
    bool ok_ = false, placed_ = false;
    glm::vec3 lastTop_{0.0f};
};
