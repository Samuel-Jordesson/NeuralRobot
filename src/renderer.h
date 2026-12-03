#pragma once
#include "tree_wall.h"
#include <unordered_set>
#include "character_model.h"
#include "gl_util.h"
#include "graphics_settings.h"
#include "physics.h"
#include "skeleton.h"
#include "weapon.h"

#include <map>
#include <string>
#include <vector>

struct RenderScene {
    const World* world = nullptr;
    const CharacterModel* character = nullptr;
    glm::mat4 characterModel{1.0f};
    const glm::mat4* bones = nullptr; // BONE_COUNT matrizes de skinning
    int characterHide = 0;            // máscara de ossos do personagem que não aparecem (embaixo da roupa)
    glm::vec3 characterPos{0.0f};
    glm::mat4 view{1.0f}, proj{1.0f};
    glm::vec3 camPos{0.0f};
    bool debugWeights = false;
    float time = 0.0f; // segundos de jogo (nuvens, granulação)

    // objetos do cenário com malha própria (mesas)
    struct Prop {
        const CharacterModel* mesh;
        glm::mat4 model;
        bool groundPaint = false; // recebe a pintura do chão (só o mapa do cenário, cujo chão faz parte do modelo)
    };
    std::vector<Prop> props;
    const struct Terrain* terrain = nullptr;    // relevo esculpido no editor
    std::vector<const class Cloth*> cloths;     // tecidos simulados (malha já no mundo)
    bool vista = false;                         // fundo de morros e montanhas em volta do mapa
    const CharacterModel* vistaTree = nullptr;
    std::string vistaAtlas; // foto pronta da mata do fundo (2x2, fundo transparente); vazio = fotografa vistaTree  // modelo de árvore fotografado para a mata ao fundo
    // profundidade de campo (câmera de cena do editor de animação): lente em mm, abertura f/, foco em m
    struct Dof {
        bool on = false;
        float focus = 3.0f, focalMm = 35.0f, fstop = 2.8f;
    } dof;
    const struct GroundPaint* paint = nullptr;  // pintura do chão

    // armas (na mão, no corpo e no mundo) e efeitos de tiro (do jogador e dos inimigos)
    std::vector<Prop> guns;
    const Weapon* weapon = nullptr;
    const Weapon* enemyWeapon = nullptr;

    // outros personagens animados (soldados)
    struct Actor {
        const CharacterModel* mesh;
        glm::mat4 model;
        const glm::mat4* bones; // BONE_COUNT matrizes de skinning
        int hide = 0;           // máscara de ossos que não aparecem (embaixo da roupa)
    };
    std::vector<Actor> actors;

    // peças de cenário que giram (porta): cubo unitário centrado -> mundo
    struct Panel {
        glm::mat4 model;
        glm::vec3 color;
        int material; // 3 = metal liso, 4 = madeira, 6 = vidro, 7 = imagem (image)
        std::string image; // material 7: caminho completo da imagem
    };
    std::vector<Panel> panels; // material 6 = vidro (desenhado transparente depois da cena)

    // luzes postas no editor (0 pontual, 1 spot, 2 ambiente)
    struct Light {
        int type = 0;
        glm::vec3 pos{0.0f}, dir{0.0f, -1.0f, 0.0f}, color{1.0f}; // cor já com o brilho
        float range = 8.0f, cosInner = 0.9f, cosOuter = 0.75f;
        bool shadow = true; // personagens fazem sombra com ela (até 4 luzes de cada vez)
    };
    std::vector<Light> lights;

    // pintura nos modelos (editor): carimbos que escurecem/tingem a superfície
    struct Stain {
        glm::vec3 pos, normal;
        float size, angle, strength, soft;
        std::string image; // caminho completo da imagem; vazio = sujeira automática
    };
    std::vector<Stain> stains;
    // ondas na água das poças: (x, z, quando começou em 'time', força)
    std::vector<glm::vec4> ripples;

    // HUD
    std::vector<glm::vec4> pushers; // quem dobra a grama: pés (xyz) e raio (w)
    float crosshairAlpha = 0.0f;
    float promptAlpha = 0.0f;
    int promptStyle = 0; // ícone de "pegar": 0 tecla E, 1 botão X (Xbox), 2 quadrado (PlayStation)
    glm::vec3 promptWorld{0.0f}; // onde a tecla "E" aparece
    // estúdio do editor de animação: fundo escuro, sem céu nem névoa, grade no chão com os eixos
    bool studio = false;
    glm::vec3 studioCenter{0.0f};
    // editor: contorno de seleção seguindo a silhueta dos modelos (bones nulo = parado)
    struct Outline {
        const CharacterModel* mesh;
        glm::mat4 model;
        const glm::mat4* bones = nullptr;
        int hide = 0;
        glm::vec3 color{1.0f, 0.55f, 0.1f};
    };
    std::vector<Outline> outlines;
    glm::vec3 outlineColor{1.0f, 0.55f, 0.1f};
};

class Renderer {
public:
    bool init(const std::string& shaderDir, int width, int height);
    void applySettings(const GraphicsSettings& gs);
    void resize(int width, int height);
    // targetFbo = 0 desenha na janela. dt alimenta a exposição automática.
    void render(const RenderScene& s, float dt, GLuint targetFbo = 0);
    void resetExposure() { exposureReset_ = true; }

    glm::vec3 sunDir() const { return sunDir_; }

private:
    struct FxVertex {
        float pos[3];
        float uv[2];
        float color[4];
        float kind;
    };
    enum class Pass { Shadow, Prepass, Color };

    void updateSun();
    void updateEnvironment(float time);
    void computeCascades(const RenderScene& s);
    void setLightingUniforms(Shader& sh, const RenderScene& s);
    void drawWorld(Shader& sh, const RenderScene& s, Pass pass);
    void drawSkinned(Shader& sh, const CharacterModel& m, const glm::mat4& model, const glm::mat4* bones, bool material);
    void drawScene(Shader& worldSh, Shader& skinSh, const RenderScene& s, Pass pass, const glm::mat4& vp);
    void drawEffects(const RenderScene& s);
    void drawWeaponFx(const RenderScene& s, const Weapon& w);
    void drawHud(const RenderScene& s);
    void drawFx(const std::vector<FxVertex>& v);
    void fullscreen();
    void createTargets();
    void destroyTargets();
    void createShadowMap();

    GraphicsSettings gs_;
    float grassNear_ = 18.0f, grassFar_ = 24.0f;
    glm::vec4 pushers_[8];
    int pusherCount_ = 0;
    float time_ = 0.0f;
    glm::mat4 cullVP_{1.0f}; // visão do passo atual (corta os blocos do mapa fora dela)
    void drawGlass(const RenderScene& s);
    void drawStains(const RenderScene& s);
    void drawGrass(const RenderScene& s);
    Shader grass_, glass_;
    GLuint stainTexture(const std::string& path); // carrega uma vez (0 se não abriu)
    std::string shaderDir_; // pasta dos shaders (a raiz do jogo fica um nível acima)
    std::map<std::string, GLuint> stainTex_;
    Shader stain_;
    void updateRoof(const World& w);
    void updateRoofTex(const RoofMap& roof);
    size_t roofKey_ = 0;
    GLuint shadowRawSampler_ = 0;
    float cascadeDepth_[4] = {100, 100, 100, 100};
    std::vector<unsigned char> roofUser_; // células cobertas por blocos/formas do editor
    GLuint roofTex_ = 0;   // mapa de teto (lado de dentro): R altura, G cobertura suavizada
    int roofVersion_ = -1;
    glm::vec4 roofRect_{0.0f};
    int w_ = 0, h_ = 0;   // janela
    int rw_ = 0, rh_ = 0; // resolução interna
    Shader distStatic_, outlineMask_, outline_, easu_, rcas_;
    GLuint fsrInFbo_ = 0, fsrInTex_ = 0, fsrUpFbo_ = 0, fsrUpTex_ = 0; // FSR: FXAA na resolução interna -> EASU -> RCAS
    int fsrW_ = 0, fsrH_ = 0, fsrRW_ = 0, fsrRH_ = 0;
    GLuint olFbo_ = 0, olTex_ = 0, olDepth_ = 0;
    void drawOutlines(const RenderScene& s, GLuint targetFbo);
    Shader skinned_, skinnedDepth_, skinnedPre_, world_, worldDepth_, worldPre_;
    Shader sky_, skyAtmo_, prefilter_, irradiance_;
    Shader ssao_, ssaoBlur_, volumetric_, fogComp_, bloomDown_, bloomUp_, lum_, adapt_, post_, fxaa_;
    Shader fx_, decal_, hud_;
    Mesh cube_, sphere_, plane_;
    GLuint emptyVao_ = 0;
    GLuint noiseTex_ = 0;
    GLuint fxVao_ = 0, fxVbo_ = 0;
    glm::mat4 identityBones_[BONE_COUNT];
    int shadowCascade_ = -1;
    std::vector<std::pair<float, int>> propOrder_;
    std::vector<int> foliage_;   // objetos com recorte por alpha (desenhados por último no passo de cor)
    bool noAlphaCut_ = false;    // segunda passada da folhagem: a profundidade já recortou // objetos visíveis no passo, por distância // cascata sendo desenhada no passo de sombra
    std::unordered_set<const Shader*> identityLoaded_; // shaders que já estão com os ossos na identidade

    // sombras em cascata
    static constexpr int kMaxCascades = 4;
    GLuint shadowFbo_ = 0, shadowTex_ = 0;
    GLuint shadowRaw_ = 0, shadowMinFbo_ = 0; // sombra como desenhada; shadowTex_ = ela engordada 1 texel
    Shader shadowMin_;
    Mesh vista_; // fundo gerado (criado na primeira vez)
    TreeWall trees_; // mata ao fundo (impostors)
    Shader impostor_;
    // impostor octaédrico das árvores do cenário: perto o modelo 3D, longe as fotos de todos os ângulos
    struct Octo {
        GLuint albedo = 0, normal = 0;
        glm::vec3 center{0.0f};
        float radius = 1.0f;
    };
    static constexpr int kOctoN = 12, kOctoRes = 160; // 12 x 12 fotos de 160 px
    std::map<const CharacterModel*, Octo> octo_;
    Shader octoBake_, octoSh_;
    GLuint octoVao_ = 0, octoVbo_ = 0;
    float octoNear_ = 32.0f, octoFar_ = 42.0f; // começa a virar impostor / já é só impostor (m)
    bool octoOn_ = true;
    std::vector<float> propFade_;                 // parte já impostor de cada objeto neste passo
    std::vector<std::pair<int, float>> octoDraw_; // objetos desenhados como impostor neste passo
    void bakeOcto(const CharacterModel& m, Octo& o);
    GLuint bakeImpostor(const CharacterModel& m, float& aspect, float& height);
    // sombra das luzes do editor: mapas em cubo (distância até a luz) para até 4 luzes
    static constexpr int kLightShadows = 4, kLightShadowRes = 512;
    Shader dist_;
    GLuint lsFbo_ = 0, lsDepth_ = 0, lsCube_[4] = {}, lsDummy_ = 0;
    GLuint lsStatic_[4] = {}, lsReadFbo_ = 0; // sombra do cenário parado por luz (refeita só quando muda)
    size_t lsStaticKey_[4] = {};
    std::vector<const void*> lsLights_; // quais luzes ganharam sombra neste quadro (na ordem dos cubos)
    void renderLightShadows(const RenderScene& s);
    int shadowRes_ = 0, shadowLayers_ = 0;
    glm::mat4 cascadeVP_[kMaxCascades];
    float cascadeSplit_[kMaxCascades] = {}, cascadeTexel_[kMaxCascades] = {};

    // céu e iluminação do ambiente
    static constexpr int kSkyRes = 128, kEnvRes = 64, kEnvMips = 6, kIrrRes = 16;
    GLuint captureFbo_ = 0, skyCube_ = 0, envRaw_ = 0, envPref_ = 0, irrCube_ = 0;
    glm::vec3 skyCubeSun_{0.0f};
    float envTime_ = -1e9f;
    bool envDirty_ = true;
    glm::vec3 skyAmbient_{0.3f};

    // alvos de renderização
    GLuint preFbo_ = 0, preNormal_ = 0, preDepth_ = 0;
    GLuint aoFbo_ = 0, aoTex_ = 0, aoBlurFbo_ = 0, aoBlurTex_ = 0;
    int samples_ = 0;
    GLuint msFbo_ = 0, msColor_ = 0, msDepth_ = 0;
    GLuint hdrFbo_ = 0, hdrTex_ = 0;
    GLuint volFbo_ = 0, volTex_ = 0;
    GLuint fogFbo_ = 0, fogTex_ = 0;
    static constexpr int kBloomMips = 6;
    GLuint bloomFbo_[kBloomMips] = {}, bloomTex_[kBloomMips] = {};
    int bloomW_[kBloomMips] = {}, bloomH_[kBloomMips] = {};
    static constexpr int kLumRes = 128;
    GLuint lumFbo_ = 0, lumTex_ = 0, adaptFbo_[2] = {}, adaptTex_[2] = {};
    int adaptCur_ = 0;
    bool exposureReset_ = true;
    GLuint ldrFbo_ = 0, ldrTex_ = 0;

    glm::vec3 sunDir_ = glm::normalize(glm::vec3(0.45f, 0.78f, 0.32f));
    glm::vec3 sunColor_{3.3f};
    glm::vec3 cloudSunColor_{3.3f};
    float skyIntensity_ = 8.0f;
};
