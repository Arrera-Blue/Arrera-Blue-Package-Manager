#pragma once

#include <cctype>
#include <filesystem>
#include <string>

namespace abpm::core {

// Transforme un nom tiré d'un fichier en nom d'application sûr.
// Renvoie une chaîne vide si rien d'utilisable ne reste (ex: "..").
inline std::string sanitize_app_name(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        bool is_ascii_alnum = c < 128 && std::isalnum(c);
        if (is_ascii_alnum || c == '.' || c == '_' || c == '+' || c == '-' || c == ' ') {
            out += static_cast<char>(std::tolower(c));
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
    }

    // Le nom doit commencer par une lettre ou un chiffre
    size_t start = out.find_first_of("abcdefghijklmnopqrstuvwxyz0123456789");
    if (start == std::string::npos) return "";
    out.erase(0, start);

    // Et ne pas finir par un séparateur
    out.erase(out.find_last_not_of(" .-_") + 1);
    return out;
}

// Vérifie que target est un élément placé directement dans base
inline bool is_direct_child(const std::filesystem::path& base, const std::filesystem::path& target) {
    auto b = base.lexically_normal();
    auto t = target.lexically_normal();
    return !t.filename().empty() && t.parent_path() == b;
}

} // namespace abpm::core