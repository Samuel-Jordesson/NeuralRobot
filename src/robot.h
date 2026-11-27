#pragma once
#include "animation.h"
#include "character_model.h"
#include "mocap.h"
#include "renderer.h"

#include <memory>
#include <string>
#include <vector>

// Robô pesado (assets/robo/robo.glb, gerado por tools/robo/robo.py no Blender): malha em peças
// rígidas presas ao rig próprio, encaixado no nosso esqueleto. Anda de um lado para o outro e,
// nas pontas, faz um número: olhar em volta, bater no peito, socar o chão ou mostrar os braços.
struct RobotAssets {
    Skeleton skeleton;
    CharacterModel model;
    MocapClip walk;
    bool load(const std::string& root);
};

struct Robot {
    explicit Robot(const Skeleton& sk) : anim(sk) {}
    Animator anim;
    glm::vec3 a{0.0f}, b{0.0f}, pos{0.0f};
    float yaw = 0.0f;
    int state = 0;      // 0 andando, 1 olhando em volta, 2 número
    int act = 0;        // qual número (gira a cada parada)
    float t = 0.0f;     // tempo no estado
    float clock = 0.0f; // tempo total (respiração)
    bool toB = true;
    float speed = 0.0f;
    glm::mat4 model{1.0f};
    glm::mat4 globals[BONE_COUNT], skin[BONE_COUNT];
};

class RobotCrew {
public:
    // places: x, y, z, rumo (graus). Cada robô patrulha 7 m para a frente e volta.
    void init(const RobotAssets* assets, const std::vector<glm::vec4>& places);
    void update(float dt);
    void addToScene(RenderScene& sc) const;
    std::vector<std::unique_ptr<Robot>> robots;

private:
    const RobotAssets* assets_ = nullptr;
    void pose(Robot& r, float dt);
};
