#pragma once
#include <cstdint>
#include "game.hpp"

namespace we {

struct EspSettings {
    bool esp = true;
    bool teamCheck = true;
    bool box = true;
    bool hp = true;
    bool name = true;
    bool dist = true;
    float maxDist = 3000.0f;
    float thickness = 2.0f;
    float minBoxH = 12.0f;
    // v9 additions go after the v8 prefix (old-build neutralizer only reads +0..+15).
    bool silentAim = true;
    bool aimHead = true;
    uint8_t padAim[2] = {0, 0};
    float aimFov = 12.0f;
};

struct EspStats {
    int localTeam = -1;
    int brains = 0;
    int enemies = 0;
    int drawn = 0;
    int mode = -1;
    uintptr_t battle = 0;
    uintptr_t camera = 0;
    bool inGame = false;
    bool selfValid = false;
    float selfDist = -1.0f;
    int fNoBody = 0, fHp = 0, fDown = 0, fMode = 0, fSkelDead = 0, fBone = 0, fPos = 0;
    int aimCands = 0;        // enemies in the silent-aim snapshot
    float aimBestDeg = 180.0f; // smallest angle to the camera forward (debug)
    // v10 camera/scope diagnostics (defaults matter: no camera yet).
    float camFov = -1.0f;
    float proj0 = 0.0f, proj5 = 0.0f;
    float ads = 0.0f;
    uintptr_t scopeCur = 0, scopeCam = 0;
    float scopeFov = -1.0f, scopeZoom = 1.0f;
    int scopeLive = -1;
};

extern EspSettings g_esp;
extern EspStats g_stats;

void RenderEsp(int screenW, int screenH);

// v9 silent aim: the render thread publishes a small POD snapshot of enemy aim points
// each frame; the WEBrain.Shoot detour (game thread) reads it via SRWLOCK.
struct AimTarget {
    uintptr_t brain = 0;
    Vec3 point{0, 0, 0};
    float dist = 0.0f;
};

void ClearAimCache();
bool PickAimTarget(uintptr_t self, const Vec3& origAim, Vec3& outPoint, uintptr_t& outBrain, float& outAngle);

extern volatile long g_aimShots;
extern volatile long g_aimRedirects;
extern volatile long g_shootAll;
extern volatile long g_shootSelf;

} // namespace we
