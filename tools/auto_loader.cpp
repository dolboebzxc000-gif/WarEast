// v14 standalone launcher: embeds wareast_esp.dll (RCDATA 101), waits for
// WarEast Warfare.exe, extracts the DLL to %TEMP%\wareast\v14\<hash>\wareast_esp.dll
// and injects it with CreateRemoteThread(LoadLibraryW). The \wareast\v14\ path is
// required by NeutralizeOldBuilds() for old-build detection; the hash subfolder
// keeps rebuilds from reusing an already-loaded module without a game restart.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr WORD kDllResourceId = 101;
constexpr wchar_t kGameExe[] = L"WarEast Warfare.exe";
constexpr wchar_t kDllName[] = L"wareast_esp.dll";
constexpr wchar_t kBuildTag[] = L"v14";

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

uint64_t Fnv1a64(const uint8_t* data, size_t size) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < size; ++i) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

bool EnsureDir(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool FileHasSize(const std::wstring& path, DWORD size) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    return fad.nFileSizeHigh == 0 && fad.nFileSizeLow == size;
}

bool WriteDllToDisk(const void* data, DWORD size, const std::wstring& dllPath) {
    if (FileHasSize(dllPath, size)) return true;

    const std::wstring tmp = dllPath + L".tmp" + std::to_wstring(GetCurrentProcessId());
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        std::printf("Не удалось создать %s: ошибка %lu\n", Utf8(tmp).c_str(), GetLastError());
        return false;
    }
    const uint8_t* p = static_cast<const uint8_t*>(data);
    DWORD left = size;
    bool ok = true;
    while (left > 0) {
        DWORD wrote = 0;
        const DWORD chunk = left > 0x100000 ? 0x100000 : left;
        if (!WriteFile(h, p, chunk, &wrote, nullptr) || wrote == 0) {
            std::printf("Ошибка записи DLL: %lu\n", GetLastError());
            ok = false;
            break;
        }
        p += wrote;
        left -= wrote;
    }
    if (ok) FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }

    if (!MoveFileExW(tmp.c_str(), dllPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD err = GetLastError();
        // Same hash => same bytes; an already-existing file with the right size is fine
        // (it may be locked by another process that already loaded this exact build).
        if (FileHasSize(dllPath, size)) {
            DeleteFileW(tmp.c_str());
            return true;
        }
        std::printf("Не удалось переименовать DLL (%lu): %s -> %s\n", err,
                    Utf8(tmp).c_str(), Utf8(dllPath).c_str());
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

DWORD FindGamePid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, kGameExe) == 0) {
            pid = pe.th32ProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return pid;
}

bool ProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return GetLastError() != ERROR_INVALID_PARAMETER;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

bool ModuleLoaded(DWORD pid, const wchar_t* moduleName, uintptr_t* baseOut = nullptr,
                  const std::wstring* fullPath = nullptr) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
        const bool match = fullPath ? (_wcsicmp(me.szExePath, fullPath->c_str()) == 0)
                                    : (_wcsicmp(me.szModule, moduleName) == 0);
        if (match) {
            if (baseOut) *baseOut = reinterpret_cast<uintptr_t>(me.modBaseAddr);
            found = true;
            break;
        }
    }
    CloseHandle(snap);
    return found;
}

bool WaitForGameAssembly(DWORD pid) {
    bool announced = false;
    for (int i = 0; i < 240; ++i) { // up to 120 s
        if (!ProcessAlive(pid)) return false;
        if (ModuleLoaded(pid, L"GameAssembly.dll")) return true;
        if (!announced) {
            std::printf("Жду загрузки GameAssembly.dll в PID %lu...\n", pid);
            announced = true;
        }
        Sleep(500);
    }
    std::printf("GameAssembly.dll не появился за 120 с — инжекчу как есть.\n");
    return true;
}

bool InjectDll(DWORD pid, const std::wstring& dllPath, uintptr_t& baseOut, bool& alreadyLoaded) {
    alreadyLoaded = false;
    if (ModuleLoaded(pid, kDllName, &baseOut, &dllPath)) {
        alreadyLoaded = true;
        return true;
    }

    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                               PROCESS_VM_WRITE | PROCESS_VM_READ,
                           FALSE, pid);
    if (!h) {
        std::printf("OpenProcess(%lu) не удался: ошибка %lu\n", pid, GetLastError());
        return false;
    }

    const SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        std::printf("VirtualAllocEx не удался: ошибка %lu\n", GetLastError());
        CloseHandle(h);
        return false;
    }
    if (!WriteProcessMemory(h, remote, dllPath.c_str(), bytes, nullptr)) {
        std::printf("WriteProcessMemory не удался: ошибка %lu\n", GetLastError());
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLibraryW = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(k32, "LoadLibraryW"));
    if (!loadLibraryW) {
        std::printf("LoadLibraryW в kernel32 не найден\n");
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }

    HANDLE th = CreateRemoteThread(h, nullptr, 0, loadLibraryW, remote, 0, nullptr);
    if (!th) {
        std::printf("CreateRemoteThread не удался: ошибка %lu\n", GetLastError());
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return false;
    }

    const DWORD wait = WaitForSingleObject(th, 15000);
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    CloseHandle(th);
    VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    CloseHandle(h);

    if (wait == WAIT_TIMEOUT) {
        std::printf("LoadLibraryW не завершился за 15 с\n");
    }

    for (int i = 0; i < 20; ++i) {
        if (ModuleLoaded(pid, kDllName, &baseOut, &dllPath)) return true;
        Sleep(50);
    }
    if (exitCode == 0) std::printf("LoadLibraryW вернул NULL (DllMain не загрузился?)\n");
    std::printf("Модуль %s не найден в PID %lu после инжекта (exit=0x%lx)\n",
                Utf8(kDllName).c_str(), pid, exitCode);
    return false;
}

bool IsOwnConsole() {
    DWORD pids[4]{};
    const DWORD n = GetConsoleProcessList(pids, 4);
    return n <= 1;
}

void PauseOnFailure() {
    if (!IsOwnConsole()) return;
    std::printf("\nНажмите Enter для выхода...");
    std::fflush(stdout);
    (void)std::getchar();
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("WarEast %s — автоинжектор (один exe, DLL внутри)\n", Utf8(kBuildTag).c_str());

    HMODULE self = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(kDllResourceId), MAKEINTRESOURCEW(10));
    if (!res) {
        std::printf("ОШИБКА: в exe нет ресурса DLL (код %lu)\n", GetLastError());
        PauseOnFailure();
        return 1;
    }
    const DWORD dllSize = SizeofResource(self, res);
    HGLOBAL resHandle = LoadResource(self, res);
    const void* dllData = resHandle ? LockResource(resHandle) : nullptr;
    if (!dllData || dllSize == 0) {
        std::printf("ОШИБКА: не удалось прочитать ресурс DLL\n");
        PauseOnFailure();
        return 1;
    }

    wchar_t tmp[MAX_PATH]{};
    const DWORD tmpLen = GetTempPathW(MAX_PATH, tmp);
    if (tmpLen == 0 || tmpLen >= MAX_PATH) {
        std::printf("ОШИБКА: GetTempPathW (%lu)\n", GetLastError());
        PauseOnFailure();
        return 1;
    }
    std::wstring tempDir(tmp, tmpLen);
    if (!tempDir.empty() && tempDir.back() != L'\\') tempDir.push_back(L'\\');

    wchar_t hashBuf[32]{};
    const uint64_t hash = Fnv1a64(static_cast<const uint8_t*>(dllData), dllSize);
    std::swprintf(hashBuf, 32, L"%016llx", static_cast<unsigned long long>(hash));

    const std::wstring rootDir = tempDir + L"wareast";
    const std::wstring verDir = rootDir + L"\\" + kBuildTag;
    const std::wstring buildDir = verDir + L"\\" + hashBuf;
    const std::wstring dllPath = buildDir + L"\\" + kDllName;

    if (!EnsureDir(rootDir) || !EnsureDir(verDir) || !EnsureDir(buildDir)) {
        std::printf("ОШИБКА: не удалось создать каталог %s (код %lu)\n",
                    Utf8(buildDir).c_str(), GetLastError());
        PauseOnFailure();
        return 1;
    }
    if (!WriteDllToDisk(dllData, dllSize, dllPath)) {
        PauseOnFailure();
        return 1;
    }
    std::printf("DLL: %s (%lu байт, hash=%s)\n", Utf8(dllPath).c_str(), dllSize,
                Utf8(hashBuf).c_str());

    bool waitingMsg = false;
    for (;;) {
        DWORD pid = FindGamePid();
        if (!pid) {
            if (!waitingMsg) {
                std::printf("Жду запуск WarEast Warfare.exe (можно запускать игру сейчас)...\n");
                waitingMsg = true;
            }
            Sleep(500);
            continue;
        }
        waitingMsg = false;
        std::printf("Нашёл WarEast Warfare.exe: PID %lu\n", pid);

        if (!WaitForGameAssembly(pid)) {
            std::printf("Процесс завершился до инжекта, жду снова...\n");
            Sleep(500);
            continue;
        }

        uintptr_t base = 0;
        bool already = false;
        if (!InjectDll(pid, dllPath, base, already)) {
            if (!ProcessAlive(pid)) {
                std::printf("Игра закрылась во время инжекта, жду снова...\n");
                Sleep(500);
                continue;
            }
            PauseOnFailure();
            return 1;
        }

        if (already) {
            std::printf("УСПЕХ: этот же билд уже загружен в PID %lu (base=0x%llx), повторный инжект не нужен.\n",
                        pid, static_cast<unsigned long long>(base));
        } else {
            std::printf("УСПЕХ: v14 заинжекчен в PID %lu, модуль base=0x%llx\n",
                        pid, static_cast<unsigned long long>(base));
        }
        std::printf("Лог: %s\n", Utf8(tempDir + L"wareast_esp.log").c_str());
        std::printf("В игре: Insert — меню, F1 — ESP, F2 — тимчек, F3 — silent aim.\n");
        Sleep(1200);
        return 0;
    }
}
