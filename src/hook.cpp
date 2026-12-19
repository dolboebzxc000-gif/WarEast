#include "hook.hpp"
#include "game.hpp"
#include "esp.hpp"
#include "menu.hpp"
#include "log.hpp"

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <MinHook.h>

#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstring>
#include <cmath>
#include <cwchar>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace we {
namespace {

// v12 diagnostic counters (defined in the v12 hook block below; logged by tick).
extern volatile LONG g_dFiredAll, g_dFiredSelf, g_dPlayerStepAll, g_dPlayerStepSelf;
extern volatile LONG g_dFireRocketAll, g_dFireRocketSelf, g_dPullAll, g_dPullSelf;
extern volatile LONG g_dPredAll, g_dPredSelf, g_dSendAll, g_dSendFire;
extern volatile LONG g_dMsgAll;
extern volatile LONG g_dSetLastAll, g_dSetLastSelf, g_dPlayAll, g_dPlayMine;

// --- Coexistence with previously injected builds of this DLL -----------------
// Every rebuild is a new module (Windows won't reload the same path), and the
// old modules stay in the process until the game restarts. They would keep
// polling Insert/F1/F2 and drawing their own ESP on top of the new one, so a
// fresh build switches the old ones off: zero their EspSettings::esp flag and
// swallow Insert/F1/F2 coming from their code.
struct ModRange { uintptr_t lo, hi; };
std::vector<ModRange> g_oldRanges;

bool InOldRange(uintptr_t a) {
    for (const auto& r : g_oldRanges) {
        if (a >= r.lo && a < r.hi) return true;
    }
    return false;
}

using GaksFn = SHORT(WINAPI*)(int);
GaksFn g_origGaks = nullptr;

SHORT WINAPI hkGetAsyncKeyState(int vk) {
    if (vk == VK_INSERT || vk == VK_F1 || vk == VK_F2 || vk == VK_F3) {
        if (InOldRange(reinterpret_cast<uintptr_t>(__builtin_return_address(0)))) return 0;
    }
    return g_origGaks(vk);
}

uintptr_t FindEspSettings(uint8_t* base, size_t size, float& outMaxDist, float& outThick) {
    if (size < 0x200) return 0;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        uintptr_t start = reinterpret_cast<uintptr_t>(base) + sec->VirtualAddress;
        size_t len = sec->Misc.VirtualSize;
        const uintptr_t end = reinterpret_cast<uintptr_t>(base) + size;
        if (start >= end) continue;
        if (start + len > end) len = end - start;
        for (size_t off = 0; off + 16 <= len; ++off) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(start + off);
            if (p[0] != 1 || p[1] != 1 || p[2] != 1 || p[3] != 1 || p[4] != 1 || p[5] != 1 ||
                p[6] != 0 || p[7] != 0) continue;
            float md = 0.0f, th = 0.0f;
            std::memcpy(&md, p + 8, 4);
            std::memcpy(&th, p + 12, 4);
            if (md >= 50.0f && md <= 3000.0f && th >= 0.5f && th <= 4.0f) {
                outMaxDist = md;
                outThick = th;
                return start + off;
            }
        }
    }
    return 0;
}

void NeutralizeOldBuilds() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(reinterpret_cast<uintptr_t>(&NeutralizeOldBuilds)), &self);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        Log("coexist: module snapshot failed err=%lu", GetLastError());
        return;
    }
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    int oldCount = 0, disabled = 0, aimDisabled = 0;
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
        if (_wcsicmp(me.szModule, L"wareast_esp.dll") != 0) continue;
        if (me.hModule == self) continue;
        ++oldCount;
        g_oldRanges.push_back(ModRange{reinterpret_cast<uintptr_t>(me.modBaseAddr),
                                       reinterpret_cast<uintptr_t>(me.modBaseAddr) + me.modBaseSize});
        float md = 0.0f, th = 0.0f;
        uintptr_t addr = FindEspSettings(reinterpret_cast<uint8_t*>(me.modBaseAddr), me.modBaseSize, md, th);
        if (!addr) {
            Log("coexist: old build base=%p: esp settings not found", (void*)me.modBaseAddr);
            continue;
        }
        DWORD oldProt = 0;
        if (VirtualProtect(reinterpret_cast<void*>(addr), 1, PAGE_READWRITE, &oldProt)) {
            *reinterpret_cast<volatile uint8_t*>(addr) = 0;
            VirtualProtect(reinterpret_cast<void*>(addr), 1, oldProt, &oldProt);
            ++disabled;
            Log("coexist: disabled old ESP base=%p esp@%p maxDist=%.0f thick=%.1f",
                (void*)me.modBaseAddr, (void*)addr, md, th);
        } else {
            Log("coexist: VirtualProtect failed at %p err=%lu", (void*)addr, GetLastError());
        }
        // v9+ old builds: zero EspSettings.silentAim (+20) so their Shoot detour
        // forwards to the real function instead of redirecting on its own.
        bool v9PlusPath = false;
        if (const wchar_t* tag = wcsstr(me.szExePath, L"\\wareast\\v")) {
            const wchar_t* q = tag + wcslen(L"\\wareast\\v");
            int n = 0;
            while (*q >= L'0' && *q <= L'9' && n <= 10000) { n = n * 10 + (*q - L'0'); ++q; }
            v9PlusPath = n >= 9 && (*q == L'\\' || *q == L'/');
        }
        if (v9PlusPath) {
            const uint8_t* s = reinterpret_cast<const uint8_t*>(addr);
            const uint8_t p20 = s[20], p21 = s[21], p22 = s[22], p23 = s[23];
            float fov = 0.0f;
            std::memcpy(&fov, s + 24, 4);
            if (p20 <= 1 && p21 <= 1 && p22 == 0 && p23 == 0 && fov >= 0.5f && fov <= 60.0f) {
                DWORD oldAimProt = 0;
                if (VirtualProtect(reinterpret_cast<void*>(addr + 20), 1, PAGE_READWRITE, &oldAimProt)) {
                    *reinterpret_cast<volatile uint8_t*>(addr + 20) = 0;
                    VirtualProtect(reinterpret_cast<void*>(addr + 20), 1, oldAimProt, &oldAimProt);
                    ++aimDisabled;
                    Log("coexist: disabled old aim base=%p path=%ls aim@%p silent=%d fov=%.1f",
                        (void*)me.modBaseAddr, me.szExePath, (void*)(addr + 20), (int)p20, fov);
                } else {
                    Log("coexist: aim VirtualProtect failed at %p err=%lu", (void*)(addr + 20), GetLastError());
                }
            } else {
                Log("coexist: old v9+ base=%p aim pattern mismatch p20=%d p21=%d p22=%d p23=%d fov=%.2f",
                    (void*)me.modBaseAddr, (int)p20, (int)p21, (int)p22, (int)p23, fov);
            }
        }
    }
    CloseHandle(snap);
    Log("coexist: old builds=%d esp-disabled=%d aim-disabled=%d", oldCount, disabled, aimDisabled);
    if (oldCount > 0) {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        void* gaks = u32 ? reinterpret_cast<void*>(GetProcAddress(u32, "GetAsyncKeyState")) : nullptr;
        if (!gaks) { Log("coexist: GetAsyncKeyState not found"); return; }
        MH_STATUS st = MH_CreateHook(gaks, reinterpret_cast<LPVOID>(&hkGetAsyncKeyState),
                                     reinterpret_cast<LPVOID*>(&g_origGaks));
        Log("coexist: key hook create=%d orig=%p", (int)st, (void*)g_origGaks);
        if (st == MH_OK) {
            st = MH_EnableHook(gaks);
            Log("coexist: key hook enable=%d", (int)st);
        }
    }
}

// --- Swap chain hooks ---------------------------------------------------------

using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using ResizeFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, UINT, UINT);
using ShootFn = void (*)(void* self, Vec3* aimPoint);

PresentFn g_origPresent = nullptr;
ResizeFn g_origResize = nullptr;
ShootFn g_origShoot = nullptr;

HWND g_hwnd = nullptr;
WNDPROC g_origWndProc = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
ID3D11Texture2D* g_rtvTex = nullptr;
IDXGISwapChain* g_gameSc = nullptr;
bool g_imguiReady = false;
bool g_showMenu = false;
bool g_inPresent = false;
bool g_insertDown = false;
bool g_f1Down = false;
bool g_f2Down = false;
bool g_f3Down = false;
volatile LONG g_frameNo = 0;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_showMenu && g_imguiReady) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return 1;
        if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) return 1;
    }
    return CallWindowProcW(g_origWndProc, hwnd, msg, wp, lp);
}

void InitImGui(IDXGISwapChain* sc, HWND hwnd) {
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&g_device)) || !g_device) {
        Log("imgui: GetDevice failed");
        return;
    }
    g_device->GetImmediateContext(&g_ctx);
    g_hwnd = hwnd;
    g_gameSc = sc;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    menu::ApplyStyle();

    const ImWchar* ranges = io.Fonts->GetGlyphRangesCyrillic();
    ImFont* font = nullptr;
    const char* fontPaths[] = {
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\tahoma.ttf",
    };
    for (const char* fp : fontPaths) {
        font = io.Fonts->AddFontFromFileTTF(fp, 16.0f, nullptr, ranges);
        if (font) {
            Log("imgui: font %s", fp);
            break;
        }
    }
    if (!font) {
        io.Fonts->AddFontDefault();
        Log("imgui: default font (cyrillic may be missing)");
    }

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_ctx);

    g_origWndProc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)&WndProc);

    DXGI_SWAP_CHAIN_DESC desc{};
    sc->GetDesc(&desc);
    Log("imgui: init hwnd=%p sc=%p backbuffer=%ux%u device=%p ctx=%p oldwndproc=%p",
        (void*)hwnd, (void*)sc, desc.BufferDesc.Width, desc.BufferDesc.Height,
        (void*)g_device, (void*)g_ctx, (void*)g_origWndProc);
    g_imguiReady = true;
}

bool PollKey(int vk, bool& prev) {
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool pressed = down && !prev;
    prev = down;
    return pressed;
}

void RenderFrame(IDXGISwapChain* sc) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) return;

    D3D11_TEXTURE2D_DESC td{};
    back->GetDesc(&td);

    if (back != g_rtvTex) {
        if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
        if (g_rtvTex) { g_rtvTex->Release(); g_rtvTex = nullptr; }
        if (SUCCEEDED(g_device->CreateRenderTargetView(back, nullptr, &g_rtv))) {
            g_rtvTex = back;
            g_rtvTex->AddRef();
        }
    }
    back->Release();
    if (!g_rtv) return;

    if (PollKey(VK_INSERT, g_insertDown)) {
        g_showMenu = !g_showMenu;
        Log("menu: %s (Insert)", g_showMenu ? "open" : "closed");
    }
    if (PollKey(VK_F1, g_f1Down)) {
        g_esp.esp = !g_esp.esp;
        Log("hotkey: esp=%d (F1)", (int)g_esp.esp);
    }
    if (PollKey(VK_F2, g_f2Down)) {
        g_esp.teamCheck = !g_esp.teamCheck;
        Log("hotkey: teamCheck=%d (F2)", (int)g_esp.teamCheck);
    }
    if (PollKey(VK_F3, g_f3Down)) {
        g_esp.silentAim = !g_esp.silentAim;
        Log("hotkey: silentAim=%d (F3)", (int)g_esp.silentAim);
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)td.Width, (float)td.Height);
    io.MouseDrawCursor = g_showMenu;

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    RenderEsp((int)td.Width, (int)td.Height);
    menu::Render((int)td.Width, (int)td.Height, g_showMenu);

    ImGui::Render();
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    const LONG f = InterlockedIncrement(&g_frameNo);
    if (f == 1 || (f % 240) == 0) {
        Log("tick[%s]: f=%ld %dx%d menu=%d esp=%d tc=%d game=%d mode=%d lteam=%d brains=%d enemies=%d drawn=%d battle=%p cam=%p selfDelta=%.2f | filt noBody=%d hp=%d down=%d mode=%d skelDead=%d bone=%d pos=%d | aim on=%d shots=%ld redir=%ld cands=%d best=%.1f shoot all=%ld self=%ld | fov=%.2f p0=%.4f p5=%.4f ads=%.3f scope=%p live=%d scfov=%.1f zoom=%.2f | %s fired(a=%ld s=%ld) pstep(a=%ld s=%ld) rocket(a=%ld s=%ld) pull(a=%ld s=%ld) pred(a=%ld s=%ld) send(a=%ld fe=%ld) msg(a=%ld) sls(a=%ld s=%ld) play(a=%ld mine=%ld)",
            BuildTag(), f, (int)td.Width, (int)td.Height, (int)g_showMenu, (int)g_esp.esp, (int)g_esp.teamCheck,
            (int)g_stats.inGame, g_stats.mode, g_stats.localTeam, g_stats.brains, g_stats.enemies, g_stats.drawn,
            (void*)g_stats.battle, (void*)g_stats.camera, g_stats.selfDist,
            g_stats.fNoBody, g_stats.fHp, g_stats.fDown, g_stats.fMode, g_stats.fSkelDead, g_stats.fBone, g_stats.fPos,
            (int)g_esp.silentAim, g_aimShots, g_aimRedirects, g_stats.aimCands, g_stats.aimBestDeg,
            g_shootAll, g_shootSelf,
            g_stats.camFov, g_stats.proj0, g_stats.proj5, g_stats.ads,
            (void*)g_stats.scopeCur, g_stats.scopeLive, g_stats.scopeFov, g_stats.scopeZoom,
            BuildTag(),
            g_dFiredAll, g_dFiredSelf, g_dPlayerStepAll, g_dPlayerStepSelf, g_dFireRocketAll, g_dFireRocketSelf,
            g_dPullAll, g_dPullSelf, g_dPredAll, g_dPredSelf, g_dSendAll, g_dSendFire, g_dMsgAll,
            g_dSetLastAll, g_dSetLastSelf, g_dPlayAll, g_dPlayMine);
    }
}

// --- v9 silent aim: WEBrain.Shoot detour --------------------------------------
// void WEBrain.Shoot(WEBrain* this [rcx], Vector3* aimPoint [rdx], const MethodInfo*)
// rva 0x871D40. The original computes dir = normalize(aimPoint - muzzle) and feeds that
// same direction into WEWeapons.Shot, WECombat.Report, WENet.ShotFired and WEAntiCheat.Fired.
// Redirecting aimPoint to an enemy therefore moves bullets, tracer and the anti-cheat shot
// record together; the local camera/aim input stays untouched.
void hkShoot(void* self, Vec3* aimPoint) {
    if (!g_origShoot) return;
    if (!self || !aimPoint) {
        g_origShoot(self, aimPoint);
        return;
    }
    // v10 diagnostics: count every Shoot call and whether it belongs to the possessed player.
    const LONG all = InterlockedIncrement(&g_shootAll);
    const uintptr_t poss = CurrentPossessed();
    const bool selfMatch = poss == reinterpret_cast<uintptr_t>(self);
    if (selfMatch) InterlockedIncrement(&g_shootSelf);
    if (all <= 16) {
        Log("shoot[call #%ld]: self=%p poss=%p match=%d silent=%d aim=(%.2f,%.2f,%.2f)",
            all, self, (void*)poss, (int)selfMatch, (int)g_esp.silentAim,
            aimPoint->x, aimPoint->y, aimPoint->z);
    }
    if (selfMatch) {
        static volatile LONG selfLogs = 0;
        const LONG sn = InterlockedIncrement(&selfLogs);
        if (sn <= 16) {
            Log("shoot[self #%ld]: self=%p silent=%d aim=(%.2f,%.2f,%.2f)",
                sn, self, (int)g_esp.silentAim, aimPoint->x, aimPoint->y, aimPoint->z);
        }
    }

    if (g_esp.silentAim && selfMatch) {
        Vec3 orig{};
        std::memcpy(&orig, aimPoint, sizeof(orig));
        InterlockedIncrement(&g_aimShots);
        bool finite = std::isfinite(orig.x) && std::isfinite(orig.y) && std::isfinite(orig.z) &&
                      std::fabs(orig.x) <= 20000.0f && std::fabs(orig.y) <= 5000.0f && std::fabs(orig.z) <= 20000.0f;
        Vec3 pt{};
        uintptr_t brain = 0;
        float ang = 0.0f;
        if (finite && PickAimTarget(reinterpret_cast<uintptr_t>(self), orig, pt, brain, ang)) {
            Vec3 mod = pt;
            const LONG n = InterlockedIncrement(&g_aimRedirects);
            if (n <= 24 || (n % 200) == 0) {
                Log("aim[fire #%ld]: self=%p orig=(%.2f,%.2f,%.2f) -> brain=%p pt=(%.2f,%.2f,%.2f) ang=%.2f fov=%.1f part=%s",
                    n, self, orig.x, orig.y, orig.z, (void*)brain, mod.x, mod.y, mod.z, ang,
                    g_esp.aimFov, g_esp.aimHead ? "head" : "chest");
            }
            g_origShoot(self, &mod);
            return;
        }
        static volatile LONG noTgtLogs = 0;
        const LONG nl = InterlockedIncrement(&noTgtLogs);
        if (nl <= 12) {
            Log("shoot[self #%ld]: no aim redirect finite=%d best=%.1f fov=%.1f cands=%d",
                nl, (int)finite, g_stats.aimBestDeg, g_esp.aimFov, g_stats.aimCands);
        }
    }
    g_origShoot(self, aimPoint);
}

// --- v12 diagnostics: which path actually fires online ----------------------
// Hook every candidate in the firing chain, log the original caller (return
// address -> RVA), raw-read state around the possessed brain/gun. No managed
// calls, no redirects yet; every hook is outside Present on the game thread.
inline float RdF(uintptr_t a) { float v = 0.0f; std::memcpy(&v, reinterpret_cast<const void*>(a), 4); return v; }
inline uint32_t RdU32(uintptr_t a) { uint32_t v = 0; std::memcpy(&v, reinterpret_cast<const void*>(a), 4); return v; }
inline int32_t RdI32(uintptr_t a) { int32_t v = 0; std::memcpy(&v, reinterpret_cast<const void*>(a), 4); return v; }
inline uint8_t RdU8(uintptr_t a) { uint8_t v = 0; std::memcpy(&v, reinterpret_cast<const void*>(a), 1); return v; }
inline void* RdPtr(uintptr_t a) { void* v = nullptr; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof(v)); return v; }
inline uintptr_t RetRva(const void* ret) {
    const uintptr_t b = GameBase(), r = reinterpret_cast<uintptr_t>(ret);
    return (b && r > b) ? (r - b) : r;
}
inline uintptr_t PossessedGun(uintptr_t& possOut, uintptr_t& bodyOut, uintptr_t& gunOut) {
    possOut = CurrentPossessed();
    bodyOut = possOut ? reinterpret_cast<uintptr_t>(RdPtr(possOut + 0x1F0)) : 0;
    gunOut = bodyOut ? reinterpret_cast<uintptr_t>(RdPtr(bodyOut + 0xC8)) : 0;
    return gunOut;
}

// --- v13 silent aim: AimPoint swap on the firing path -------------------------
// Online shots are NOT driven by WEBrain.Shoot: WENet.LateUpdate calls
// PredictOwnShot (local shot prediction -> PlayShot/tracer) and ClientSendInput
// (serializes the input block brain+0x118..0x16b into packet 0x14 and, when
// Aim||Fire, calls OwnRay and appends a hit claim vid/zone/vloc). Both read
// WEBrain.AimPoint (+0x124 x, +0x128 y, +0x12C z).
// While Fire (+0x133) is set we temporarily replace those 12 bytes with the
// picked enemy point, run the original, then restore them byte-for-byte.
inline bool ReadAimPoint(uintptr_t brain, Vec3& out) {
    out.x = RdF(brain + 0x124);
    out.y = RdF(brain + 0x128);
    out.z = RdF(brain + 0x12C);
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) &&
           std::fabs(out.x) <= 20000.0f && std::fabs(out.y) <= 5000.0f && std::fabs(out.z) <= 20000.0f;
}

bool BeginAimRedirect(uintptr_t poss, Vec3& savedOrig, Vec3& outPt, uintptr_t& outBrain, float& outAng) {
    if (!g_esp.silentAim || !poss) return false;
    if (RdU8(poss + 0x133) == 0) return false; // Fire flag only: never touch idle/ADS ticks
    Vec3 orig{};
    if (!ReadAimPoint(poss, orig)) return false;
    Vec3 pt{};
    uintptr_t brain = 0;
    float ang = 0.0f;
    if (!PickAimTarget(poss, orig, pt, brain, ang)) return false;
    if (!std::isfinite(pt.x) || !std::isfinite(pt.y) || !std::isfinite(pt.z)) return false;
    savedOrig = orig;
    std::memcpy(reinterpret_cast<void*>(poss + 0x124), &pt, 12);
    outPt = pt;
    outBrain = brain;
    outAng = ang;
    return true;
}

inline void EndAimRedirect(uintptr_t poss, const Vec3& savedOrig) {
    std::memcpy(reinterpret_cast<void*>(poss + 0x124), &savedOrig, 12);
}

using GunFiredFn = void (*)(void* gun, float strength, void* method);
using PlayerStepFn = void (*)(void* self, void* orders, void* method);
using FireRocketFn = void (*)(void* self, Vec3* aimPoint, void* method);
using PullTriggerFn = void (*)(void* self, Vec3* aim, void* method);
using PredictOwnShotFn = void (*)(void* self, void* method);
using ClientSendInputFn = void (*)(void* self, void* method);
using ClientMessageFn = void (*)(void* self, uint32_t type, void* body, void* reader, void* method);
using SetLastShotFn = void (*)(void* brain, void* method);
using PlayShotFn = void (*)(Vec3* muzzle, Vec3* dir, void* weapon, bool mine, void* method);

GunFiredFn g_origGunFired = nullptr;
PlayerStepFn g_origPlayerStep = nullptr;
FireRocketFn g_origFireRocket = nullptr;
PullTriggerFn g_origPullTrigger = nullptr;
PredictOwnShotFn g_origPredictOwnShot = nullptr;
ClientSendInputFn g_origClientSendInput = nullptr;
ClientMessageFn g_origClientMessage = nullptr;
SetLastShotFn g_origSetLastShot = nullptr;
PlayShotFn g_origPlayShot = nullptr;

volatile LONG g_dFiredAll = 0, g_dFiredSelf = 0, g_dPlayerStepAll = 0, g_dPlayerStepSelf = 0;
volatile LONG g_dFireRocketAll = 0, g_dFireRocketSelf = 0, g_dPullAll = 0, g_dPullSelf = 0;
volatile LONG g_dPredAll = 0, g_dPredSelf = 0, g_dSendAll = 0, g_dSendFire = 0;
volatile LONG g_dMsgAll = 0;
volatile LONG g_dSetLastAll = 0, g_dSetLastSelf = 0, g_dPlayAll = 0, g_dPlayMine = 0;

void hkGunFired(void* gun, float strength, void* method) {
    const LONG n = InterlockedIncrement(&g_dFiredAll);
    uintptr_t poss = 0, body = 0, myGun = 0;
    PossessedGun(poss, body, myGun);
    const bool self = gun && reinterpret_cast<uintptr_t>(gun) == myGun;
    static volatile LONG selfLogs = 0;
    if (self) {
        InterlockedIncrement(&g_dFiredSelf);
        const LONG sl = InterlockedIncrement(&selfLogs);
        if (sl <= 24) {
            const uintptr_t g = reinterpret_cast<uintptr_t>(gun);
            const void* ret = __builtin_return_address(0);
            Log("v13 fired[self #%ld/%ld]: gun=%p str=%.2f ret=%p rva=+0x%llx rounds=%u shots=%u gunLast=%.3f poss=%p",
                sl, n, gun, strength, ret, (unsigned long long)RetRva(ret),
                RdU32(g + 0x50), RdU32(g + 0x54), RdF(g + 0x94), (void*)poss);
        }
    } else if (n <= 8) {
        const void* ret = __builtin_return_address(0);
        Log("v13 fired[bot #%ld]: gun=%p str=%.2f ret=%p rva=+0x%llx myGun=%p body=%p",
            n, gun, strength, ret, (unsigned long long)RetRva(ret), (void*)myGun, (void*)body);
    }
    if (g_origGunFired) g_origGunFired(gun, strength, method);
}

void hkPlayerStep(void* self, void* orders, void* method) {
    const LONG n = InterlockedIncrement(&g_dPlayerStepAll);
    const uintptr_t poss = CurrentPossessed();
    const bool selfMatch = self && reinterpret_cast<uintptr_t>(self) == poss;
    static volatile LONG selfLogs = 0;
    if (selfMatch) {
        InterlockedIncrement(&g_dPlayerStepSelf);
        const LONG sl = InterlockedIncrement(&selfLogs);
        if (sl <= 16) {
            const uintptr_t b = reinterpret_cast<uintptr_t>(self), o = reinterpret_cast<uintptr_t>(orders);
            const void* ret = __builtin_return_address(0);
            Log("v13 pstep[self #%ld]: self=%p ord=%p ret=%p rva=+0x%llx ord(spd=%.2f crouch=%.2f hunch=%.2f prone=%.2f lean=%.2f carry=%d) "
                "brain(trig=%.3f semi=%u aim=(%.2f,%.2f,%.2f) last=%.3f served=%.3f held=%u)",
                sl, self, orders, ret, (unsigned long long)RetRva(ret),
                o ? RdF(o + 0x40) : -1.0f, o ? RdF(o + 0x44) : -1.0f, o ? RdF(o + 0x48) : -1.0f,
                o ? RdF(o + 0x4C) : -1.0f, o ? RdF(o + 0x50) : -1.0f, o ? (int)RdI32(o + 0x54) : -1,
                RdF(b + 0x170), (unsigned)RdU8(b + 0x16C), RdF(b + 0x124), RdF(b + 0x128), RdF(b + 0x12C),
                RdF(b + 0x3B8), RdF(b + 0x2CC), (unsigned)RdU8(b + 0x1B8));
        }
    } else if (n <= 6) {
        const void* ret = __builtin_return_address(0);
        Log("v13 pstep[other #%ld]: self=%p poss=%p ret=%p rva=+0x%llx", n, self, (void*)poss, ret,
            (unsigned long long)RetRva(ret));
    }
    if (g_origPlayerStep) g_origPlayerStep(self, orders, method);
}

void hkFireRocket(void* self, Vec3* aimPoint, void* method) {
    const LONG n = InterlockedIncrement(&g_dFireRocketAll);
    const uintptr_t poss = CurrentPossessed();
    const bool selfMatch = self && reinterpret_cast<uintptr_t>(self) == poss;
    if (selfMatch) InterlockedIncrement(&g_dFireRocketSelf);
    if (selfMatch || n <= 12) {
        const void* ret = __builtin_return_address(0);
        Log("v13 rocket[%s #%ld]: self=%p match=%d aim=%p (%.2f,%.2f,%.2f) ret=%p rva=+0x%llx",
            selfMatch ? "self" : "other", n, self, (int)selfMatch, (void*)aimPoint,
            aimPoint ? aimPoint->x : 0.0f, aimPoint ? aimPoint->y : 0.0f, aimPoint ? aimPoint->z : 0.0f,
            ret, (unsigned long long)RetRva(ret));
    }
    if (selfMatch && aimPoint && g_esp.silentAim) {
        Vec3 orig{};
        std::memcpy(&orig, aimPoint, sizeof(orig));
        const bool finite = std::isfinite(orig.x) && std::isfinite(orig.y) && std::isfinite(orig.z) &&
                            std::fabs(orig.x) <= 20000.0f && std::fabs(orig.y) <= 5000.0f &&
                            std::fabs(orig.z) <= 20000.0f;
        Vec3 pt{};
        uintptr_t brain = 0;
        float ang = 0.0f;
        if (finite && PickAimTarget(poss, orig, pt, brain, ang)) {
            static volatile LONG rocketLogs = 0;
            const LONG k = InterlockedIncrement(&rocketLogs);
            const LONG r = InterlockedIncrement(&g_aimRedirects);
            if (k <= 24 || (k % 100) == 0) {
                Log("v13 aim[rocket #%ld]: poss=%p orig=(%.2f,%.2f,%.2f) -> brain=%p pt=(%.2f,%.2f,%.2f) ang=%.2f fov=%.1f",
                    r, (void*)poss, orig.x, orig.y, orig.z, (void*)brain, pt.x, pt.y, pt.z, ang, g_esp.aimFov);
            }
            if (g_origFireRocket) g_origFireRocket(self, &pt, method);
            return;
        }
    }
    if (g_origFireRocket) g_origFireRocket(self, aimPoint, method);
}

void hkPullTrigger(void* self, Vec3* aim, void* method) {
    const LONG n = InterlockedIncrement(&g_dPullAll);
    const uintptr_t poss = CurrentPossessed();
    const bool selfMatch = self && reinterpret_cast<uintptr_t>(self) == poss;
    if (selfMatch) InterlockedIncrement(&g_dPullSelf);
    if (selfMatch || n <= 12) {
        const void* ret = __builtin_return_address(0);
        Log("v13 pull[%s #%ld]: self=%p match=%d aim=%p (%.2f,%.2f,%.2f) ret=%p rva=+0x%llx",
            selfMatch ? "self" : "other", n, self, (int)selfMatch, (void*)aim,
            aim ? aim->x : 0.0f, aim ? aim->y : 0.0f, aim ? aim->z : 0.0f,
            ret, (unsigned long long)RetRva(ret));
    }
    if (selfMatch && aim && g_esp.silentAim) {
        Vec3 orig{};
        std::memcpy(&orig, aim, sizeof(orig));
        const bool finite = std::isfinite(orig.x) && std::isfinite(orig.y) && std::isfinite(orig.z) &&
                            std::fabs(orig.x) <= 20000.0f && std::fabs(orig.y) <= 5000.0f &&
                            std::fabs(orig.z) <= 20000.0f;
        Vec3 pt{};
        uintptr_t brain = 0;
        float ang = 0.0f;
        if (finite && PickAimTarget(poss, orig, pt, brain, ang)) {
            static volatile LONG pullLogs = 0;
            const LONG k = InterlockedIncrement(&pullLogs);
            const LONG r = InterlockedIncrement(&g_aimRedirects);
            if (k <= 24 || (k % 100) == 0) {
                Log("v13 aim[pull #%ld]: poss=%p orig=(%.2f,%.2f,%.2f) -> brain=%p pt=(%.2f,%.2f,%.2f) ang=%.2f fov=%.1f",
                    r, (void*)poss, orig.x, orig.y, orig.z, (void*)brain, pt.x, pt.y, pt.z, ang, g_esp.aimFov);
            }
            if (g_origPullTrigger) g_origPullTrigger(self, &pt, method);
            return;
        }
    }
    if (g_origPullTrigger) g_origPullTrigger(self, aim, method);
}

void hkPredictOwnShot(void* self, void* method) {
    const LONG n = InterlockedIncrement(&g_dPredAll);
    const uintptr_t poss = CurrentPossessed();
    const uint8_t fire = poss ? RdU8(poss + 0x133) : 0;
    if (fire) InterlockedIncrement(&g_dPredSelf);
    if (n <= 4) {
        const void* ret = __builtin_return_address(0);
        Log("v13 pred[#%ld]: self=%p poss=%p fire=%u ret=%p rva=+0x%llx", n, self, (void*)poss,
            (unsigned)fire, ret, (unsigned long long)RetRva(ret));
    }
    Vec3 saved{}, pt{};
    uintptr_t tgtBrain = 0;
    float ang = 0.0f;
    bool swapped = false;
    if (fire && poss) {
        swapped = BeginAimRedirect(poss, saved, pt, tgtBrain, ang);
        if (swapped) {
            static volatile LONG predRedir = 0;
            const LONG k = InterlockedIncrement(&predRedir);
            if (k <= 24 || (k % 200) == 0) {
                Log("v13 aim[pred #%ld]: poss=%p orig=(%.2f,%.2f,%.2f) -> brain=%p pt=(%.2f,%.2f,%.2f) ang=%.2f fov=%.1f part=%s",
                    k, (void*)poss, saved.x, saved.y, saved.z, (void*)tgtBrain, pt.x, pt.y, pt.z,
                    ang, g_esp.aimFov, g_esp.aimHead ? "head" : "chest");
            }
        }
    }
    if (g_origPredictOwnShot) g_origPredictOwnShot(self, method);
    if (swapped) EndAimRedirect(poss, saved);
}

void hkClientSendInput(void* self, void* method) {
    const LONG n = InterlockedIncrement(&g_dSendAll);
    const uintptr_t poss = CurrentPossessed();
    const uint8_t fire = poss ? RdU8(poss + 0x133) : 0;
    const uint8_t aim = poss ? RdU8(poss + 0x132) : 0;
    static volatile LONG prevFire = 0;
    const uint8_t pf = (uint8_t)InterlockedExchange(&prevFire, (LONG)fire);
    const bool fireEdge = fire && !pf;
    if (fireEdge) {
        InterlockedIncrement(&g_dSendFire);
        InterlockedIncrement(&g_aimShots); // trigger pulls on the live online firing path
    }
    if (fireEdge || n <= 4 || (n % 600) == 0) {
        const void* ret = __builtin_return_address(0);
        Log("v13 send[#%ld%s]: self=%p poss=%p ret=%p rva=+0x%llx fire=%u aim=%u aimPt=(%.2f,%.2f,%.2f) trig=%.3f last=%.3f",
            n, fireEdge ? " fire+" : "", self, (void*)poss, ret, (unsigned long long)RetRva(ret),
            (unsigned)fire, (unsigned)aim,
            poss ? RdF(poss + 0x124) : 0.0f, poss ? RdF(poss + 0x128) : 0.0f, poss ? RdF(poss + 0x12C) : 0.0f,
            poss ? RdF(poss + 0x170) : 0.0f, poss ? RdF(poss + 0x3B8) : 0.0f);
    }
    Vec3 saved{}, pt{};
    uintptr_t tgtBrain = 0;
    float ang = 0.0f;
    bool swapped = false;
    if (fire && poss) {
        swapped = BeginAimRedirect(poss, saved, pt, tgtBrain, ang);
        if (swapped) {
            const LONG r = InterlockedIncrement(&g_aimRedirects);
            if (r <= 32 || (r % 100) == 0) {
                Log("v13 aim[send #%ld]: poss=%p orig=(%.2f,%.2f,%.2f) -> brain=%p pt=(%.2f,%.2f,%.2f) ang=%.2f fov=%.1f part=%s aim=%u",
                    r, (void*)poss, saved.x, saved.y, saved.z, (void*)tgtBrain, pt.x, pt.y, pt.z,
                    ang, g_esp.aimFov, g_esp.aimHead ? "head" : "chest", (unsigned)aim);
            }
        } else {
            static volatile LONG missLogs = 0;
            const LONG m = InterlockedIncrement(&missLogs);
            if (m <= 12) {
                Log("v13 aim[send miss #%ld]: poss=%p fire=%u aim=%u best=%.1f fov=%.1f cands=%d silent=%d",
                    m, (void*)poss, (unsigned)fire, (unsigned)aim, g_stats.aimBestDeg, g_esp.aimFov,
                    g_stats.aimCands, (int)g_esp.silentAim);
            }
        }
    }
    if (g_origClientSendInput) g_origClientSendInput(self, method);
    if (swapped) EndAimRedirect(poss, saved);
}

void hkClientMessage(void* self, uint32_t type, void* body, void* reader, void* method) {
    InterlockedIncrement(&g_dMsgAll);
    if (g_origClientMessage) g_origClientMessage(self, type, body, reader, method);
}

void hkSetLastShot(void* brain, void* method) {
    const LONG n = InterlockedIncrement(&g_dSetLastAll);
    const uintptr_t poss = CurrentPossessed();
    const bool selfMatch = brain && reinterpret_cast<uintptr_t>(brain) == poss;
    if (selfMatch) InterlockedIncrement(&g_dSetLastSelf);
    static volatile LONG selfLogs = 0;
    if (selfMatch) {
        const LONG sl = InterlockedIncrement(&selfLogs);
        if (sl <= 20) {
            const uintptr_t b = reinterpret_cast<uintptr_t>(brain);
            const void* ret = __builtin_return_address(0);
            Log("v13 setlast[self #%ld/%ld]: brain=%p last=%.3f trig=%.3f ret=%p rva=+0x%llx",
                sl, n, brain, RdF(b + 0x3B8), RdF(b + 0x170), ret, (unsigned long long)RetRva(ret));
        }
    } else if (n <= 6) {
        const void* ret = __builtin_return_address(0);
        Log("v13 setlast[other #%ld]: brain=%p ret=%p rva=+0x%llx", n, brain, ret,
            (unsigned long long)RetRva(ret));
    }
    if (g_origSetLastShot) g_origSetLastShot(brain, method);
}

void hkPlayShot(Vec3* muzzle, Vec3* dir, void* weapon, bool mine, void* method) {
    const LONG n = InterlockedIncrement(&g_dPlayAll);
    const LONG ml = mine ? InterlockedIncrement(&g_dPlayMine) : 0;
    if ((mine && ml <= 20) || (!mine && n <= 8)) {
        const void* ret = __builtin_return_address(0);
        Log("v13 play[%s #%ld/%ld]: muzzle=%p (%.2f,%.2f,%.2f) dir=%p (%.3f,%.3f,%.3f) weapon=%p ret=%p rva=+0x%llx",
            mine ? "mine" : "other", mine ? ml : n, n, (void*)muzzle,
            muzzle ? muzzle->x : 0.0f, muzzle ? muzzle->y : 0.0f, muzzle ? muzzle->z : 0.0f,
            (void*)dir, dir ? dir->x : 0.0f, dir ? dir->y : 0.0f, dir ? dir->z : 0.0f,
            weapon, ret, (unsigned long long)RetRva(ret));
    }
    if (g_origPlayShot) g_origPlayShot(muzzle, dir, weapon, mine, method);
}

bool CreateDummySwapChain(void** present, void** resize) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"we_dummy_wnd";
    RegisterClassExW(&wc);
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                               0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!wnd) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = wnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* sc = nullptr;
    D3D_FEATURE_LEVEL lvl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, &lvl, &ctx);
    if (FAILED(hr) || !sc) {
        DestroyWindow(wnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }
    void** vt = *(void***)sc;
    *present = vt[8];
    *resize = vt[13];
    sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(wnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return true;
}

HRESULT __stdcall hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (g_inPresent) return g_origPresent(sc, sync, flags);
    g_inPresent = true;

    if (!g_imguiReady) {
        static HWND cand = nullptr;
        static int stable = 0;
        DXGI_SWAP_CHAIN_DESC d{};
        if (SUCCEEDED(sc->GetDesc(&d)) && d.OutputWindow && IsWindow(d.OutputWindow) &&
            d.BufferDesc.Width >= 320 && d.BufferDesc.Height >= 200) {
            wchar_t cls[64]{};
            if (GetClassNameW(d.OutputWindow, cls, 63) && wcscmp(cls, L"UnityWndClass") == 0) {
                if (d.OutputWindow != cand) {
                    cand = d.OutputWindow;
                    stable = 0;
                } else if (++stable >= 3) {
                    InitImGui(sc, d.OutputWindow);
                }
            }
        }
    }

    if (g_imguiReady && sc == g_gameSc) RenderFrame(sc);

    g_inPresent = false;
    return g_origPresent(sc, sync, flags);
}

HRESULT __stdcall hkResize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, UINT fmt, UINT flags) {
    if (g_ctx) {
        ID3D11RenderTargetView* none = nullptr;
        g_ctx->OMSetRenderTargets(0, &none, nullptr);
    }
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
    if (g_rtvTex) { g_rtvTex->Release(); g_rtvTex = nullptr; }
    return g_origResize(sc, count, w, h, fmt, flags);
}

} // namespace

void InstallHooks() {
    void* present = nullptr;
    void* resize = nullptr;
    if (!CreateDummySwapChain(&present, &resize)) {
        Log("hooks: dummy swapchain FAILED err=%lu", GetLastError());
        return;
    }
    Log("hooks: present=%p resize=%p", present, resize);
    MH_STATUS st = MH_Initialize();
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
        Log("hooks: MH_Initialize=%d", (int)st);
        return;
    }
    st = MH_CreateHook(present, (LPVOID)&hkPresent, (LPVOID*)&g_origPresent);
    Log("hooks: create present=%d orig=%p", (int)st, (void*)g_origPresent);
    if (st != MH_OK) return;
    st = MH_CreateHook(resize, (LPVOID)&hkResize, (LPVOID*)&g_origResize);
    Log("hooks: create resize=%d orig=%p", (int)st, (void*)g_origResize);
    if (uintptr_t base = GameBase()) {
        auto reg = [base](const char* name, uintptr_t rva, LPVOID detour, LPVOID* orig) {
            void* target = reinterpret_cast<void*>(base + rva);
            MH_STATUS s = MH_CreateHook(target, detour, orig);
            Log("hooks: create %s=%d target=%p rva=+0x%llx orig=%p", name, (int)s, target,
                (unsigned long long)rva, (void*)*orig);
        };
        reg("shoot", 0x871D40, reinterpret_cast<LPVOID>(&hkShoot), reinterpret_cast<LPVOID*>(&g_origShoot));
        reg("fired", 0x8B1640, reinterpret_cast<LPVOID>(&hkGunFired), reinterpret_cast<LPVOID*>(&g_origGunFired));
        reg("pstep", 0x86D440, reinterpret_cast<LPVOID>(&hkPlayerStep), reinterpret_cast<LPVOID*>(&g_origPlayerStep));
        reg("rocket", 0x864160, reinterpret_cast<LPVOID>(&hkFireRocket), reinterpret_cast<LPVOID*>(&g_origFireRocket));
        reg("pull", 0x86F0C0, reinterpret_cast<LPVOID>(&hkPullTrigger), reinterpret_cast<LPVOID*>(&g_origPullTrigger));
        reg("pred", 0x63C330, reinterpret_cast<LPVOID>(&hkPredictOwnShot), reinterpret_cast<LPVOID*>(&g_origPredictOwnShot));
        reg("send", 0x61DC20, reinterpret_cast<LPVOID>(&hkClientSendInput), reinterpret_cast<LPVOID*>(&g_origClientSendInput));
        reg("msg", 0x618620, reinterpret_cast<LPVOID>(&hkClientMessage), reinterpret_cast<LPVOID*>(&g_origClientMessage));
        reg("setlast", 0x6476F0, reinterpret_cast<LPVOID>(&hkSetLastShot), reinterpret_cast<LPVOID*>(&g_origSetLastShot));
        reg("play", 0x63AD80, reinterpret_cast<LPVOID>(&hkPlayShot), reinterpret_cast<LPVOID*>(&g_origPlayShot));
    } else {
        Log("hooks: game hooks skipped: GameAssembly base=0");
    }
    st = MH_EnableHook(MH_ALL_HOOKS);
    Log("hooks: enable=%d", (int)st);
    NeutralizeOldBuilds();
}

} // namespace we
