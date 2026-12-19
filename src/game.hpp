#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace we {

struct Vec3 {
    float x, y, z;
};

struct Entity {
    uintptr_t brain = 0;
    int team = 0;
    float hp = 0.0f;
    bool playerControlled = false;
    std::string name;
    Vec3 head{0, 0, 0};
    Vec3 headRaw{0, 0, 0};   // Head bone without the +0.12 box-top offset
    Vec3 chest{0, 0, 0};
    Vec3 foot{0, 0, 0};
    Vec3 armA{0, 0, 0};
    Vec3 armB{0, 0, 0};
    bool hasArms = false;
    bool hasChest = false;
    Vec3 world{0, 0, 0};
    float dist = 0.0f;
};

struct WorldSnapshot {
    bool inGame = false;
    uintptr_t battle = 0;
    uintptr_t possessed = 0;
    uintptr_t camera = 0;
    int localTeam = -1;
    int mode = -1;
    float ads = 0.0f;
    Vec3 eyes{0, 0, 0};
    Vec3 selfPelvis{0, 0, 0};
    bool selfValid = false;
    int totalBrains = 0;
    int fNoBody = 0, fHp = 0, fDown = 0, fMode = 0, fSkelDead = 0, fBone = 0, fPos = 0;
    std::vector<Entity> entities;
};

bool InitGame();
bool GameReady();
uintptr_t GameBase();
uintptr_t CurrentPossessed();
bool BrainAlive(uintptr_t brain);
WorldSnapshot Snapshot();
Vec3 WorldToScreenRaw(uintptr_t camera, const Vec3& world);
bool WorldToScreen(uintptr_t camera, const Vec3& world, Vec3& out);
bool GetCamViewMatrix(uintptr_t camera, float out[16]);
bool GetCamProjMatrix(uintptr_t camera, float out[16]);
float GetCamFov(uintptr_t camera);
// Read-only diagnostic probe of the scope singletons (WEScope / WEBuiltinScope).
struct ScopeProbe {
    uintptr_t current = 0;
    uintptr_t cam = 0;
    uintptr_t inst = 0;
    float fov = 0.0f;
    float zoom = 1.0f;
    uint8_t live = 0;
    // v11: the "WE scope lens" quad. WEScope lives on that GameObject, its MeshRenderer is
    // WEScope+0x90 and the quad's local->world matrix maps the RT (uv 0..1) to world space.
    uintptr_t rend = 0;       // MeshRenderer (WEScope+0x90)
    uintptr_t image = 0;      // RenderTexture (WEScope+0x70)
    float radius = 0.0f;      // WEScope+0x40
    float eyeRelief = 0.0f;   // WEScope+0x44
    float zoomProp = 1.0f;    // WEScope+0x48
    uint8_t thermal = 0;      // WEScope+0x4C
    bool lensOk = false;
    float lensL2W[16]{};      // Transform.localToWorldMatrix of the lens quad
};
ScopeProbe ProbeScope();
Vec3 CamPosFromView(const float v[16]);
// Own projection from the camera matrices: out = (x, y top-left pixel, forward depth > 0 in front).
bool ProjectWithMatrices(const float view[16], const float proj[16], const Vec3& world,
                         float screenW, float screenH, Vec3& out);
// Camera-matrix projection to NDC: out = (ndcX, ndcY, forward depth > 0 in front).
bool ProjectNdc(const float view[16], const float proj[16], const Vec3& world, Vec3& out);
// Affine point transform by a Unity column-major 4x4 (w = 1).
Vec3 MulPoint(const float m[16], const Vec3& p);

} // namespace we
