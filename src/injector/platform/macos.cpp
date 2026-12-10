#include "platform.h"

#include <Security/Security.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <libproc.h>
#include <spawn.h>
#include <string>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace fs = std::filesystem;

namespace {
thread_local std::string last_error;

struct TempFile {
    std::string path;
    int descriptor;

    explicit TempFile(const char* pattern) : path(pattern), descriptor(mkstemp(path.data())) {
    }

    ~TempFile() {
        if(descriptor >= 0) {
            close(descriptor);
            unlink(path.c_str());
        }
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
};

std::string quote_string(const std::string& value) {
    std::string quoted = "\"";

    for(unsigned char character : value) {
        if(character == '\\' || character == '"') {
            quoted += '\\';
        }

        if(character < 32 || character >= 127) {
            char escape[5];
            std::snprintf(escape, sizeof(escape), "\\%03o", character);
            quoted += escape;
        } else {
            quoted += character;
        }
    }

    return quoted + "\"";
}

bool allows_debugger(int pid) {
    CFNumberRef process_id = CFNumberCreate(nullptr, kCFNumberIntType, &pid);
    const void* attribute_name = kSecGuestAttributePid;
    const void* attribute_value = process_id;
    CFDictionaryRef attributes =
        CFDictionaryCreate(nullptr, &attribute_name, &attribute_value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    SecCodeRef process_code = nullptr;
    CFDictionaryRef signing_info = nullptr;
    bool allowed = true;

    if(SecCodeCopyGuestWithAttributes(nullptr, attributes, kSecCSDefaultFlags, &process_code) == errSecSuccess &&
        SecCodeCopySigningInformation(process_code, kSecCSSigningInformation, &signing_info) == errSecSuccess) {
        auto flags = static_cast<CFNumberRef>(CFDictionaryGetValue(signing_info, kSecCodeInfoFlags));
        auto entitlements = static_cast<CFDictionaryRef>(CFDictionaryGetValue(signing_info, kSecCodeInfoEntitlementsDict));
        uint32_t signing_flags = 0;

        if(flags) {
            CFNumberGetValue(flags, kCFNumberSInt32Type, &signing_flags);
        }

        bool debug_enabled =
            entitlements && CFDictionaryGetValue(entitlements, CFSTR("com.apple.security.get-task-allow")) == kCFBooleanTrue;
        allowed = !(signing_flags & kSecCodeSignatureRuntime) || debug_enabled;
    }

    if(signing_info) {
        CFRelease(signing_info);
    }

    if(process_code) {
        CFRelease(process_code);
    }

    CFRelease(attributes);
    CFRelease(process_id);
    return allowed;
}

std::string debugger_script(const std::string& library_path) {
    std::string load_expression = "(void*)dlopen(" + quote_string(library_path) + ", 2)";
    std::string python = "load_expression = " + quote_string(load_expression) + "\n";
    python += R"PYTHON(import lldb
import os
import sys

process = lldb.debugger.GetSelectedTarget().GetProcess()
exit_code = 1

def evaluate(expression):
    frame = process.GetSelectedThread().GetFrameAtIndex(0)
    result = frame.EvaluateExpression(expression)
    if not result.GetError().Success():
        raise RuntimeError(str(result.GetError()))
    return result.GetValueAsUnsigned()

try:
    library = evaluate(load_expression)
    if not library:
        raise RuntimeError("dlopen could not load the client library")
    entrypoint = evaluate('(void*)dlsym((void*)%d, "wraith_init")' % library)
    if not entrypoint:
        raise RuntimeError("wraith_init was not found in the client library")
    evaluate('(int)(((void(*)())%d)(), 1)' % entrypoint)
    print("Wraith: initialized")
    exit_code = 0
except Exception as error:
    print("error: " + str(error))
finally:
    process.Detach()
    sys.stdout.flush()
    sys.stderr.flush()

os._exit(exit_code)
)PYTHON";
    return "script exec(" + quote_string(python) + ")\n";
}

bool run_debugger(int pid, const std::string& library_path) {
    TempFile script_file("/tmp/wraith-lldb-XXXXXX");
    TempFile output_file("/tmp/wraith-lldb-output-XXXXXX");

    if(script_file.descriptor < 0 || output_file.descriptor < 0) {
        last_error = "Unable to create debugger files.";
        return false;
    }

    std::ofstream script(script_file.path);
    script << debugger_script(library_path);
    script.close();

    if(!script) {
        last_error = "Unable to write debugger script.";
        return false;
    }

    std::string process_id = std::to_string(pid);
    const char* arguments[] = {
        "lldb", "--batch", "--no-lldbinit", "--attach-pid", process_id.c_str(), "--source", script_file.path.c_str(), nullptr};
    posix_spawn_file_actions_t file_actions;
    posix_spawn_file_actions_init(&file_actions);
    posix_spawn_file_actions_adddup2(&file_actions, output_file.descriptor, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&file_actions, output_file.descriptor, STDERR_FILENO);
    posix_spawn_file_actions_addclose(&file_actions, output_file.descriptor);

    pid_t debugger_pid = -1;
    int spawn_error = posix_spawn(&debugger_pid, "/usr/bin/lldb", &file_actions, nullptr, const_cast<char**>(arguments), environ);
    posix_spawn_file_actions_destroy(&file_actions);

    if(spawn_error) {
        last_error = "Unable to start LLDB. Install Xcode Command Line Tools.";
        return false;
    }

    int exit_status = 0;

    while(waitpid(debugger_pid, &exit_status, 0) < 0) {
        if(errno != EINTR) {
            last_error = "Unable to read debugger exit status.";
            return false;
        }
    }

    std::ifstream output(output_file.path);
    std::string message((std::istreambuf_iterator<char>(output)), std::istreambuf_iterator<char>());
    std::cerr << message;

    if(!WIFEXITED(exit_status) || WEXITSTATUS(exit_status) != 0) {
        size_t error_start = message.find("error:");
        last_error = error_start == std::string::npos ? "Debugger failed. Check debugger access and the target architecture."
                                                      : message.substr(error_start, 1600);
        return false;
    }

    return true;
}

bool wait_for_overlay(int pid) {
    for(int attempt = 0; attempt < 100; attempt++) {
        std::string status = wraith::platform::read_status(pid);

        if(status == "ready") {
            return true;
        }

        if(!status.empty() && status != "starting" && status != "unloaded") {
            last_error = status;
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    last_error = "Library loaded, but no overlay frame was rendered. Restore the Minecraft window and try again.";
    return false;
}

bool written_since_start(int pid) {
    proc_bsdinfo info{};
    struct stat file_info{};

    if(stat(wraith::platform::status_path(pid).c_str(), &file_info) != 0) {
        return false;
    }

    if(proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info)) {
        return false;
    }

    return static_cast<uint64_t>(file_info.st_mtime) >= info.pbi_start_tvsec;
}

std::string process_arguments(int pid) {
    int query[] = {CTL_KERN, KERN_PROCARGS2, pid};
    size_t buffer_size = 0;

    if(sysctl(query, 3, nullptr, &buffer_size, nullptr, 0) != 0 || buffer_size <= sizeof(int)) {
        return "";
    }

    std::vector<char> buffer(buffer_size);

    if(sysctl(query, 3, buffer.data(), &buffer_size, nullptr, 0) != 0) {
        return "";
    }

    int argument_count = 0;
    std::memcpy(&argument_count, buffer.data(), sizeof(argument_count));
    size_t position = sizeof(argument_count);

    while(position < buffer_size && buffer[position]) {
        position++;
    }

    while(position < buffer_size && !buffer[position]) {
        position++;
    }

    std::string command;

    for(int argument = 0; argument < argument_count && position < buffer_size; argument++) {
        while(position < buffer_size && buffer[position]) {
            command += buffer[position++];
        }

        command += ' ';
        position++;
    }

    std::transform(command.begin(), command.end(), command.begin(), [](unsigned char character) {
        return std::tolower(character);
    });

    return command;
}

std::string launcher_name(const std::string& command) {
    const std::pair<const char*, const char*> launchers[] = {{"lunar", "Lunar"}, {"badlion", "Badlion"}, {"cheatbreaker", "CheatBreaker"},
        {"oneclient", "OneClient"}, {"labymod", "LabyMod"}, {"forge", "Forge"}, {"prism", "Prism"}};

    for(const auto& launcher : launchers) {
        if(command.find(launcher.first) != std::string::npos) {
            return launcher.second;
        }
    }

    return "Vanilla";
}

std::string game_version(const std::string& command) {
    for(const char* version : {"1.8.9", "1.7.10"}) {
        if(command.find(version) != std::string::npos) {
            return version;
        }
    }

    return "";
}
}

namespace wraith::platform {
std::string executable_path() {
    char path[PROC_PIDPATHINFO_MAXSIZE] = {};

    if(proc_pidpath(getpid(), path, sizeof(path)) <= 0) {
        return "";
    }

    return path;
}

std::string injection_error() {
    return last_error;
}

bool inject(int pid, const std::string& library_path) {
    last_error.clear();

    if(!allows_debugger(pid)) {
        last_error = "This Java runtime blocks debugger attachment. Use a debug-enabled Java runtime, then restart Minecraft.";
        return false;
    }

    if(!run_debugger(pid, library_path)) {
        return false;
    }

    return wait_for_overlay(pid);
}

std::vector<McProcess> find_minecraft() {
    std::vector<McProcess> processes;
    int capacity = proc_listallpids(nullptr, 0);

    if(capacity <= 0) {
        return processes;
    }

    std::vector<pid_t> process_ids(capacity + 128);
    int process_count = proc_listallpids(process_ids.data(), static_cast<int>(process_ids.size() * sizeof(pid_t)));

    for(int index = 0; index < process_count && index < static_cast<int>(process_ids.size()); index++) {
        int pid = process_ids[index];
        char path[PROC_PIDPATHINFO_MAXSIZE] = {};

        if(proc_pidpath(pid, path, sizeof(path)) <= 0 || fs::path(path).filename() != "java") {
            continue;
        }

        std::string command = process_arguments(pid);
        bool minecraft = command.find("minecraft") != std::string::npos || command.find("lunar") != std::string::npos ||
                         command.find("badlion") != std::string::npos;

        if(minecraft) {
            McProcess process{pid, launcher_name(command), game_version(command)};
            process.injected = status_active(pid) && written_since_start(pid);
            processes.push_back(process);
        }
    }

    std::sort(processes.begin(), processes.end(), [](const McProcess& first, const McProcess& second) {
        return first.pid < second.pid;
    });

    return processes;
}
}
