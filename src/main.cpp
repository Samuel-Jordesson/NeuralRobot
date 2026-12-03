#include <fstream>
#include <GL/glew.h>
#include <glm/gtx/quaternion.hpp>
#include <GLFW/glfw3.h>
#include <glm/gtx/quaternion.hpp>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <imgui.h>

#include "aim_ik.h"
#include "builder.h"
#include "gun_tuning.h"
#include "free_editor.h"
#include "anim_editor.h"
#include "mocap_video.h"
#include "level.h"
#if !GA_EDITOR
#include "level_baked.h"
#endif
#include "animation.h"
#include "arena.h"
#include "character_model.h"
#include "config.h"
#include "cover.h"
#include "foot_ik.h"
#include "graphics_settings.h"
#include "gun_handling.h"
#include "loadout.h"
#include "menu.h"
#include "physics.h"
#include "ragdoll.h"
#include "renderer.h"
#include "skeleton.h"
#include "coat.h"
#include "robot.h"
#include "soldiers.h"
#include "table.h"
#include "terrain.h"
#include "cloth.h"
#include "cinematic.h"
#include "weapon.h"

namespace {

float g_scroll = 0.0f;
void scrollCallback(GLFWwindow* w, double x, double y) {
    g_scroll += (float)y;
    (void)w;
    if (ImGui::GetCurrentContext()) ImGui::GetIO().AddMouseWheelEvent((float)x, (float)y); // painéis e editor
}

float wrapAngle(float a) {
    while (a > (float)M_PI) a -= 2.0f * (float)M_PI;
    while (a < -(float)M_PI) a += 2.0f * (float)M_PI;
    return a;
}

float approach(float cur, float target, float rate, float dt) {
    return cur + (target - cur) * (1.0f - std::exp(-rate * dt));
}

// Câmera orbital em 3ª pessoa com ombro deslocado e colisão contra o cenário.
// Mirando (aimBlend = 1) ela chega perto do ombro e fecha o campo de visão.
struct ThirdPersonCamera {
    float yaw = 0.0f;     // 0 = olhando para +Z
    float pitch = 0.22f;  // positivo = olhando para baixo
    float dist = 4.2f, targetDist = 4.2f;
    float shoulder = 0.38f;
    float side = 1.0f;    // 1 = ombro direito, -1 = esquerdo (espiando pela quina esquerda da cobertura)
    float aimBlend = 0.0f;
    float kick = 0.0f;    // coice do tiro (sobe a câmera um pouco)
    float baseFov = 60.0f;
    glm::vec3 pivot{0.0f}, pos{0.0f}, forward{0, 0, 1};
    glm::mat4 view{1.0f};
    bool initialized = false;

    float fov() const { return glm::radians(baseFov * (1.0f - 0.27f * aimBlend)); }

    void update(const World& w, const glm::vec3& charPos, float dt) {
        glm::vec3 target = charPos + glm::vec3(0.0f, 1.45f + 0.1f * aimBlend, 0.0f);
        if (!initialized) { pivot = target; initialized = true; }
        float kh = 1.0f - std::exp(-20.0f * dt), kv = 1.0f - std::exp(-9.0f * dt);
        pivot.x += (target.x - pivot.x) * kh;
        pivot.z += (target.z - pivot.z) * kh;
        pivot.y += (target.y - pivot.y) * kv;
        dist += (targetDist - dist) * (1.0f - std::exp(-10.0f * dt));

        float p = pitch - kick;
        float d = dist + (1.9f - dist) * aimBlend;
        float sh = (shoulder + (0.62f - shoulder) * aimBlend) * side;
        forward = glm::vec3(std::cos(p) * std::sin(yaw), -std::sin(p), std::cos(p) * std::cos(yaw));
        glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0, 1, 0)));
        glm::vec3 desired = pivot + right * sh - forward * d;
        glm::vec3 dv = desired - pivot;
        float len = glm::length(dv);
        glm::vec3 dir = dv / len;
        float hit = w.raycast(pivot, dir, len + 0.25f);
        float actual = std::max(0.3f, std::min(len, hit - 0.25f));
        pos = pivot + dir * actual;
        pos.y = std::max(pos.y, w.floorAt(pos.x, pos.z) + 0.15f);
        view = glm::lookAt(pos, pos + forward, glm::vec3(0, 1, 0));
    }

    // Ponto do mundo exatamente sob a mira (centro da tela).
    glm::vec3 aimPoint(const World& w) const {
        World::RayHit h = w.raycastHit(pos, forward, 250.0f);
        return pos + forward * (h.hit ? h.t : 250.0f);
    }
};

struct Args {
    const char* shot = nullptr;
    const char* anim = "idle";
    float phase = 0.0f, time = 1.0f;
    float camYaw = 180.0f, camPitch = 8.0f, camDist = 3.6f;
    glm::vec3 pos{0.0f};
    float yaw = 0.0f;
    bool debug = false, noIK = false;
    float simTime = 0.0f; // > 0: simula andando para frente por esse tempo antes da foto
    bool simRun = false;
    bool gun = false, aim = false; // segurando a arma / mirando
    int fire = 0;                  // tiros disparados antes da foto
    bool viewCam = false;          // foto de outra câmera (a mira continua vindo da câmera de jogo)
    float viewYaw = 0.0f, viewPitch = 0.0f, viewDist = 3.0f;
    bool viewAtSet = false;
    glm::vec3 viewAt{0.0f}; // ponto que a câmera de observação enquadra
    int width = 1600, height = 900;
    std::vector<std::pair<std::string, std::string>> gfx; // --gfx chave=valor
    int preset = -1;
    bool menu = false;  // desenha o menu de pausa na foto
    int scene = -1;     // --scene N: cenário (0 = teste/arena, 1 = oficial)
    bool freeEdit = false; // --freeedit: abre já na edição livre do cenário
    int bench = 0;      // renderiza N quadros e mede o tempo
    bool holster = false;       // todas as armas guardadas no corpo
    int weapon = 0;             // arma usada por --gun/--aim/--act: 0 pistola, 1 AK-47, 2 AK-12
    const char* act = nullptr;  // pickup | stow | draw: foto no meio da animação
    float actTime = 0.0f;
    float npcTime = 0.0f;       // simula os soldados por esse tempo antes da foto
    bool doorOpen = false;      // porta da arena aberta na foto
    bool vaultTest = false;     // imprime o que o parkour faria em alguns pontos do mapa
    int killNpc = 0;            // mata os N primeiros soldados (testar a queda)
    const char* coverClip = nullptr; // low | stand: pose do clipe de cobertura (--coverclip tipo lado fase)
    int coverClipSide = 0;
    float coverClipPhase = 0.0f;
    float crouch = 0.0f;        // agachado (m que o quadril desce), como atrás de uma cobertura baixa
    const char* mocapIn = nullptr;   // --mocap-video pontos.txt anims/nome.anim: grava a animação e sai
    const char* mocapOut = nullptr;
    bool mocapStanding = false;      // --standing: pernas do vídeo (padrão: sentado)
    const char* animClip = nullptr;  // --animclip nome t: foto com a pose de anims/nome.anim no tempo t
    float animClipT = 0.0f;
};

Args parseArgs(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(argv[i], "--shot")) a.shot = next();
        else if (!std::strcmp(argv[i], "--anim")) a.anim = next();
        else if (!std::strcmp(argv[i], "--phase")) a.phase = (float)std::atof(next());
        else if (!std::strcmp(argv[i], "--time")) a.time = (float)std::atof(next());
        else if (!std::strcmp(argv[i], "--cam")) {
            a.camYaw = (float)std::atof(next());
            a.camPitch = (float)std::atof(next());
            a.camDist = (float)std::atof(next());
        } else if (!std::strcmp(argv[i], "--pos")) {
            a.pos.x = (float)std::atof(next());
            a.pos.y = (float)std::atof(next());
            a.pos.z = (float)std::atof(next());
        } else if (!std::strcmp(argv[i], "--yaw")) a.yaw = glm::radians((float)std::atof(next()));
        else if (!std::strcmp(argv[i], "--noik")) a.noIK = true;
        else if (!std::strcmp(argv[i], "--sim")) a.simTime = (float)std::atof(next());
        else if (!std::strcmp(argv[i], "--simrun")) a.simRun = true;
        else if (!std::strcmp(argv[i], "--gun")) a.gun = true;
        else if (!std::strcmp(argv[i], "--aim")) a.aim = a.gun = true;
        else if (!std::strcmp(argv[i], "--fire")) a.fire = std::atoi(next());
        else if (!std::strcmp(argv[i], "--viewat")) {
            a.viewAtSet = true;
            a.viewAt.x = (float)std::atof(next());
            a.viewAt.y = (float)std::atof(next());
            a.viewAt.z = (float)std::atof(next());
        } else if (!std::strcmp(argv[i], "--view")) {
            a.viewCam = true;
            a.viewYaw = (float)std::atof(next());
            a.viewPitch = (float)std::atof(next());
            a.viewDist = (float)std::atof(next());
        }
        else if (!std::strcmp(argv[i], "--debug")) a.debug = true;
        else if (!std::strcmp(argv[i], "--hour")) a.gfx.push_back({"timeOfDay", next()});
        else if (!std::strcmp(argv[i], "--gfx")) {
            std::string kv = next();
            size_t eq = kv.find('=');
            if (eq != std::string::npos) a.gfx.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
        } else if (!std::strcmp(argv[i], "--preset")) a.preset = std::atoi(next());
        else if (!std::strcmp(argv[i], "--menu")) a.menu = true;
        else if (!std::strcmp(argv[i], "--scene")) a.scene = std::atoi(next());
        else if (!std::strcmp(argv[i], "--freeedit")) a.freeEdit = a.menu = true;
        else if (!std::strcmp(argv[i], "--bench")) a.bench = std::atoi(next());
        else if (!std::strcmp(argv[i], "--holster")) a.holster = true;
        else if (!std::strcmp(argv[i], "--weapon")) a.weapon = std::atoi(next());
        else if (!std::strcmp(argv[i], "--act")) {
            a.act = next();
            a.actTime = (float)std::atof(next());
        }
        else if (!std::strcmp(argv[i], "--npc")) a.npcTime = (float)std::atof(next());
        else if (!std::strcmp(argv[i], "--door")) a.doorOpen = true;
        else if (!std::strcmp(argv[i], "--vaulttest")) a.vaultTest = true;
        else if (!std::strcmp(argv[i], "--coverclip")) {
            a.coverClip = next();
            a.coverClipSide = std::atoi(next());
            a.coverClipPhase = (float)std::atof(next());
        } else if (!std::strcmp(argv[i], "--mocap-video")) { a.mocapIn = next(); a.mocapOut = next(); }
        else if (!std::strcmp(argv[i], "--standing")) a.mocapStanding = true;
        else if (!std::strcmp(argv[i], "--animclip")) { a.animClip = next(); a.animClipT = (float)std::atof(next()); }
        else if (!std::strcmp(argv[i], "--crouch")) a.crouch = (float)std::atof(next());
        else if (!std::strcmp(argv[i], "--kill")) a.killNpc = std::atoi(next());
        else if (!std::strcmp(argv[i], "--size")) std::sscanf(next(), "%dx%d", &a.width, &a.height);
    }
    return a;
}

void printControls() {
    std::printf(
        "\n=== Controles ===\n"
        "  W A S D      mover (relativo a camera)\n"
        "  Shift        correr\n"
        "  Espaco       pular\n"
        "  E            pegar a arma (da mesa)\n"
        "  1 / 2 / 3    pistola (cintura) / fuzil 1 / fuzil 2 (costas): saca, guarda ou troca\n"
        "  Botao dir.   mirar (zoom)\n"
        "  Botao esq.   atirar\n"
        "  G            soltar a arma\n"
        "  K            golpe sem arma (perto de um inimigo: segura e soca)\n"
        "  Q            cobertura (entra/sai); A/D anda colado; botao dir. atira dela\n"
        "  Mouse        girar camera | Scroll: zoom\n"
        "  F1           ver pesos do rig (debug)\n"
        "  F2           liga/desliga Foot IK\n"
        "  R            voltar ao inicio\n"
        "  Esc          menu (graficos) / pausa\n\n");
}

} // namespace

int main(int argc, char** argv) {
    Args args = parseArgs(argc, argv);
#if GA_EDITOR
    if (argc == 1) args.freeEdit = args.menu = true; // versão de desenvolvimento abre no editor
#endif
    const bool shotMode = args.shot != nullptr || args.mocapIn != nullptr;

    // API gráfica: com "vulkan=1" no settings.ini o OpenGL do jogo roda sobre o Vulkan (Zink do Mesa).
    // Precisa ser antes de criar o contexto; GA_GL=1 no ambiente força o OpenGL nativo.
    if (!getenv("GA_GL") && !getenv("MESA_LOADER_DRIVER_OVERRIDE")) {
        std::vector<std::string> cand = {std::string(GA_ROOT) + "/settings.ini"};
        std::error_code ec;
        std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec) cand.insert(cand.begin(), (exe.parent_path() / "settings.ini").string());
        for (const std::string& pth : cand) {
            std::ifstream in(pth);
            if (!in) continue;
            std::string line;
            while (std::getline(in, line))
                if (line == "vulkan=1" || line == "vulkan=true") setenv("MESA_LOADER_DRIVER_OVERRIDE", "zink", 1);
            break;
        }
    }

    // No Wayland o GLFW carrega o libdecor-gtk, que aborta no GNOME novo; e o GLEW
    // do Ubuntu só funciona com GLX. Usa X11 (XWayland) quando disponível.
#ifdef GLFW_PLATFORM_X11
    if (glfwPlatformSupported(GLFW_PLATFORM_X11))
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif
    if (!glfwInit()) {
        std::fprintf(stderr, "Falha ao iniciar GLFW\n");
        return 1;
    }
    {   // controles: base de mapeamentos do SDL atualizada (DualSense/PS5, DualShock 4, Xbox, 8BitDo, Switch...)
        std::ifstream db(std::string(GA_ROOT) + "/gamecontrollerdb.txt");
        if (db) {
            std::string txt((std::istreambuf_iterator<char>(db)), std::istreambuf_iterator<char>());
            if (!glfwUpdateGamepadMappings(txt.c_str())) std::fprintf(stderr, "[controle] mapeamentos não carregados\n");
        }
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    if (shotMode) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(args.width, args.height, "GA - teste do personagem", nullptr, nullptr);
    if (!win) {
        std::fprintf(stderr, "Falha ao criar janela OpenGL 3.3\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK) {
        std::fprintf(stderr, "Falha ao iniciar GLEW\n");
        return 1;
    }
    std::printf("[gl] %s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

    std::string root = GA_ROOT;
#if !GA_EDITOR
    // jogo copiado pelo Compilar: os arquivos ficam junto do executável
    {
        std::error_code ec;
        std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec && std::filesystem::exists(exe.parent_path() / "shaders", ec)) root = exe.parent_path().string();
    }
#endif
    std::printf("[jogo] arquivos em %s\n", root.c_str());
    {   // modelos já processados ficam em .cache/modelos (a segunda abertura não relê os arquivos pesados)
        std::error_code ec;
        std::filesystem::create_directories(root + "/.cache/modelos", ec);
        if (!ec) CharacterModel::cacheDir = root + "/.cache/modelos";
    }
    Skeleton skeleton = Skeleton::makeCrashDummy();
    CharacterModel character;
    if (!character.load(root + "/crash_dummy.glb", &skeleton, {})) return 1;
    if (args.mocapIn) { // captura de movimento de vídeo -> animação do editor
        std::string msg;
        bool ok = bakeVideoMocap(skeleton, args.mocapIn, args.mocapOut, !args.mocapStanding, msg);
        std::printf("[mocap-video] %s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    // armas: pistola, AK-47 e AK-12 (cada uma com sua definição em guns.cpp)
    const GunDef* defs[3] = {&pistolDef(), &ak47Def(), &ak12Def()};
    CharacterModel gunMeshes[3];
    for (int i = 0; i < 3; ++i) {
        CharacterModel::LoadOptions gunOpt;
        gunOpt.groundAtZero = false;
        gunOpt.fixSkinnedAxes = true;
        gunOpt.maxTextureSize = 2048;
        if (!gunMeshes[i].load(root + "/" + defs[i]->file, nullptr, gunOpt)) return 1;
    }
    // ajustes das armas feitos no editor (weapons.ini)
    const std::string weaponsPath = root + "/weapons.ini";
    loadGunTuning(weaponsPath);
    CharacterModel tableMesh;
    CharacterModel::LoadOptions tableOpt;
    tableOpt.maxTextureSize = 2048;
    if (!tableMesh.load(root + "/wooden_table.glb", nullptr, tableOpt)) return 1;

    int fbw, fbh;
    glfwGetFramebufferSize(win, &fbw, &fbh);
    if (shotMode) { fbw = args.width; fbh = args.height; }
    ThirdPersonCamera cam;
    Renderer renderer;
    if (!renderer.init(root + "/shaders", fbw, fbh)) return 1;

    // opções gráficas: salvas em settings.ini (a captura usa os padrões + --preset/--gfx)
    const std::string settingsPath = root + "/settings.ini";
    GraphicsSettings gfx;
    if (!shotMode) gfx.load(settingsPath);
    if (args.preset >= 0) gfx.applyPreset(args.preset);
    for (auto& kv : args.gfx)
        if (!gfx.setValue(kv.first, kv.second)) std::fprintf(stderr, "[gfx] opcao desconhecida: %s\n", kv.first.c_str());
    renderer.applySettings(gfx);
    glfwSwapInterval(gfx.vsync ? 1 : 0);
    cam.baseFov = gfx.fov;

    // cenário: no editor o escolhido no menu (ou --scene); a versão final é sempre a oficial
#if GA_EDITOR
    int startScene = std::max(0, args.scene >= 0 ? args.scene : gfx.scene);
#else
    const int startScene = SceneCasa; // jogo final: casa velha + depósito de containers
#endif
    World world;
    Arena arena;              // área de combate: porta, inimigos (no teste é a arena murada)
    std::vector<Table> tables; // só no cenário de teste
    Terrain terrain;          // relevo e pintura do chão do cenário atual (editor)
    GroundPaint paint;
    int paintScene = -1;      // cenário de onde vieram (só recarrega ao trocar de cenário)
    std::vector<std::unique_ptr<Cloth>> cloths; // tecidos do cenário (simulados)
    AssetLibrary assets;      // modelos postos no cenário pelo editor
    assets.root = root;
    assets.loadConfig();
    OfficialLevel official;   // carregado quando o cenário oficial é usado
    int sceneId = -1;
    SoldierAssets soldierAssets;
    if (!soldierAssets.load(root)) return 1;
    RobotAssets robotAssets;
    const bool robotOk = robotAssets.load(root);
    RobotCrew robots;
    Coat coat;
    coat.load(root, skeleton);
    // manequins (boneco parado vestindo casaco/chapéu): com E a peça passa para o jogador e volta
    bool wearCoat = true, wearHat = true;
    // braço robótico (manequim tipo 2): troca o braço direito, mira esticando e dispara raios
    CharacterModel armModel;
    bool armOk = false, wearArm = false;
    int armShots = 0;                 // raios que ainda aguenta; no fim se desfaz
    float armAimW = 0.0f, armKick = 0.0f;
    glm::mat4 armSkin[BONE_COUNT];
    const int kArmShots = 12;
    const int armMask = (1 << UARM_R) | (1 << FARM_R) | (1 << HAND_R) | (1 << FING1_R) | (1 << FING2_R) |
                        (1 << FING3_R) | (1 << THUMB_R);
    {
        CharacterModel::LoadOptions ao;
        ao.groundAtZero = false;
        ao.boneMap = [&skeleton](const std::string& n) {
            for (int b = 0; b < BONE_COUNT; ++b)
                if (skeleton.name[b] && n == skeleton.name[b]) return b;
            return (int)HAND_R;
        };
        armOk = armModel.load(root + "/assets/braco/braco.glb", nullptr, ao);
    }
    glm::mat4 manSkin[BONE_COUNT];
    {
        Animator ma(skeleton);
        ma.forceClip("idle", 0.0f, 0.0f);
        glm::mat4 g[BONE_COUNT];
        computeGlobals(skeleton, ma.pose(), g);
        computeSkinMatrices(skeleton, g, manSkin);
    }
    auto manModel = [](const glm::vec4& m) {
        return glm::translate(glm::mat4(1.0f), glm::vec3(m)) * glm::rotate(glm::mat4(1.0f), glm::radians(m.w), glm::vec3(0, 1, 0));
    };
    // põe os manequins na cena; a roupa que o jogador não está usando fica neles
    auto dressMannequins = [&](RenderScene& sc, float dt, const World& w) {
        for (const auto& [m, kind] : arena.mannequins) {
            glm::mat4 mm = manModel(m);
            RenderScene::Actor a{&character, mm, manSkin};
            if (kind == 0 && !wearCoat) {
                coat.update(skeleton, mm, manSkin, w, Wind(), dt, (float)glfwGetTime());
                coat.addCoat(sc, mm, manSkin, a.hide);
            }
            if (kind == 1 && !wearHat) coat.addHat(sc, mm, manSkin);
            if (kind == 2 && !wearArm && armOk) {
                sc.actors.push_back({&armModel, mm, manSkin});
                a.hide |= armMask;
            }
            sc.actors.push_back(a);
        }
    };
    // pose do braço robótico (mirando com peso aimW): endireita, aponta, estica e aplica os ajustes
    // do editor (Editar arma > Braço). Saída: pulso e direção do braço (espaço do modelo).
    auto poseRoboArm = [&](Pose& pose, glm::mat4* globals, glm::mat4* skin, const glm::mat4& charModel,
                           const glm::vec3& aimPoint, float armAimW, glm::vec3& wrOut, glm::vec3& dirOut) {
        const ArmAimCfg& cf = armAimCfg();
        setFingerCurl(skeleton, pose, 1, glm::mix(0.5f, cf.fingers, armAimW), glm::mix(0.45f, cf.thumb, armAimW));
        computeGlobals(skeleton, pose, globals);
        computeSkinMatrices(skeleton, globals, skin);
        for (int b = 0; b < BONE_COUNT; ++b) armSkin[b] = skin[b];
        glm::mat4 inv = glm::inverse(charModel);
        glm::vec3 sh = glm::vec3(globals[UARM_R][3]), el = glm::vec3(globals[FARM_R][3]), wr = glm::vec3(globals[HAND_R][3]);
        const int lower[] = {FARM_R, HAND_R, FING1_R, FING2_R, FING3_R, THUMB_R};
        const int all[] = {UARM_R, FARM_R, HAND_R, FING1_R, FING2_R, FING3_R, THUMB_R};
        const int hand[] = {HAND_R, FING1_R, FING2_R, FING3_R, THUMB_R};
        auto about = [](const glm::vec3& c, const glm::quat& q) {
            return glm::translate(glm::mat4(1.0f), c) * glm::mat4_cast(q) * glm::translate(glm::mat4(1.0f), -c);
        };
        auto pt = [](const glm::mat4& m, const glm::vec3& v) { return glm::vec3(m * glm::vec4(v, 1.0f)); };
        glm::vec3 dir = glm::normalize(wr - sh);
        if (armAimW > 0.001f) {
            float w = glm::smoothstep(0.0f, 1.0f, armAimW);
            const glm::quat I(1, 0, 0, 0);
            // 1) cotovelo reto
            glm::mat4 t1 = about(el, glm::slerp(I, glm::rotation(glm::normalize(wr - el), glm::normalize(el - sh)), w));
            for (int b : lower) armSkin[b] = t1 * armSkin[b];
            wr = pt(t1, wr);
            // 2) o braço inteiro aponta para a mira
            glm::vec3 tgt = pt(inv, aimPoint);
            glm::mat4 t2 = about(sh, glm::slerp(I, glm::rotation(glm::normalize(wr - sh), glm::normalize(tgt - sh)), w));
            for (int b : all) armSkin[b] = t2 * armSkin[b];
            wr = pt(t2, wr);
            el = pt(t2, el);
            dir = glm::normalize(wr - sh);
            // 3) estica (mais um pouco no tranco do tiro)
            float k = 1.0f + (cf.stretch * 0.01f + 0.25f * armKick) * w;
            glm::mat4 st = glm::translate(glm::mat4(1.0f), sh) *
                           glm::mat4(glm::mat3(1.0f) + (k - 1.0f) * glm::outerProduct(dir, dir)) *
                           glm::translate(glm::mat4(1.0f), -sh);
            glm::vec3 wr2 = pt(st, wr);
            armSkin[UARM_R] = st * armSkin[UARM_R];
            armSkin[FARM_R] = st * armSkin[FARM_R];
            for (int b : hand) armSkin[b] = glm::translate(glm::mat4(1.0f), wr2 - wr) * armSkin[b];
            wr = wr2;
            el = pt(st, el);
            // eixos do braço: up = cima (perpendicular ao braço), side = gira para cima
            glm::vec3 up = glm::vec3(0, 1, 0) - dir * dir.y;
            up = glm::length(up) > 1e-3f ? glm::normalize(up) : glm::vec3(0, 0, 1);
            glm::vec3 side = glm::normalize(glm::cross(dir, up));
            auto rot = [&](float deg, const glm::vec3& ax) { return glm::angleAxis(glm::radians(deg) * w, ax); };
            // 4) ombro: sobe/desce e esquerda/direita
            glm::mat4 t4 = about(sh, rot(cf.shoulder.y, up) * rot(cf.shoulder.x, side));
            for (int b : all) armSkin[b] = t4 * armSkin[b];
            el = pt(t4, el); wr = pt(t4, wr);
            // 5) cotovelo: dobra para cima/baixo e para os lados
            glm::vec3 fd = glm::normalize(wr - el);
            glm::vec3 up2 = glm::normalize(glm::cross(side, fd)), side2 = glm::normalize(glm::cross(fd, up2));
            glm::mat4 t5 = about(el, rot(cf.elbow.y, up2) * rot(cf.elbow.x, side2));
            for (int b : lower) armSkin[b] = t5 * armSkin[b];
            wr = pt(t5, wr);
            fd = glm::normalize(wr - el);
            up2 = glm::normalize(glm::cross(side2, fd)); side2 = glm::normalize(glm::cross(fd, up2));
            // 6) mão: levanta no pulso (ângulo do editor), vira para os lados e gira
            glm::vec3 tip = pt(armSkin[FING1_R], skeleton.bindJoint[FING1_R]);
            glm::vec3 hd = glm::normalize(tip - wr);
            float a = glm::radians(cf.wrist.x);
            glm::vec3 want = glm::normalize(fd * std::cos(a) + up2 * std::sin(a));
            glm::quat qh = glm::angleAxis(glm::radians(cf.wrist.z) * w, want) * rot(cf.wrist.y, up2) *
                           glm::slerp(I, glm::rotation(hd, want), w);
            glm::mat4 t6 = about(wr, qh);
            for (int b : hand) armSkin[b] = t6 * armSkin[b];
            dir = fd;
        }
        wrOut = wr;
        dirOut = dir;
    };
    Squad squad;
    Weapon enemyFx; // tiros dos soldados
    CharacterBody body;
    // Captura de movimento (Mixamo) convertida para o esqueleto do boneco
    MocapClip walkClip, runClip;
    loadMixamoClip(root + "/Walking.fbx", skeleton, walkClip);
    loadMixamoClip(root + "/Running.fbx", skeleton, runClip);
    // cobertura (de costas para a parede): de pé na alta, agachado na baixa; [0] = esquerda, [1] = direita
    MocapClip coverStand[2], coverLow[2];
    loadMixamoClip(root + "/animation-teste/Left Cover Sneak.fbx", skeleton, coverStand[0]);
    loadMixamoClip(root + "/animation-teste/Right Cover Sneak.fbx", skeleton, coverStand[1]);
    // agachar (Ctrl): parado e andando abaixado
    MocapClip crouchIdle, crouchWalk;
    loadMixamoClip(root + "/animation-teste/abaixando/Crouch Idle.fbx", skeleton, crouchIdle);
    loadMixamoClip(root + "/animation-teste/abaixando/Crouched Walking.fbx", skeleton, crouchWalk);
    loadMixamoClip(root + "/animation-teste/Crouched Sneaking Left.fbx", skeleton, coverLow[0]);
    loadMixamoClip(root + "/animation-teste/Crouched Sneaking Right.fbx", skeleton, coverLow[1]);
    // parkour: pulo correndo (Running Jump) e salto por cima de obstáculos (Jumping)
    MocapClip runJumpClip, vaultClip;
    loadMixamoClip(root + "/animation-teste/Jump.fbx", skeleton, runJumpClip);
    loadMixamoClip(root + "/animation-teste/parkur/Jumping.fbx", skeleton, vaultClip);
    MocapClip punchClip; // luta sem arma: segura o inimigo com a esquerda e soca com a direita
    loadMixamoClip(root + "/animation-teste/luta/seg.fbx", skeleton, punchClip);
    MocapClip comboClip; // socos sem arma (clique): cotovelada + gancho
    loadMixamoClip(root + "/animation-teste/luta/Elbow Uppercut Combo.fbx", skeleton, comboClip);
    // pulo correndo: quem sobe é a física, então o clipe fica com o pé mais baixo sempre na altura
    // do chão do modelo (mantém o agachar da saída e da chegada, tira a subida)
    if (runJumpClip.valid()) {
        // no chão (antes do impulso / depois da aterrissagem): pé mais baixo no chão.
        // no ar: tira do quadril só o arco (parábola do clipe), quem faz o arco é a física;
        // assim o quadril segue o voo e são as pernas que encolhem para cima, como nos jogos
        const float ankle = skeleton.joint[FOOT_L].y;
        const float fTake = 1.5f, fLand = 19.5f; // iguais a kRunJumpTakeoff / kRunJumpLand
        int n = (int)runJumpClip.frames.size();
        std::vector<float> hipY(n), corr(n);
        for (int i = 0; i < n; ++i) {
            glm::mat4 g[BONE_COUNT];
            computeGlobals(skeleton, runJumpClip.frames[i], g);
            hipY[i] = g[HIPS][3].y;
            corr[i] = std::max(0.0f, std::min(g[FOOT_L][3].y, g[FOOT_R][3].y) - ankle);
        }
        auto at = [&](const std::vector<float>& v, float f) {
            int a = std::clamp((int)f, 0, n - 1), b = std::min(a + 1, n - 1);
            return glm::mix(v[a], v[b], f - (float)a);
        };
        float h0 = at(hipY, fTake) - at(corr, fTake), h1 = at(hipY, fLand) - at(corr, fLand);
        float peak = *std::max_element(hipY.begin(), hipY.end());
        for (int i = 0; i < n; ++i) {
            float f = (float)i;
            if (f <= fTake || f >= fLand) { runJumpClip.frames[i].rootOffset.y -= corr[i]; continue; }
            float u = (f - fTake) / (fLand - fTake);
            float base = glm::mix(h0, h1, u) + 4.0f * u * (1.0f - u) * (peak - 0.5f * (h0 + h1));
            float off = hipY[i] - base; // quanto o quadril foge do arco (encolher/esticar)
            runJumpClip.frames[i].rootOffset.y += (glm::mix(h0, h1, u) + off) - hipY[i];
        }
    }
    // quadros do clipe: pé sai do chão / volta ao chão (medidos no arquivo)
    const float kRunJumpTakeoff = 1.5f, kRunJumpLand = 19.5f; // Jump.fbx (31 quadros)
    const float kVaultTakeoff = 10.5f;                         // Jumping (35 quadros)
    // entrar/sair da cobertura (tocam uma vez): [0] = em pé, [1] = agachado
    MocapClip coverIn[2], coverOut[2];
    {
        const std::string dir = root + "/animation-teste/cover saindo e entrando/";
        loadMixamoClip(dir + "entrando no cover em pe.fbx", skeleton, coverIn[0]);
        loadMixamoClip(dir + "entrando no cover abaixado.fbx", skeleton, coverIn[1]);
        loadMixamoClip(dir + "saindo do cover em pe.fbx", skeleton, coverOut[0]);
        loadMixamoClip(dir + "saindo do cover abaixado.fbx", skeleton, coverOut[1]);
        // a pose de costas para a parede fica olhando para +Z (como no jogo): último quadro do
        // "entrando" e primeiro do "saindo"
        for (MocapClip* c : {&coverIn[0], &coverIn[1]})
            if (c->valid()) rotateClip(*c, -poseYaw(c->frames.back()));
        for (MocapClip* c : {&coverOut[0], &coverOut[1]})
            if (c->valid()) rotateClip(*c, -poseYaw(c->frames.front()));
    }
    // costas retas na parede (o Mixamo vem com o peito um pouco girado) e as fases em que dá para
    // parar: os dois pés no chão com a abertura de quem está parado
    std::vector<float> coverIdle[4];
    {
        MocapClip* all[4] = {&coverStand[0], &coverStand[1], &coverLow[0], &coverLow[1]};
        for (int k = 0; k < 4; ++k) {
            MocapClip& c = *all[k];
            if (!c.valid()) continue;
            removeClipYaw(c);
            const int n = (int)c.frames.size();
            std::vector<float> score(n);
            for (int f = 0; f < n; ++f) {
                glm::mat4 g[BONE_COUNT];
                computeGlobals(skeleton, c.frames[f], g);
                glm::vec3 l(g[FOOT_L][3]), r(g[FOOT_R][3]);
                float width = glm::length(glm::vec2(l.x - r.x, l.z - r.z));
                score[f] = std::fabs(width - 0.3f) + 3.0f * std::fabs(l.y - r.y);
            }
            // os dois melhores quadros, separados por pelo menos 1/3 do ciclo
            int a = (int)(std::min_element(score.begin(), score.end()) - score.begin()), b = -1;
            for (int f = 0; f < n; ++f) {
                int d = std::abs(f - a);
                if (std::min(d, n - d) < n / 3) continue;
                if (b < 0 || score[f] < score[b]) b = f;
            }
            // fase = quadro/n descontado o deslocamento de fase do clipe
            for (int f : {a, b})
                if (f >= 0) coverIdle[k].push_back(std::fmod((float)f / n - c.phaseOffset + 1.0f, 1.0f));
        }
    }
    Animator animator(skeleton);
    animator.setClips(&walkClip, &runClip);
    FootIK footIK;
    footIK.enabled = !args.noIK;
    Weapon weapon; // tiros e efeitos
    // as armas deitadas perto da borda virada para o início; os fuzis com o cano para a esquerda,
    // a coronha correndo junto da borda (tudo em cima do tampo)
    Loadout loadout;
    GunHandling handling;
    float charYaw = 0.0f;
    float visualY = 0.0f; // altura do corpo na tela (suaviza os degraus da cápsula)
    float aimW = 0.0f;    // 0 = arma baixa, 1 = mirando
    bool debugWeights = args.debug;

    glm::mat4 globals[BONE_COUNT], skin[BONE_COUNT];
    glm::mat4 animGlobals[BONE_COUNT], animSkin[BONE_COUNT]; // editor de animação
    AnimEditor animEdit;
    // editor de animação no estúdio: só o boneco (e o objeto), chão escuro e grade
    World studioWorld;
    auto toStudio = [&](RenderScene& st) {
        const glm::vec3 c = glm::vec3(animEdit.stageMatrix()[3]);
        studioWorld.groundY = c.y;
        st.world = &studioWorld;
        st.studio = true;
        st.studioCenter = c;
        st.props.clear();
        st.cloths.clear();
        st.actors.clear();
        st.lights.clear();
        st.stains.clear();
        st.ripples.clear();
        st.pushers.clear();
        st.terrain = nullptr;
        st.paint = nullptr;
        st.vista = false;
        st.weapon = st.enemyWeapon = nullptr;
        st.panels.clear();
        st.panels.push_back({glm::translate(glm::mat4(1.0f), c - glm::vec3(0.0f, 0.05f, 0.0f)) *
                         glm::scale(glm::mat4(1.0f), glm::vec3(600.0f, 0.1f, 600.0f)),
                     glm::vec3(0.035f, 0.035f, 0.037f), 10, ""}); // chão fosco (sem reflexo)
        if (coat.ok() && wearCoat) coat.addCoat(st, st.characterModel, st.bones, st.characterHide);
        if (coat.ok() && wearHat) coat.addHat(st, st.characterModel, st.bones);
    };
    RenderScene scene;
    scene.world = &world;
    scene.character = &character;
    scene.bones = skin;
    scene.weapon = &weapon;
    scene.enemyWeapon = &enemyFx;

    // Layout de cada cenário (editor livre): de fábrica + o salvo em levels/; a versão final usa o
    // layout oficial embutido no executável.
#if GA_EDITOR
    loadUserScenes(root);
#endif
    std::vector<LevelLayout> layouts(sceneCount());
    defaultTestLayout(layouts[SceneTest]);
    defaultOfficialLayout(layouts[SceneOfficial]);
#if GA_EDITOR
    for (int i = 0; i < sceneCount(); ++i)
        if (layouts[i].load(root + "/" + sceneFile(i))) std::printf("[cenario] layout carregado de %s\n", sceneFile(i));
#else
    layouts[SceneCasa].parse(kBakedOfficialLevel);
#endif

    // Monta um cenário: mundo (colisões), objetos, área de combate, armas e o jogador no começo.
    // formas do editor (cubo, esfera, pirâmide): malha refeita quando muda
    std::vector<std::unique_ptr<CharacterModel>> shapeModels;
    std::vector<std::string> shapeKeys;
    auto shapeProps = [&](const LevelLayout& L, std::vector<RenderScene::Prop>& out) {
        if (shapeModels.size() < L.shapes.size()) { shapeModels.resize(L.shapes.size()); shapeKeys.resize(L.shapes.size()); }
        for (size_t i = 0; i < L.shapes.size(); ++i) {
            const ShapePlace& sp = L.shapes[i];
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%.3f %.3f %.3f %.2f %.2f %d|", sp.color.r, sp.color.g, sp.color.b, sp.rough, sp.metal, sp.smooth ? 1 : 0);
            std::string key = buf + sp.mesh.serialize();
            if (!shapeModels[i]) shapeModels[i] = std::make_unique<CharacterModel>();
            if (shapeKeys[i] != key) {
                std::vector<glm::vec3> p, n;
                std::vector<glm::vec2> uv;
                std::vector<unsigned> idx;
                sp.mesh.triangulate(p, n, uv, idx, sp.smooth);
                shapeModels[i]->buildMesh(p, n, uv, idx, sp.color, sp.rough, sp.metal);
                shapeKeys[i] = key;
            }
            out.push_back({shapeModels[i].get(), sp.matrix()});
        }
    };
    auto setupScene = [&](int id) {
        if (id == SceneOfficial && !official.load(root, layouts[SceneOfficial])) {
            std::fprintf(stderr, "[cenario] falha ao carregar o cenario oficial; usando o de teste\n");
            id = SceneTest;
        }
        if (id < 0 || id >= (int)layouts.size()) id = SceneTest;
        sceneId = id;
        LevelLayout& L = layouts[id];
        scene.props.clear();
        if (id >= SceneCount) {
            tables.clear();
            arena = buildEmptyScene(world, L);
        } else if (id == SceneTest) {
            // mapa de blocos, arena com porta e soldados (russian_soldier.glb) com AK-47, mesas com armas
            arena = buildTestScene(world, L, tables);
            for (const Table& t : tables) scene.props.push_back({&tableMesh, t.model()});
        } else {
            tables.clear();
            arena = official.build(world, scene.props, L);
            for (auto& [i, b] : L.boxes) // caixas visíveis movidas no editor livre (batente da porta)
                if (i >= 0 && i < (int)world.boxes.size() && !world.boxes[i].hidden) { world.boxes[i].min = b.first; world.boxes[i].max = b.second; }
        }
        assets.build(world, scene.props, L); // objetos arrastados do navegador de conteúdo
        for (const ShapePlace& sp : L.shapes) { // formas do editor: colisão pela caixa (já no mundo)
            if (!sp.collide || sp.mesh.v.empty()) continue;
            const glm::mat4 M = sp.matrix();
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (const glm::vec3& v : sp.mesh.v) { glm::vec3 w = glm::vec3(M * glm::vec4(v, 1.0f)); lo = glm::min(lo, w); hi = glm::max(hi, w); }
            Box b{lo, hi, sp.color};
            b.hidden = true;
            world.boxes.push_back(b);
        }
        // tecidos: cada um começa de novo na posição do layout
        for (auto& cl : cloths) cl->release();
        cloths.clear();
        scene.cloths.clear();
        for (const ClothPlace& cp : L.cloths) {
            cloths.push_back(std::make_unique<Cloth>());
            cloths.back()->build(cp, root);
            scene.cloths.push_back(cloths.back().get());
        }
        if (paintScene != id) { // relevo e pintura salvos do cenário
            paintScene = id;
            terrain.release();
            paint.release();
            if (L.terrainOn) {
                terrain.origin = L.terrainOrigin;
                terrain.size = L.terrainSize;
                terrain.n = L.terrainN;
                if (!terrain.load(root + "/" + sceneTerrainFile(id))) terrain.create(L.terrainOrigin + glm::vec2(L.terrainSize * 0.5f), L.terrainSize, L.terrainN, 0.0f);
            }
            if (L.paintOn) {
                paint.create(L.paintOrigin, L.paintSize, L.paintRes);
                for (const LevelLayout::PaintLayer& pl : L.paintLayers)
                    paint.layers.push_back({pl.albedo, pl.normal, pl.rough, pl.height, pl.ao, pl.normalDX, pl.tile, pl.kind, pl.grass, pl.depth});
                paint.uploadLayers(root);
                paint.loadWeights(root + "/" + scenePaintFile(id));
            }
        }
        CharacterModel::releaseShared(); // solta o arquivo aberto e as texturas guardadas para as partes
        world.terrain = &terrain;
        scene.vista = id == SceneCasa; // fundo gerado (morros com mata, serras e montanhas)
        scene.vistaTree = nullptr;
        scene.vistaAtlas = ""; // sem paredão de árvores no fundo: as árvores são postas com o pincel
        scene.terrain = &terrain;
        scene.paint = &paint;
        const glm::vec3 start = L.start;
        const float startYaw = L.startYaw;
        // armas: no teste em cima das mesas, perto da borda virada para o início (os fuzis com o cano
        // para a esquerda); no oficial no chão, perto de onde o personagem acorda
        loadout = Loadout();
        const struct { int table; float across, along, turn; } spots[3] = {
            {0, 0.80f, 0.45f, glm::radians(20.0f)},  // pistola
            {0, 0.60f, -0.72f, glm::radians(75.0f)}, // AK-47
            {1, 0.60f, -0.65f, glm::radians(75.0f)}, // AK-12
        };
        for (int i = 0; i < 3; ++i) {
            GunItem it;
            it.def = defs[i];
            if (auto g = L.guns.find(i); g != L.guns.end()) {
                it.drop(g->second.first, g->second.second); // posta no editor
            } else if (id == SceneTest && (int)tables.size() > spots[i].table) {
                const Table& t = tables[spots[i].table];
                it.placeOnTable(t.topPoint(spots[i].across, spots[i].along), t.facingFromPlusX(), spots[i].turn, t.pos.y);
            } else {
                glm::vec3 fwd(std::sin(startYaw), 0.0f, std::cos(startYaw)), right(-fwd.z, 0.0f, fwd.x);
                it.drop(start + fwd * 1.2f + right * (0.6f * (i - 1)), startYaw + 1.3f);
            }
            loadout.items.push_back(it);
        }
        squad.init(&soldierAssets, defs[1], arena.spawns, arena.spawnYaw, arena.targets);
        wearCoat = wearHat = true; // sem manequim no cenário, o jogador já usa
        for (const auto& mk : arena.mannequins)
            if (mk.second < 2) (mk.second == 0 ? wearCoat : wearHat) = false;
        wearArm = false;
        coat.resetSim();
        robots.init(robotOk ? &robotAssets : nullptr, arena.robots);
        handling = GunHandling();
        weapon = Weapon();
        enemyFx = Weapon();
        body = CharacterBody();
        body.pos = start;
        charYaw = startYaw;
        cam.yaw = startYaw; // câmera atrás do personagem, olhando para onde ele começa virado
        visualY = start.y;
        footIK.reset();
        renderer.resetExposure();
        std::printf("[cenario] %s\n", sceneName(id));
    };
    setupScene(startScene);

    // onde cada arma está agora: na mão, no corpo ou deitada (mesa/chão). Espaço canônico -> mundo.
    auto gunMatrix = [&](int i, const glm::mat4& charModel) {
        const GunItem& it = loadout.items[i];
        switch (it.place) {
        case GunPlace::Hand: return charModel * gunInHand(globals[HAND_R], *it.def);
        case GunPlace::Body: return charModel * slotMatrix(skeleton, globals, it.slot, *it.def);
        default: return it.groundMatrix();
        }
    };
    // eventos das animações: a arma muda de lugar. Retorna a arma que mudou (-1 nenhuma).
    auto applyEvents = [&](const GunHandling::Events& ev) {
        if (ev.grabbed) loadout.toHand(handling.item());
        if (ev.stowed) loadout.toBody(handling.item());
        return ev.grabbed || ev.stowed ? handling.item() : -1;
    };
    // Braços com a arma (segurar/mirar/pegar/guardar/sacar) por cima da animação do corpo.
    // Deixa 'globals' e 'skin' prontos.
    auto poseArms = [&](Pose& pose, const glm::mat4& charModel, const glm::vec3& aimWorld, float aimW, float recoil) {
        const glm::vec3 aimLocal = glm::vec3(glm::inverse(charModel) * glm::vec4(aimWorld, 1.0f));
        const GunDef* hd = loadout.hand >= 0 ? loadout.items[loadout.hand].def : nullptr;
        const bool rifle = hd && hd->rifle;
        if (rifle) {
            applyRifleTorso(skeleton, pose, aimLocal, aimW);
            applyRightHand(skeleton, pose, handForGun(rifleHold(skeleton, pose, *hd, aimLocal, aimW, recoil), *hd), 1.0f);
        } else if (hd) {
            applyCarryGrip(skeleton, pose, *hd, 1.0f - aimW);
            applyAimPose(skeleton, pose, *hd, aimLocal, aimW, recoil);
        }
        float support = rifle ? 1.0f : 0.0f; // mão esquerda no guarda-mão
        if (handling.busy() || handling.fading()) { // desistindo: a pose de pegar some aos poucos
            const GunItem& it = loadout.items[handling.item()];
            computeGlobals(skeleton, pose, globals);
            HandReach hr = handling.reach(skeleton, globals, *it.def, glm::inverse(charModel) * it.groundMatrix());
            applyHandReach(skeleton, pose, hr);
            if (rifle) support = hr.support;
        }
        if (rifle) applySupportHand(skeleton, pose, *hd, support);
        setFingerCurl(skeleton, pose, 1, handling.fingerCurl(hd != nullptr), hd ? 1.0f : 0.2f);
        float left = rifle ? support : aimW;
        setFingerCurl(skeleton, pose, 0, 0.3f + 0.6f * left, 0.2f + 0.4f * left);
        computeGlobals(skeleton, pose, globals);
        computeSkinMatrices(skeleton, globals, skin);
    };
    auto fillGuns = [&](const glm::mat4& charModel, std::vector<glm::mat4>& mats) {
        mats.resize(loadout.items.size());
        for (size_t i = 0; i < loadout.items.size(); ++i) mats[i] = gunMatrix((int)i, charModel);
    };
    // luzes postas no editor (do layout do cenário atual)
    auto sceneLights = [&]() {
        scene.lights.clear();
        if (sceneId < 0) return;
        for (const LightPlace& li : layouts[sceneId].lights) {
            RenderScene::Light l;
            l.type = li.type;
            l.pos = li.pos;
            l.dir = li.dir();
            l.color = li.color * li.intensity;
            l.range = std::max(0.1f, li.range);
            l.cosInner = std::cos(glm::radians(std::min(li.inner, li.outer)));
            l.cosOuter = li.type == LightPlace::Area ? std::max(0.05f, li.size) : std::cos(glm::radians(li.outer)); // área: tamanho
            l.shadow = li.shadow;
            scene.lights.push_back(l);
        }
        // pintura nos modelos (sujeira, manchas) do mesmo cenário
        scene.stains.clear();
        for (const StainPlace& st : layouts[sceneId].stains)
            scene.stains.push_back({st.pos, st.normal, st.size, st.angle, st.strength, st.soft,
                                    st.tex.empty() ? std::string() : root + "/" + st.tex});
    };
    auto sceneGuns = [&](const std::vector<glm::mat4>& mats) {
        scene.guns.clear();
        for (size_t i = 0; i < loadout.items.size(); ++i) {
            int k = (int)(std::find(defs, defs + 3, loadout.items[i].def) - defs);
            scene.guns.push_back({&gunMeshes[k], mats[i] * loadout.items[i].def->meshFix});
        }
    };
    // onde a tecla E aparece (acima da empunhadura da arma)
    auto promptFor = [&](int i) {
        const GunItem& it = loadout.items[i];
        return glm::vec3(it.groundMatrix() * glm::vec4(it.def->grip, 1.0f)) + glm::vec3(0.0f, 0.3f, 0.0f);
    };

    // ---------- modo screenshot (usado para validar rig/animações/tiro) ----------
    if (shotMode) {
        GLuint fbo, tex;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbw, fbh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);

        // armas no corpo / na mão conforme os argumentos
        const int wi = std::clamp(args.weapon, 0, 2);
        if (args.holster)
            for (int i = 0; i < 3; ++i) loadout.equipDirect(i, false);
        if (args.gun) loadout.equipDirect(wi, true);
        if (args.act) {
            if (!std::strcmp(args.act, "pickup")) {
                GunItem& it = loadout.items[wi];
                if (!it.onTable) { // no chão: de frente para a arma, vindo de onde o personagem está
                    glm::vec3 d = it.groundPos - args.pos;
                    d.y = 0.0f;
                    float facing = glm::length(d) > 0.05f ? std::atan2(d.x, d.z) : args.yaw;
                    glm::vec3 fwd(std::sin(facing), 0.0f, std::cos(facing)), right(-std::cos(facing), 0.0f, std::sin(facing));
                    it.standPos = glm::vec3(it.groundPos.x, args.pos.y, it.groundPos.z) - fwd * 0.40f - right * 0.15f;
                    it.standYaw = facing;
                }
                args.pos = loadout.items[wi].standPos;
                args.yaw = loadout.items[wi].standYaw;
                handling.startPickUp(wi);
                handling.begin();
            } else if (!std::strcmp(args.act, "stow")) {
                loadout.equipDirect(wi, true);
                handling.startStow(wi, loadout.items[wi].slot);
            } else if (!std::strcmp(args.act, "draw")) {
                loadout.equipDirect(wi, false);
                handling.startDraw(wi, loadout.items[wi].slot);
            }
            for (float t = 0.0f; t < args.actTime; t += 1.0f / 120.0f) applyEvents(handling.update(1.0f / 120.0f));
            std::printf("[act] %s t=%.2f arma %s na mao %d\n", args.act, args.actTime, defs[wi]->name.c_str(), loadout.hand);
        }
        glm::mat4 model = glm::translate(glm::mat4(1.0f), args.pos) * glm::rotate(glm::mat4(1.0f), args.yaw, glm::vec3(0, 1, 0));
        Pose pose;
        if (args.simTime > 0.0f) {
            // mesmo pipeline do jogo, com entrada fixa "para frente"
            body.pos = args.pos;
            visualY = args.pos.y;
            glm::vec3 dir(std::sin(args.yaw), 0.0f, std::cos(args.yaw));
            const float sdt = 1.0f / 120.0f;
            for (float t = 0.0f; t < args.simTime; t += sdt) {
                body.step(world, dir, args.simRun ? animator.runSpeed() : animator.walkSpeed(), false, sdt);
                arena.door.update(world, {&body}, sdt);
                for (auto& cl : cloths) cl->step(sdt, world, {&body}, {}, Wind(), t); // tecidos reagem à simulação
                for (Door& d : arena.extraDoors) d.update(world, {&body}, sdt);
                AnimInput ai;
                ai.dt = sdt;
                ai.speed = glm::length(glm::vec2(body.vel.x, body.vel.z));
                ai.verticalVel = body.vel.y;
                ai.grounded = body.grounded;
                ai.landed = body.justLanded;
                ai.landImpact = body.landImpact;
                animator.update(ai);
                visualY = body.grounded ? std::clamp(visualY + (body.pos.y - visualY) * (1.0f - std::exp(-12.0f * sdt)),
                                                     body.pos.y - 0.45f, body.pos.y + 0.45f)
                                        : body.pos.y;
                model = glm::translate(glm::mat4(1.0f), glm::vec3(body.pos.x, visualY, body.pos.z)) *
                        glm::rotate(glm::mat4(1.0f), args.yaw, glm::vec3(0, 1, 0));
                pose = animator.pose();
                footIK.apply(skeleton, pose, model, world, animator.groundedWeight(), sdt);
                if (std::getenv("GA_FOOTLOG")) { // depuração: altura dos tornozelos andando
                    glm::mat4 g[BONE_COUNT];
                    computeGlobals(skeleton, pose, g);
                    static int k = 0;
                    static bool dn[2] = {true, true};
                    for (int f = 0; f < 2; ++f) {
                        float h = glm::vec3(model * g[f ? FOOT_R : FOOT_L][3]).y - visualY;
                        if (!dn[f] && h < 0.19f) { dn[f] = true; std::printf("[pe] onda pe %d t=%.2f\n", f, ++k / 120.0f); }
                        else if (dn[f] && h > 0.22f) dn[f] = false;
                    }
                    ++k;
                }
            }
            args.pos = glm::vec3(body.pos.x, visualY, body.pos.z);
            std::printf("[sim] pos %.2f %.2f %.2f visualY %.2f estado %s\n", body.pos.x, body.pos.y, body.pos.z, visualY,
                        animator.stateName());
        } else {
            animator.forceClip(args.anim, args.phase, args.time);
            for (int i = 0; i < 8; ++i) { pose = animator.pose(); footIK.apply(skeleton, pose, model, world, 1.0f, 1.0f); }
        }

        float fovy = glm::radians(55.0f);
        if (args.aim) {
            // câmera de mira de verdade, atrás do ombro
            cam.yaw = args.yaw;
            cam.pitch = glm::radians(args.camPitch);
            cam.aimBlend = 1.0f;
            fovy = cam.fov();
        } else {
            cam.yaw = glm::radians(args.camYaw);
            cam.pitch = glm::radians(args.camPitch);
            cam.dist = cam.targetDist = args.camDist;
            cam.shoulder = 0.0f;
        }
        cam.update(world, args.pos, 1.0f);
        glm::vec3 aimPoint = cam.aimPoint(world);

        if (args.aim && loadout.hand < 0) loadout.equipDirect(wi, true);
        std::vector<glm::mat4> gunMats;
        // na porta (simulando andar até ela): mão espalmada ou ombro
        Door::Touch shotTouch = args.simTime > 0.0f ? arena.door.touch(body) : Door::Touch();
        auto poseWithGun = [&](float recoil) {
            Pose p = pose;
            if (args.coverClip) {
                std::string k = args.coverClip;
                if (k == "low" || k == "stand") {
                    const MocapClip& c = (k == "low" ? coverLow : coverStand)[args.coverClipSide & 1];
                    if (c.valid()) p = c.sample(args.coverClipPhase);
                } else if (k == "agachado" || k == "agachadoanda") { // agachar (fase 0..1)
                    const MocapClip& c = k == "agachado" ? crouchIdle : crouchWalk;
                    if (c.valid()) p = c.sample(args.coverClipPhase);
                } else if (k == "luta") { // golpe (fase 0..1)
                    if (punchClip.valid()) p = punchClip.frames[(size_t)(std::clamp(args.coverClipPhase, 0.0f, 1.0f) * (punchClip.frames.size() - 1))];
                } else if (k == "runjump" || k == "vault") { // parkour (fase 0..1)
                    const MocapClip& c = k == "vault" ? vaultClip : runJumpClip;
                    if (c.valid()) p = c.frames[(size_t)(std::clamp(args.coverClipPhase, 0.0f, 1.0f) * (c.frames.size() - 1))];
                } else { // in / out / inlow / outlow: quadro da transição (fase 0..1)
                    const MocapClip& c = (k.rfind("in", 0) == 0 ? coverIn : coverOut)[k.find("low") != std::string::npos];
                    if (c.valid()) p = c.frames[(size_t)std::clamp(args.coverClipPhase, 0.0f, 1.0f) * (c.frames.size() - 1)];
                }
            }
            if (args.animClip) { // pose de uma animação do editor
                AnimClip c;
                if (c.load(root + "/anims/" + args.animClip + ".anim")) p = c.sample(args.animClipT);
                pose = p;
                computeGlobals(skeleton, p, globals);
                computeSkinMatrices(skeleton, globals, skin);
                fillGuns(model, gunMats);
                return;
            }
            applyCrouch(skeleton, p, args.crouch, args.crouch * 0.8f);
            if (loadout.hand >= 0) applyShoulderPush(p, shotTouch.weight);
            poseArms(p, model, aimPoint, args.aim ? 1.0f : 0.0f, recoil);
            if (loadout.hand < 0 && shotTouch.weight > 0.001f) {
                glm::mat4 inv = glm::inverse(model);
                glm::vec3 pl = glm::vec3(inv * glm::vec4(shotTouch.point, 1.0f));
                applyPalmOnSurface(skeleton, p, pl.x < 0.15f, pl, glm::vec3(inv * glm::vec4(shotTouch.normal, 0.0f)), shotTouch.weight);
                computeGlobals(skeleton, p, globals);
                computeSkinMatrices(skeleton, globals, skin);
            }
            fillGuns(model, gunMats);
        };
        poseWithGun(0.0f);
        for (int i = 0; i < args.fire && loadout.hand >= 0; ++i) {
            const GunDef& d = *loadout.items[loadout.hand].def;
            weapon.cooldown = 0.0f;
            weapon.fire(world, d, gunMats[loadout.hand], aimPoint + glm::vec3(0.12f * (i % 3 - 1), 0.1f * (i % 2), 0.0f));
            weapon.update(world, i + 1 < args.fire ? 0.3f : 0.012f);
            poseWithGun(weapon.recoil);
        }

        if (args.viewCam) {
            ThirdPersonCamera view;
            view.yaw = glm::radians(args.viewYaw);
            view.pitch = glm::radians(args.viewPitch);
            view.dist = view.targetDist = args.viewDist;
            view.shoulder = 0.0f;
            view.update(world, args.viewAtSet ? args.viewAt - glm::vec3(0.0f, 1.45f, 0.0f) : args.pos, 1.0f);
            cam = view;
            fovy = glm::radians(50.0f);
        }
        scene.characterModel = model;
        scene.characterPos = args.pos;
        scene.pushers.assign(1, glm::vec4(args.pos, 0.6f));
        sceneGuns(gunMats);
        // --npc T: simula os soldados por T segundos com o jogador parado em --pos
        for (float t = 0.0f; t < args.npcTime; t += 1.0f / 60.0f) {
            arena.door.update(world, squad.aliveBodies(), 1.0f / 60.0f);
            for (Door& d : arena.extraDoors) d.update(world, squad.aliveBodies(), 1.0f / 60.0f);
            robots.update(1.0f / 60.0f);
            squad.update(world, {args.pos, glm::vec3(0.0f), true}, enemyFx, 1.0f / 60.0f);
            enemyFx.update(world, t + 1.0f / 60.0f < args.npcTime ? 1.0f / 60.0f : 0.0f);
        }
        if (args.doorOpen) { // todas as portas abertas
            arena.door.angle = -1.2f;
            arena.door.update(world, {}, 1e-4f);
            for (Door& d : arena.extraDoors) {
                d.angle = -1.2f;
                d.update(world, {}, 1e-4f);
            }
        }
        for (int k = 0; k < args.killNpc && k < (int)squad.soldiers.size(); ++k) {
            squad.damage(k, 1000.0f, glm::vec3(0, 0, -1), args.pos, squad.soldiers[k]->body.pos + glm::vec3(0, 1.4f, 0));
            for (int f = 0; f < 150; ++f) squad.update(world, {args.pos, glm::vec3(0.0f), false}, enemyFx, 1.0f / 60.0f);
        }
        scene.actors.clear();
        scene.characterHide = 0;
        scene.panels.clear();
        squad.addToScene(scene, gunMeshes[1]);
        robots.addToScene(scene);
        if (coat.ok()) { // casaco: assenta as abas antes da foto
            const char* run = std::getenv("GA_COATRUN"); // depuração: "clipe velocidade" corre antes da foto
            char clip[16] = "run";
            float spd = 0.0f;
            if (run) std::sscanf(run, "%15s %f", clip, &spd);
            const glm::vec3 fwd = glm::vec3(model[2]);
            for (int f = 0; f < 150; ++f) {
                glm::mat4 m = model;
                if (run) {
                    animator.forceClip(clip, std::fmod(f / 60.0f * 1.3f, 1.0f), f / 60.0f);
                    Pose rp = animator.pose();
                    computeGlobals(skeleton, rp, globals);
                    computeSkinMatrices(skeleton, globals, skin);
                    m = glm::translate(glm::mat4(1.0f), fwd * (spd * (f - 149) / 60.0f)) * model;
                }
                if (wearCoat) coat.update(skeleton, m, skin, world, Wind(), 1.0f / 60.0f, f / 60.0f);
            }
            if (wearCoat) coat.addCoat(scene, model, skin, scene.characterHide);
            if (wearHat) coat.addHat(scene, model, skin);
            if (std::getenv("GA_ARM") && armOk) { // depuração: GA_ARM=1 parado, GA_ARM=2 mirando para a frente
                Pose rp = animator.pose();
                glm::vec3 wr, dir;
                poseRoboArm(rp, globals, skin, model, glm::vec3(model * glm::vec4(0.0f, 1.5f, 12.0f, 1.0f)),
                            std::getenv("GA_ARM")[0] >= '2' ? 1.0f : 0.0f, wr, dir);
                scene.actors.push_back({&armModel, model, armSkin});
                scene.characterHide |= armMask;
                if (std::getenv("GA_ARM")[0] == '3') { // depuração: raio
                    glm::vec3 f = glm::vec3(model * glm::vec4(wr + dir * 0.13f, 1.0f));
                    weapon.beams.clear();
                    weapon.beams.push_back({f, f + glm::normalize(glm::vec3(model * glm::vec4(dir, 0.0f))) * 12.0f, 0.05f});
                }
            }
            dressMannequins(scene, 1.0f / 60.0f, world);
        }
        arena.door.addPanels(scene.panels);
        for (const Door& d : arena.extraDoors) d.addPanels(scene.panels);
        sceneLights();
        for (RenderScene::Panel& pn : scene.panels) // imagem da folha da porta: caminho a partir da raiz
            if (!pn.image.empty() && pn.image[0] != '/') pn.image = root + "/" + pn.image;
        scene.view = cam.view;
        scene.proj = glm::perspective(fovy, (float)fbw / fbh, 0.05f, 1000.0f);
        scene.camPos = cam.pos;
        scene.debugWeights = debugWeights;
        scene.crosshairAlpha = args.aim && !args.viewCam ? 1.0f : 0.0f;
        int pick = handling.busy() ? -1 : loadout.pickable(args.pos);
        scene.promptAlpha = pick >= 0 ? 1.0f : 0.0f;
        if (pick >= 0) scene.promptWorld = promptFor(pick);
        scene.time = 30.0f;
        if (const char* rp = std::getenv("GA_RIPPLES")) { // depuração: "x z idade força;..." ondas na foto
            std::string all = rp;
            for (size_t a = 0; a < all.size();) {
                size_t b = all.find(';', a);
                float x, z, age, st;
                if (std::sscanf(all.substr(a, b - a).c_str(), "%f %f %f %f", &x, &z, &age, &st) == 4)
                    scene.ripples.push_back(glm::vec4(x, z, scene.time - age, st));
                if (b == std::string::npos) break;
                a = b + 1;
            }
        }
        for (auto& cl : cloths) cl->upload();
        if (args.menu) menu::init(win, false);
        const int frames = std::max(1, args.bench);
        glFinish();
        double t0 = glfwGetTime();
        for (int i = 0; i < frames; ++i) {
            renderer.render(scene, 1.0f / 60.0f, fbo);
            if (args.menu) {
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                bool changed;
                menu::beginFrame();
                menu::drawPauseMenu(gfx, changed);
                menu::endFrame();
            }
        }
        glFinish();
        if (args.bench) std::printf("[bench] %.2f ms por quadro (%dx%d)\n", (glfwGetTime() - t0) * 1000.0 / frames, fbw, fbh);
        std::vector<unsigned char> px((size_t)fbw * fbh * 4);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        stbi_flip_vertically_on_write(1);
        stbi_write_png(args.shot, fbw, fbh, 4, px.data(), fbw * 4);
        std::printf("[shot] salvo %s\n", args.shot);
        glfwTerminate();
        return 0;
    }

    // ---------- jogo ----------
    printControls();
    glfwSetScrollCallback(win, scrollCallback);
    if (!menu::init(win, true)) {
        std::fprintf(stderr, "Falha ao iniciar o menu (ImGui)\n");
        return 1;
    }
    glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    if (glfwRawMouseMotionSupported()) glfwSetInputMode(win, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
    bool mouseCaptured = !args.menu;
    if (args.menu) glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    double lastMx, lastMy;
    glfwGetCursorPos(win, &lastMx, &lastMy);

    const float fixedDt = 1.0f / 120.0f;
    float accumulator = 0.0f;
    double lastTime = glfwGetTime(), titleTimer = 0.0;
    int frames = 0;
    bool f1Was = false, f2Was = false, escWas = false, eWas = false, gWas = false, lmbWas = false;
    bool numWas[kSlotCount] = {};
    bool fireQueued = false;
    bool rmbWas = false;
    bool menuOpen = args.menu; // --menu: já começa com o menu aberto
    bool vsync = gfx.vsync;
    float gameTime = 0.0f, fpsShown = 0.0f, msShown = 0.0f;
    float hipFireTimer = 0.0f; // atirar sem segurar o botão direito levanta a arma por um instante
    float promptAlpha = 0.0f;
    std::vector<glm::vec4> ripples; // ondas na água (x, z, início, força)
    bool footDown[2] = {true, true};
    glm::vec3 promptPos(0.0f);
    std::vector<glm::mat4> gunMats, lastGuns;
    fillGuns(glm::mat4(1.0f), lastGuns);
    int transferItem = -1;  // arma trocando de lugar (mesa/corpo <-> mão): suaviza o encaixe
    glm::mat4 transferFrom(1.0f);
    float transferT = 1.0f;
    // próximo gesto depois de guardar a arma da mão (trocar de arma / pegar outra da mesa)
    enum class Next { None, Draw, PickUp } next = Next::None;
    int nextItem = -1;
    float hitch = 0.0f; // pausa curta entre guardar e o próximo gesto

    // combate na arena: vida do jogador, morte/renascimento e ondas de soldados
    float health = 100.0f, sinceHurt = 10.0f, hurtFlash = 0.0f, hitMarker = 0.0f, deadT = 0.0f, waveT = 0.0f;
    bool playerAlive = true, hitKill = false;
    int kills = 0, wave = 1;
    float doorW = 0.0f; // empurrando a porta (mão ou ombro)
    Ragdoll playerRag;  // corpo mole quando o jogador morre
    // cobertura (Q): colado numa caixa/parede; agacha atrás das baixas, espia pela quina nas altas
    bool coverOn = false, coverEntering = false, qWas = false, coverHint = false;
    // animação de entrar/sair da cobertura tocando: 1 = entrando, -1 = saindo
    int coverTrans = 0;
    float transT = 0.0f, transYaw = 0.0f, transYawFrom = 0.0f;
    float transClipYaw = 0.0f; // giro do clipe neste quadro (vai para a direção do personagem, não para a pose)
    // parkour: pulo correndo (clipe sincronizado com o voo) e salto por cima de obstáculos
    bool runJumpOn = false, vaultOn = false;
    float runJumpRate = 1.0f;     // velocidade do clipe no ar (o trecho no ar dura o mesmo que o voo)
    float runJumpT = 0.0f, vaultT = 0.0f, vaultT0 = 0.0f, vaultSpeed = 0.0f, vaultYaw = 0.0f;
    glm::vec3 vaultDir(0.0f, 0.0f, 1.0f);
    glm::vec3 vaultPlant(0.0f); // onde a mão esquerda apoia no topo do obstáculo (com arma na mão)
    auto frameTime = [](const MocapClip& c, float f) { return f / (float)c.frames.size() * c.duration; };
    // começa o Running Jump: o trecho no ar do clipe é esticado para durar o voo inteiro (2 vy / g)
    auto startRunJump = [&](float vy) {
        if (!runJumpClip.valid()) return;
        float clipAir = frameTime(runJumpClip, kRunJumpLand) - frameTime(runJumpClip, kRunJumpTakeoff);
        runJumpRate = std::clamp(clipAir / (2.0f * vy / kGravity), 0.4f, 1.5f);
        runJumpOn = true;
        runJumpT = frameTime(runJumpClip, kRunJumpTakeoff - 1.5f); // um pouco antes do impulso (entra suave)
    };
    // pose do clipe no tempo t, tocando uma vez (sem voltar ao começo)
    // luta sem arma (clipe animation-teste/luta/seg.fbx): a esquerda agarra o inimigo e a direita soca
    constexpr float kFightGrab = 12.0f / 30.0f, kFightHit = 49.0f / 30.0f, kFightEnd = 78.0f / 30.0f;
    int fightTarget = -1;
    float fightT = -1.0f, fightK = 1.0f, fightYaw = 0.0f;
    bool fightHit = false;
    glm::vec3 fightDir(0.0f, 0.0f, 1.0f);
    // combo de socos (clique sem arma). Tempos do clipe Elbow Uppercut Combo (30 qps):
    //   golpe 1 (cotovelada) acerta no quadro 21; sem 2º clique sai misturando a partir do 27;
    //   golpe 2 (gancho) acerta no 40; volta à guarda até o 74 (dá para começar outro combo a partir do 58)
    constexpr float kCombo1Hit = 21.0f / 30.0f, kCombo1Exit = 27.0f / 30.0f, kCombo2Hit = 40.0f / 30.0f;
    constexpr float kComboCancel = 58.0f / 30.0f, kComboOut = 0.35f;
    // sem a preparação: começa no quadro 13 (braço já saindo) e toca 25% mais rápido -> soco logo após o clique
    constexpr float kComboStart = 13.0f / 30.0f, kComboSpeed = 1.25f;
    // pés presos no chão na saída dos golpes (até o jogador andar): não escorregam voltando à pose parada
    float feetLockW = 0.0f, feetLockT = 0.0f;
    bool feetLockWant = false;
    glm::vec3 feetLockPos[2] = {glm::vec3(0.0f), glm::vec3(0.0f)};
    int comboStage = 0;          // 0 parado, 1 primeiro golpe, 2 segundo golpe
    // andando/correndo: o golpe vale só da cintura para cima (pernas continuam na locomoção)
    bool comboMoving = false;
    float comboUpperOnly = 0.0f; // 0 = golpe de corpo inteiro (parado), 1 = só tronco e braços
    float comboT = 0.0f, comboExitT = -1.0f, hitStop = 0.0f, comboYaw = 0.0f, punchShake = 0.0f;
    bool comboQueued = false, comboHit1 = false, comboHit2 = false;
    int comboTarget = -1;
    glm::vec3 fightHandL(0.0f); // mão esquerda no mundo (quadro anterior): o inimigo seguro vai junto com ela
    bool fightHandOk = false;
    auto sampleOnce = [](const MocapClip& c, float t) {
        const int n = (int)c.frames.size();
        float f = std::clamp(t / c.duration, 0.0f, 1.0f) * (n - 1);
        int i0 = std::min((int)f, n - 1), i1 = std::min(i0 + 1, n - 1);
        return blendPose(c.frames[i0], c.frames[i1], f - i0);
    };
    // Obstáculo na frente, medido pelo perfil de altura do chão ao longo do caminho (de 10 em 10 cm),
    // no centro e nos dois lados do corpo. 0 = nada, 1 = salto de parkour (65 cm a 1,15 m),
    // 2 = baixo (só passa a perna por cima com um pulinho). Recusa escada (continua subindo),
    // coisas compridas (mesa de lado), a ponta do obstáculo e o que não tem chão livre do outro lado.
    auto findVault = [&](const glm::vec3& pos, const glm::vec3& dir, float& faceDist, float& height) {
        const glm::vec3 side(-dir.z, 0.0f, dir.x);
        const float step = 0.1f, range = 3.2f;
        float face = 1e9f, end = -1.0f, top = 0.0f;
        for (float off : {0.0f, -0.25f, 0.25f}) {
            float f = -1.0f, e = -1.0f, h = 0.0f;
            bool after = false; // já passou do obstáculo
            for (float d = step; d <= range; d += step) {
                glm::vec3 p = pos + dir * d + side * off;
                float g = world.groundHeightAt(p.x, p.z, pos.y + 3.0f) - pos.y;
                bool solid = g > kStepHeight - 0.02f;
                if (solid && after) return 0; // subiu de novo depois: escada / mais obstáculos
                if (solid) {
                    if (f < 0.0f) f = d;
                    e = d;
                    h = std::max(h, g);
                } else if (f >= 0.0f) {
                    after = true;
                    if (d - e > 1.1f) break; // chão livre o bastante para cair
                }
            }
            if (f < 0.0f || !after) return 0;             // não tem obstáculo (ou não acaba): nada
            if (off != 0.0f && std::fabs(f - face) > 0.25f) return 0; // ponta / quina: não é o mesmo obstáculo
            face = std::min(face, f);
            end = std::max(end, e);
            top = std::max(top, h);
        }
        float depth = end - face + step;
        if (depth > 1.3f || top > 1.15f) return 0;
        // espaço livre por cima para o corpo passar
        glm::vec3 over = pos + glm::vec3(0.0f, top + 0.45f, 0.0f);
        if (world.raycast(over, dir, end + 1.0f) < end + 1.0f) return 0;
        faceDist = face - step * 0.5f;
        height = top;
        return top >= 0.65f ? 1 : 2;
    };
    if (args.vaultTest) { // depuração do parkour: o que ele faria em cada ponto
        const struct { const char* name; glm::vec3 pos, dir; } tests[] = {
            {"escada", {6.5f, 0, 4.0f}, {0, 0, 1}},          {"azul baixa 0.5", {-4.5f, 0, 4.0f}, {0, 0, 1}},
            {"azul 0.8", {-4.5f, 0, 7.0f}, {0, 0, 1}},       {"mureta arena", {-7.0f, 0, 30.0f}, {0, 0, 1}},
            {"ponta da mureta", {-8.45f, 0, 30.0f}, {0, 0, 1}}, {"mesa (lado comprido)", {2.2f, 0, 1.6f}, {0, 0, 1}},
            {"mesa (pela ponta)", {0.3f, 0, 3.0f}, {1, 0, 0}},
        };
        if (getenv("GA_BOXES")) // depuração: caixas de colisão numa região (x0 z0 x1 z1)
            {
                float r[4];
                std::sscanf(getenv("GA_BOXES"), "%f %f %f %f", &r[0], &r[1], &r[2], &r[3]);
                for (const Box& b : world.boxes)
                    if (b.max.x > r[0] && b.min.x < r[2] && b.max.z > r[1] && b.min.z < r[3] && b.max.y > -10.0f)
                        std::printf("[caixa] x %.2f..%.2f y %.2f..%.2f z %.2f..%.2f %s\n", b.min.x, b.max.x, b.min.y,
                                    b.max.y, b.min.z, b.max.z, b.solid ? "" : "(so raios)");
            }
        for (auto& t : tests) {
            float face = 0, h = 0;
            int k = findVault(t.pos, glm::normalize(t.dir), face, h);
            std::printf("[parkour] %-22s -> %s (frente %.2f m, altura %.2f m)\n", t.name,
                        k == 1 ? "SALTO" : k == 2 ? "pulinho" : "nada", face, h);
        }
        for (int i = 0; i < SceneCount; ++i) { // layout: salvar e ler de volta tem que dar o mesmo texto
            LevelLayout copy;
            copy.parse(layouts[i].serialize());
            std::printf("[layout] %s: ida e volta %s\n", sceneName(i), copy.serialize() == layouts[i].serialize() ? "ok" : "DIFERENTE");
        }
        glfwTerminate();
        return 0;
    }
    const MocapClip* transClip = nullptr;
    glm::vec3 transFrom(0.0f), transTo(0.0f);
    CoverFace coverF;
    float coverCrouch = 0.0f, coverPeek = 0.0f, peekSide = 1.0f, peekEdge = 0.0f;
    float coverAnimW = 0.0f, coverPhase = 0.0f; // peso e fase do clipe de cobertura
    struct GunSway { glm::vec3 off{0.0f}, vel{0.0f}, pivot{0.0f}, prevPivot{0.0f}, pvS{0.0f}, pvSPrev{0.0f}; bool init = false, on = false; };
    std::vector<GunSway> gunSway; // balanço das armas guardadas no corpo
    // Armas guardadas no corpo (Editar arma > Nas costas/Na cintura > Balanço): pendurada pelo ponto de fixação.
    // O centro da arma tem um deslocamento (mola amortecida) em relação ao lugar de descanso; a aceleração do
    // ponto de fixação (suavizada, sem o tremor dos passos) empurra a massa para trás pela inércia. Integração
    // em subpassos com amortecimento implícito: estável com qualquer dt, sem tremedeira.
    auto applySway = [&](std::vector<glm::mat4>& mats, float dt, const glm::mat4& charModel) {
        if (gunSway.size() != loadout.items.size()) gunSway.assign(loadout.items.size(), GunSway());
        const glm::vec3 fwd = glm::normalize(glm::vec3(charModel[2].x, 0.0f, charModel[2].z)); // frente do personagem
        for (size_t i = 0; i < loadout.items.size() && i < mats.size(); ++i) {
            GunSway& g = gunSway[i];
            const GunItem& it = loadout.items[i];
            if (it.place != GunPlace::Body || dt <= 0.0f) { g = GunSway(); continue; }
            const GunDef& gd = *it.def;
            const GunSwayCfg& c = gunTuning(gd).sway[std::clamp(it.slot, 0, kSlotCount - 1)];
            const glm::mat4 M = mats[i];
            const glm::vec3 muz = glm::vec3(M * glm::vec4(gd.muzzle, 1.0f));
            const glm::vec3 grip = glm::vec3(M * glm::vec4(gd.grip, 1.0f));
            const glm::vec3 stock = glm::vec3(M * glm::vec4(gd.grip - (gd.muzzle - gd.grip) * 0.45f, 1.0f));
            glm::vec3 pivot = c.pivot == 1 ? grip : c.pivot == 2 ? muz : c.pivot == 3 ? stock : (muz.y > stock.y ? muz : stock);
            pivot += glm::normalize(muz - grip) * (c.along * 0.01f);
            g.pivot = pivot;
            g.on = c.on;
            const glm::vec3 rest = (muz + stock) * 0.5f;
            const float L = glm::length(rest - pivot);
            if (!c.on || L < 0.03f) { g.init = false; continue; }
            const float h = std::min(dt, 1.0f / 20.0f);
            if (!g.init || glm::length(pivot - g.prevPivot) > 1.0f) {
                g = GunSway(); g.pivot = pivot; g.on = true; g.prevPivot = pivot; g.init = true;
            }
            // velocidade do ponto suavizada (tira o tremor de alta frequência dos passos) -> aceleração
            const glm::vec3 pv = (pivot - g.prevPivot) / h;
            g.prevPivot = pivot;
            g.pvSPrev = g.pvS;
            g.pvS += (pv - g.pvS) * (1.0f - std::exp(-h * 10.0f));
            glm::vec3 accP = (g.pvS - g.pvSPrev) / h;
            const float aLen = glm::length(accP);
            if (aLen > 40.0f) accP *= 40.0f / aLen;
            const glm::vec3 axis = (rest - pivot) / L;
            const float k = std::max(c.stiff, 1.0f);
            const float damp = std::max(c.damp, 0.9f * std::sqrt(k)); // nunca muito pouco amortecido
            const float maxOff = std::sin(glm::radians(c.maxDeg)) * L;
            const int steps = std::max(1, (int)std::ceil(h / (1.0f / 240.0f)));
            const float hs = h / steps;
            for (int s = 0; s < steps; ++s) {
                glm::vec3 f = -g.off * k - accP * c.force;
                g.vel = (g.vel + f * hs) / (1.0f + damp * hs);
                g.vel -= axis * glm::dot(g.vel, axis); // só gira em volta do ponto
                g.off += g.vel * hs;
                g.off -= axis * glm::dot(g.off, axis);
                float into = glm::dot(g.off, fwd); // não entra no corpo
                if (into > 0.0f) { g.off -= fwd * into; float vi = glm::dot(g.vel, fwd); if (vi > 0.0f) g.vel -= fwd * vi; }
                float ol = glm::length(g.off);
                if (ol > maxOff) { glm::vec3 n = g.off / ol; g.off = n * maxOff; float vn = glm::dot(g.vel, n); if (vn > 0.0f) g.vel -= n * vn; }
            }
            glm::vec3 a1 = glm::normalize(axis * L + g.off);
            float ang = std::acos(std::clamp(glm::dot(axis, a1), -1.0f, 1.0f));
            glm::vec3 ax = glm::cross(axis, a1);
            if (ang > 1e-4f && glm::length(ax) > 1e-6f)
                mats[i] = glm::translate(glm::mat4(1.0f), pivot) * glm::rotate(glm::mat4(1.0f), ang, glm::normalize(ax)) *
                          glm::translate(glm::mat4(1.0f), -pivot) * M;
        }
    };
    bool crouched = false, ctrlWas = false;      // agachado (Ctrl liga/desliga)
    float crouchW = 0.0f, crouchMoveW = 0.0f, crouchIdlePh = 0.0f, crouchWalkPh = 0.0f;
    float crouchT = 0.0f; // transição procedural: 0 = em pé ... 1 = agachado (linear; o peso usa uma curva suave)
    int coverSide = 0;                           // lado pedido: 0 = indo para a esquerda, 1 = direita
    float coverSideW = 0.0f;                     // mistura entre os clipes (0 = esquerda, 1 = direita), suave
    Door::Touch doorTouch;

    // editor de armas: o jogo fica pausado; o personagem mostra a arma escolhida no modo escolhido
    bool editorOpen = false;
    menu::GunEditor ed;
    float edPanel = 0.0f;                      // fração da tela ocupada pelo painel
    float edYaw = 0.0f, edPitch = 0.15f, edDist = 2.2f; // câmera em volta do personagem (yaw relativo a ele)
    int edLastMode = -1;
    bool edDragging = false;
    Loadout savedLoadout;
    GunHandling savedHandling;
    Animator previewAnim(skeleton);
    previewAnim.setClips(&walkClip, &runClip);
    const char* gunNames[3];
    bool gunIsRifle[3];
    for (int i = 0; i < 3; ++i) { gunNames[i] = defs[i]->name.c_str(); gunIsRifle[i] = defs[i]->rifle; }
    auto setEditor = [&](bool open) {
        if (open == editorOpen) return;
        editorOpen = open;
        if (open) {
            savedLoadout = loadout;
            savedHandling = handling;
            handling.cancel();
            ed.dirty = false;
            ed.status.clear();
            edLastMode = -1;
        } else {
            loadout = savedLoadout;
            handling = savedHandling;
            if (ed.dirty) loadGunTuning(weaponsPath); // fechou sem aplicar: volta ao que estava salvo
            ed.dirty = false;
            fillGuns(glm::mat4(1.0f), lastGuns);
        }
    };

    // cena de abertura do cenário oficial (último cômodo da casa)
    Cinematic cine;
    glm::mat4 cineGlobals[BONE_COUNT], cineSkin[BONE_COUNT];
    auto startCine = [&]() {
        if (sceneId != SceneOfficial || getenv("GA_NOCINE")) return;
        const glm::vec3 a(7.7f, 0.0f, -27.2f);
        cine.start(glm::vec3(a.x, world.groundHeightAt(a.x, a.z, 1.5f), a.z), 0.0f);
        cine.useClip(root + "/anims/abertura.anim", skeleton, walkClip); // editável no editor de animação
        if (const char* ct = getenv("GA_CINE_T")) cine.setTime((float)std::atof(ct)); // depuração: começa nesse ponto
    };
    // editor do jogo (abre direto na versão de desenvolvimento; menu > Edição livre)
    FreeEditor freeEdit;
    bool playFromEditor = false;  // jogando a partir do editor: Esc para e volta
    bool gunFromEditor = false;   // editor da arma aberto pelo editor: ao fechar, volta para ele
    bool editorSettings = false;  // menu de configurações aberto por cima do editor
    auto freeEditContext = [&]() {
        LevelLayout& L = layouts[sceneId];
        FreeEditor::Context c{L, world, scene.props, {}, L.hasDoor ? &arena.door : nullptr, root, sceneId};
        for (const PropPlace& p : L.props)
            c.propMeshes.push_back(!p.asset.empty() ? assets.mesh(p.asset)
                                   : sceneId == SceneTest ? &tableMesh : official.mesh(p.name));
        for (const PropPlace& p : L.props) { // triângulos de cada objeto (o pincel acerta a superfície exata)
            const std::vector<glm::vec3>* t = nullptr;
            if (!p.asset.empty()) {
                if (AssetLibrary::Entry* e = assets.get(p.asset)) t = &e->tris;
            } else if (sceneId == SceneOfficial && p.name == "mapa")
                t = &official.mapTris;
            c.propTris.push_back(t);
        }
        c.assets = &assets;
        c.terrain = &terrain;
        c.paint = &paint;
        for (int i = 0; i < 3; ++i) {
            c.gunNames.push_back(defs[i]->name);
            c.gunFiles.push_back(defs[i]->file);
            const GunItem it = i < (int)loadout.items.size() ? loadout.items[i] : GunItem(); // editor do braço: sem armas
            c.gunPos.push_back(it.groundPos);
            c.gunYaw.push_back(it.groundYaw);
        }
        return c;
    };
    // sai da edição: o cenário fica como foi editado e o jogo volta (do início do cenário)
    auto exitFreeEdit = [&]() {
        freeEdit.end();
        setupScene(sceneId);
        coverOn = coverEntering = runJumpOn = vaultOn = false;
        coverTrans = 0;
        transferT = 1.0f;
        fillGuns(glm::mat4(1.0f), lastGuns);
        // fecha o menu e volta a capturar o mouse
        menuOpen = false;
        mouseCaptured = true;
        glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
        glfwGetCursorPos(win, &lastMx, &lastMy);
    };

#if GA_EDITOR
    if (args.freeEdit) {
        glm::vec3 back(std::sin(charYaw), 0.0f, std::cos(charYaw));
        glm::vec3 p = body.pos - back * 4.0f + glm::vec3(0.0f, 2.5f, 0.0f);
        float y = charYaw, pt = 0.35f;
        if (const char* c = getenv("GA_CAM")) std::sscanf(c, "%f %f %f %f %f", &p.x, &p.y, &p.z, &y, &pt); // depuração
        freeEdit.begin(p, y, pt, root);
        if (getenv("GA_ANIM")) animEdit.begin(root, body.pos, charYaw); // depuração: abre direto o editor de animação
    }
#endif
    if (!args.freeEdit && !shotMode) startCine();
    while (!glfwWindowShouldClose(win)) {
        double now = glfwGetTime();
        float realDt = (float)std::min(now - lastTime, 0.1);
        lastTime = now;
        glfwPollEvents();

        // --- entrada: Esc abre/fecha o menu (o jogo pausa enquanto ele está aberto)
        // controle (Xbox, PlayStation ou genérico com mapeamento do SDL): o primeiro conectado
        GLFWgamepadstate pad{};
        bool padOn = false;
        static int padStyle = 1; // 1 Xbox/genérico, 2 PlayStation
        static bool usingPad = false;
        for (int j = GLFW_JOYSTICK_1; j <= GLFW_JOYSTICK_LAST && !padOn; ++j)
            if (glfwJoystickIsGamepad(j) && glfwGetGamepadState(j, &pad)) {
                padOn = true;
                std::string n = glfwGetGamepadName(j) ? glfwGetGamepadName(j) : "";
                for (char& ch : n) ch = (char)std::tolower((unsigned char)ch);
                const bool ps = n.find("ps") != std::string::npos || n.find("sony") != std::string::npos ||
                                n.find("dualshock") != std::string::npos || n.find("dualsense") != std::string::npos ||
                                n.find("wireless controller") != std::string::npos;
                padStyle = ps ? 2 : 1;
            }
        auto padBtn = [&](int b) { return padOn && pad.buttons[b] == GLFW_PRESS; };
        auto padAxis = [&](int a, float dead = 0.18f) {
            if (!padOn) return 0.0f;
            float v = pad.axes[a];
            return std::fabs(v) < dead ? 0.0f : (v - std::copysign(dead, v)) / (1.0f - dead);
        };
        if (padOn) { // ícone do botão: muda para o do controle quando ele é usado, volta ao teclado se mexer nele
            bool any = std::fabs(pad.axes[0]) > 0.3f || std::fabs(pad.axes[1]) > 0.3f || std::fabs(pad.axes[2]) > 0.3f ||
                       std::fabs(pad.axes[3]) > 0.3f;
            for (int b = 0; b <= GLFW_GAMEPAD_BUTTON_LAST; ++b) any |= pad.buttons[b] == GLFW_PRESS;
            if (any) usingPad = true;
        }
        for (int k : {GLFW_KEY_W, GLFW_KEY_A, GLFW_KEY_S, GLFW_KEY_D, GLFW_KEY_E, GLFW_KEY_SPACE})
            if (glfwGetKey(win, k) == GLFW_PRESS) usingPad = false;
        scene.promptStyle = usingPad && padOn ? padStyle : 0;
        if (const char* ps = getenv("GA_PADICON")) scene.promptStyle = std::atoi(ps); // depuração
        // botões do controle -> teclas do jogo
        auto padKey = [&](int k) {
            switch (k) {
            case GLFW_KEY_SPACE: return padBtn(GLFW_GAMEPAD_BUTTON_A);          // A / X: pular
            case GLFW_KEY_E: return padBtn(GLFW_GAMEPAD_BUTTON_X);              // X / quadrado: pegar
            case GLFW_KEY_Q: return padBtn(GLFW_GAMEPAD_BUTTON_B);              // B / bola: cobertura
            case GLFW_KEY_G: return padBtn(GLFW_GAMEPAD_BUTTON_DPAD_DOWN);      // soltar a arma
            case GLFW_KEY_1: return padBtn(GLFW_GAMEPAD_BUTTON_DPAD_LEFT);      // pistola
            case GLFW_KEY_2: return padBtn(GLFW_GAMEPAD_BUTTON_DPAD_UP);        // fuzil 1
            case GLFW_KEY_3: return padBtn(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT);     // fuzil 2
            case GLFW_KEY_LEFT_SHIFT: return padBtn(GLFW_GAMEPAD_BUTTON_LEFT_THUMB); // L3: correr
            case GLFW_KEY_ENTER: return padBtn(GLFW_GAMEPAD_BUTTON_BACK);       // View / Share: pular a cena
            case GLFW_KEY_K: return padBtn(GLFW_GAMEPAD_BUTTON_Y);              // Y / triângulo: agarrar e socar
            case GLFW_KEY_LEFT_CONTROL: return padBtn(GLFW_GAMEPAD_BUTTON_RIGHT_THUMB); // R3: agachar
            default: return false;
            }
        };
        bool esc = glfwGetKey(win, GLFW_KEY_ESCAPE) == GLFW_PRESS || padBtn(GLFW_GAMEPAD_BUTTON_START);
        auto setMenu = [&](bool open) {
            menuOpen = open;
            mouseCaptured = !open;
            glfwSetInputMode(win, GLFW_CURSOR, open ? GLFW_CURSOR_NORMAL : GLFW_CURSOR_DISABLED);
            glfwGetCursorPos(win, &lastMx, &lastMy);
            if (!open) gfx.save(settingsPath);
        };
        if (esc && !escWas && !freeEdit.active()) { // na edição livre o Esc é do editor
            if (editorOpen) setEditor(false); // Esc no editor volta ao menu
            else if (playFromEditor) { // Parar: volta ao editor com o cenário do começo
                playFromEditor = false;
                setupScene(sceneId);
                playerRag.stop();
                playerAlive = true;
                health = 100.0f;
                freeEdit.resume();
                menuOpen = true;
                mouseCaptured = false;
                glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            } else setMenu(!menuOpen);
        }
        escWas = esc;
        const float dt = menuOpen ? 0.0f : realDt; // tempo de jogo
        gameTime += dt;
        if (gfx.dayCycle && dt > 0.0f) {
            gfx.timeOfDay += dt * gfx.dayCycleSpeed / 60.0f;
            if (gfx.timeOfDay > 19.0f) gfx.timeOfDay = 5.5f;
        }
        // gatilhos: RT/R2 atira, LT/L2 mira
        const bool rt = padOn && pad.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.3f, lt = padOn && pad.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] > 0.3f;
        bool lmb = !menuOpen && (glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS || rt);
        bool rmb = !menuOpen && ((mouseCaptured && glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) || lt);
        bool lmbPressed = lmb && !lmbWas;
        lmbWas = lmb;
        if (!mouseCaptured && !menuOpen && lmbPressed) {
            glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
            mouseCaptured = true;
            glfwGetCursorPos(win, &lastMx, &lastMy);
            lmbPressed = false; // esse clique só recaptura o mouse
        }
        static bool fightKeyDebug = false;
        if (const char* gf = getenv("GA_FIGHT")) { // depuração: no quadro N fica a 1,8 m do soldado 0 e dá o golpe
            static int fr = 0;
            if (++fr == std::atoi(gf) && !squad.soldiers.empty()) {
                Soldier& s = *squad.soldiers[0];
                glm::vec3 f(std::sin(s.yaw), 0.0f, std::cos(s.yaw));
                body.pos = s.body.pos + f * 1.8f;
                body.pos.y = s.body.pos.y;
                charYaw = cam.yaw = std::atan2(-f.x, -f.z);
                mouseCaptured = true;
                fightKeyDebug = true;
            }
        }
        if (const char* gc = getenv("GA_COMBO")) { // depuração: "N cliques": no quadro N a 1,5 m do soldado 0 e clica
            static int fr = 0;
            int at = 0, clicks = 1;
            std::sscanf(gc, "%d %d", &at, &clicks);
            ++fr;
            if (fr == at && !squad.soldiers.empty()) {
                Soldier& s = *squad.soldiers[0];
                glm::vec3 f(std::sin(s.yaw), 0.0f, std::cos(s.yaw));
                body.pos = s.body.pos + f * 1.1f;
                body.pos.y = s.body.pos.y;
                charYaw = cam.yaw = std::atan2(-f.x, -f.z);
                mouseCaptured = true;
            }
            static glm::vec3 still(0.0f);
            if (fr == at && !squad.soldiers.empty()) still = squad.soldiers[0]->body.pos;
            if (fr >= at && !squad.soldiers.empty() && squad.soldiers[0]->alive) { // fica parado para o teste
                squad.soldiers[0]->grabbed = true;
                squad.soldiers[0]->holdPos = still;
            }
            static bool second = false;
            if (fr == at + 1) lmbPressed = true;
            if (clicks > 1 && !second && comboStage == 1 && comboT > kComboStart + 0.1f) { lmbPressed = true; second = true; }
        }
        // --- combo de socos: clique sem arma. Clique durante o 1º golpe fica guardado e emenda o 2º.
        // Escolha do alvo como nos jogos AAA (Arkham/Spider-Man/God of War): pontua cada inimigo por
        // distância e por quanto está na direção da câmera/do corpo; o alvo do golpe anterior tem
        // preferência (o combo não pula de um para outro à toa). Alcance de 4,5 m: o golpe "puxa" até ele.
        auto pickComboTarget = [&]() {
            glm::vec3 fwdC(std::sin(cam.yaw), 0.0f, std::cos(cam.yaw)), fwdB(std::sin(charYaw), 0.0f, std::cos(charYaw));
            float bestScore = 1e9f;
            int bi = -1;
            for (size_t i = 0; i < squad.soldiers.size(); ++i) {
                const Soldier& s = *squad.soldiers[i];
                if (!s.alive) continue;
                glm::vec3 d = s.body.pos - body.pos;
                d.y = 0.0f;
                float l = glm::length(d);
                if (l < 1e-3f) { bi = (int)i; break; }
                if (l > 4.5f || std::fabs(s.body.pos.y - body.pos.y) > 1.2f) continue;
                float facing = std::max(glm::dot(d / l, fwdC), glm::dot(d / l, fwdB));
                if (facing < (l < 1.4f ? -0.2f : 0.35f)) continue; // bem perto vale até de lado
                float score = l + (1.0f - facing) * 2.5f - ((int)i == comboTarget ? 0.8f : 0.0f);
                if (score < bestScore) { bestScore = score; bi = (int)i; }
            }
            return bi;
        };
        if (lmbPressed && mouseCaptured && loadout.hand < 0 && !handling.busy() && playerAlive && comboClip.valid() &&
            fightT < 0.0f && !coverOn && coverTrans == 0 && !vaultOn && !runJumpOn && body.grounded && !wearArm) {
            if (comboStage == 0 || (comboStage == 2 && comboT >= kComboCancel)) { // começa (ou recomeça no fim)
                comboStage = 1;
                comboT = kComboStart;
                comboUpperOnly = glm::length(glm::vec2(body.vel.x, body.vel.z)) > 0.3f ? 1.0f : 0.0f; // já em movimento
                comboExitT = -1.0f;
                comboQueued = comboHit1 = comboHit2 = false;
                comboTarget = pickComboTarget();
                comboYaw = comboTarget >= 0 ? std::atan2(squad.soldiers[comboTarget]->body.pos.x - body.pos.x,
                                                         squad.soldiers[comboTarget]->body.pos.z - body.pos.z)
                                            : cam.yaw; // sem alvo: soca para onde a câmera olha
            } else if (comboStage == 1 && comboT >= kComboStart + 0.04f && comboExitT < 0.0f) {
                comboQueued = true; // guardado: no fim do 1º golpe emenda o 2º
            }
        }
        static bool kWas = false; // K: golpe sem arma
        const bool kKey = !menuOpen && (glfwGetKey(win, GLFW_KEY_K) == GLFW_PRESS || padKey(GLFW_KEY_K));
        bool fightPressed = (kKey && !kWas) || fightKeyDebug;
        fightKeyDebug = false;
        kWas = kKey;
        if (fightPressed && fightT < 0.0f && loadout.hand < 0 && playerAlive && punchClip.valid() && !coverOn &&
            coverTrans == 0 && !vaultOn && !runJumpOn && body.grounded && !handling.locksMovement()) {
            // inimigo vivo a até 2,4 m e mais ou menos na frente (do corpo ou da câmera)
            float best = 1e9f;
            for (size_t i = 0; i < squad.soldiers.size(); ++i) {
                const Soldier& s = *squad.soldiers[i];
                if (!s.alive) continue;
                glm::vec3 d = s.body.pos - body.pos;
                d.y = 0.0f;
                float l = glm::length(d);
                if (l > 2.4f || l < 1e-3f) continue;
                glm::vec3 fwdC(std::sin(cam.yaw), 0.0f, std::cos(cam.yaw)), fwdB(std::sin(charYaw), 0.0f, std::cos(charYaw));
                if (std::max(glm::dot(d / l, fwdC), glm::dot(d / l, fwdB)) < 0.35f) continue;
                if (l < best) { best = l; fightTarget = (int)i; fightDir = d / l; }
            }
            if (best < 1e8f) {
                fightT = 0.0f;
                fightHit = false;
                fightYaw = std::atan2(fightDir.x, fightDir.z);
                // o clipe avança ~1,2 m até a mão esquerda chegar; perto demais anda menos
                fightK = std::clamp((best - 0.68f) / 1.17f, 0.0f, 1.3f);
            }
        }
        double mx, my;
        glfwGetCursorPos(win, &mx, &my);
        if (mouseCaptured) {
            float sens = 0.0025f + (0.0014f - 0.0025f) * cam.aimBlend;
            cam.yaw -= (float)(mx - lastMx) * sens;
            cam.pitch = std::clamp(cam.pitch + (float)(my - lastMy) * sens, -0.9f, 1.2f);
        }
        if (padOn && !menuOpen) { // analógico direito gira a câmera (mais devagar mirando)
            const float rate = (2.8f - 1.4f * cam.aimBlend) * realDt;
            cam.yaw -= padAxis(GLFW_GAMEPAD_AXIS_RIGHT_X) * rate;
            cam.pitch = std::clamp(cam.pitch + padAxis(GLFW_GAMEPAD_AXIS_RIGHT_Y) * rate * 0.75f, -0.9f, 1.2f);
        }
        const double prevMx = lastMx, prevMy = lastMy;
        lastMx = mx;
        lastMy = my;
        if (editorOpen) {
            // câmera do editor: arrastar com o botão esquerdo fora do painel gira; roda aproxima
            bool lmbDown = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
            int ww, wh;
            glfwGetWindowSize(win, &ww, &wh);
            if (lmbDown && !edDragging && mx < ww * (1.0f - edPanel)) edDragging = true;
            if (!lmbDown) edDragging = false;
            if (edDragging) {
                edYaw -= (float)(mx - prevMx) * 0.008f;
                edPitch = std::clamp(edPitch + (float)(my - prevMy) * 0.006f, -1.2f, 1.3f);
            }
            if (mx < ww * (1.0f - edPanel)) edDist = std::clamp(edDist - g_scroll * 0.2f, 0.6f, 6.0f);
        }
        if (!menuOpen) cam.targetDist = std::clamp(cam.targetDist - g_scroll * 0.4f, 1.6f, 9.0f);
        g_scroll = 0.0f;

        auto key = [&](int k) {
            return !menuOpen && playerAlive && !cine.active() && (glfwGetKey(win, k) == GLFW_PRESS || padKey(k)) ? 1.0f : 0.0f;
        };
        bool f1 = key(GLFW_KEY_F1) > 0;
        if (f1 && !f1Was) debugWeights = !debugWeights;
        f1Was = f1;
        bool f2 = key(GLFW_KEY_F2) > 0;
        if (f2 && !f2Was) footIK.enabled = !footIK.enabled;
        f2Was = f2;
        if (key(GLFW_KEY_R) > 0) {
            if (handling.locksMovement()) handling.cancel();
            body.pos = glm::vec3(0.0f);
            body.vel = glm::vec3(0.0f);
            visualY = 0.0f;
            footIK.reset();
        }

        if (editorOpen) {
            // só a arma escolhida, no lugar do modo escolhido
            const GunDef* d = defs[std::min(ed.gun, 2)];
            int slot = d->rifle ? (ed.mode == 2 ? ed.slot : 1) : 0;
            GunItem it;
            it.def = d;
            it.slot = slot;
            it.place = ed.mode == 2 ? GunPlace::Body : GunPlace::Hand;
            loadout = Loadout();
            loadout.items.push_back(it);
            loadout.slots[slot] = 0;
            loadout.hand = ed.mode == 2 ? -1 : 0;
            if (ed.gun == 3) loadout = Loadout(); // braço robótico: mão livre
        }

        // --- armas: pegar (E), sacar/guardar/trocar (1, 2, 3), soltar (G), mirar (botão direito),
        //     atirar (botão esquerdo; fuzis atiram enquanto segura)
        bool eKey = key(GLFW_KEY_E) > 0, gKey = key(GLFW_KEY_G) > 0;
        const bool idle = !handling.busy() && next == Next::None;
        auto stowHand = [&]() { handling.startStow(loadout.hand, loadout.items[loadout.hand].slot); };
        auto startPick = [&](int i) {
            GunItem& it = loadout.items[i];
            if (!it.onTable) { // no chão: chega perto, de frente, com a arma na frente do ombro direito, e agacha
                glm::vec3 d = it.groundPos - body.pos;
                d.y = 0.0f;
                float facing = glm::length(d) > 0.05f ? std::atan2(d.x, d.z) : charYaw;
                glm::vec3 fwd(std::sin(facing), 0.0f, std::cos(facing)), right(-std::cos(facing), 0.0f, std::sin(facing));
                it.standPos = glm::vec3(it.groundPos.x, body.pos.y, it.groundPos.z) - fwd * 0.40f - right * 0.15f;
                it.standYaw = facing;
            }
            handling.startPickUp(i); // anda até a arma e pega com a mão
        };
        int pick = idle ? loadout.pickable(body.pos) : -1;
        int wearNear = -1; // manequim perto (E troca a roupa)
        if (pick < 0)
            for (size_t i = 0; i < arena.mannequins.size(); ++i) {
                glm::vec3 d = glm::vec3(arena.mannequins[i].first) - body.pos;
                if (d.x * d.x + d.z * d.z < 1.6f * 1.6f) wearNear = (int)i;
            }
        if (eKey && !eWas && wearNear >= 0) {
            int kd = arena.mannequins[wearNear].second;
            if (kd == 0) wearCoat = !wearCoat;
            else if (kd == 1) wearHat = !wearHat;
            else if (armOk) { wearArm = !wearArm; armShots = kArmShots; armAimW = 0.0f; }
            coat.resetSim();
        }
        if (eKey && !eWas && pick >= 0) {
            if (loadout.hand >= 0) { stowHand(); next = Next::PickUp; nextItem = pick; }
            else startPick(pick);
        }
        for (int sl = 0; sl < kSlotCount; ++sl) {
            bool k = key(GLFW_KEY_1 + sl) > 0;
            int it = loadout.slots[sl];
            if (k && !numWas[sl] && idle && it >= 0) {
                if (loadout.hand == it) stowHand();                                     // mesma arma: guarda
                else if (loadout.hand >= 0) { stowHand(); next = Next::Draw; nextItem = it; } // outra: troca
                else handling.startDraw(it, sl);                                        // mão livre: saca
            }
            numWas[sl] = k;
        }
        if (gKey && !gWas && idle && loadout.hand >= 0) {
            glm::vec3 p = body.pos + glm::vec3(std::sin(charYaw), 0.0f, std::cos(charYaw)) * 0.7f;
            p.y = world.groundHeightAt(p.x, p.z, body.pos.y + 0.5f);
            loadout.drop(loadout.hand, p, charYaw + 1.3f);
            aimW = 0.0f;
        }
        eWas = eKey;
        gWas = gKey;
        // depois de guardar, continua a troca
        if (next != Next::None && !handling.busy()) {
            hitch += dt;
            if (hitch > 0.06f) {
                if (next == Next::Draw) handling.startDraw(nextItem, loadout.items[nextItem].slot);
                else startPick(nextItem);
                next = Next::None;
                hitch = 0.0f;
            }
        }
        const GunDef* held = loadout.hand >= 0 ? loadout.items[loadout.hand].def : nullptr;
        bool armed = held && !handling.busy() && playerAlive;
        if (armed && mouseCaptured && (lmbPressed || (held->automatic && lmb))) {
            fireQueued = true;
            hipFireTimer = 0.8f;
        }
        if (!armed) fireQueued = false;
        hipFireTimer -= dt;
        if (!rmb && rmbWas) hipFireTimer = 0.0f; // soltou a mira: volta na hora (mesmo depois de atirar)
        rmbWas = rmb;
        bool aiming = armed && (rmb || hipFireTimer > 0.0f);
        const bool armAiming = wearArm && loadout.hand < 0 && rmb && playerAlive && !handling.busy();
        aiming = aiming || armAiming;
        cam.kick = approach(cam.kick, 0.0f, 9.0f, dt);

        glm::vec3 camF(std::sin(cam.yaw), 0.0f, std::cos(cam.yaw));
        glm::vec3 camR(-std::cos(cam.yaw), 0.0f, std::sin(cam.yaw));
        glm::vec3 move = camF * (key(GLFW_KEY_W) - key(GLFW_KEY_S)) + camR * (key(GLFW_KEY_D) - key(GLFW_KEY_A));
        if (padOn && !menuOpen && playerAlive && !cine.active()) { // analógico esquerdo: anda (inclinar pouco = devagar)
            move += camF * -padAxis(GLFW_GAMEPAD_AXIS_LEFT_Y) + camR * padAxis(GLFW_GAMEPAD_AXIS_LEFT_X);
            if (glm::length(move) > 1.0f) move = glm::normalize(move);
        }
        if (glm::length(move) > 1e-3f) move = glm::normalize(move);
        else move = glm::vec3(0.0f);
        // velocidades iguais às da captura -> passada sem deslizar; mirando só anda
        bool run = !aiming && (key(GLFW_KEY_LEFT_SHIFT) > 0 || key(GLFW_KEY_RIGHT_SHIFT) > 0);
        float wishSpeed = run ? animator.runSpeed() : animator.walkSpeed();
        bool jump = key(GLFW_KEY_SPACE) > 0;
        {   // Ctrl: abaixa / levanta; correr ou pular levanta
            bool ctrl = key(GLFW_KEY_LEFT_CONTROL) > 0 || key(GLFW_KEY_RIGHT_CONTROL) > 0;
            if (ctrl && !ctrlWas && body.grounded) crouched = !crouched;
            ctrlWas = ctrl;
            if (run || jump) crouched = false;
            if (crouched && crouchWalk.valid()) wishSpeed = crouchWalk.naturalSpeed();
        }
        float standDist = 0.0f;
        if (getenv("GA_COMBORUN")) { move = camF; run = getenv("GA_COMBORUN")[0] == '2'; wishSpeed = run ? animator.runSpeed() : animator.walkSpeed(); } // depuração: anda/corre sozinho
        comboMoving = comboStage > 0 && glm::length(move) > 0.1f; // socando em movimento: as pernas seguem
        if (fightT >= 0.0f || (comboStage > 0 && !comboMoving)) { // lutando parado: o clipe manda no corpo
            move = glm::vec3(0.0f);
            jump = false;
        }
        // mexeu antes de fechar a mão na arma: desiste de pegar e segue o movimento (a pose some suave)
        if (handling.locksMovement() && glm::length(move) > 0.1f && !handling.pastGrab()) handling.cancel();
        if (handling.locksMovement()) {
            // pegando: caminha sozinho até a arma e fica parado durante o gesto
            jump = false;
            move = glm::vec3(0.0f);
            const GunItem& target = loadout.items[handling.item()];
            glm::vec3 d = target.standPos - body.pos;
            d.y = 0.0f;
            standDist = glm::length(d);
            if (handling.approaching()) {
                if (standDist < 0.04f || handling.approachTime > 1.5f) handling.begin();
                else {
                    move = d / standDist;
                    wishSpeed = std::min(animator.walkSpeed(), 0.25f + standDist * 3.0f);
                }
            }
        }

        // --- cobertura: Q entra/sai; dentro anda de lado colado (A/D); puxar para trás sai
        const float coverOff = body.radius + 0.06f;
        {
            bool qKey = key(GLFW_KEY_Q) > 0;
            CoverFace cand;
            bool free = !coverOn && !coverEntering && coverTrans == 0 && playerAlive && !handling.locksMovement() &&
                        body.grounded;
            coverHint = free && findPlayerCover(world, body.pos, cam.forward, cand);
            // começa uma transição: o clipe de entrar/sair toca uma vez
            auto startTrans = [&](int dir) {
                coverTrans = dir;
                transT = 0.0f;
                transClip = &(dir > 0 ? coverIn : coverOut)[coverF.low ? 1 : 0];
                if (!transClip->valid()) { coverTrans = 0; transClip = nullptr; }
            };
            if (qKey && !qWas && coverTrans == 0) {
                if (coverOn) {
                    startTrans(-1);
                    coverOn = false;
                    transYaw = charYaw;
                } else if (coverHint) {
                    // entra: vira de costas para a parede pela animação enquanto desliza até ela
                    coverF = cand;
                    transFrom = body.pos;
                    transTo = coverF.pointAt(std::clamp(coverF.along(body.pos), coverF.s0 + 0.25f, coverF.s1 - 0.25f), coverOff);
                    transTo.y = body.pos.y;
                    transYaw = std::atan2(coverF.n.x, coverF.n.z);
                    coverEntering = true;
                    startTrans(1);
                    // o primeiro quadro do clipe fica virado para onde o personagem já está (não pula)
                    if (coverTrans) transYawFrom = wrapAngle(charYaw - poseYaw(transClip->frames.front()));
                    if (!coverTrans) { body.pos = transTo; coverEntering = false; coverOn = true; } // sem clipe: gruda direto
                }
            }
            qWas = qKey;
            if (handling.locksMovement() || !playerAlive) { coverOn = coverEntering = false; coverTrans = 0; }
        }
        float edgeDist = 1e9f, edgeSide = 1.0f;
        if (coverTrans != 0) { // durante a animação de entrar/sair não anda nem pula
            move = glm::vec3(0.0f);
            jump = false;
            aiming = false;
            fireQueued = false;
        }
        if (coverOn) {
            jump = false;
            if (glm::dot(move, coverF.n) > 0.75f) {
                // puxou para longe da parede: sai com a animação
                coverOn = false;
                coverTrans = -1;
                transT = 0.0f;
                transYaw = charYaw;
                transClip = &coverOut[coverF.low ? 1 : 0];
                if (!transClip->valid()) coverTrans = 0;
            } else {
                float sNow = coverF.along(body.pos);
                float ms = glm::dot(move, coverF.t);
                if ((ms > 0.0f && sNow >= coverF.s1 - 0.25f) || (ms < 0.0f && sNow <= coverF.s0 + 0.25f)) ms = 0.0f;
                move = std::fabs(ms) > 0.3f ? coverF.t * (ms > 0.0f ? 1.0f : -1.0f) : glm::vec3(0.0f);
                const MocapClip& c = (coverF.low ? coverLow : coverStand)[coverSide];
                wishSpeed = c.valid() ? c.naturalSpeed() : 1.3f; // passada do clipe, sem deslizar
                edgeDist = std::min(sNow - coverF.s0, coverF.s1 - sNow);
                edgeSide = coverF.s1 - sNow < sNow - coverF.s0 ? 1.0f : -1.0f;
            }
        }
        // cobertura alta: só dá para mirar perto da quina (espia para fora); baixa: levanta e mira por cima
        if (coverOn && !coverF.low && edgeDist > 0.8f) { aiming = false; fireQueued = false; }
        aimW = approach(aimW, aiming ? 1.0f : 0.0f, aiming ? 16.0f : 8.0f, dt);
        cam.aimBlend = approach(cam.aimBlend, (armed || armAiming) && rmb && aiming ? 1.0f : 0.0f, 11.0f, dt);
        armAimW = approach(armAimW, armAiming && aiming ? 1.0f : 0.0f, 9.0f, dt);

        // --- parkour: correndo de frente para um obstáculo baixo, salta por cima sozinho
        const float hSpeed = glm::length(glm::vec2(body.vel.x, body.vel.z));
        if (!vaultOn && vaultClip.valid() && run && body.grounded && hSpeed > 3.0f && glm::length(move) > 0.5f &&
            !coverOn && coverTrans == 0 && !handling.busy() && playerAlive) {
            glm::vec3 dir = glm::normalize(glm::vec3(body.vel.x, 0.0f, body.vel.z));
            float face, height;
            int kind = glm::dot(dir, move) > 0.8f ? findVault(body.pos, dir, face, height) : 0;
            if (kind == 2 && face > 0.35f && face < 0.9f && body.grounded) {
                // baixo: pulinho só para passar a perna por cima (altura do obstáculo + folga)
                body.vel.y = std::sqrt(2.0f * kGravity * (height + 0.2f));
                body.grounded = false;
                startRunJump(body.vel.y);
            }
            if (kind == 1 && face > 0.45f && face < 1.4f) {
                // começa o clipe de modo que o pé saia do chão uns 30 cm antes do obstáculo
                float perFrame = glm::length(vaultClip.travel) / (float)vaultClip.frames.size();
                float startFrame = std::max(0.0f, kVaultTakeoff - (face - 0.3f) / perFrame);
                vaultOn = true;
                vaultT = vaultT0 = frameTime(vaultClip, startFrame);
                vaultDir = dir;
                // apoio da mão esquerda: logo depois da borda, um pouco à esquerda do corpo
                glm::vec3 left(dir.z, 0.0f, -dir.x); // esquerda de quem olha para 'dir'
                vaultPlant = body.pos + dir * (face + 0.15f) + left * 0.2f;
                vaultPlant.y = body.pos.y + height + 0.01f;
                vaultYaw = std::atan2(dir.x, dir.z);
                vaultSpeed = glm::length(vaultClip.travel) / vaultClip.duration;
                runJumpOn = false;
            }
        }
        // correndo, o pulo é mais baixo e longo: o voo dura o mesmo que no clipe Running Jump
        body.jumpSpeed = run && hSpeed > 3.0f && runJumpClip.valid() ? 5.9f : kJumpSpeed; // ~0,8 m de altura

        // --- física em passo fixo
        bool landed = false, jumped = false;
        float impact = 0.0f;
        accumulator += dt;
        if (vaultOn) { // saltando o obstáculo: o corpo segue o clipe (passa por cima, sem colidir)
            accumulator = 0.0f;
            body.pos += vaultDir * vaultSpeed * dt;
            body.vel = vaultDir * vaultSpeed;
            vaultT += dt;
            if (vaultT >= vaultClip.duration - 0.05f) {
                vaultOn = false;
                body.vel = vaultDir * animator.runSpeed();
            }
        }
        while (accumulator >= fixedDt) {
            body.step(world, move, wishSpeed, jump, fixedDt);
            stepBalls(world, body, fixedDt);
            if (body.justLanded) { landed = true; impact = std::max(impact, body.landImpact); }
            if (body.justJumped) jumped = true;
            accumulator -= fixedDt;
        }
        if (jumped && body.jumpSpeed < kJumpSpeed) startRunJump(body.jumpSpeed); // pulou correndo: Running Jump
        if (runJumpOn) {
            // no ar o clipe anda no ritmo do voo; se o voo demorar mais (caindo de algum lugar), segura
            // a pose de queda; tocou o chão: segue da aterrissagem em velocidade normal
            float landT = frameTime(runJumpClip, kRunJumpLand);
            if (!body.grounded) runJumpT = std::min(runJumpT + dt * runJumpRate, landT - 0.04f);
            else runJumpT = std::max(runJumpT, landT - 0.04f) + dt;
            if (runJumpT >= runJumpClip.duration || coverOn || vaultOn) runJumpOn = false;
        }
        if (coverOn) { // continua colado na parede
            float d = coverF.dist(body.pos);
            body.pos += coverF.n * (coverOff - d);
        }
        // transição: o corpo acompanha o deslocamento do clipe
        float transW = 0.0f;
        Pose transPose;
        if (coverTrans != 0 && transClip) {
            float prevT = transT;
            transT = std::min(transT + dt, transClip->duration);
            float u0 = prevT / transClip->duration, u1 = transT / transClip->duration;
            if (coverTrans > 0) { // entrando: desliza até o ponto da parede
                glm::vec3 p = glm::mix(transFrom, transTo, glm::smoothstep(0.0f, 0.85f, u1));
                body.pos.x = p.x;
                body.pos.z = p.z;
            } else {              // saindo: afasta da parede como no clipe
                glm::vec3 step = glm::angleAxis(transYaw, glm::vec3(0, 1, 0)) * transClip->travel * (u1 - u0);
                body.pos.x += step.x;
                body.pos.z += step.z;
            }
            body.vel.x = body.vel.z = 0.0f;
            // pose do clipe (uma vez, sem voltar ao começo), entrando e saindo misturada
            const int n = (int)transClip->frames.size();
            float f = u1 * (n - 1);
            int i0 = std::min((int)f, n - 1), i1 = std::min(i0 + 1, n - 1);
            transPose = blendPose(transClip->frames[i0], transClip->frames[i1], f - i0);
            // o giro do clipe sai da pose e entra na direção do personagem: misturando com as outras
            // animações (todas viradas para a frente) o corpo não dá meia-volta
            transClipYaw = poseYaw(transPose);
            {
                glm::quat q = glm::angleAxis(-transClipYaw, glm::vec3(0, 1, 0));
                transPose.rot[HIPS] = glm::normalize(q * transPose.rot[HIPS]);
                transPose.rootOffset = q * transPose.rootOffset;
            }
            float left = transClip->duration - transT;
            float in = glm::smoothstep(0.0f, 0.2f, transT), out = glm::smoothstep(0.0f, 0.3f, left);
            transW = in * out;
            if (transT >= transClip->duration) {
                if (coverTrans > 0) { coverEntering = false; coverOn = true; }
                else charYaw = wrapAngle(transYaw + poseYaw(transClip->frames.back())); // continua virado como o clipe terminou
                coverTrans = 0;
                transW = 0.0f;
            }
        }

        // --- luta: avança como no clipe, segura o inimigo na frente e no soco ele voa para trás e para cima
        float fightW = 0.0f;
        Pose fightPose;
        if (fightT >= 0.0f) {
            const float prevT = fightT;
            fightT += dt;
            const float T = punchClip.duration;
            auto disp = [&](float t) { // quanto o quadril andou para a frente desde o começo
                t = std::clamp(t, 0.0f, T);
                return sampleOnce(punchClip, t).rootOffset.z - punchClip.frames.front().rootOffset.z + punchClip.travel.z * t / T;
            };
            const float step = (disp(fightT) - disp(prevT)) * fightK;
            body.pos.x += fightDir.x * step;
            body.pos.z += fightDir.z * step;
            body.vel.x = body.vel.z = 0.0f;
            charYaw = fightYaw;
            if (getenv("GA_FIGHT")) { cam.yaw = fightYaw + 1.45f; cam.pitch = 0.12f; } // depuração: vista de lado
            if (fightTarget >= 0 && fightTarget < (int)squad.soldiers.size()) {
                Soldier& s = *squad.soldiers[fightTarget];
                if (s.alive) {
                    // da pegada até o soco o corpo dele fica preso na mão esquerda (a gola na mão)
                    s.grabbed = fightT >= kFightGrab - 0.05f && fightT < kFightHit;
                    s.holdPos = fightHandOk ? fightHandL + fightDir * 0.20f : body.pos + fightDir * 0.85f;
                    s.alert = !s.passive;
                }
                if (!fightHit && fightT >= kFightHit) {
                    fightHit = true;
                    if (s.alive) {
                        glm::vec3 head = glm::vec3(s.model * s.globals[HEAD][3]);
                        squad.knockout(fightTarget, fightDir * 7.5f + glm::vec3(0.0f, 5.5f, 0.0f),
                                       fightDir * 9.0f + glm::vec3(0.0f, 3.0f, 0.0f), head);
                        cam.kick += 0.05f;
                        hitKill = true;
                        ++kills;
                    }
                }
            }
            fightPose = sampleOnce(punchClip, fightT);
            float clipYaw = poseYaw(punchClip.frames.front()); // só o giro do começo sai (fixo): os pés não giram no chão
            glm::quat q = glm::angleAxis(-clipYaw, glm::vec3(0, 1, 0));
            fightPose.rot[HIPS] = glm::normalize(q * fightPose.rot[HIPS]);
            fightPose.rootOffset.x = fightPose.rootOffset.z = 0.0f;
            fightW = glm::smoothstep(0.0f, 0.12f, fightT) * glm::smoothstep(0.0f, 0.35f, kFightEnd - fightT);
            if (fightT >= kFightEnd) {
                fightT = -1.0f;
                fightW = 0.0f;
                if (fightTarget >= 0 && fightTarget < (int)squad.soldiers.size()) squad.soldiers[fightTarget]->grabbed = false;
                fightTarget = -1;
            }
        }

        // --- combo de socos
        float comboW = 0.0f;
        Pose comboPose;
        if (comboStage > 0) {
            hitStop = std::max(0.0f, hitStop - dt);
            const float prevT = comboT;
            comboT += (hitStop > 0.0f ? dt * 0.06f : dt) * kComboSpeed; // pausa curtinha no impacto (peso do golpe)
            // segue o alvo: vira para ele e encurta a distância até ~0,95 m durante a preparação
            if (comboTarget >= 0 && comboTarget < (int)squad.soldiers.size() && squad.soldiers[comboTarget]->alive) {
                glm::vec3 d = squad.soldiers[comboTarget]->body.pos - body.pos;
                d.y = 0.0f;
                float l = glm::length(d);
                if (l > 1e-3f) {
                    comboYaw = wrapAngle(comboYaw + wrapAngle(std::atan2(d.x, d.z) - comboYaw) * (1.0f - std::exp(-14.0f * dt)));
                    bool closing = (comboStage == 1 && comboT < kCombo1Hit) || (comboStage == 2 && comboT > kCombo1Exit && comboT < kCombo2Hit);
                    static float slid = 0.0f; // quanto já escorregou neste golpe (limitado: pé no chão não patina)
                    if (comboT < 0.05f) slid = 0.0f;
                    // "motion warping": durante a preparação o corpo avança só o que falta para o punho
                    // chegar na cabeça dele exatamente no quadro do impacto (nunca passa do ponto)
                    const float hitAt = comboStage == 1 ? kCombo1Hit : kCombo2Hit;
                    const float ideal = 0.85f;
                    if (closing && l > ideal && hitAt > prevT && slid < 3.5f) {
                        float frac = glm::clamp((comboT - prevT) / (hitAt - prevT), 0.0f, 1.0f);
                        float stepLen = std::min({(l - ideal) * frac, 7.0f * dt, 3.5f - slid});
                        glm::vec3 np = body.pos + d / l * stepLen;
                        if (world.raycast(body.pos + glm::vec3(0, 0.9f, 0), d / l, stepLen + 0.3f) >= stepLen + 0.3f) { body.pos = np; slid += stepLen; }
                    }
                }
            }
            comboUpperOnly = glm::clamp(comboUpperOnly + (comboMoving ? 1.0f : -1.0f) * dt * 7.0f, 0.0f, 1.0f);
            if (!comboMoving) {
                body.vel.x = body.vel.z = 0.0f;
                charYaw = comboYaw;
            } else {
                comboYaw = charYaw; // correndo: o corpo vai para onde anda e o golpe sai para a frente
            }
            if (getenv("GA_COMBO")) { cam.yaw = comboYaw + 1.45f; cam.pitch = 0.12f; } // depuração: vista de lado
            // golpe acerta: o inimigo mais perto na frente, até 1,3 m
            auto strike = [&](bool uppercut) {
                glm::vec3 fwd(std::sin(charYaw), 0.0f, std::cos(charYaw));
                int hitI = -1;
                float best = 1.6f;
                // alvo travado do golpe: acerta garantido se chegou perto (o warping já levou até ele)
                if (comboTarget >= 0 && comboTarget < (int)squad.soldiers.size() && squad.soldiers[comboTarget]->alive) {
                    glm::vec3 d = squad.soldiers[comboTarget]->body.pos - body.pos;
                    d.y = 0.0f;
                    if (glm::length(d) < 1.8f) hitI = comboTarget;
                }
                if (hitI < 0)
                for (size_t i = 0; i < squad.soldiers.size(); ++i) {
                    const Soldier& s = *squad.soldiers[i];
                    if (!s.alive) continue;
                    glm::vec3 d = s.body.pos - body.pos;
                    d.y = 0.0f;
                    float l = glm::length(d);
                    if (l < best && l > 1e-3f && glm::dot(d / l, fwd) > 0.3f) { best = l; hitI = (int)i; }
                }
                if (hitI < 0) return;
                comboTarget = hitI;
                Soldier& s = *squad.soldiers[hitI];
                glm::vec3 head = glm::vec3(s.model * s.globals[HEAD][3]);
                hitStop = uppercut ? 0.12f : 0.085f; // congela os dois no impacto (peso do golpe)
                cam.kick += uppercut ? 0.08f : 0.05f;
                punchShake = uppercut ? 1.0f : 0.65f;
                // lado do golpe: o punho mais perto da cabeça dele, à esquerda ou à direita dele
                const glm::mat4 approxM = glm::translate(glm::mat4(1.0f), body.pos) * glm::rotate(glm::mat4(1.0f), charYaw, glm::vec3(0, 1, 0));
                const glm::vec3 hl = glm::vec3(approxM * globals[HAND_L][3]), hr = glm::vec3(approxM * globals[HAND_R][3]);
                const glm::vec3 fist = glm::length(hl - head) < glm::length(hr - head) ? hl : hr;
                const glm::vec3 sRight(-std::cos(s.yaw), 0.0f, std::sin(s.yaw));
                const float side = glm::dot(fist - s.body.pos, sRight) < 0.0f ? 1.0f : -1.0f;
                if (s.passive) { // alvo de treino: só a reação, não cai
                    squad.headHit(hitI, uppercut ? 1 : 0, side);
                    s.hurt = 0.0f;
                } else if (s.health - (uppercut ? 70.0f : 45.0f) <= 0.0f) { // derrubou: voa (o gancho joga para cima)
                    squad.knockout(hitI, fwd * (uppercut ? 3.0f : 5.0f) + glm::vec3(0.0f, uppercut ? 6.5f : 2.0f, 0.0f),
                                   fwd * 5.0f + glm::vec3(0.0f, uppercut ? 6.0f : 1.0f, 0.0f), head);
                    hitKill = true;
                    ++kills;
                } else {
                    squad.damage(hitI, uppercut ? 70.0f : 45.0f, fwd, body.pos, head);
                    squad.headHit(hitI, uppercut ? 1 : 0, side);
                    s.hurt = 0.0f; // a reação do clipe substitui o tranco genérico
                    s.body.pos += fwd * (uppercut ? 0.35f : 0.25f); // tranco para trás
                    s.body.vel += fwd * 2.0f;
                }
            };
            if (!comboHit1 && prevT < kCombo1Hit && comboT >= kCombo1Hit) { comboHit1 = true; strike(false); }
            if (comboStage == 1 && comboT >= kCombo1Exit) {
                if (comboQueued) comboStage = 2;                 // emenda o gancho
                else if (comboExitT < 0.0f) comboExitT = comboT; // sai misturando
            }
            if (comboStage == 2 && !comboHit2 && prevT < kCombo2Hit && comboT >= kCombo2Hit) { comboHit2 = true; strike(true); }
            comboPose = sampleOnce(comboClip, comboT);
            {   // giro do clipe intacto: a frente do corpo aponta para o inimigo, o peito fica de lado na guarda e
                // torce nos golpes como no clipe (pés plantados); o quadril anda como no clipe
                const Pose& p0 = comboClip.frames.front();
                glm::vec3 off = comboPose.rootOffset - p0.rootOffset;
                comboPose.rootOffset = glm::vec3(off.x, comboPose.rootOffset.y, off.z);
            }
            setFingerCurl(skeleton, comboPose, 0, 1.0f, 0.85f); // punhos fechados
            setFingerCurl(skeleton, comboPose, 1, 1.0f, 0.85f);
            float in = glm::smoothstep(kComboStart, kComboStart + 0.08f, comboT); // entra rápido, já no meio do golpe
            float out = comboExitT >= 0.0f ? 1.0f - glm::smoothstep(comboExitT, comboExitT + kComboOut, comboT)
                                           : glm::smoothstep(0.0f, 0.4f, comboClip.duration - comboT);
            if (!comboMoving && feetLockW <= 0.0f && (comboExitT >= 0.0f || comboT > comboClip.duration - 0.4f))
                feetLockWant = true; // começou a sair (parado)
            comboW = in * out;
            if ((comboExitT >= 0.0f && comboT >= comboExitT + kComboOut) || comboT >= comboClip.duration) {
                comboStage = 0;
                comboW = 0.0f;
            }
        }

        // --- direção do corpo: mirando, fica de frente para a mira; senão, vira para o movimento
        float prevYaw = charYaw;
        bool moving = glm::length(move) > 0.1f;
        if (fightT >= 0.0f) {
            charYaw = fightYaw;
        } else if (comboStage > 0 && !comboMoving) {
            charYaw = comboYaw;
        } else if (vaultOn) {
            charYaw = vaultYaw;
        } else if (coverTrans > 0 && transClip) {
            // entrando: do jeito que estava até de costas para a parede no fim (o resto do giro vem do clipe)
            float u = glm::smoothstep(0.0f, 1.0f, transT / transClip->duration);
            charYaw = wrapAngle(transYawFrom + wrapAngle(transYaw - transYawFrom) * u + transClipYaw);
        } else if (coverTrans != 0) {
            charYaw = wrapAngle(transYaw + transClipYaw); // saindo: o corpo gira como no clipe
        } else if (aiming) {
            charYaw = wrapAngle(charYaw + wrapAngle(cam.yaw - charYaw) * (1.0f - std::exp(-18.0f * dt)));
        } else if (coverOn) { // de costas para a cobertura
            float faceYaw = std::atan2(coverF.n.x, coverF.n.z);
            charYaw = wrapAngle(charYaw + wrapAngle(faceYaw - charYaw) * (1.0f - std::exp(-12.0f * dt)));
        } else if (handling.locksMovement() && (!moving || standDist < 0.35f)) {
            // de frente para a mesa
            float faceYaw = loadout.items[handling.item()].standYaw;
            charYaw = wrapAngle(charYaw + wrapAngle(faceYaw - charYaw) * (1.0f - std::exp(-10.0f * dt)));
        } else if (moving) {
            float target = std::atan2(move.x, move.z);
            float rate = body.grounded ? 11.0f : 4.0f;
            charYaw = wrapAngle(charYaw + wrapAngle(target - charYaw) * (1.0f - std::exp(-rate * dt)));
        }
        float turnRate = dt > 0.0f ? wrapAngle(charYaw - prevYaw) / dt : 0.0f;

        AnimInput ai;
        ai.dt = dt;
        ai.speed = glm::length(glm::vec2(body.vel.x, body.vel.z));
        ai.verticalVel = body.vel.y;
        ai.turnRate = aiming || coverOn ? 0.0f : turnRate;
        ai.grounded = body.grounded;
        ai.landed = landed;
        ai.landImpact = impact;
        if (aiming && moving) {
            // andando de lado/de costas mirando: pernas na direção do movimento
            float rel = wrapAngle(std::atan2(move.x, move.z) - charYaw);
            ai.backwards = std::fabs(rel) > 1.75f;
            ai.legYaw = std::clamp(ai.backwards ? wrapAngle(rel - (float)M_PI) : rel, -1.7f, 1.7f);
        }
        animator.update(ai);

        // A cápsula sobe degraus "de uma vez"; o corpo visível sobe suave como numa rampa.
        if (body.grounded) {
            visualY += (body.pos.y - visualY) * (1.0f - std::exp(-12.0f * dt));
            visualY = std::clamp(visualY, body.pos.y - 0.45f, body.pos.y + 0.45f);
        } else {
            visualY = body.pos.y;
        }
        glm::vec3 visualPos(body.pos.x, visualY, body.pos.z);
        // agachado atrás da baixa (levanta ao mirar); espiando pela quina da alta
        coverCrouch = approach(coverCrouch, coverOn && coverF.low && !aiming ? 0.5f : 0.0f, 10.0f, dt);
        bool peeking = coverOn && !coverF.low && aiming;
        if (peeking) { peekSide = edgeSide; peekEdge = std::min(edgeDist, 0.8f); }
        coverPeek = approach(coverPeek, peeking ? 1.0f : 0.0f, 10.0f, dt);
        // costas encostadas: a cápsula fica afastada (raio), o corpo visível encosta na parede
        if (coverAnimW > 0.001f) visualPos -= coverF.n * (coverF.low ? 0.14f : 0.17f) * coverAnimW;
        // espiando: o corpo fica atrás da quina; só ombro, cabeça e arma passam para fora
        // espiando para a esquerda do personagem a arma (destra) fica do lado da parede: sai um pouco mais
        bool peekLeft = glm::dot(coverF.t * peekSide, glm::vec3(-std::cos(charYaw), 0.0f, std::sin(charYaw))) < 0.0f;
        if (coverPeek > 0.001f)
            visualPos += (coverF.t * peekSide * (std::max(0.0f, peekEdge - 0.12f) + (peekLeft ? 0.22f : 0.0f)) +
                          coverF.n * (peekLeft ? 0.14f : 0.08f)) * coverPeek;
        // quina à esquerda da câmera: câmera vai para o ombro esquerdo (senão mira de dentro da parede)
        {
            glm::vec3 camRight(-std::cos(cam.yaw), 0.0f, std::sin(cam.yaw));
            bool leftEdge = glm::dot(coverF.t * peekSide, camRight) < 0.0f;
            cam.side = approach(cam.side, coverPeek > 0.3f && leftEdge ? -1.0f : 1.0f, 8.0f, dt);
        }
        glm::mat4 charModel = glm::translate(glm::mat4(1.0f), visualPos) *
                              glm::rotate(glm::mat4(1.0f), charYaw, glm::vec3(0, 1, 0));
        Pose& pose = animator.pose();
        // agachado: Crouch Idle parado, Crouched Walking andando (misturados pela velocidade)
        const float spd = glm::length(glm::vec2(body.vel.x, body.vel.z));
        // abaixar/levantar: transição procedural de ~0,4 s com curva suave (começa e termina devagar)
        crouchT = std::clamp(crouchT + (crouched && !coverOn ? dt : -dt) / 0.4f, 0.0f, 1.0f);
        crouchW = crouchT * crouchT * (3.0f - 2.0f * crouchT);
        if (crouchW > 0.001f && crouchIdle.valid() && crouchWalk.valid()) {
            crouchMoveW = approach(crouchMoveW, glm::clamp(spd / std::max(0.1f, crouchWalk.naturalSpeed()), 0.0f, 1.0f), 8.0f, dt);
            crouchIdlePh = std::fmod(crouchIdlePh + dt / std::max(0.1f, crouchIdle.duration), 1.0f);
            crouchWalkPh = std::fmod(crouchWalkPh + spd / std::max(0.05f, crouchWalk.cycleLength) * dt, 1.0f);
            Pose cp = blendPose(crouchIdle.sample(crouchIdlePh), crouchWalk.sample(crouchWalkPh), crouchMoveW);
            pose = blendPose(pose, cp, crouchW);
        }
        if (crouchT > 0.0f && crouchT < 1.0f) { // no meio do movimento o tronco inclina para a frente (equilíbrio)
            const float mid = std::sin(crouchT * (float)M_PI);
            pose.rot[SPINE] = pose.rot[SPINE] * glm::angleAxis(0.22f * mid, glm::vec3(1, 0, 0));
            pose.rot[CHEST] = pose.rot[CHEST] * glm::angleAxis(0.10f * mid, glm::vec3(1, 0, 0));
            pose.rot[NECK] = pose.rot[NECK] * glm::angleAxis(-0.20f * mid, glm::vec3(1, 0, 0)); // olhar fica à frente
        }
        // na cobertura: clipe de andar de lado de costas para a parede (agachado na baixa);
        // parado segura a pose; mirando volta para a pose normal de mira
        coverAnimW = approach(coverAnimW, (coverOn || coverTrans > 0) && !aiming ? 1.0f : 0.0f, 8.0f, dt);
        if (coverAnimW > 0.001f) {
            const MocapClip* clips = coverF.low ? coverLow : coverStand;
            glm::vec3 charLeft(std::cos(charYaw), 0.0f, -std::sin(charYaw)); // esquerda do personagem = +X
            float side = glm::dot(glm::vec3(body.vel.x, 0.0f, body.vel.z), charLeft);
            if (std::fabs(side) > 0.15f) coverSide = side > 0.0f ? 0 : 1;
            // troca de lado sem tranco: os dois clipes tocam na mesma fase e a mistura vai de um para o outro
            coverSideW = approach(coverSideW, (float)coverSide, 7.0f, dt);
            const MocapClip &cl = clips[0], &cr = clips[1];
            if (cl.valid() && cr.valid()) {
                float cycle = glm::mix(cl.cycleLength, cr.cycleLength, coverSideW);
                float advance = std::fabs(side) / cycle * dt;
                if (glm::length(move) < 0.1f) {
                    // soltou a tecla: vai rápido (para frente ou para trás) até a pose de parado mais
                    // próxima, com os pés no chão, e para ali
                    const std::vector<float>& idle = coverIdle[(coverF.low ? 2 : 0) + coverSide];
                    float best = 0.0f, bestAbs = 1.0f;
                    for (float ph : idle) {
                        float d = std::fmod(ph - coverPhase + 2.5f, 1.0f) - 0.5f; // -0.5..0.5
                        if (std::fabs(d) < bestAbs) { bestAbs = std::fabs(d); best = d; }
                    }
                    float maxStep = 2.5f * dt; // ~0,2 s para acertar os pés
                    advance = std::clamp(best, -maxStep, maxStep);
                }
                coverPhase = std::fmod(coverPhase + advance + 1.0f, 1.0f);
                Pose cp = blendPose(cl.sample(coverPhase), cr.sample(coverPhase), coverSideW);
                pose = blendPose(pose, cp, coverAnimW);
            }
        }
        if (transW > 0.001f) pose = blendPose(pose, transPose, transW); // entrando/saindo da cobertura
        if (fightW > 0.001f) pose = blendPose(pose, fightPose, fightW);  // luta sem arma
        if (comboW > 0.001f) { // socos (clique): parado o corpo inteiro; andando/correndo só da cintura para cima
            const float legsW = comboW * (1.0f - comboUpperOnly);
            for (int b = 0; b < BONE_COUNT; ++b) {
                const bool lower = b == HIPS || (b >= THIGH_L && b <= FOOT_R);
                const float w = lower ? legsW : comboW;
                if (w <= 0.001f) continue;
                glm::quat q = comboPose.rot[b];
                if (glm::dot(q, pose.rot[b]) < 0.0f) q = -q;
                pose.rot[b] = glm::normalize(glm::slerp(pose.rot[b], q, w));
            }
            pose.rootOffset = glm::mix(pose.rootOffset, comboPose.rootOffset, legsW);
        }
        // parkour: pose dos clipes por cima da animação (entra e sai misturando)
        if (runJumpOn) {
            // entra em ~0,15 s a partir do começo e sai nos últimos 0,3 s (aterrissagem -> corrida)
            float t0 = frameTime(runJumpClip, kRunJumpTakeoff - 1.5f);
            float w = glm::smoothstep(0.0f, 0.3f, runJumpClip.duration - runJumpT) *
                      glm::smoothstep(t0, t0 + 0.15f * runJumpRate, runJumpT);
            pose = blendPose(pose, sampleOnce(runJumpClip, runJumpT), w);
        }
        if (vaultOn) {
            float w = glm::smoothstep(0.0f, 0.2f, vaultClip.duration - vaultT) * glm::smoothstep(0.0f, 0.12f, vaultT - vaultT0);
            pose = blendPose(pose, sampleOnce(vaultClip, vaultT), w);
        }
        footIK.apply(skeleton, pose, charModel, world, animator.groundedWeight(), dt);
        {   // pés presos: guarda onde estão ao começar a sair do golpe; soltam devagar quando o jogador anda
            if (feetLockWant) {
                glm::mat4 g[BONE_COUNT];
                computeGlobals(skeleton, pose, g);
                feetLockPos[0] = glm::vec3(charModel * g[FOOT_L][3]);
                feetLockPos[1] = glm::vec3(charModel * g[FOOT_R][3]);
                feetLockW = 1.0f;
                feetLockT = 0.0f;
                feetLockWant = false;
            }
            if (feetLockW > 0.0f) {
                feetLockT += dt;
                bool release = (comboStage == 1 && comboExitT < 0.0f) || glm::length(move) > 0.1f || !body.grounded || feetLockT > 2.5f;
                if (release) feetLockW = std::max(0.0f, feetLockW - dt * 5.0f);
                const glm::mat4 inv = glm::inverse(charModel);
                for (int sd = 0; sd < 2; ++sd) legTo(skeleton, pose, sd, glm::vec3(inv * glm::vec4(feetLockPos[sd], 1.0f)), feetLockW);
            }
        }
        if (getenv("GA_COMBO") && comboStage > 0) { // depuração: pés no mundo (escorregando?)
            glm::mat4 g[BONE_COUNT];
            computeGlobals(skeleton, pose, g);
            glm::vec3 a = glm::vec3(charModel * g[FOOT_L][3]), b = glm::vec3(charModel * g[FOOT_R][3]);
            std::printf("[pes] t %.3f w %.2f L %.3f %.3f %.3f R %.3f %.3f %.3f\n", comboT, comboW, a.x, a.y, a.z, b.x, b.y, b.z);
        }
        // luta: a esquerda segura o peito (gola) do inimigo e o soco da direita vai no rosto dele
        if (fightW > 0.001f && fightTarget >= 0 && fightTarget < (int)squad.soldiers.size()) {
            const Soldier& s = *squad.soldiers[fightTarget];
            const glm::mat4 inv = glm::inverse(charModel);
            glm::mat4 g[BONE_COUNT];
            computeGlobals(skeleton, pose, g);
            const glm::vec3 back = glm::vec3(inv * glm::vec4(-fightDir, 0.0f)); // do inimigo para o jogador
            float grabW = glm::smoothstep(kFightGrab - 0.2f, kFightGrab, fightT) * (1.0f - glm::smoothstep(kFightHit - 0.02f, kFightHit + 0.12f, fightT));
            if (grabW > 0.001f && !fightHit) {
                // segura pela gola com o braço quase esticado na frente do peito e vai puxando o inimigo
                // para perto do punho direito até o soco (o corpo dele vai junto com essa mão)
                float u = glm::smoothstep(kFightGrab, kFightHit, fightT);
                glm::vec3 holdA(0.12f, 1.30f, 0.58f), holdB(-0.02f, 1.36f, 0.50f); // no espaço do personagem
                glm::mat4 hand = g[HAND_L];
                hand[3] = glm::vec4(glm::mix(holdA, holdB, u) + pose.rootOffset * glm::vec3(0, 1, 0), 1.0f);
                applyHandTarget(skeleton, pose, false, hand, grabW * fightW);
                setFingerCurl(skeleton, pose, 0, 0.85f * grabW, 0.6f * grabW); // mão fechada na gola
            }
            float punchW = glm::smoothstep(kFightHit - 0.22f, kFightHit, fightT) * (1.0f - glm::smoothstep(kFightHit, kFightHit + 0.25f, fightT));
            if (punchW > 0.001f) {
                glm::vec3 face = fightHit ? glm::vec3(g[HAND_R][3]) // já voou: o braço termina o golpe onde está
                                          : glm::vec3(inv * (s.model * glm::vec4(glm::vec3(s.globals[HEAD][3]) + glm::vec3(0.0f, 0.04f, 0.0f), 1.0f))) + back * 0.12f;
                glm::mat4 hand = g[HAND_R];
                hand[3] = glm::vec4(face, 1.0f);
                applyHandTarget(skeleton, pose, true, hand, punchW * 0.85f * fightW);
                setFingerCurl(skeleton, pose, 1, 1.0f * punchW, 0.8f * punchW); // punho fechado
            }
            computeGlobals(skeleton, pose, g);
            fightHandL = glm::vec3(charModel * g[HAND_L] * glm::vec4(skeleton.tail[HAND_L] - skeleton.joint[HAND_L], 1.0f));
            fightHandOk = true;
        } else {
            fightHandOk = false;
        }
        if (coverPeek > 0.001f) {
            // tronco inclinado para o lado da quina (expõe o mínimo)
            glm::vec3 charRight(-std::cos(charYaw), 0.0f, std::sin(charYaw));
            bool right = glm::dot(coverF.t * peekSide, charRight) > 0.0f;
            float lean = (right ? 0.22f : -0.38f) * coverPeek; // para a esquerda inclina mais (tira a arma da parede)
            pose.rot[SPINE] = pose.rot[SPINE] * glm::angleAxis(lean * 0.4f, glm::vec3(0, 0, 1));
            pose.rot[CHEST] = pose.rot[CHEST] * glm::angleAxis(lean * 0.6f, glm::vec3(0, 0, 1));
        }

        // --- câmera, mira e pose de tiro
        cam.update(world, visualPos - glm::vec3(0.0f, coverCrouch * 0.6f + crouchW * 0.45f, 0.0f), dt);
        glm::vec3 aimPoint = cam.aimPoint(world);
        {   // soldado na frente da mira: o ponto mirado é nele
            Squad::Hit h = squad.raycast(cam.pos, cam.forward, glm::length(aimPoint - cam.pos));
            if (h.soldier >= 0) aimPoint = cam.pos + cam.forward * h.t;
        }
        int moved = applyEvents(handling.update(dt));
        if (moved >= 0) {
            transferItem = moved;
            transferFrom = lastGuns[moved];
            transferT = 0.0f;
        }
        // indo contra a porta: com a mão livre espalma a mão nela; armado, empurra com o ombro
        {
            Door::Touch t = arena.door.touch(body);
            for (const Door& d : arena.extraDoors) {
                Door::Touch e = d.touch(body);
                if (e.weight > t.weight) t = e;
            }
            if (t.weight > 0.01f) doorTouch = t;
            doorW = approach(doorW, playerAlive && !handling.busy() ? t.weight : 0.0f, 9.0f, dt);
        }
        const bool doorArmed = loadout.hand >= 0;
        if (doorArmed) applyShoulderPush(pose, doorW * (1.0f - aimW));
        poseArms(pose, charModel, aimPoint, aimW, weapon.recoil);
        if (!doorArmed && doorW > 0.001f) {
            glm::mat4 inv = glm::inverse(charModel);
            glm::vec3 pl = glm::vec3(inv * glm::vec4(doorTouch.point, 1.0f));
            glm::vec3 nl = glm::vec3(inv * glm::vec4(doorTouch.normal, 0.0f));
            applyPalmOnSurface(skeleton, pose, pl.x < 0.15f, pl, nl, doorW); // mão do lado da porta (esquerda = +X)
            computeGlobals(skeleton, pose, globals);
            computeSkinMatrices(skeleton, globals, skin);
        }
        // parkour com arma: a mão esquerda solta a arma e apoia no topo do obstáculo enquanto passa por cima
        if (vaultOn && loadout.hand >= 0) {
            float f = vaultT / vaultClip.duration * (float)vaultClip.frames.size(); // quadro do clipe
            float w = glm::smoothstep(kVaultTakeoff - 3.0f, kVaultTakeoff, f) * (1.0f - glm::smoothstep(18.0f, 23.0f, f));
            if (w > 0.001f) {
                // mão espalmada no topo: palma para baixo, dedos para a frente do salto
                glm::vec3 x(0.0f, 1.0f, 0.0f), y = -vaultDir; // eixos da mão esquerda: palma = -X, dedos = -Y
                glm::quat rot = glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
                glm::vec3 wrist = vaultPlant - rot * glm::vec3(-0.03f, -0.07f, 0.0f) + glm::vec3(0.0f, 0.02f, 0.0f);
                glm::mat4 inv = glm::inverse(charModel);
                glm::mat4 hand = inv * (glm::translate(glm::mat4(1.0f), wrist) * glm::mat4_cast(rot));
                applyHandTarget(skeleton, pose, false, hand, w);
                setFingerCurl(skeleton, pose, 0, 0.1f * w + 0.3f * (1.0f - w), 0.2f);
                computeGlobals(skeleton, pose, globals);
                computeSkinMatrices(skeleton, globals, skin);
            }
        }
        // na cobertura sem arma: a mão que passa da face da parede (a de trás no passo de lado)
        // fica espalmada nela em vez de atravessar
        if (loadout.hand < 0 && (coverOn || coverTrans != 0) && coverAnimW > 0.05f) {
            glm::mat4 inv = glm::inverse(charModel);
            bool changed = false;
            for (int side = 0; side < 2; ++side) {
                Bone h = side == 0 ? HAND_L : HAND_R;
                glm::vec3 tip = glm::vec3(charModel * globals[h] * glm::vec4(skeleton.tail[h] - skeleton.joint[h], 1.0f));
                glm::vec3 wrist = glm::vec3(charModel * globals[h][3]);
                float d = std::min(coverF.dist(tip), coverF.dist(wrist));
                float pen = 0.04f - d; // quanto passou da parede (com folga de 4 cm)
                if (pen <= 0.0f) continue;
                // mesma mão do clipe (mesma rotação), só empurrada para fora da parede
                glm::mat4 hand = globals[h];
                glm::vec3 push = glm::vec3(inv * glm::vec4(coverF.n * pen, 0.0f));
                hand[3] += glm::vec4(push, 0.0f);
                applyHandTarget(skeleton, pose, side == 1, hand, coverAnimW);
                changed = true;
            }
            if (changed) {
                computeGlobals(skeleton, pose, globals);
                computeSkinMatrices(skeleton, globals, skin);
            }
        }
        if (playerRag.active()) { // morto: o ragdoll manda no corpo (a arma continua na mão)
            playerRag.step(world, dt);
            playerRag.apply(skeleton, pose, charModel);
            computeGlobals(skeleton, pose, globals);
            computeSkinMatrices(skeleton, globals, skin);
        }
        // braço robótico: endireita, aponta para a mira e estica; clique dispara o raio
        if (wearArm) {
            armKick = approach(armKick, 0.0f, 7.0f, dt);
            glm::vec3 wr, dir;
            poseRoboArm(pose, globals, skin, charModel, aimPoint, armAimW, wr, dir);
            const int all[] = {UARM_R, FARM_R, HAND_R, FING1_R, FING2_R, FING3_R, THUMB_R};
            if (armAimW > 0.85f && lmbPressed && mouseCaptured && armShots > 0) {
                glm::vec3 from = glm::vec3(charModel * glm::vec4(wr + dir * 0.13f, 1.0f));
                glm::vec3 d = glm::normalize(aimPoint - from);
                float wallT = world.raycast(from, d, 300.0f);
                Squad::Hit h = squad.raycast(from, d, wallT);
                float t = h.soldier >= 0 ? h.t : std::min(wallT, 300.0f);
                if (h.soldier >= 0) {
                    hitKill = squad.damage(h.soldier, h.head ? 200.0f : 90.0f, d, body.pos, from + d * h.t);
                    kills += hitKill ? 1 : 0;
                    hitMarker = 1.0f;
                }
                weapon.beams.push_back({from, from + d * t, 0.0f});
                for (int i = 0; i < 18; ++i) { // faíscas azuis no ponto atingido
                    glm::vec3 r(std::sin(i * 2.3f + t), std::cos(i * 1.7f), std::sin(i * 3.1f));
                    weapon.particles.push_back({from + d * (t - 0.05f), (r - d) * 3.0f, glm::vec3(1.5f, 3.5f, 8.0f), 0.0f, 0.35f, 0.02f, false});
                }
                armKick = 1.0f;
                if (--armShots <= 0) {
                    // desmancha: pedaços azuis saem das juntas e o braço volta ao manequim
                    for (int b : all) {
                        glm::vec3 p = glm::vec3(charModel * armSkin[b] * glm::vec4(skeleton.bindJoint[b], 1.0f));
                        for (int i = 0; i < 14; ++i) {
                            glm::vec3 r(std::sin(i * 1.3f + b), std::cos(i * 2.1f + b) * 0.7f + 0.6f, std::sin(i * 0.7f + b * 2.0f));
                            weapon.particles.push_back({p, r * 2.5f, glm::vec3(1.0f, 2.2f, 5.0f), 0.0f, 0.6f, 0.03f, false});
                            weapon.particles.push_back({p, r * 0.6f, glm::vec3(0.6f, 0.7f, 0.85f), 0.0f, 1.2f, 0.08f, true});
                        }
                    }
                    wearArm = false;
                    armAimW = 0.0f;
                }
            }
        }
        // água: cada pé que encosta numa poça e cada tiro que bate nela fazem uma onda
        {
            auto waterAt = [&](const glm::vec3& p) {
                if (!paint.active) return 0.0f;
                float w = 0.0f;
                for (int k = 0; k < (int)paint.layers.size() && k < 4; ++k)
                    if (paint.layers[k].kind == 1) w = std::max(w, paint.weightAt(glm::vec2(p.x, p.z), k));
                return w;
            };
            auto addRipple = [&](const glm::vec3& p, float strength) {
                if (waterAt(p) < 0.3f) return;
                ripples.push_back(glm::vec4(p.x, p.z, gameTime, strength));
                if (ripples.size() > 16) ripples.erase(ripples.begin());
            };
            for (int f = 0; f < 2; ++f) {
                glm::vec3 foot = glm::vec3(charModel * globals[f == 0 ? FOOT_L : FOOT_R][3]);
                // tornozelo: ~11 cm parado, ~16 cm apoiado andando, até ~32 cm no meio do passo
                const float h = foot.y - visualY;
                if (!footDown[f] && h < 0.19f && body.grounded) { addRipple(foot, 0.8f); footDown[f] = true; } // pisou
                else if (footDown[f] && h > 0.22f) footDown[f] = false; // levantou: o próximo passo faz outra onda
            }
            for (Weapon* wp : {&weapon, &enemyFx}) {
                for (const glm::vec3& p : wp->impacts) addRipple(p, 1.6f);
                wp->impacts.clear();
            }
            ripples.erase(std::remove_if(ripples.begin(), ripples.end(), [&](const glm::vec4& r) { return gameTime - r.z > 2.6f; }),
                          ripples.end());
            scene.ripples = ripples;
        }
        fillGuns(charModel, gunMats);
        applySway(gunMats, dt, charModel);
        if (transferT < 1.0f) {
            transferT = std::min(1.0f, transferT + dt / 0.12f);
            gunMats[transferItem] = blendRigid(transferFrom, gunMats[transferItem], glm::smoothstep(0.0f, 1.0f, transferT));
        }
        if (editorOpen) {
            // animação de prévia (no lugar) e pose do modo escolhido
            AnimInput pa;
            pa.dt = realDt;
            pa.speed = ed.anim == 0 ? 0.0f : ed.anim == 1 ? animator.walkSpeed() : animator.runSpeed();
            pa.grounded = true;
            previewAnim.update(pa);
            Pose pp = previewAnim.pose();
            glm::vec3 ahead = glm::vec3(charModel * glm::vec4(0.0f, 1.5f, 12.0f, 1.0f));
            poseArms(pp, charModel, ahead, ed.mode == 0 ? 1.0f : 0.0f, 0.0f);
            fillGuns(charModel, gunMats);
            applySway(gunMats, realDt, charModel); // prévia do balanço no editor
            if (ed.gun == 3 && armOk) { // braço robótico: prévia mirando para a frente
                glm::vec3 wr, dir;
                Pose ap = pp;
                poseRoboArm(ap, globals, skin, charModel, ahead, 1.0f, wr, dir);
            }
            transferT = 1.0f;
        } else {
            lastGuns = gunMats;
        }

        held = loadout.hand >= 0 ? loadout.items[loadout.hand].def : nullptr;
        if (fireQueued && held && aimW > 0.85f && weapon.ready()) {
            // bala da boca do cano até a mira: acerta o primeiro soldado no caminho
            const glm::mat4& gm = gunMats[loadout.hand];
            glm::vec3 muzzle = glm::vec3(gm * glm::vec4(held->muzzle, 1.0f));
            glm::vec3 dir = glm::normalize(aimPoint - muzzle);
            Squad::Hit h = squad.raycast(muzzle, dir, world.raycast(muzzle, dir, 300.0f));
            if (h.soldier >= 0) {
                float dmg = (held->rifle ? 28.0f : 36.0f) * (h.head ? 3.0f : 1.0f);
                hitKill = squad.damage(h.soldier, dmg, dir, body.pos, muzzle + dir * h.t);
                kills += hitKill ? 1 : 0;
                hitMarker = 1.0f;
                weapon.fire(world, *held, gm, muzzle + dir * h.t, true);
            } else {
                weapon.fire(world, *held, gm, aimPoint);
            }
            cam.kick += held->recoilKick;
            fireQueued = false;
        }
        weapon.update(world, dt);

        // --- arena: porta, soldados, dano no jogador, morte e novas ondas
        {
            std::vector<CharacterBody*> pushers = squad.aliveBodies();
            pushers.push_back(&body);
            arena.door.update(world, pushers, dt);
            for (Door& d : arena.extraDoors) d.update(world, pushers, dt);
            assets.stepDynamics(world, scene.props, pushers, dt); // objetos com física
            robots.update(dt);
            float hurt = squad.update(world, {visualPos, body.vel, playerAlive, 1.3f - std::max(coverCrouch * 0.95f, crouchW * 0.45f)}, enemyFx,
                                     hitStop > 0.0f ? dt * 0.08f : dt); // impacto: o inimigo também congela
            enemyFx.update(world, dt);
#if GA_EDITOR
            const bool immortal = gfx.immortal;
#else
            const bool immortal = false;
#endif
            if (hurt > 0.0f && playerAlive) {
                if (!immortal) health -= hurt;
                sinceHurt = 0.0f;
                hurtFlash = 1.0f;
                if (health <= 0.0f) {
                    health = 0.0f;
                    playerAlive = false;
                    deadT = 0.0f;
                    // cai para longe de onde veio o tiro (o soldado mais perto)
                    glm::vec3 from = body.pos + glm::vec3(std::sin(charYaw), 0.0f, std::cos(charYaw));
                    float best = 1e9f;
                    for (const glm::vec3& p : squad.alivePositions())
                        if (glm::length(p - body.pos) < best) { best = glm::length(p - body.pos); from = p; }
                    glm::vec3 push = body.pos - from;
                    push.y = 0.0f;
                    push = glm::length(push) > 1e-3f ? glm::normalize(push) * 3.0f : glm::vec3(0.0f);
                    playerRag.start(skeleton, globals, charModel, body.vel, push, visualPos + glm::vec3(0.0f, 1.3f, 0.0f));
                    coverOn = coverEntering = false;
                    coverTrans = 0;
                    fireQueued = false;
                    if (handling.locksMovement()) handling.cancel();
                }
            }
            sinceHurt += dt;
            hurtFlash = std::max(0.0f, hurtFlash - dt * 2.5f);
            hitMarker = std::max(0.0f, hitMarker - dt * 4.0f);
            if (playerAlive && sinceHurt > 5.0f) health = std::min(100.0f, health + 12.0f * dt); // recupera fora de combate
            if (!playerAlive) {
                deadT += dt;
                if (deadT > 4.0f) { // renasce no início e a arena recomeça
                    playerAlive = true;
                    playerRag.stop();
                    health = 100.0f;
                    body.pos = body.vel = glm::vec3(0.0f);
                    visualY = 0.0f;
                    charYaw = 0.0f;
                    footIK.reset();
                    squad.reset();
                    wave = 1;
                    waveT = 0.0f;
                }
            }
            if (squad.aliveCount() == 0) {
                waveT += dt;
                if (waveT > 8.0f) { // arena limpa: nova onda
                    squad.reset();
                    wave++;
                    waveT = 0.0f;
                }
            }
        }
        promptAlpha = approach(promptAlpha, pick >= 0 || wearNear >= 0 ? 1.0f : 0.0f, 14.0f, dt);
        if (pick >= 0) promptPos = promptFor(pick);
        else if (wearNear >= 0) promptPos = glm::vec3(arena.mannequins[wearNear].first) + glm::vec3(0.0f, 1.25f, 0.0f);

        // --- render
        glfwGetFramebufferSize(win, &fbw, &fbh);
        if (fbw > 0 && fbh > 0) {
            renderer.resize(fbw, fbh);
            scene.characterModel = charModel;
            scene.characterPos = visualPos;
            scene.pushers.clear(); // grama e plantas se dobram em volta de quem passa
            scene.pushers.push_back(glm::vec4(visualPos, 0.6f));
            for (CharacterBody* b : squad.aliveBodies())
                if (scene.pushers.size() < 8) scene.pushers.push_back(glm::vec4(b->pos, 0.6f));
            sceneGuns(gunMats);
            scene.actors.clear();
            scene.characterHide = 0;
            scene.panels.clear();
            squad.addToScene(scene, gunMeshes[1]);
        robots.addToScene(scene);
            arena.door.addPanels(scene.panels);
            for (const Door& d : arena.extraDoors) d.addPanels(scene.panels);
            sceneLights();
            for (RenderScene::Panel& pn : scene.panels) // imagem da folha da porta: caminho a partir da raiz
                if (!pn.image.empty() && pn.image[0] != '/') pn.image = root + "/" + pn.image;
            scene.view = cam.view;
            if (punchShake > 0.0f) { // tremor curto do soco (some em ~0,2 s)
                static float shT = 0.0f;
                shT += dt;
                float a = punchShake * punchShake * 0.012f;
                scene.view = glm::rotate(glm::mat4(1.0f), a * std::sin(shT * 71.0f), glm::vec3(0, 0, 1)) *
                             glm::rotate(glm::mat4(1.0f), a * std::sin(shT * 53.0f + 1.3f), glm::vec3(1, 0, 0)) * scene.view;
                punchShake = std::max(0.0f, punchShake - dt * 5.0f);
            }
            scene.proj = glm::perspective(cam.fov(), (float)fbw / fbh, 0.05f, 1000.0f);
            scene.camPos = cam.pos;
            scene.debugWeights = debugWeights;
            scene.crosshairAlpha = armed ? std::clamp((aimW - 0.3f) / 0.7f, 0.0f, 1.0f) : 0.0f;
            scene.promptAlpha = promptAlpha;
            if (editorOpen) {
                // ao trocar de modo, a câmera vai para um ângulo bom: mira por trás do ombro,
                // segurando pela frente, guardada pelas costas (ou pelo lado da cintura)
                if (ed.mode != edLastMode) {
                    edLastMode = ed.mode;
                    bool rifle = defs[std::min(ed.gun, 2)]->rifle;
                    edYaw = glm::radians(ed.mode == 0 ? -140.0f : ed.mode == 1 ? -40.0f : rifle ? 180.0f : -100.0f);
                    edPitch = 0.15f;
                    edDist = 2.2f;
                }
                float a = charYaw + edYaw;
                glm::vec3 pivot = visualPos + glm::vec3(0.0f, ed.mode == 2 && !defs[std::min(ed.gun, 2)]->rifle ? 1.0f : 1.3f, 0.0f);
                glm::vec3 eye = pivot + glm::vec3(std::sin(a) * std::cos(edPitch), std::sin(edPitch),
                                                  std::cos(a) * std::cos(edPitch)) * edDist;
                scene.view = glm::lookAt(eye, pivot, glm::vec3(0, 1, 0));
                // personagem centrado na parte da tela livre do painel
                scene.proj = glm::translate(glm::mat4(1.0f), glm::vec3(-edPanel, 0.0f, 0.0f)) *
                             glm::perspective(glm::radians(45.0f), (float)fbw / fbh, 0.05f, 1000.0f);
                scene.camPos = eye;
                scene.crosshairAlpha = 0.0f;
                scene.promptAlpha = 0.0f;
            }
            scene.promptWorld = promptPos;
            scene.time = gameTime;
            FreeEditor::Context feCtx = freeEditContext();
            scene.bones = skin;
            if (animEdit.active()) {
                // editor de animação: boneco no palco, câmera orbitando, objeto animado
                glm::vec3 eye;
                glm::mat4 v, p;
                animEdit.update(win, realDt, skeleton, v, p, eye);
                computeGlobals(skeleton, animEdit.pose(), animGlobals);
                computeSkinMatrices(skeleton, animGlobals, animSkin);
                scene.bones = animSkin;
                scene.characterModel = animEdit.stageMatrix();
                scene.guns.clear();
                if (int g = animEdit.propGun(); g >= 0 && g < 3)
                    scene.guns.push_back({&gunMeshes[g], animEdit.propMatrix(animGlobals, *defs[g]) * defs[g]->meshFix});
                scene.actors.clear();
                scene.characterHide = 0;
                scene.view = v;
                scene.proj = p;
                scene.camPos = eye;
                scene.crosshairAlpha = 0.0f;
                scene.promptAlpha = 0.0f;
            } else if (freeEdit.active()) {
                // edição livre: câmera voando, seleção e gestos; confirmar remonta o cenário
                glm::vec3 eye;
                glm::mat4 v, p;
                FreeEditor::Result r = freeEdit.update(win, realDt, feCtx, fbw, fbh, v, p, eye);
                if (r == FreeEditor::Result::Rebuild) setupScene(sceneId);
                scene.view = v;
                scene.proj = p;
                scene.camPos = eye;
                scene.crosshairAlpha = 0.0f;
                scene.promptAlpha = 0.0f;
            }
            if (playFromEditor) { // jogando pelo editor: a imagem fica na vista, entre os painéis
                int ww, wh;
                glfwGetWindowSize(win, &ww, &wh);
                scene.proj = freeEdit.viewportFix((float)ww, (float)wh, (float)fbw / std::max(1, fbh)) * scene.proj;
            }
            // casaco do personagem: malha nos ossos + abas de pano simuladas
            if (coat.ok() && scene.bones && scene.character == &character) {
                Wind cw;
                cw.on = gfx.wind;
                cw.strength = gfx.windStrength;
                cw.dir = glm::radians(gfx.windDir);
                cw.gust = gfx.windGust;
                const float cdt = (freeEdit.active() || animEdit.active()) ? realDt : dt;
                if (wearCoat) {
                    coat.update(skeleton, scene.characterModel, scene.bones, world, cw, cdt, (float)glfwGetTime());
                    coat.addCoat(scene, scene.characterModel, scene.bones, scene.characterHide);
                }
                if (wearHat) coat.addHat(scene, scene.characterModel, scene.bones);
                if ((wearArm || (editorOpen && ed.gun == 3)) && armOk) {
                    scene.actors.push_back({&armModel, scene.characterModel, armSkin});
                    scene.characterHide |= armMask;
                }
                dressMannequins(scene, cdt, world);
            }
            // tecidos: gravidade, vento (Configurações) e quem encosta (no editor também, para ver o vento)
            if (!cloths.empty()) {
                const float cdt = (freeEdit.active() || animEdit.active()) ? realDt : dt;
                Wind wind;
                wind.on = gfx.wind;
                wind.strength = gfx.windStrength;
                wind.dir = glm::radians(gfx.windDir);
                wind.gust = gfx.windGust;
                std::vector<const CharacterBody*> pushers;
                if (!freeEdit.active()) {
                    pushers.push_back(&body);
                    for (CharacterBody* b : squad.aliveBodies()) pushers.push_back(b);
                }
                std::vector<std::pair<glm::vec3, glm::vec3>> movers; // objetos com física (caixa de cada um agora)
                for (const auto& d : assets.dynamics) movers.push_back({d.lo + d.offset, d.hi + d.offset});
                for (auto& cl : cloths) {
                    cl->step(cdt, world, pushers, movers, wind, (float)glfwGetTime());
                    cl->upload();
                }
            }
            const size_t propsBefore = scene.props.size();
            if (sceneId >= 0) shapeProps(layouts[sceneId], scene.props);
            scene.outlines.clear(); // contorno na silhueta: o selecionado (editor) ou tudo (botão Depurar)
            {
                const bool ed = freeEdit.active(), dbg = freeEdit.debugLines();
                const glm::vec3 kOrange(1.0f, 0.55f, 0.1f);
                std::vector<int> selP, selS;
                if (ed) freeEdit.selection(selP, selS);
                auto has = [](const std::vector<int>& v, int i) { return std::find(v.begin(), v.end(), i) != v.end(); };
                for (size_t i = 0; i < scene.props.size(); ++i) { // modelos do cenário e formas
                    const bool shape = i >= propsBefore;
                    const bool sel = shape ? has(selS, (int)(i - propsBefore)) : has(selP, (int)i);
                    if (scene.props[i].mesh && (sel || dbg))
                        scene.outlines.push_back({scene.props[i].mesh, scene.props[i].model, nullptr, 0, sel ? kOrange : glm::vec3(0.35f, 0.8f, 1.0f)});
                }
                const bool startSel = ed && freeEdit.startSelected();
                if (scene.character && scene.bones && (startSel || dbg)) // personagem: verde
                    scene.outlines.push_back({scene.character, scene.characterModel, scene.bones, scene.characterHide,
                                              startSel ? kOrange : glm::vec3(0.3f, 0.86f, 0.43f)});
                for (size_t i = 0; i < squad.count() && i < scene.actors.size(); ++i) { // inimigos: vermelho
                    const bool sel = ed && freeEdit.spawnSelected((int)i);
                    if (sel || dbg)
                        scene.outlines.push_back({scene.actors[i].mesh, scene.actors[i].model, scene.actors[i].bones, scene.actors[i].hide,
                                                  sel ? kOrange : glm::vec3(0.92f, 0.27f, 0.24f)});
                }
                for (size_t i = 0; i < loadout.items.size() && i < scene.guns.size(); ++i) { // armas: amarelo
                    const bool sel = ed && freeEdit.gunSelected((int)i);
                    if (sel || dbg)
                        scene.outlines.push_back({scene.guns[i].mesh, scene.guns[i].model, nullptr, 0, sel ? kOrange : glm::vec3(0.94f, 0.78f, 0.31f)});
                }
            }
            scene.dof = RenderScene::Dof();
            if (animEdit.active()) {
                // câmera de cena: prévia numa textura do tamanho da janela (mostrada em 16:9 embaixo)
                static GLuint pvFbo = 0, pvTex = 0;
                static int pvW = 0, pvH = 0, pvFrame = 0;
                RenderScene::Dof d;
                d.on = animEdit.dofOn();
                d.focus = animEdit.focusDist();
                d.focalMm = animEdit.focalMm();
                d.fstop = animEdit.fstop();
                if (animEdit.previewWanted()) {
                    if (!pvFbo || pvW != fbw || pvH != fbh) {
                        if (!pvFbo) { glGenFramebuffers(1, &pvFbo); glGenTextures(1, &pvTex); }
                        glBindTexture(GL_TEXTURE_2D, pvTex);
                        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fbw, fbh, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                        glBindFramebuffer(GL_FRAMEBUFFER, pvFbo);
                        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pvTex, 0);
                        glBindFramebuffer(GL_FRAMEBUFFER, 0);
                        pvW = fbw;
                        pvH = fbh;
                    }
                    if ((pvFrame++ & 1) == 0) { // um quadro sim, um não: a prévia custa uma segunda renderização
                        RenderScene ps = scene;
                        if (animEdit.studio()) toStudio(ps);
                        ps.view = animEdit.cineView();
                        ps.proj = animEdit.cineProj(16.0f / 9.0f);
                        ps.camPos = animEdit.cineEye();
                        ps.dof = d;
                        renderer.render(ps, 0.0f, pvFbo);
                    }
                    animEdit.setPreviewTexture(pvTex);
                } else animEdit.setPreviewTexture(0);
                if (animEdit.pilotView()) scene.dof = d; // vendo pela câmera: mesmo foco na vista
            }
            // cena de abertura: câmera, robô, rato e lixeira vêm dela (o jogador fica parado)
            size_t cinePropsAt = scene.props.size();
            if (sceneId == SceneOfficial && (cine.active() || cine.time() > 0.0f)) // a lixeira fica na sala depois
                if (CharacterModel* can = assets.mesh("elements-cenari/realistic_trash_can_damaged_lowpoly_free.glb"))
                    scene.props.push_back({can, cine.canModel() * glm::scale(glm::mat4(1.0f), glm::vec3(0.0056f))});
            if (cine.active()) {
                static bool enterWas = false;
                const bool enter = glfwGetKey(win, GLFW_KEY_ENTER) == GLFW_PRESS || padKey(GLFW_KEY_ENTER) || padBtn(GLFW_GAMEPAD_BUTTON_A);
                if (enter && !enterWas) cine.skip(); // Enter pula
                enterWas = enter;
                if (!menuOpen) cine.update(getenv("GA_CINE_T") ? 0.0f : realDt);
                Pose cp = cine.robotPose(skeleton, walkClip);
                computeGlobals(skeleton, cp, cineGlobals);
                computeSkinMatrices(skeleton, cineGlobals, cineSkin);
                scene.bones = cineSkin;
                scene.characterModel = cine.robotModel();
                scene.characterPos = cine.endPos();
                scene.guns.clear();
                if (cine.mouseVisible())
                    if (CharacterModel* mouse = assets.mesh("house_mouse.glb")) scene.props.push_back({mouse, cine.mouseModel(0.04f)});
                float focus;
                glm::vec3 eye;
                cine.camera((float)fbw / std::max(1, fbh), scene.view, scene.proj, eye, focus);
                scene.camPos = eye;
                scene.dof.on = true;
                scene.dof.focus = focus;
                scene.dof.focalMm = 50.0f;
                scene.dof.fstop = 1.8f;
                scene.crosshairAlpha = 0.0f;
                scene.promptAlpha = 0.0f;
                if (!cine.active()) { // acabou: o jogador assume onde o robô parou
                    body = CharacterBody();
                    body.pos = cine.endPos();
                    charYaw = cine.endYaw();
                    cam.yaw = charYaw;
                    visualY = body.pos.y;
                    footIK.reset();
                }
            }
            if (animEdit.studio()) {
                RenderScene st = scene;
                toStudio(st);
                renderer.render(st, realDt);
            } else
            renderer.render(scene, realDt);
            scene.props.resize(cinePropsAt);
            scene.props.resize(propsBefore); // as formas entram de novo no próximo quadro

            menu::beginFrame();
            if (cine.active() || (cine.time() > 0.0f && cine.time() < Cinematic::kLength)) {
                // barras de cinema (2,39:1) e fade
                ImDrawList* fg = ImGui::GetForegroundDrawList();
                const ImVec2 ds = ImGui::GetIO().DisplaySize;
                const float bar = std::max(0.0f, (ds.y - ds.x / 2.39f) * 0.5f) * cine.bars();
                fg->AddRectFilled(ImVec2(0, 0), ImVec2(ds.x, bar), IM_COL32(0, 0, 0, 255));
                fg->AddRectFilled(ImVec2(0, ds.y - bar), ImVec2(ds.x, ds.y), IM_COL32(0, 0, 0, 255));
                if (cine.fade() > 0.001f) fg->AddRectFilled(ImVec2(0, 0), ds, IM_COL32(0, 0, 0, (int)(255 * cine.fade())));
                if (cine.time() > 1.5f && cine.time() < 5.0f)
                    fg->AddText(ImVec2(ds.x - 170, ds.y - bar + 8), IM_COL32(200, 200, 200, 140), "Enter para pular");
            }
            if (animEdit.active()) {
                if (animEdit.drawUi(skeleton, {defs[0]->name, defs[1]->name, defs[2]->name})) animEdit.end();
            } else if (freeEdit.active()) {
                FreeEditor::Result r = freeEdit.drawUi(feCtx, scene.proj * scene.view, fbw, fbh);
                using R = FreeEditor::Result;
                if (r == R::Rebuild) {
                    double t0 = glfwGetTime();
                    setupScene(sceneId);
                    if (getenv("GA_PLACE")) std::printf("[place] setupScene %.0f ms\n", (glfwGetTime() - t0) * 1000.0);
                }
                else if (r == R::Play) {
                    editorSettings = false;
                    playFromEditor = true;
                    playerRag.stop();
                    playerAlive = true;
                    health = 100.0f;
                    exitFreeEdit();
                    startCine(); // cenário oficial: começa pela cena de abertura
                } else if (r == R::Compile) {
                    saveGunTuning(weaponsPath);
                    builder::start(root);
                } else if (r == R::Settings) editorSettings = !editorSettings;
                else if (r == R::Animate) {
                    editorSettings = false;
                    animEdit.begin(root, visualPos, charYaw);
                }
                else if (r == R::EditGun) {
                    freeEdit.end();
                    editorSettings = false;
                    gunFromEditor = true;
                    ed.gun = freeEdit.gunToEdit();
                    setEditor(true);
                } else if (r == R::ChangeScene) {
                    const int gone = freeEdit.takeDeletedScene();
                    if (gone >= SceneCount && gone < (int)layouts.size()) {
                        layouts.erase(layouts.begin() + gone);
                        paintScene = -1; // os ids depois dela mudaram
                    }
                    while ((int)layouts.size() < sceneCount()) { // cena nova: vazia, personagem no meio
                        layouts.emplace_back();
                        layouts.back().load(root + "/" + sceneFile((int)layouts.size() - 1));
                    }
                    gfx.scene = freeEdit.sceneTarget();
                    setupScene(gfx.scene);
                    gfx.save(settingsPath);
                }
                if (editorSettings && freeEdit.active()) {
                    bool changed = false;
                    menu::Action act = menu::drawPauseMenu(gfx, changed, true);
                    if (act == menu::Action::Resume || act == menu::Action::FreeEdit) editorSettings = false;
                    else if (act == menu::Action::Quit) glfwSetWindowShouldClose(win, 1);
                    else if (act == menu::Action::Compile) { saveGunTuning(weaponsPath); builder::start(root); editorSettings = false; }
                    if (changed) gfx.save(settingsPath);
                }
            } else if (editorOpen) {
                menu::EditorAction ea = menu::drawGunEditor(ed, gunNames, gunIsRifle, 3, edPanel);
                // ponto de fixação do balanço: círculo amarelo em cima da arma guardada
                if (ed.mode == 2 && !gunSway.empty() && gunSway[0].on) {
                    glm::vec4 cp = scene.proj * scene.view * glm::vec4(gunSway[0].pivot, 1.0f);
                    if (cp.w > 0.01f) {
                        ImGuiIO& io = ImGui::GetIO();
                        ImVec2 sp((cp.x / cp.w * 0.5f + 0.5f) * io.DisplaySize.x, (0.5f - cp.y / cp.w * 0.5f) * io.DisplaySize.y);
                        ImDrawList* dl = ImGui::GetForegroundDrawList();
                        dl->AddCircleFilled(sp, 7.0f, IM_COL32(255, 200, 40, 230));
                        dl->AddCircle(sp, 11.0f, IM_COL32(20, 20, 20, 220), 0, 2.0f);
                        dl->AddText(ImVec2(sp.x + 14, sp.y - 8), IM_COL32(255, 220, 90, 255), "fixação");
                    }
                }
                auto apply = [&]() {
                    bool ok = saveGunTuning(weaponsPath);
                    ed.dirty = !ok;
                    ed.status = ok ? "Aplicado e salvo em weapons.ini" : "Erro ao salvar weapons.ini";
                    return ok;
                };
                if (ea == menu::EditorAction::Apply) apply();
                else if (ea == menu::EditorAction::Revert) { loadGunTuning(weaponsPath); ed.dirty = false; ed.status.clear(); }
                else if (ea == menu::EditorAction::Close) setEditor(false);
                else if (ea == menu::EditorAction::Compile && apply()) builder::start(root);
            } else if (menuOpen) {
                bool changed = false;
                menu::Action act = menu::drawGameMenu(gfx, changed); // no jogo: menu simples (o completo fica no editor)
                if (changed) renderer.applySettings(gfx);
                if (act == menu::Action::Resume) setMenu(false);
                else if (act == menu::Action::Quit) glfwSetWindowShouldClose(win, 1);
                else if (act == menu::Action::EditGuns) setEditor(true);
                else if (act == menu::Action::FreeEdit) freeEdit.begin(cam.pos, cam.yaw, cam.pitch, root);
                else if (act == menu::Action::ChangeScene) {
                    // troca de cenário na hora: zera tudo que é do jogador e do combate
                    setupScene(gfx.scene);
                    coverOn = coverEntering = runJumpOn = vaultOn = false;
                    coverTrans = 0;
                    playerRag.stop();
                    playerAlive = true;
                    health = 100.0f;
                    wave = 1;
                    waveT = 0.0f;
                    next = Next::None;
                    transferT = 1.0f;
                    fillGuns(glm::mat4(1.0f), lastGuns);
                    gfx.save(settingsPath);
                }
                else if (act == menu::Action::Compile) {
                    saveGunTuning(weaponsPath);
                    builder::start(root);
                }
            }
            if (gunFromEditor && !editorOpen) { // fechou o editor da arma: volta ao editor
                gunFromEditor = false;
                freeEdit.resume();
            }
            if (playFromEditor) freeEdit.drawPlaying(feCtx); // painéis do editor em volta do jogo
            menu::drawBuildStatus();
            if (!editorOpen && !freeEdit.active() && !cine.active()) {
                menu::CombatHud hud;
                hud.health = health;
                hud.hurtFlash = hurtFlash;
                hud.hitMarker = hitMarker;
                hud.hitKill = hitKill;
                hud.alive = squad.aliveCount();
                hud.total = (int)squad.soldiers.size();
                hud.kills = kills;
                hud.wave = wave;
                hud.inArena = arena.inside(body.pos) || squad.aliveCount() < hud.total;
                hud.dead = !playerAlive;
                hud.coverHint = coverHint;
                hud.inCover = coverOn;
                hud.padStyle = scene.promptStyle;
                hud.nextWave = hud.alive == 0 ? std::max(0.0f, 8.0f - waveT) : -1.0f;
                if (playFromEditor) { // jogando pelo editor: a vida e os avisos ficam dentro da vista
                    int ww, wh;
                    glfwGetWindowSize(win, &ww, &wh);
                    freeEdit.viewArea((float)ww, (float)wh, hud.x0, hud.y0, hud.x1, hud.y1);
                }
                menu::drawCombatHud(hud);
            }
            if (gfx.showFps) menu::drawFps(fpsShown, msShown);
            menu::endFrame();
            renderer.applySettings(gfx);
            cam.baseFov = gfx.fov;
            if (gfx.vsync != vsync) {
                vsync = gfx.vsync;
                glfwSwapInterval(vsync ? 1 : 0);
            }
        }
        // depuração: GA_GRAB="quadro arquivo.png" salva a tela do jogo nesse quadro e fecha
        if (const char* grab = getenv("GA_GRAB")) {
            static int frameNo = 0;
            int at = 0;
            char path[512] = {};
            if (std::sscanf(grab, "%d %511s", &at, path) == 2 && ++frameNo == at) {
                std::vector<unsigned char> px((size_t)fbw * fbh * 4);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                stbi_flip_vertically_on_write(1);
                stbi_write_png(path, fbw, fbh, 4, px.data(), fbw * 4);
                glfwSetWindowShouldClose(win, 1);
            }
        }
        if (const char* fs = std::getenv("GA_FIGHTSHOTS"); fs && (fightT >= 0.0f || comboStage > 0)) { // depuração: fotos da luta a cada 0,15 s
            static float nextShot = 0.0f;
            static int shotN = 0;
            const float ft = fightT >= 0.0f ? fightT : comboT;
            if (ft >= nextShot) {
                nextShot += 0.15f;
                std::vector<unsigned char> px((size_t)fbw * fbh * 4);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                stbi_flip_vertically_on_write(1);
                char path[600];
                std::snprintf(path, sizeof(path), "%s/luta_%02d_%.2f_e%d.png", fs, shotN++, ft, comboStage);
                stbi_write_png(path, fbw, fbh, 4, px.data(), fbw * 4);
            }
        }
        if (const char* es = std::getenv("GA_EDSHOT")) { // depuração: foto da janela no quadro N (com GA_CLICK/GA_DRAG testa o editor)
            static int fr = 0;
            int at = 0;
            char path[512] = {};
            if (std::sscanf(es, "%d %511s", &at, path) == 2 && ++fr == at) {
                std::vector<unsigned char> px((size_t)fbw * fbh * 4);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                stbi_flip_vertically_on_write(1);
                stbi_write_png(path, fbw, fbh, 4, px.data(), fbw * 4);
                glfwSetWindowShouldClose(win, 1);
            }
        }
        glfwSwapBuffers(win);

        frames++;
        titleTimer += realDt;
        if (titleTimer >= 0.5) {
            fpsShown = (float)(frames / titleTimer);
            msShown = (float)(titleTimer * 1000.0 / frames);
            char title[160];
            std::snprintf(title, sizeof(title), "GA - teste | %.0f FPS | %s | %.1f m/s | Foot IK %s%s%s",
                          frames / titleTimer, animator.stateName(), ai.speed, footIK.enabled ? "on" : "off",
                          held ? (" | " + held->name).c_str() : "", debugWeights ? " | DEBUG RIG" : "");
            glfwSetWindowTitle(win, title);
            frames = 0;
            titleTimer = 0.0;
        }
    }
    gfx.save(settingsPath);
    menu::shutdown();
    glfwTerminate();
    return 0;
}
