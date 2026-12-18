#pragma once

#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace abpm::core {

// Le chemin existe-t-il, même sous forme de lien cassé ?
inline bool path_is_taken(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(p, ec));
}

// Vrai si link est un lien symbolique qui pointe dans app_dir
inline bool is_link_into(const std::filesystem::path& link, const std::filesystem::path& app_dir) {
    std::error_code ec;
    auto target = std::filesystem::read_symlink(link, ec);
    if (ec) return false;
    auto rel = (link.parent_path() / target).lexically_normal().lexically_relative(app_dir.lexically_normal());
    return !rel.empty() && *rel.begin() != "..";
}

// Vrai si une commande de ce nom existe ailleurs que dans bin_dir
inline bool command_exists_elsewhere(const std::string& name, const std::filesystem::path& bin_dir) {
    std::vector<std::filesystem::path> dirs = {
        "/usr/bin", "/usr/sbin", "/bin", "/sbin", "/usr/local/bin", "/usr/local/sbin"
    };
    const char* env_path = std::getenv("PATH");
    std::stringstream ss(env_path ? env_path : "");
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (!dir.empty()) dirs.emplace_back(dir);
    }
    for (const auto& d : dirs) {
        std::error_code ec;
        if (d == bin_dir || std::filesystem::equivalent(d, bin_dir, ec)) continue;
        if (path_is_taken(d / name)) return true;
    }
    return false;
}

// Choisit un nom de lanceur qui ne remplace ni ne masque celui d'une autre application
inline std::filesystem::path choose_desktop_path(const std::filesystem::path& desktop_dir,
                                                 const std::string& app_name,
                                                 const std::string& filename) {
    const std::vector<std::filesystem::path> dirs = {
        desktop_dir,
        "/usr/share/applications",
        "/usr/local/share/applications",
        "/var/lib/flatpak/exports/share/applications"
    };
    for (const auto& d : dirs) {
        if (path_is_taken(d / filename)) {
            return desktop_dir / ("abpm-" + app_name + "-" + filename);
        }
    }
    return desktop_dir / filename;
}

} // namespace abpm::core