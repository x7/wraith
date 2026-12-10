#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>

namespace wraith {
extern bool debug;

class Log {
public:
    static Log& instance() {
        static Log log;

        return log;
    }

    template <typename T>
    Log& operator<<(const T& value) {
        std::lock_guard<std::mutex> lock(mutex);
        buffer << value;

        return *this;
    }

    Log& operator<<(std::ostream& (*manipulator)(std::ostream&)) {
        std::lock_guard<std::mutex> lock(mutex);
        buffer << manipulator;
        flush();

        return *this;
    }

private:
    Log() {
        if(!debug) {
            return;
        }

        const char* home = std::getenv(
#ifdef _WIN32
            "USERPROFILE"
#else
            "HOME"
#endif
        );
        std::filesystem::path folder = std::filesystem::path(home ? home : "/tmp") / ".wraith";
        std::filesystem::create_directories(folder);
        file.open(folder / "wraith.log", std::ios::out | std::ios::trunc);
    }

    void flush() {
        std::string line = buffer.str();
        buffer.str("");
        buffer.clear();

        if(!debug) {
            return;
        }

        file << line << std::flush;
        std::cout << line << std::flush;
    }

    std::mutex mutex;
    std::ofstream file;
    std::ostringstream buffer;
};
}

#define wraith_log wraith::Log::instance()
