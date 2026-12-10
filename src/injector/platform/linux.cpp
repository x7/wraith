#include "platform.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

#include <sys/ptrace.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

namespace wraith::platform {
namespace {
using Markers = std::vector<const char*>;

struct Launcher {
    const char* name;
    Markers markers;
};

const std::vector<Launcher> kLaunchers = {
    {"CheatBreaker", {".cheatbreaker", "CheatBreaker", "cheatbreaker"}},
    {"OneClient", {"OneClient", "oneclient", "Polyfrost", "polyfrost"}},
    {"Badlion", {"Badlion Client/Data/jre", "versions/BLClient", "logs/blclient"}},
    {"Lunar", {"lunarclient", "lunar", "Lunar"}},
    {"LabyMod", {"LabyMod", "labymod", "laby"}},
    {"Prism", {"PrismLauncher", "prismlauncher"}},
    {"Forge", {"GradleStart", "fml", "minecraftforge", "cpw.mods"}},
    {"Vanilla", {"launchwrapper"}},
};

const Markers kMinecraftMarkers = {
    "net.minecraft",
    "GradleStart",
    "launchwrapper",
    "minecraft",
    "Minecraft",
    "LabyMod",
    "labymod",
    "OneClient",
    "oneclient",
    "Polyfrost",
    "lunarclient",
    "lunar",
    "Lunar",
};

const char* kVersions[] = {"1.8.9", "1.7.10"};
const char* kShells[] = {"sh", "bash", "dash", "zsh"};
constexpr uint64_t kReturnTrap = 0xDEAD;

bool contains_any(const std::string& text, const Markers& markers) {
    return std::any_of(markers.begin(), markers.end(), [&](const char* marker) {
        return text.find(marker) != std::string::npos;
    });
}

bool loose_match(const std::string& text, const std::string& version) {
    for(size_t pos = text.find(version); pos != std::string::npos; pos = text.find(version, pos + 1)) {
        char before = pos > 0 ? text[pos - 1] : ' ';

        if(!std::isdigit(static_cast<unsigned char>(before)) && before != '.') {
            return true;
        }
    }

    return false;
}

std::string detect_version(const std::string& cmdline) {
    for(const char* version : kVersions) {
        std::string name = version;
        const std::string markers[] = {
            "minecraft-" + name + "-client",
            "minecraft-" + name + ".jar",
            "--version " + name + " ",
            "instances/" + name + "/",
            "versions/" + name + "/",
            "forge-" + name + "-",
            "running-version=" + name + " ",
        };

        bool found = std::any_of(std::begin(markers), std::end(markers), [&](const std::string& marker) {
            return cmdline.find(marker) != std::string::npos;
        });

        if(found) {
            return version;
        }
    }

    std::string cleaned;
    std::string token;

    for(size_t i = 0; i <= cmdline.size(); i++) {
        char current = i < cmdline.size() ? cmdline[i] : ' ';

        if(current != ' ' && current != ':') {
            token += current;
            continue;
        }

        bool noise = token.find("launchwrapper") != std::string::npos || token.find("log_configs") != std::string::npos;
        cleaned += noise ? "" : token + ' ';
        token.clear();
    }

    for(const char* version : kVersions) {
        if(loose_match(cleaned, version)) {
            return version;
        }
    }

    return "";
}

std::string file_name(const std::string& path) {
    size_t slash = path.rfind('/');

    return slash == std::string::npos ? path : path.substr(slash + 1);
}

uint64_t library_base(pid_t pid, const std::string& name) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    std::string line;

    while(std::getline(maps, line)) {
        size_t dash = line.find('-');

        if(line.find(name) != std::string::npos && dash != std::string::npos) {
            return std::stoull(line.substr(0, dash), nullptr, 16);
        }
    }

    return 0;
}

bool write_memory(pid_t pid, uint64_t address, const void* data, size_t size) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);

    for(size_t i = 0; i < size; i += sizeof(long)) {
        size_t chunk = std::min(sizeof(long), size - i);
        long word = chunk < sizeof(long) ? ptrace(PTRACE_PEEKDATA, pid, address + i, nullptr) : 0;
        std::memcpy(&word, bytes + i, chunk);

        if(ptrace(PTRACE_POKEDATA, pid, address + i, word) == -1) {
            std::perror("[Wraith] POKEDATA");

            return false;
        }
    }

    return true;
}

bool call_remote(pid_t pid, uint64_t function, user_regs_struct& regs) {
    user_regs_struct call_regs = regs;
    call_regs.rip = function;
    call_regs.orig_rax = static_cast<unsigned long long>(-1);
    call_regs.rsp = ((regs.rsp - 0x2000) & ~0xFULL) - 8;

    if(!write_memory(pid, call_regs.rsp, &kReturnTrap, sizeof(kReturnTrap))) {
        return false;
    }

    if(ptrace(PTRACE_SETREGS, pid, nullptr, &call_regs) == -1) {
        return false;
    }

    ptrace(PTRACE_CONT, pid, nullptr, nullptr);

    while(true) {
        int status = 0;
        waitpid(pid, &status, 0);

        if(!WIFSTOPPED(status)) {
            return false;
        }

        int signal = WSTOPSIG(status);
        user_regs_struct current;
        ptrace(PTRACE_GETREGS, pid, nullptr, &current);

        if(signal == SIGSEGV && current.rip == kReturnTrap) {
            regs.rax = current.rax;

            return true;
        }

        ptrace(PTRACE_CONT, pid, nullptr, reinterpret_cast<void*>(static_cast<uintptr_t>(signal)));
    }
}

void restore(pid_t pid, user_regs_struct& original) {
    ptrace(PTRACE_SETREGS, pid, nullptr, &original);
    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
}

bool fail(pid_t pid, user_regs_struct& original, const char* message) {
    std::cerr << "[Wraith] " << message << std::endl;
    restore(pid, original);

    return false;
}
}

std::vector<McProcess> find_minecraft() {
    std::vector<McProcess> found;

    for(const auto& entry : std::filesystem::directory_iterator("/proc")) {
        std::string name = entry.path().filename().string();
        bool is_pid = !name.empty() && std::all_of(name.begin(), name.end(), ::isdigit);
        std::ifstream file(entry.path() / "cmdline");
        std::string cmdline;

        if(is_pid) {
            std::getline(file, cmdline);
        }

        std::string program = cmdline.substr(0, cmdline.find('\0'));
        std::string exe = program.substr(program.find_last_of('/') + 1);
        bool is_shell = std::find(std::begin(kShells), std::end(kShells), exe) != std::end(kShells);
        std::replace(cmdline.begin(), cmdline.end(), '\0', ' ');

        if(is_shell || cmdline.find("java") == std::string::npos || !contains_any(cmdline, kMinecraftMarkers)) {
            continue;
        }

        auto launcher = std::find_if(kLaunchers.begin(), kLaunchers.end(), [&](const Launcher& candidate) {
            return contains_any(cmdline, candidate.markers);
        });

        int pid = std::stoi(name);
        McProcess process{pid, launcher == kLaunchers.end() ? "" : launcher->name, detect_version(cmdline)};
        process.injected = status_active(pid) && library_base(pid, "libwraith-client") != 0;
        found.push_back(process);
    }

    return found;
}

bool inject(int pid, const std::string& library_path) {
    int status = 0;

    if(ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) == -1) {
        std::perror("[Wraith] ptrace attach");

        return false;
    }

    waitpid(pid, &status, 0);
    user_regs_struct original;

    if(!WIFSTOPPED(status) || ptrace(PTRACE_GETREGS, pid, nullptr, &original) == -1) {
        std::cerr << "[Wraith] Failed to attach to process " << pid << std::endl;
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);

        return false;
    }

    void* local_dlopen = dlsym(RTLD_DEFAULT, "dlopen");
    Dl_info info;
    std::string libc_name = local_dlopen && dladdr(local_dlopen, &info) ? file_name(info.dli_fname) : "";
    uint64_t local_base = libc_name.empty() ? 0 : library_base(getpid(), libc_name);
    uint64_t remote_base = libc_name.empty() ? 0 : library_base(pid, libc_name);

    if(local_base == 0 || remote_base == 0) {
        return fail(pid, original, "Failed to resolve dlopen in target");
    }

    uint64_t remote_dlopen = remote_base + (reinterpret_cast<uint64_t>(local_dlopen) - local_base);
    uint64_t path_address = (original.rsp - 0x1000) & ~0xFULL;

    if(!write_memory(pid, path_address, library_path.c_str(), library_path.size() + 1)) {
        return fail(pid, original, "Failed to write library path");
    }

    user_regs_struct regs = original;
    regs.rdi = path_address;
    regs.rsi = RTLD_NOW;

    if(!call_remote(pid, remote_dlopen, regs) || regs.rax == 0) {
        return fail(pid, original, "dlopen failed in target");
    }

    std::cout << "[Wraith] Library loaded" << std::endl;

    void* local_dlsym = dlsym(RTLD_DEFAULT, "dlsym");
    bool same_library = local_dlsym && dladdr(local_dlsym, &info) && file_name(info.dli_fname) == libc_name;
    uint64_t remote_dlsym = remote_base + (reinterpret_cast<uint64_t>(local_dlsym) - local_base);
    uint64_t name_address = path_address + ((library_path.size() + 16) & ~0xFULL);
    const char init_name[] = "wraith_init";
    regs.rdi = regs.rax;
    regs.rsi = name_address;
    bool resolved = same_library && write_memory(pid, name_address, init_name, sizeof(init_name)) && call_remote(pid, remote_dlsym, regs);
    uint64_t remote_init = resolved ? regs.rax : 0;
    regs = original;

    if(remote_init == 0) {
        std::cerr << "[Wraith] wraith_init not found, relying on the library constructor" << std::endl;
    }

    if(remote_init != 0 && !call_remote(pid, remote_init, regs)) {
        std::cerr << "[Wraith] wraith_init call failed" << std::endl;
    }

    restore(pid, original);

    return true;
}

std::string executable_path() {
    return std::filesystem::canonical("/proc/self/exe").string();
}

std::string injection_error() {
    return "Injection failed. Check ptrace_scope or debugger permissions.";
}
}
