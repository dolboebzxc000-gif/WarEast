#include <windows.h>

#include "log.hpp"
#include "game.hpp"
#include "hook.hpp"

namespace {
HMODULE g_self = nullptr;

DWORD WINAPI InitThread(LPVOID) {
    we::Log("dll[%s]: attached base=%p pid=%lu", we::BuildTag(), (void*)g_self, (unsigned long)GetCurrentProcessId());
    bool game = false;
    for (int i = 0; i < 360; ++i) {
        if (we::InitGame()) {
            game = true;
            break;
        }
        Sleep(500);
    }
    if (!game) we::Log("dll: GameAssembly.dll not found or IL2CPP not ready, ESP will stay idle");
    we::InstallHooks();
    we::Log("dll: init thread done");
    return 0;
}
} // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod;
        DisableThreadLibraryCalls(mod);
        HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
