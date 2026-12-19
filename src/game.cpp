#include "game.hpp"
#include "log.hpp"

#include <windows.h>

#include <cmath>
#include <cstring>

namespace we {
namespace {

uintptr_t g_base = 0;

using GetPosFn = void (*)(Vec3* out, void* rbManaged);
using W2SFn = void (*)(Vec3* out, void* camManaged, const Vec3* worldPos);
using MatFn = void (*)(void* camManaged, float* out16);
using FovFn = float (*)(void* camManaged);
using GetTransformFn = void* (*)(void* component);
using L2WFn = void (*)(void* transform, float* out16);
GetPosFn g_getPos = nullptr;
W2SFn g_w2s = nullptr;
MatFn g_viewMat = nullptr;
MatFn g_projMat = nullptr;
FovFn g_fov = nullptr;
GetTransformFn g_getTransform = nullptr;
L2WFn g_l2w = nullptr;

// Script metadata slots (RVA from GameAssembly.dll base, Il2CppDumper script.json).
constexpr uintptr_t RVA_WEBATTLE_TI = 0x1e230a0;
constexpr uintptr_t RVA_WEBRAIN_TI  = 0x1e23a78;
constexpr uintptr_t RVA_WENET_TI    = 0x1e27c88;
constexpr uintptr_t RVA_WESCOPE_TI  = 0x1e292f8;
constexpr uintptr_t RVA_WEBUILTINSCOPE_TI = 0x1e23d48;

// Compiled IL2CPP wrappers (thin icall thunks, no managed/GC code):
//   Rigidbody.get_position()             -> get_position_Injected
//   Camera.WorldToScreenPoint(Vector3)   -> WorldToScreenPoint_Injected (eye = 2, as compiled default)
//   Camera.get_worldToCameraMatrix/_Injected -> native icall (out matrix)
//   Camera.get_projectionMatrix/_Injected    -> native icall (out matrix)
//   Camera.get_fieldOfView()                 -> native icall
constexpr uintptr_t RVA_RB_GET_POS     = 0x15E1290;
constexpr uintptr_t RVA_CAM_W2S        = 0x154AC80;
constexpr uintptr_t RVA_CAM_VIEW_MAT   = 0x154B670;
constexpr uintptr_t RVA_CAM_PROJ_MAT   = 0x154B460;
constexpr uintptr_t RVA_CAM_FOV        = 0x154B250;
// v11: the scope lens quad transform. Component.get_transform is a thin wrapper
// around the native icall; Transform.get_localToWorldMatrix_Injected writes 16 floats.
constexpr uintptr_t RVA_COMP_GET_TRANSFORM = 0x156EA10;
constexpr uintptr_t RVA_TRANSFORM_L2W      = 0x1599500;

// Il2CppClass / object layout.
constexpr uintptr_t OFF_KLASS_NAME   = 0x10;
constexpr uintptr_t OFF_KLASS_STATIC = 0xB8;

// Il2Cpp List<T> / T[] / string.
constexpr uintptr_t OFF_LIST_ITEMS  = 0x10;
constexpr uintptr_t OFF_LIST_SIZE   = 0x18;
constexpr uintptr_t OFF_ARRAY_LEN   = 0x18;
constexpr uintptr_t OFF_ARRAY_ITEMS = 0x20;
constexpr uintptr_t OFF_STR_LEN     = 0x10;
constexpr uintptr_t OFF_STR_CHARS   = 0x14;

// WEBattle static + instance fields.
constexpr uintptr_t OFF_BATTLE_INSTANCE_SF = 0x10;
constexpr uintptr_t OFF_BATTLE_MODE        = 0x90;
constexpr uintptr_t OFF_BATTLE_POSSESSED   = 0x98;
constexpr uintptr_t OFF_BATTLE_VIEW        = 0xA8;
constexpr uintptr_t OFF_BATTLE_ADS         = 0xBC;
constexpr uintptr_t OFF_BATTLE_EYES        = 0xE4;

// WEBrain.
constexpr uintptr_t OFF_BRAIN_ALL_SF = 0x8;
constexpr uintptr_t OFF_BRAIN_TEAM   = 0x88;
constexpr uintptr_t OFF_BRAIN_PC     = 0x114;
constexpr uintptr_t OFF_BRAIN_BODY   = 0x1F0;
constexpr uintptr_t OFF_BRAIN_MODE   = 0x3A4;

// WENet + WEPlayer.
constexpr uintptr_t OFF_NET_PLAYERS_SF  = 0xC0;
constexpr uintptr_t OFF_NET_MYID_SF     = 0xC8;
constexpr uintptr_t OFF_PLAYER_ID       = 0x10;
constexpr uintptr_t OFF_PLAYER_NAME     = 0x18;
constexpr uintptr_t OFF_PLAYER_TEAM     = 0x20;
constexpr uintptr_t OFF_PLAYER_SOLDIER  = 0x90;

// WESoldierBody / WESkeleton / WEBone.
constexpr uintptr_t OFF_BODY_SKEL   = 0x20;
constexpr uintptr_t OFF_BODY_HP     = 0x28;
constexpr uintptr_t OFF_BODY_DOWNED = 0x40C;
constexpr uintptr_t OFF_SKEL_PELVIS = 0x28;
constexpr uintptr_t OFF_SKEL_CHEST  = 0x30;
constexpr uintptr_t OFF_SKEL_HEAD   = 0x38;
constexpr uintptr_t OFF_SKEL_UPPERARMS = 0x48;
constexpr uintptr_t OFF_SKEL_FEET   = 0x70;
constexpr uintptr_t OFF_SKEL_DEAD   = 0x7C;
constexpr uintptr_t OFF_BONE_RB     = 0x28;

constexpr int MODE_DEAD = 5; // WEBrain.Mode

template <class T>
inline T rd(uintptr_t a) {
    T v{};
    std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof(T));
    return v;
}

// Before il2cpp_init patches the metadata-usage slots, GameAssembly .data holds
// encoded tokens like 0x20006b95 instead of Il2CppClass* pointers. Dereferencing
// one of those crashes the game, so wait until every slot we use points into
// committed readable memory.
bool ReadableRange(uintptr_t addr, size_t len) {
    if (addr < 0x10000 || len == 0 || addr + len < addr) return false;
    uintptr_t cur = addr;
    const uintptr_t end = addr + len;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == 0) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) return false;
        const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        if (mbi.RegionSize == 0 || regionBase + mbi.RegionSize <= cur) return false;
        cur = regionBase + mbi.RegionSize;
    }
    return true;
}

bool MetadataSlotReady(uintptr_t base, uintptr_t slotRva) {
    const uintptr_t slot = base + slotRva;
    if (!ReadableRange(slot, sizeof(uintptr_t))) return false;
    const uintptr_t klass = rd<uintptr_t>(slot);
    if (klass < 0x10000 || (klass & 7) != 0) return false;
    if (!ReadableRange(klass + 0x10, 0x10)) return false;
    const uintptr_t namePtr = rd<uintptr_t>(klass + OFF_KLASS_NAME);
    const uintptr_t nsPtr = rd<uintptr_t>(klass + 0x18);
    if (namePtr && !ReadableRange(namePtr, 1)) return false;
    if (nsPtr && !ReadableRange(nsPtr, 1)) return false;
    return true;
}

// Only the core gameplay classes are needed to install hooks and start the
// overlay. WEScope / WEBuiltinScope metadata-usage slots stay encoded tokens
// (0x20006ef1 / 0x20006c11) until the game's scope code runs for the first time,
// so they must never gate startup and must be validated on each StaticFields read.
bool MetadataCoreReady(uintptr_t base) {
    return MetadataSlotReady(base, RVA_WEBATTLE_TI) &&
           MetadataSlotReady(base, RVA_WEBRAIN_TI) &&
           MetadataSlotReady(base, RVA_WENET_TI);
}

inline uintptr_t StaticFields(uintptr_t slotRva) {
    if (!g_base) return 0;
    if (!MetadataSlotReady(g_base, slotRva)) return 0;
    uintptr_t klass = rd<uintptr_t>(g_base + slotRva);
    if (!klass) return 0;
    return rd<uintptr_t>(klass + OFF_KLASS_STATIC);
}

inline bool Plausible(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           std::fabs(v.x) < 20000.0f && std::fabs(v.y) < 5000.0f && std::fabs(v.z) < 20000.0f &&
           (v.x != 0.0f || v.y != 0.0f || v.z != 0.0f);
}

std::string ReadIl2CppString(uintptr_t str, int maxLen = 48) {
    if (!str) return {};
    int len = rd<int>(str + OFF_STR_LEN);
    if (len <= 0 || len > maxLen) return {};
    std::wstring w((size_t)len, L'\0');
    std::memcpy(w.data(), reinterpret_cast<const void*>(str + OFF_STR_CHARS), (size_t)len * 2);
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), len, out.data(), n, nullptr, nullptr);
    for (char& c : out) {
        unsigned char u = (unsigned char)c;
        if (u < 0x20) c = '?';
    }
    return out;
}

Vec3 BonePos(uintptr_t bone) {
    if (!bone) return Vec3{0, 0, 0};
    uintptr_t rb = rd<uintptr_t>(bone + OFF_BONE_RB);
    if (!rb) return Vec3{0, 0, 0};
    Vec3 v{0, 0, 0};
    g_getPos(&v, reinterpret_cast<void*>(rb));
    return v;
}

std::string ReadCStr(uintptr_t ptr, int maxLen = 96) {
    if (!ptr) return {};
    const char* p = reinterpret_cast<const char*>(ptr);
    std::string s;
    for (int i = 0; i < maxLen && p[i]; ++i) s.push_back(p[i]);
    return s;
}

void LogClass(uintptr_t slotRva, const char* label) {
    const uintptr_t slot = g_base + slotRva;
    if (!ReadableRange(slot, sizeof(uintptr_t))) return;
    uintptr_t klass = rd<uintptr_t>(slot);
    std::string name, ns;
    if (klass && ReadableRange(klass + 0x10, 0x10)) {
        const uintptr_t namePtr = rd<uintptr_t>(klass + OFF_KLASS_NAME);
        const uintptr_t nsPtr = rd<uintptr_t>(klass + 0x18);
        if (namePtr && ReadableRange(namePtr, 1)) name = ReadCStr(namePtr, 64);
        if (nsPtr && ReadableRange(nsPtr, 1)) ns = ReadCStr(nsPtr, 64);
    }
    Log("cls %s: klass=%p ns=%s name=%s", label, (void*)klass, ns.c_str(), name.c_str());
}

} // namespace

bool InitGame() {
    HMODULE ga = GetModuleHandleA("GameAssembly.dll");
    if (!ga) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(ga);
    if (!MetadataCoreReady(base)) {
        static uintptr_t waitLoggedFor = 0;
        if (waitLoggedFor != base) {
            Log("game: GameAssembly=%p loaded, waiting for IL2CPP metadata... (battle=%d brain=%d net=%d scope=%d/%d)",
                (void*)base,
                (int)MetadataSlotReady(base, RVA_WEBATTLE_TI),
                (int)MetadataSlotReady(base, RVA_WEBRAIN_TI),
                (int)MetadataSlotReady(base, RVA_WENET_TI),
                (int)MetadataSlotReady(base, RVA_WESCOPE_TI),
                (int)MetadataSlotReady(base, RVA_WEBUILTINSCOPE_TI));
            waitLoggedFor = base;
        }
        return false;
    }
    g_base = base;
    g_getPos = reinterpret_cast<GetPosFn>(g_base + RVA_RB_GET_POS);
    g_w2s = reinterpret_cast<W2SFn>(g_base + RVA_CAM_W2S);
    g_viewMat = reinterpret_cast<MatFn>(g_base + RVA_CAM_VIEW_MAT);
    g_projMat = reinterpret_cast<MatFn>(g_base + RVA_CAM_PROJ_MAT);
    g_fov = reinterpret_cast<FovFn>(g_base + RVA_CAM_FOV);
    g_getTransform = reinterpret_cast<GetTransformFn>(g_base + RVA_COMP_GET_TRANSFORM);
    g_l2w = reinterpret_cast<L2WFn>(g_base + RVA_TRANSFORM_L2W);
    Log("game: GameAssembly=%p getPos=%p w2s=%p viewMat=%p projMat=%p fov=%p getTransform=%p trL2W=%p",
        (void*)g_base, (void*)g_getPos, (void*)g_w2s, (void*)g_viewMat, (void*)g_projMat, (void*)g_fov,
        (void*)g_getTransform, (void*)g_l2w);
    LogClass(RVA_WEBATTLE_TI, "WEBattle");
    LogClass(RVA_WEBRAIN_TI, "WEBrain");
    LogClass(RVA_WENET_TI, "WENet");
    return true;
}

bool GameReady() { return g_base != 0 && g_getPos && g_w2s; }

uintptr_t GameBase() { return g_base; }

uintptr_t CurrentPossessed() {
    if (!g_base) return 0;
    uintptr_t sf = StaticFields(RVA_WEBATTLE_TI);
    if (!sf) return 0;
    uintptr_t battle = rd<uintptr_t>(sf + OFF_BATTLE_INSTANCE_SF);
    if (!battle) return 0;
    return rd<uintptr_t>(battle + OFF_BATTLE_POSSESSED);
}

// Same liveness filters as Snapshot(), re-checked on the game thread right before firing.
bool BrainAlive(uintptr_t b) {
    if (!b) return false;
    uintptr_t body = rd<uintptr_t>(b + OFF_BRAIN_BODY);
    if (!body) return false;
    float hp = rd<float>(body + OFF_BODY_HP);
    if (!(hp > 0.0f) || hp > 1000.0f) return false;
    if (rd<uint8_t>(body + OFF_BODY_DOWNED) != 0) return false;
    if (rd<int>(b + OFF_BRAIN_MODE) == MODE_DEAD) return false;
    uintptr_t skel = rd<uintptr_t>(body + OFF_BODY_SKEL);
    if (!skel) return false;
    if (rd<uint8_t>(skel + OFF_SKEL_DEAD) != 0) return false;
    return true;
}

bool GetCamViewMatrix(uintptr_t camera, float out[16]) {
    if (!camera || !g_viewMat) return false;
    for (int i = 0; i < 16; ++i) out[i] = 0.0f;
    g_viewMat(reinterpret_cast<void*>(camera), out);
    return true;
}

bool GetCamProjMatrix(uintptr_t camera, float out[16]) {
    if (!camera || !g_projMat) return false;
    for (int i = 0; i < 16; ++i) out[i] = 0.0f;
    g_projMat(reinterpret_cast<void*>(camera), out);
    return true;
}

float GetCamFov(uintptr_t camera) {
    if (!camera || !g_fov) return 0.0f;
    return g_fov(reinterpret_cast<void*>(camera));
}

ScopeProbe ProbeScope() {
    ScopeProbe p;
    const uintptr_t ws = StaticFields(RVA_WESCOPE_TI);
    if (ws) {
        p.current = rd<uintptr_t>(ws + 0x8);
        if (p.current) {
            p.live = rd<uint8_t>(p.current + 0x88);
            p.cam = rd<uintptr_t>(p.current + 0x68);
            if (p.cam) p.fov = GetCamFov(p.cam);
            p.rend = rd<uintptr_t>(p.current + 0x90);
            p.image = rd<uintptr_t>(p.current + 0x70);
            p.radius = rd<float>(p.current + 0x40);
            p.eyeRelief = rd<float>(p.current + 0x44);
            p.zoomProp = rd<float>(p.current + 0x48);
            p.thermal = rd<uint8_t>(p.current + 0x4C);
            if (p.rend && g_getTransform && g_l2w) {
                void* tr = g_getTransform(reinterpret_cast<void*>(p.current));
                if (tr) {
                    g_l2w(tr, p.lensL2W);
                    p.lensOk = true;
                }
            }
        }
    }
    const uintptr_t bs = StaticFields(RVA_WEBUILTINSCOPE_TI);
    if (bs) {
        p.zoom = rd<float>(bs + 0x0);
        p.inst = rd<uintptr_t>(bs + 0x8);
    }
    return p;
}

Vec3 CamPosFromView(const float v[16]) {
    const float t0 = v[12], t1 = v[13], t2 = v[14];
    Vec3 c;
    c.x = -(v[0] * t0 + v[1] * t1 + v[2] * t2);
    c.y = -(v[4] * t0 + v[5] * t1 + v[6] * t2);
    c.z = -(v[8] * t0 + v[9] * t1 + v[10] * t2);
    return c;
}

bool ProjectWithMatrices(const float v[16], const float p[16], const Vec3& w,
                         float screenW, float screenH, Vec3& out) {
    // Unity matrices are column-major: element[row + 4*col].
    const float vx = v[0] * w.x + v[4] * w.y + v[8] * w.z + v[12];
    const float vy = v[1] * w.x + v[5] * w.y + v[9] * w.z + v[13];
    const float vz = v[2] * w.x + v[6] * w.y + v[10] * w.z + v[14];
    const float vw = v[3] * w.x + v[7] * w.y + v[11] * w.z + v[15];
    out = Vec3{0, 0, 0};
    // In front of the camera: view-space z is negative (Unity camera looks down -Z).
    if (!(vw > 1e-6f)) return false;

    const float cx = p[0] * vx + p[4] * vy + p[8] * vz + p[12] * vw;
    const float cy = p[1] * vx + p[5] * vy + p[9] * vz + p[13] * vw;
    const float cw = p[3] * vx + p[7] * vy + p[11] * vz + p[15] * vw;
    if (std::fabs(cw) < 1e-6f) return false;
    const float ndcX = cx / cw;
    const float ndcY = cy / cw;
    out.x = (ndcX * 0.5f + 0.5f) * screenW;
    out.y = (0.5f - ndcY * 0.5f) * screenH;
    out.z = -vz; // positive in front: distance along the camera forward axis
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool ProjectNdc(const float v[16], const float p[16], const Vec3& w, Vec3& out) {
    const float vx = v[0] * w.x + v[4] * w.y + v[8] * w.z + v[12];
    const float vy = v[1] * w.x + v[5] * w.y + v[9] * w.z + v[13];
    const float vz = v[2] * w.x + v[6] * w.y + v[10] * w.z + v[14];
    const float vw = v[3] * w.x + v[7] * w.y + v[11] * w.z + v[15];
    out = Vec3{0, 0, 0};
    if (!(vw > 1e-6f)) return false;
    const float cx = p[0] * vx + p[4] * vy + p[8] * vz + p[12] * vw;
    const float cy = p[1] * vx + p[5] * vy + p[9] * vz + p[13] * vw;
    const float cw = p[3] * vx + p[7] * vy + p[11] * vz + p[15] * vw;
    if (std::fabs(cw) < 1e-6f) return false;
    out.x = cx / cw;
    out.y = cy / cw;
    out.z = -vz / vw;
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

Vec3 MulPoint(const float m[16], const Vec3& p) {
    return Vec3{
        m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
        m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
        m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14],
    };
}

Vec3 WorldToScreenRaw(uintptr_t camera, const Vec3& world) {
    Vec3 out{0, 0, 0};
    if (!camera || !g_w2s) return out;
    g_w2s(&out, reinterpret_cast<void*>(camera), &world);
    return out;
}

bool WorldToScreen(uintptr_t camera, const Vec3& world, Vec3& out) {
    if (!camera || !g_w2s) return false;
    out = WorldToScreenRaw(camera, world);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) && out.z > 0.05f;
}

WorldSnapshot Snapshot() {
    WorldSnapshot s;
    if (!GameReady()) return s;

    uintptr_t sfBattle = StaticFields(RVA_WEBATTLE_TI);
    uintptr_t sfBrain = StaticFields(RVA_WEBRAIN_TI);
    if (!sfBattle || !sfBrain) return s;

    s.battle = rd<uintptr_t>(sfBattle + OFF_BATTLE_INSTANCE_SF);
    if (!s.battle) return s;

    s.possessed = rd<uintptr_t>(s.battle + OFF_BATTLE_POSSESSED);
    s.camera = rd<uintptr_t>(s.battle + OFF_BATTLE_VIEW);
    s.mode = rd<int>(s.battle + OFF_BATTLE_MODE);
    s.ads = rd<float>(s.battle + OFF_BATTLE_ADS);
    s.eyes = rd<Vec3>(s.battle + OFF_BATTLE_EYES);

    // WENet: local id/team + player names.
    struct PlayerRow {
        int id;
        int team;
        uintptr_t name;
        uintptr_t soldier;
    };
    std::vector<PlayerRow> players;
    uintptr_t sfNet = StaticFields(RVA_WENET_TI);
    int myId = 0;
    if (sfNet) {
        myId = rd<int>(sfNet + OFF_NET_MYID_SF);
        uintptr_t list = rd<uintptr_t>(sfNet + OFF_NET_PLAYERS_SF);
        if (list) {
            uintptr_t items = rd<uintptr_t>(list + OFF_LIST_ITEMS);
            int size = rd<int>(list + OFF_LIST_SIZE);
            if (items && size > 0 && size < 256) {
                players.reserve((size_t)size);
                for (int i = 0; i < size; ++i) {
                    uintptr_t p = rd<uintptr_t>(items + OFF_ARRAY_ITEMS + (uintptr_t)i * 8);
                    if (!p) continue;
                    PlayerRow q{};
                    q.id = rd<int>(p + OFF_PLAYER_ID);
                    q.team = rd<int>(p + OFF_PLAYER_TEAM);
                    q.name = rd<uintptr_t>(p + OFF_PLAYER_NAME);
                    q.soldier = rd<uintptr_t>(p + OFF_PLAYER_SOLDIER);
                    players.push_back(q);
                }
            }
        }
    }

    if (s.possessed) {
        s.localTeam = rd<int>(s.possessed + OFF_BRAIN_TEAM);
    } else if (myId) {
        for (const auto& p : players) {
            if (p.id == myId) {
                s.localTeam = p.team;
                break;
            }
        }
    }

    // Self body: for the log sanity check (eyes vs pelvis).
    if (s.possessed) {
        uintptr_t body = rd<uintptr_t>(s.possessed + OFF_BRAIN_BODY);
        if (body) {
            uintptr_t skel = rd<uintptr_t>(body + OFF_BODY_SKEL);
            if (skel) {
                Vec3 pel = BonePos(rd<uintptr_t>(skel + OFF_SKEL_PELVIS));
                if (Plausible(pel)) {
                    s.selfPelvis = pel;
                    s.selfValid = true;
                }
            }
        }
    }

    uintptr_t all = rd<uintptr_t>(sfBrain + OFF_BRAIN_ALL_SF);
    if (!all) return s;

    uintptr_t items = rd<uintptr_t>(all + OFF_LIST_ITEMS);
    int size = rd<int>(all + OFF_LIST_SIZE);
    s.inGame = true;
    s.totalBrains = size;
    if (!items || size <= 0 || size > 256) return s;

    s.entities.reserve((size_t)size);
    for (int i = 0; i < size; ++i) {
        uintptr_t b = rd<uintptr_t>(items + OFF_ARRAY_ITEMS + (uintptr_t)i * 8);
        if (!b || b == s.possessed) continue;

        uintptr_t body = rd<uintptr_t>(b + OFF_BRAIN_BODY);
        if (!body) { ++s.fNoBody; continue; }

        float hp = rd<float>(body + OFF_BODY_HP);
        if (!(hp > 0.0f) || hp > 1000.0f) { ++s.fHp; continue; }
        if (rd<uint8_t>(body + OFF_BODY_DOWNED) != 0) { ++s.fDown; continue; }

        int mode = rd<int>(b + OFF_BRAIN_MODE);
        if (mode == MODE_DEAD) { ++s.fMode; continue; }

        uintptr_t skel = rd<uintptr_t>(body + OFF_BODY_SKEL);
        if (!skel) { ++s.fBone; continue; }
        if (rd<uint8_t>(skel + OFF_SKEL_DEAD) != 0) { ++s.fSkelDead; continue; }

        uintptr_t pelvisBone = rd<uintptr_t>(skel + OFF_SKEL_PELVIS);
        uintptr_t headBone = rd<uintptr_t>(skel + OFF_SKEL_HEAD);
        if (!pelvisBone || !headBone) { ++s.fBone; continue; }

        Vec3 chest{0, 0, 0};
        bool hasChest = false;
        uintptr_t chestBone = rd<uintptr_t>(skel + OFF_SKEL_CHEST);
        if (chestBone) {
            Vec3 c = BonePos(chestBone);
            if (Plausible(c)) { chest = c; hasChest = true; }
        }

        Vec3 pelvis = BonePos(pelvisBone);
        Vec3 head = BonePos(headBone);
        if (!Plausible(pelvis) || !Plausible(head)) { ++s.fPos; continue; }

        Vec3 footSum{0, 0, 0};
        int footN = 0;
        uintptr_t feetArr = rd<uintptr_t>(skel + OFF_SKEL_FEET);
        if (feetArr) {
            int fn = rd<int>(feetArr + OFF_ARRAY_LEN);
            if (fn > 8) fn = 8;
            for (int k = 0; k < fn; ++k) {
                uintptr_t fb = rd<uintptr_t>(feetArr + OFF_ARRAY_ITEMS + (uintptr_t)k * 8);
                Vec3 fp = BonePos(fb);
                if (!Plausible(fp)) continue;
                footSum.x += fp.x;
                footSum.y += fp.y;
                footSum.z += fp.z;
                ++footN;
            }
        }
        Vec3 foot;
        if (footN > 0) {
            foot = Vec3{footSum.x / (float)footN, footSum.y / (float)footN, footSum.z / (float)footN};
        } else {
            foot = Vec3{pelvis.x, pelvis.y - 0.9f, pelvis.z};
        }
        Entity e;
        e.brain = b;

        // Shoulders (UpperArms[]): widest horizontal pair gives a box that fits the model.
        Vec3 arms[4];
        int armN = 0;
        uintptr_t armArr = rd<uintptr_t>(skel + OFF_SKEL_UPPERARMS);
        if (armArr) {
            int an = rd<int>(armArr + OFF_ARRAY_LEN);
            if (an > 4) an = 4;
            for (int k = 0; k < an && armN < 4; ++k) {
                uintptr_t ab = rd<uintptr_t>(armArr + OFF_ARRAY_ITEMS + (uintptr_t)k * 8);
                Vec3 ap = BonePos(ab);
                if (Plausible(ap)) arms[armN++] = ap;
            }
        }
        bool hasArms = false;
        if (armN >= 2) {
            int bi = 0, bj = 1;
            float best = -1.0f;
            for (int i = 0; i < armN; ++i) {
                for (int j = i + 1; j < armN; ++j) {
                    const float ax = arms[i].x - arms[j].x;
                    const float az = arms[i].z - arms[j].z;
                    const float d2 = ax * ax + az * az;
                    if (d2 > best) { best = d2; bi = i; bj = j; }
                }
            }
            e.armA = arms[bi];
            e.armB = arms[bj];
            e.hasArms = true;
        }

        e.headRaw = head;
        head.y += 0.12f;
        foot.y -= 0.04f;
        e.chest = chest;
        e.hasChest = hasChest;

        e.team = rd<int>(b + OFF_BRAIN_TEAM);
        e.hp = hp;
        e.playerControlled = rd<uint8_t>(b + OFF_BRAIN_PC) != 0;
        e.head = head;
        e.foot = foot;
        e.world = pelvis;
        float dx = head.x - s.eyes.x;
        float dy = head.y - s.eyes.y;
        float dz = head.z - s.eyes.z;
        e.dist = std::sqrt(dx * dx + dy * dy + dz * dz);

        if (e.playerControlled) {
            e.name = "PLAYER";
            for (const auto& p : players) {
                if (p.soldier == b) {
                    std::string nm = ReadIl2CppString(p.name, 32);
                    if (!nm.empty()) e.name = nm;
                    break;
                }
            }
        } else {
            e.name = "BOT";
        }
        s.entities.push_back(std::move(e));
    }
    return s;
}

} // namespace we
