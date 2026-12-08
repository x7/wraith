#pragma once

#include <ctime>
#include <map>
#include <string>
#include <vector>

namespace wraith {
class ConfigManager {
public:
    static ConfigManager& instance();

    bool save(const std::string& name);
    bool load(const std::string& name);
    bool remove(const std::string& name);

    const std::vector<std::string>& list_profiles();

    void refresh_profiles() {
        profiles_dirty = true;
    }

    const std::string& current() const {
        return current_profile;
    }

    void open_profiles_folder();
    std::time_t profile_modified(const std::string& name);

    int profile_bind(const std::string& name);
    void set_profile_bind(const std::string& name, int key);
    std::string profile_for_bind(int key);

    const std::map<std::string, int>& profile_binds() const {
        return binds;
    }

private:
    ConfigManager();

    std::string profiles_dir();
    std::string profile_path(const std::string& name);

    std::string current_profile;
    std::vector<std::string> profile_cache;
    bool profiles_dirty = true;
    std::map<std::string, int> binds;
};
}
