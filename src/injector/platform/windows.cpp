#include "platform.h"
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>

namespace wraith::platform {
namespace {
thread_local std::string last_error;
std::string error(const char* operation) {
    DWORD code = GetLastError();
    return std::string(operation) + " failed (Windows error " + std::to_string(code) + ").";
}
struct Handle {
    HANDLE value;
    ~Handle() {
        if(value && value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }
};
struct WindowSearch {
    DWORD pid;
    std::wstring title;
};
BOOL CALLBACK find_window(HWND window, LPARAM data) {
    auto& search = *reinterpret_cast<WindowSearch*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if(pid != search.pid || !IsWindowVisible(window)) {
        return TRUE;
    }
    wchar_t title[1024]{};
    GetWindowTextW(window, title, 1024);
    if(title[0]) {
        search.title = title;
    }
    return TRUE;
}
}
std::string executable_path() {
    wchar_t path[32768]{};
    DWORD length = GetModuleFileNameW(nullptr, path, 32768);
    return std::filesystem::path(std::wstring(path, length)).string();
}
std::string injection_error() {
    return last_error;
}
std::vector<McProcess> find_minecraft() {
    std::vector<McProcess> found;
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    PROCESSENTRY32W entry{sizeof(entry)};
    for(BOOL ok = Process32FirstW(snapshot.value, &entry); ok; ok = Process32NextW(snapshot.value, &entry)) {
        std::wstring name = entry.szExeFile;
        std::transform(name.begin(), name.end(), name.begin(), towlower);
        if(name != L"javaw.exe" && name != L"java.exe") {
            continue;
        }
        WindowSearch search{entry.th32ProcessID, {}};
        EnumWindows(find_window, reinterpret_cast<LPARAM>(&search));
        std::wstring title = search.title;
        std::transform(title.begin(), title.end(), title.begin(), towlower);
        const std::pair<const wchar_t*, const char*> clients[] = {{L"lunar", "Lunar"}, {L"badlion", "Badlion"},
            {L"cheatbreaker", "CheatBreaker"}, {L"oneclient", "OneClient"}, {L"labymod", "LabyMod"}, {L"forge", "Forge"},
            {L"minecraft", "Vanilla"}};
        std::string launcher;
        for(auto [keyword, label] : clients) {
            if(title.find(keyword) != std::wstring::npos) {
                launcher = label;
                break;
            }
        }
        if(launcher.empty()) {
            continue;
        }
        std::string version = title.find(L"1.7.10") != std::wstring::npos  ? "1.7.10"
                              : title.find(L"1.8.9") != std::wstring::npos ? "1.8.9"
                                                                           : "Unknown";
        int pid = static_cast<int>(entry.th32ProcessID);
        found.push_back({pid, launcher, version, status_active(pid)});
    }
    return found;
}
bool inject(int pid, const std::string& library_path) {
    last_error.clear();
    Handle process{OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid)};
    if(!process.value) {
        last_error = error("Opening game");
        return false;
    }
    BOOL target_wow = FALSE, self_wow = FALSE;
    if(!IsWow64Process(process.value, &target_wow) || !IsWow64Process(GetCurrentProcess(), &self_wow)) {
        last_error = error("Checking JVM architecture");
        return false;
    }
    if(target_wow != self_wow) {
        last_error = "The injector and JVM must both be 64-bit.";
        return false;
    }
    // Resolve the function's owning module because Kernel32 exports can forward to KernelBase.
    auto loader = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HMODULE owner = nullptr;
    if(!loader || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                      reinterpret_cast<LPCWSTR>(loader), &owner)) {
        last_error = error("Resolving DLL loader");
        return false;
    }
    wchar_t owner_path[32768]{};
    GetModuleFileNameW(owner, owner_path, 32768);
    auto owner_name = std::filesystem::path(owner_path).filename().wstring();
    Handle modules{CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)};
    MODULEENTRY32W module{sizeof(module)};
    uintptr_t remote_loader = 0;
    for(BOOL ok = Module32FirstW(modules.value, &module); ok; ok = Module32NextW(modules.value, &module)) {
        if(_wcsicmp(module.szModule, owner_name.c_str()) == 0) {
            remote_loader =
                reinterpret_cast<uintptr_t>(module.modBaseAddr) + reinterpret_cast<uintptr_t>(loader) - reinterpret_cast<uintptr_t>(owner);
            break;
        }
    }
    if(!remote_loader) {
        last_error = "Could not locate the DLL loader in the game.";
        return false;
    }
    std::wstring path = std::filesystem::absolute(library_path).wstring();
    size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    void* remote_path = VirtualAllocEx(process.value, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if(!remote_path) {
        last_error = error("Allocating DLL path");
        return false;
    }
    if(!WriteProcessMemory(process.value, remote_path, path.c_str(), bytes, nullptr)) {
        last_error = error("Writing DLL path");
        VirtualFreeEx(process.value, remote_path, 0, MEM_RELEASE);
        return false;
    }
    std::error_code ignored;
    std::filesystem::remove(status_path(pid), ignored);
    Handle thread{
        CreateRemoteThread(process.value, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_loader), remote_path, 0, nullptr)};
    if(!thread.value) {
        last_error = error("Loading client");
        VirtualFreeEx(process.value, remote_path, 0, MEM_RELEASE);
        return false;
    }
    DWORD wait = WaitForSingleObject(thread.value, 30000);
    if(wait != WAIT_OBJECT_0) {
        last_error = "DLL loading timed out. Restart the game before retrying.";
        return false; // The running loader still owns its path buffer.
    }
    VirtualFreeEx(process.value, remote_path, 0, MEM_RELEASE);
    DWORD result = 0;
    if(!GetExitCodeThread(thread.value, &result) || !result) {
        last_error = "Windows could not load the client DLL.";
        return false;
    }
    // Explicit initialization also supports re-injection after the overlay has unloaded.
    HMODULE local = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    auto start = local ? GetProcAddress(local, "wraith_start") : nullptr;
    uintptr_t offset = start ? reinterpret_cast<uintptr_t>(start) - reinterpret_cast<uintptr_t>(local) : 0;
    if(local) {
        FreeLibrary(local);
    }
    Handle loaded_modules{CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid)};
    MODULEENTRY32W loaded{sizeof(loaded)};
    uintptr_t remote_start = 0;
    for(BOOL ok = Module32FirstW(loaded_modules.value, &loaded); ok && offset; ok = Module32NextW(loaded_modules.value, &loaded)) {
        if(_wcsicmp(loaded.szExePath, path.c_str()) == 0) {
            remote_start = reinterpret_cast<uintptr_t>(loaded.modBaseAddr) + offset;
            break;
        }
    }
    if(remote_start) {
        Handle initialize{
            CreateRemoteThread(process.value, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_start), nullptr, 0, nullptr)};
        if(!initialize.value) {
            last_error = error("Starting client");
            return false;
        }
        WaitForSingleObject(initialize.value, 5000);
    }
    for(int attempt = 0; attempt < 150; ++attempt) {
        std::string status = read_status(pid);
        if(status == "ready") {
            return true;
        }
        if(!status.empty() && status != "starting") {
            last_error = status;
            return false;
        }
        Sleep(100);
    }
    last_error = "Client loaded, but no rendered frame was reported within 15 seconds.";
    return false;
}
}
