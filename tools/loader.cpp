// Tiny injector: CreateRemoteThread(LoadLibraryA(dll)) in the target pid.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: wareast_loader <pid> <path-to-dll>\n");
        return 2;
    }
    const DWORD pid = (DWORD)std::strtoul(argv[1], nullptr, 10);
    if (!pid) {
        std::printf("bad pid\n");
        return 2;
    }
    char full[MAX_PATH * 4]{};
    if (!GetFullPathNameA(argv[2], MAX_PATH * 4, full, nullptr)) {
        std::printf("GetFullPathName failed err=%lu\n", GetLastError());
        return 1;
    }
    HANDLE h = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                               PROCESS_VM_WRITE | PROCESS_VM_READ,
                           FALSE, pid);
    if (!h) {
        std::printf("OpenProcess(%lu) failed err=%lu\n", (unsigned long)pid, GetLastError());
        return 1;
    }
    const SIZE_T bytes = std::strlen(full) + 1;
    void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        std::printf("VirtualAllocEx failed err=%lu\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    if (!WriteProcessMemory(h, remote, full, bytes, nullptr)) {
        std::printf("WriteProcessMemory failed err=%lu\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    LPTHREAD_START_ROUTINE loadLib = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryA");
    HANDLE th = CreateRemoteThread(h, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!th) {
        std::printf("CreateRemoteThread failed err=%lu\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    WaitForSingleObject(th, 10000);
    DWORD code = 0;
    GetExitCodeThread(th, &code);
    std::printf("injected: pid=%lu module=0x%lx\n", (unsigned long)pid, (unsigned long)code);
    CloseHandle(th);
    VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    CloseHandle(h);
    return code ? 0 : 1;
}
