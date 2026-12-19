#include "esp.hpp"
#include "game.hpp"
#include "log.hpp"

#include <imgui.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace we {

EspSettings g_esp;
EspStats g_stats;
volatile long g_aimShots = 0;
volatile long g_aimRedirects = 0;
volatile long g_shootAll = 0;
volatile long g_shootSelf = 0;

namespace {

inline bool Finite(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct AimCache {
    uintptr_t possessed = 0;
    uintptr_t battle = 0;
    Vec3 camPos{0, 0, 0};
    Vec3 camFwd{0, 0, 1};
    int count = 0;
    AimTarget targets[32];
};

SRWLOCK g_aimLock = SRWLOCK_INIT;
AimCache g_aimShared;

struct Item {
    const Entity* e = nullptr;
    bool ally = false;
    float dist = 0.0f;
    float hp = 0.0f;
    ImVec2 p0{}, p1{};   // final box corners (top-left, bottom-right)
    float h = 0.0f;      // real projected height before min-size expansion
    float w = 0.0f;      // final box width
    char distBuf[16]{};
    ImVec2 namePos{}, distPos{};
    bool hasName = false, hasDist = false;
};

// Labels of different targets are pushed apart vertically instead of piling up.
// Returns false when every candidate slot is occupied (no label is drawn then,
// instead of leaving an orphan label pinned at (0,0)).
bool PlaceLabel(ImVec2 ts, float cx, float baseY, float screenW, float screenH,
                std::vector<ImVec4>& placed, ImVec2& outPos) {
    outPos = ImVec2(0, 0);
    static const float eff[5] = {0.0f, 1.0f, -1.0f, 2.0f, -2.0f};
    const float step = ts.y + 2.0f;
    for (int k = 0; k < 5; ++k) {
        float y = baseY + eff[k] * step;
        if (y < 0.0f) y = 0.0f;
        if (y + ts.y > screenH) y = screenH - ts.y;
        float x = cx - ts.x * 0.5f;
        if (x < 0.0f) x = 0.0f;
        if (x + ts.x > screenW) x = screenW - ts.x;
        const ImVec4 r(x - 2.0f, y - 1.0f, x + ts.x + 2.0f, y + ts.y + 1.0f);
        bool hit = false;
        for (const auto& q : placed) {
            if (r.x < q.z && r.z > q.x && r.y < q.w && r.w > q.y) { hit = true; break; }
        }
        if (hit) continue;
        placed.push_back(r);
        outPos = ImVec2(x, y);
        return true;
    }
    return false;
}

} // namespace

void ClearAimCache() {
    AcquireSRWLockExclusive(&g_aimLock);
    g_aimShared.count = 0;
    g_aimShared.possessed = 0;
    ReleaseSRWLockExclusive(&g_aimLock);
}

bool PickAimTarget(uintptr_t self, const Vec3& origAim, Vec3& outPoint, uintptr_t& outBrain, float& outAngle) {
    AimCache c;
    AcquireSRWLockShared(&g_aimLock);
    c = g_aimShared;
    ReleaseSRWLockShared(&g_aimLock);
    if (!c.possessed || c.possessed != self || c.count <= 0 || c.count > 32) return false;

    float fov = g_esp.aimFov;
    if (!(fov >= 0.5f)) fov = 0.5f;
    if (fov > 50.0f) fov = 50.0f; // hard cap: WEBrain.Shoot aborts above 60 deg from the gun axis

    // Direction from the camera to where the player is actually aiming.
    Vec3 dir{origAim.x - c.camPos.x, origAim.y - c.camPos.y, origAim.z - c.camPos.z};
    float dl = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (!(dl > 0.25f) || !std::isfinite(dl)) {
        dir = c.camFwd;
        dl = 1.0f;
    }
    dir.x /= dl;
    dir.y /= dl;
    dir.z /= dl;

    int bestIdx = -1;
    float bestAng = fov;
    for (int i = 0; i < c.count; ++i) {
        const AimTarget& t = c.targets[i];
        if (!t.brain || t.brain == self) continue;
        const float dx = t.point.x - c.camPos.x;
        const float dy = t.point.y - c.camPos.y;
        const float dz = t.point.z - c.camPos.z;
        const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(len > 0.1f) || !std::isfinite(len)) continue;
        float dot = (dx * dir.x + dy * dir.y + dz * dir.z) / len;
        dot = std::max(-1.0f, std::min(1.0f, dot));
        const float ang = std::acos(dot) * 57.2957795f;
        if (ang > fov) continue;
        if (bestIdx >= 0 && ang >= bestAng) continue;
        if (!BrainAlive(t.brain)) continue;
        bestAng = ang;
        bestIdx = i;
    }
    if (bestIdx < 0) return false;
    outPoint = c.targets[bestIdx].point;
    outBrain = c.targets[bestIdx].brain;
    outAngle = bestAng;
    return true;
}

void UpdateAimCache(const WorldSnapshot& snap, const float view[16], const Vec3& camPos) {
    AimCache c;
    c.possessed = snap.possessed;
    c.battle = snap.battle;
    c.camPos = camPos;
    float fx = -view[2], fy = -view[6], fz = -view[10];
    const float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fl > 1e-6f) { fx /= fl; fy /= fl; fz /= fl; } else { fx = 0.0f; fy = 0.0f; fz = 1.0f; }
    c.camFwd = Vec3{fx, fy, fz};

    int n = 0;
    float bestDeg = 180.0f;
    if (snap.possessed && snap.localTeam >= 0) {
        for (const auto& e : snap.entities) {
            if (!e.brain || e.team == snap.localTeam) continue;
            Vec3 pt{};
            bool ok = false;
            if (g_esp.aimHead && Finite(e.headRaw)) { pt = e.headRaw; ok = true; }
            if (!ok && e.hasChest && Finite(e.chest)) { pt = e.chest; ok = true; }
            if (!ok && Finite(e.head)) { pt = e.head; ok = true; }
            if (!ok) continue;
            const float dx = pt.x - camPos.x, dy = pt.y - camPos.y, dz = pt.z - camPos.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (!(dist > 0.1f) || dist > g_esp.maxDist) continue;
            const float dot = (dx * fx + dy * fy + dz * fz) / dist;
            const float ang = std::acos(std::max(-1.0f, std::min(1.0f, dot))) * 57.2957795f;
            if (ang < bestDeg) bestDeg = ang;
            if (n < 64) {
                c.targets[n].brain = e.brain;
                c.targets[n].point = pt;
                c.targets[n].dist = dist;
                ++n;
            }
        }
    }
    if (n > 32) {
        std::sort(c.targets, c.targets + n, [](const AimTarget& a, const AimTarget& b) { return a.dist < b.dist; });
        n = 32;
    }
    c.count = n;
    AcquireSRWLockExclusive(&g_aimLock);
    g_aimShared = c;
    ReleaseSRWLockExclusive(&g_aimLock);
    g_stats.aimCands = n;
    g_stats.aimBestDeg = n ? bestDeg : 180.0f;
}

void RenderEsp(int screenW, int screenH) {
    WorldSnapshot snap = Snapshot();

    g_stats.localTeam = snap.localTeam;
    g_stats.brains = snap.totalBrains;
    g_stats.enemies = 0;
    g_stats.drawn = 0;
    g_stats.mode = snap.mode;
    g_stats.ads = snap.ads;
    g_stats.battle = snap.battle;
    g_stats.camera = snap.camera;
    g_stats.inGame = snap.inGame;
    g_stats.selfValid = snap.selfValid;
    g_stats.fNoBody = snap.fNoBody;
    g_stats.fHp = snap.fHp;
    g_stats.fDown = snap.fDown;
    g_stats.fMode = snap.fMode;
    g_stats.fSkelDead = snap.fSkelDead;
    g_stats.fBone = snap.fBone;
    g_stats.fPos = snap.fPos;
    g_stats.selfDist = -1.0f;
    if (snap.selfValid) {
        float dx = snap.selfPelvis.x - snap.eyes.x;
        float dy = snap.selfPelvis.y - snap.eyes.y;
        float dz = snap.selfPelvis.z - snap.eyes.z;
        g_stats.selfDist = std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    static int selfLogs = 0;
    if (snap.selfValid && selfLogs < 2) {
        ++selfLogs;
        Log("self: eyes=(%.2f,%.2f,%.2f) pelvis=(%.2f,%.2f,%.2f) delta=%.2f",
            snap.eyes.x, snap.eyes.y, snap.eyes.z,
            snap.selfPelvis.x, snap.selfPelvis.y, snap.selfPelvis.z, g_stats.selfDist);
    }

    if (!snap.inGame || !snap.camera) {
        ClearAimCache();
        g_stats.aimCands = 0;
        g_stats.aimBestDeg = 180.0f;
        g_stats.camFov = -1.0f;
        g_stats.proj0 = g_stats.proj5 = 0.0f;
        g_stats.scopeCur = g_stats.scopeCam = 0;
        g_stats.scopeFov = -1.0f;
        g_stats.scopeZoom = 1.0f;
        g_stats.scopeLive = -1;
        return;
    }

    float view[16]{}, proj[16]{};
    if (!GetCamViewMatrix(snap.camera, view) || !GetCamProjMatrix(snap.camera, proj)) {
        ClearAimCache();
        g_stats.aimCands = 0;
        g_stats.aimBestDeg = 180.0f;
        return;
    }
    const Vec3 camPos = CamPosFromView(view);
    UpdateAimCache(snap, view, camPos);

    const float sw = (float)screenW, sh = (float)screenH;
    const float minH = g_esp.minBoxH < 0.0f ? 0.0f : g_esp.minBoxH;

    // v10/v11 diagnostics: what the main camera and the scope singletons are doing.
    const ScopeProbe sp = ProbeScope();
    {
        const float fov = GetCamFov(snap.camera);
        g_stats.camFov = fov;
        g_stats.proj0 = proj[0];
        g_stats.proj5 = proj[5];
        g_stats.scopeCur = sp.current;
        g_stats.scopeCam = sp.cam;
        g_stats.scopeFov = sp.fov;
        g_stats.scopeZoom = sp.zoom;
        g_stats.scopeLive = (int)sp.live;

        auto q = [](float v, float scale) {
            return (int)(v * scale + (v >= 0.0f ? 0.5f : -0.5f));
        };
        static uintptr_t pCam = 0, pScope = 0, pScam = 0;
        static int pFov = -1, pProj0 = 0, pProj5 = 0, pAds = -1, pScFov = -1, pZoom = -1, pLive = -1;
        const int qFov = q(fov, 10.0f);
        const int qP0 = q(proj[0], 10000.0f);
        const int qP5 = q(proj[5], 10000.0f);
        const int qAds = q(snap.ads, 20.0f);
        const int qScFov = sp.cam ? q(sp.fov, 10.0f) : -1;
        const int qZoom = q(sp.zoom, 20.0f);
        const bool changed = snap.camera != pCam || sp.current != pScope || sp.cam != pScam ||
                             (int)sp.live != pLive || qFov != pFov || qP0 != pProj0 || qP5 != pProj5 ||
                             qAds != pAds || qScFov != pScFov || qZoom != pZoom;
        if (changed) {
            pCam = snap.camera; pScope = sp.current; pScam = sp.cam; pLive = (int)sp.live;
            pFov = qFov; pProj0 = qP0; pProj5 = qP5; pAds = qAds; pScFov = qScFov; pZoom = qZoom;
            Log("cam: cam=%p fov=%.2f proj0=%.4f proj5=%.4f ads=%.3f | scope cur=%p live=%d cam=%p fov=%.2f zoom=%.2f inst=%p",
                (void*)snap.camera, fov, proj[0], proj[5], snap.ads,
                (void*)sp.current, (int)sp.live, (void*)sp.cam, sp.fov, sp.zoom, (void*)sp.inst);
        }
    }

    if (!g_esp.esp) return;

    // v11: scope lens. A live WEScope renders the scope camera into an RT that is shown on
    // the "WE scope lens" quad (Unity builtin Quad, WEScope sits on its GameObject). A target
    // seen through the optic must be projected with the scope camera, its scope-NDC mapped
    // onto the quad UV (0..1) -> local space (-0.5..0.5) -> world through the quad's
    // localToWorldMatrix, and then projected by the main camera to the screen pixel where
    // the lens quad actually shows that RT texel.
    bool lensOk = false;
    ImVec2 lensMin{}, lensMax{};
    float scView[16]{}, scProj[16]{};
    if (sp.current && sp.live && sp.cam && sp.rend && sp.lensOk) {
        if (GetCamViewMatrix(sp.cam, scView) && GetCamProjMatrix(sp.cam, scProj)) {
            lensOk = true;
            ImVec2 q[4];
            for (int i = 0; i < 4; ++i) {
                const Vec3 local{(i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, 0.0f};
                const Vec3 wp = MulPoint(sp.lensL2W, local);
                Vec3 s{};
                if (!ProjectWithMatrices(view, proj, wp, sw, sh, s) || s.z <= 0.05f) { lensOk = false; break; }
                q[i] = ImVec2(s.x, s.y);
            }
            if (lensOk) {
                lensMin = lensMax = q[0];
                for (int i = 1; i < 4; ++i) {
                    lensMin.x = std::min(lensMin.x, q[i].x);
                    lensMin.y = std::min(lensMin.y, q[i].y);
                    lensMax.x = std::max(lensMax.x, q[i].x);
                    lensMax.y = std::max(lensMax.y, q[i].y);
                }
                static uintptr_t pCur = 0;
                static int pW = -1, pH = -1, pCx = -1, pCy = -1;
                const int lw = (int)(lensMax.x - lensMin.x + 0.5f);
                const int lh = (int)(lensMax.y - lensMin.y + 0.5f);
                const int lcx = (int)((lensMin.x + lensMax.x) * 0.5f);
                const int lcy = (int)((lensMin.y + lensMax.y) * 0.5f);
                if (sp.current != pCur || std::abs(lw - pW) >= 4 || std::abs(lh - pH) >= 4 ||
                    std::abs(lcx - pCx) >= 8 || std::abs(lcy - pCy) >= 8) {
                    pCur = sp.current; pW = lw; pH = lh; pCx = lcx; pCy = lcy;
                    Log("lens: cur=%p q=(%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f) bbox=(%.1f,%.1f)-(%.1f,%.1f) %dx%d "
                        "scfov=%.2f radius=%.2f eye=%.2f zoom=%.2f thermal=%d pos=(%.2f,%.2f,%.2f)",
                        (void*)sp.current, q[0].x, q[0].y, q[1].x, q[1].y, q[2].x, q[2].y, q[3].x, q[3].y,
                        lensMin.x, lensMin.y, lensMax.x, lensMax.y, lw, lh, sp.fov, sp.radius, sp.eyeRelief,
                        sp.zoomProp, (int)sp.thermal, sp.lensL2W[12], sp.lensL2W[13], sp.lensL2W[14]);
                }
            }
        }
    }
    // Scope-camera projection to screen pixels through the lens quad (z = scope depth).
    auto projLens = [&](const Vec3& world, Vec3& out) -> bool {
        Vec3 n{};
        if (!ProjectNdc(scView, scProj, world, n) || n.z <= 0.05f) return false;
        const Vec3 local{n.x * 0.5f, n.y * 0.5f, 0.0f};
        const Vec3 wp = MulPoint(sp.lensL2W, local);
        Vec3 s{};
        if (!ProjectWithMatrices(view, proj, wp, sw, sh, s) || s.z <= 0.05f) return false;
        if (!std::isfinite(s.x) || !std::isfinite(s.y)) return false;
        out = Vec3{s.x, s.y, n.z};
        return true;
    };

    static int frame = 0;
    ++frame;
    static int diagBudget = 0;
    static bool burstLogged = false;
    if ((frame % 300) == 1) { diagBudget = 8; burstLogged = false; }
    const bool wantDiag = diagBudget > 0;

    std::vector<Item> items;
    std::vector<Item> scopeItems;
    items.reserve(snap.entities.size());
    scopeItems.reserve(8);

    for (const auto& e : snap.entities) {
        const bool ally = snap.localTeam >= 0 && e.team == snap.localTeam;

        auto diag = [&](const char* why, const Vec3& hs, const Vec3& fs) {
            if (!wantDiag) return;
            --diagBudget;
            Log("diag[%s]: brain=%p name=%s t=%d pc=%d dist=%.1f hp=%.0f "
                "headW=(%.2f,%.2f,%.2f) footW=(%.2f,%.2f,%.2f) headS=(%.2f,%.2f,d=%.1f) footS=(%.2f,%.2f,d=%.1f)",
                why, (void*)e.brain, e.name.c_str(), e.team, (int)e.playerControlled, e.dist, e.hp,
                e.head.x, e.head.y, e.head.z, e.foot.x, e.foot.y, e.foot.z,
                hs.x, hs.y, hs.z, fs.x, fs.y, fs.z);
        };

        Vec3 hs{}, fs{};
        const bool projOk = ProjectWithMatrices(view, proj, e.head, sw, sh, hs) &&
                            ProjectWithMatrices(view, proj, e.foot, sw, sh, fs) &&
                            hs.z > 0.05f && fs.z > 0.05f;

        if (g_esp.teamCheck && ally) { diag("ally", hs, fs); continue; }
        if (!projOk) { diag("behind", hs, fs); continue; }
        const float dx = e.head.x - camPos.x;
        const float dy = e.head.y - camPos.y;
        const float dz = e.head.z - camPos.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist > g_esp.maxDist) { diag("far", hs, fs); continue; }
        ++g_stats.enemies;

        // v11: targets inside the live scope lens are drawn from the scope camera.
        bool inLens = false;
        if (lensOk) {
            Vec3 nh{}, nf{};
            if (ProjectNdc(scView, scProj, e.head, nh) && ProjectNdc(scView, scProj, e.foot, nf) &&
                nh.z > 0.05f && nf.z > 0.05f) {
                const float uc = (nh.x + nf.x) * 0.25f + 0.5f;
                const float vc = (nh.y + nf.y) * 0.25f + 0.5f;
                const float rr = std::sqrt((uc - 0.5f) * (uc - 0.5f) + (vc - 0.5f) * (vc - 0.5f));
                if (rr <= 0.47f) {
                    Vec3 lh{}, lf{};
                    if (projLens(e.head, lh) && projLens(e.foot, lf)) {
                        hs = lh;
                        fs = lf;
                        inLens = true;
                        if (wantDiag) {
                            --diagBudget;
                            Log("scope[draw]: brain=%p name=%s t=%d dist=%.1f uv=(%.3f,%.3f) r=%.3f "
                                "ndcH=(%.3f,%.3f,%.1f) ndcF=(%.3f,%.3f,%.1f) scrH=(%.1f,%.1f) scrF=(%.1f,%.1f)",
                                (void*)e.brain, e.name.c_str(), e.team, dist, uc, vc, rr,
                                nh.x, nh.y, nh.z, nf.x, nf.y, nf.z, hs.x, hs.y, fs.x, fs.y);
                        }
                    }
                }
            }
        }

        float top = std::min(hs.y, fs.y);
        float bot = std::max(hs.y, fs.y);
        float h = bot - top;
        if (!(h > 0.05f) || !Finite(hs) || !Finite(fs)) { diag("flat", hs, fs); continue; }

        // Horizontal extent: head, feet and both shoulders.
        float xmin = std::min(hs.x, fs.x);
        float xmax = std::max(hs.x, fs.x);
        if (e.hasArms) {
            Vec3 as{};
            const auto armOk = [&](const Vec3& p) {
                return inLens ? projLens(p, as)
                              : (ProjectWithMatrices(view, proj, p, sw, sh, as) && as.z > 0.05f);
            };
            if (armOk(e.armA)) {
                xmin = std::min(xmin, as.x);
                xmax = std::max(xmax, as.x);
            }
            if (armOk(e.armB)) {
                xmin = std::min(xmin, as.x);
                xmax = std::max(xmax, as.x);
            }
        }
        float cx = (xmin + xmax) * 0.5f;
        float w = (xmax - xmin) * 1.05f + 3.0f;
        if (w < h * 0.35f) w = h * 0.42f;

        // Keep distant targets readable: never smaller than the configured minimum box.
        if (h < minH) {
            const float mid = (top + bot) * 0.5f;
            top = mid - minH * 0.5f;
            bot = mid + minH * 0.5f;
        }
        const float minW = std::max(6.0f, minH * 0.62f);
        if (w < minW) w = minW;
        if (w > 500.0f) w = 500.0f;

        if (cx + w * 0.5f < 0.0f || cx - w * 0.5f > sw) { diag("offx", hs, fs); continue; }
        if (bot < 0.0f || top > sh) { diag("offy", hs, fs); continue; }

        // v12: while the scope lens is live, main-camera boxes must not paint over
        // the optic (targets outside the scope FOV still project near screen center).
        if (lensOk && !inLens) {
            const float bx0 = cx - w * 0.5f, bx1 = cx + w * 0.5f;
            if (bx0 < lensMax.x && bx1 > lensMin.x && top < lensMax.y && bot > lensMin.y) {
                diag("lens", hs, fs);
                continue;
            }
        }

        Item it;
        it.e = &e;
        it.ally = ally;
        it.dist = dist;
        it.hp = e.hp;
        it.h = h;
        it.w = w;
        it.p0 = ImVec2(cx - w * 0.5f, top);
        it.p1 = ImVec2(cx + w * 0.5f, bot);
        std::snprintf(it.distBuf, sizeof it.distBuf, "%dm", (int)(dist + 0.5f));

        static int drawLogs = 0;
        if (drawLogs < 24) {
            ++drawLogs;
            Log("draw: brain=%p name=%s t=%d dist=%.1f hp=%.0f h=%.1f w=%.1f arms=%d box=(%.1f,%.1f)-(%.1f,%.1f)",
                (void*)e.brain, e.name.c_str(), e.team, dist, e.hp, h, w, (int)e.hasArms,
                it.p0.x, it.p0.y, it.p1.x, it.p1.y);
        }
        if (inLens) scopeItems.push_back(it); else items.push_back(it);
    }

    if (items.empty() && scopeItems.empty()) return;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    auto drawList = [&](std::vector<Item>& list) {
        // Painter order: far first so closer boxes/labels are on top.
        std::sort(list.begin(), list.end(), [](const Item& a, const Item& b) { return a.dist > b.dist; });

        // Label placement goes near -> far (closer labels win the clean spot).
        {
            std::vector<ImVec4> placed;
            placed.reserve(list.size() * 2);
            for (auto it = list.rbegin(); it != list.rend(); ++it) {
                if (g_esp.dist && it->dist) {
                    const ImVec2 ts = ImGui::CalcTextSize(it->distBuf);
                    it->hasDist = PlaceLabel(ts, (it->p0.x + it->p1.x) * 0.5f, it->p1.y + 2.0f, sw, sh, placed, it->distPos);
                }
                if (g_esp.name && it->e) {
                    const char* nm = it->e->name.c_str();
                    const ImVec2 ts = ImGui::CalcTextSize(nm);
                    it->hasName = PlaceLabel(ts, (it->p0.x + it->p1.x) * 0.5f, it->p0.y - ts.y - 2.0f, sw, sh, placed, it->namePos);
                }
            }
        }

        for (const auto& it : list) {
            const ImU32 col = it.ally ? IM_COL32(90, 230, 130, 255) : IM_COL32(255, 70, 70, 255);
            const ImVec2 p0 = it.p0, p1 = it.p1;
            const float thick = g_esp.thickness;

            if (g_esp.box) {
                // Black outline for contrast on any background + colored box.
                dl->AddRect(ImVec2(p0.x - 1.0f, p0.y - 1.0f), ImVec2(p1.x + 1.0f, p1.y + 1.0f),
                            IM_COL32(0, 0, 0, 220), 0.0f, thick + 2.0f, 0);
                dl->AddRect(p0, p1, col, 0.0f, thick, 0);

                // Corner brackets make boxes readable even at minimum size.
                const float bh = p1.y - p0.y;
                const float bw = p1.x - p0.x;
                const float cl = std::min(std::max(std::min(bw, bh) * 0.28f, 3.0f), 14.0f);
                if (bh >= 10.0f && bw >= 6.0f) {
                    const float t = thick + 1.0f;
                    dl->AddLine(p0, ImVec2(p0.x + cl, p0.y), col, t);
                    dl->AddLine(p0, ImVec2(p0.x, p0.y + cl), col, t);
                    dl->AddLine(ImVec2(p1.x, p0.y), ImVec2(p1.x - cl, p0.y), col, t);
                    dl->AddLine(ImVec2(p1.x, p0.y), ImVec2(p1.x, p0.y + cl), col, t);
                    dl->AddLine(ImVec2(p0.x, p1.y), ImVec2(p0.x + cl, p1.y), col, t);
                    dl->AddLine(ImVec2(p0.x, p1.y), ImVec2(p0.x, p1.y - cl), col, t);
                    dl->AddLine(p1, ImVec2(p1.x - cl, p1.y), col, t);
                    dl->AddLine(p1, ImVec2(p1.x, p1.y - cl), col, t);
                }
            }

            if (g_esp.hp) {
                float frac = it.hp / 100.0f;
                if (frac > 1.0f) frac = 1.0f;
                if (frac < 0.0f) frac = 0.0f;
                const float bw = 4.0f;
                const float x0 = p0.x - 9.0f;
                dl->AddRectFilled(ImVec2(x0 - 1.0f, p0.y - 1.0f), ImVec2(x0 + bw + 1.0f, p1.y + 1.0f),
                                  IM_COL32(0, 0, 0, 210));
                const float bh = p1.y - p0.y;
                const float hh = bh * frac;
                const ImU32 hpc = frac > 0.5f ? IM_COL32(80, 255, 80, 255)
                                 : (frac > 0.25f ? IM_COL32(255, 220, 60, 255) : IM_COL32(255, 60, 60, 255));
                dl->AddRectFilled(ImVec2(x0, p1.y - hh), ImVec2(x0 + bw, p1.y), hpc);
            }

            if (it.hasName && it.e) {
                const char* nm = it.e->name.c_str();
                dl->AddText(ImVec2(it.namePos.x + 1.0f, it.namePos.y + 1.0f), IM_COL32(0, 0, 0, 230), nm);
                dl->AddText(it.namePos, col, nm);
            }
            if (it.hasDist) {
                dl->AddText(ImVec2(it.distPos.x + 1.0f, it.distPos.y + 1.0f), IM_COL32(0, 0, 0, 230), it.distBuf);
                dl->AddText(it.distPos, IM_COL32(240, 240, 240, 255), it.distBuf);
            }

            ++g_stats.drawn;
        }
    };

    drawList(items);
    if (!scopeItems.empty()) {
        // The shader masks the lens down to the circle inscribed in the quad; clipping to
        // the quad's screen bbox keeps in-scope boxes from spilling onto the rifle.
        dl->PushClipRect(ImVec2(lensMin.x, lensMin.y), ImVec2(lensMax.x, lensMax.y), true);
        drawList(scopeItems);
        dl->PopClipRect();
    }
}

} // namespace we
