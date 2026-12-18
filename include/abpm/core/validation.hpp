#pragma once

#include <string>

namespace abpm::core {

// Lettres ASCII, chiffres et quelques signes : ni espace, ni joker, ni caractère de shell
inline bool has_only_safe_chars(const std::string& s, const std::string& extra) {
    const std::string allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789" + extra;
    return !s.empty() && s.size() <= 255 && s.find_first_not_of(allowed) == std::string::npos;
}

// Identifiant de dépôt (ex: "fedora", "copr:copr.fedorainfracloud.org:user:projet")
inline bool is_valid_repo_id(const std::string& id) {
    return has_only_safe_chars(id, "_.:@+-") && id.front() != '-';
}

// Propriétaire Copr, avec "@" devant pour un groupe
inline bool is_valid_copr_owner(const std::string& owner) {
    std::string name = owner.starts_with('@') ? owner.substr(1) : owner;
    return has_only_safe_chars(name, "_.-") && name.front() != '-' && name.front() != '.';
}

// Projet Copr
inline bool is_valid_copr_project(const std::string& project) {
    return has_only_safe_chars(project, "_.+-") && project.front() != '-' && project.front() != '.';
}

// Adresse web d'un fichier .repo : ni espace, ni caractère de contrôle
inline bool is_valid_repo_url(const std::string& url) {
    if (!url.starts_with("https://") && !url.starts_with("http://")) return false;
    for (unsigned char c : url) {
        if (c <= 0x20 || c == 0x7f) return false;
    }
    return url.size() > url.find("://") + 3;
}

} // namespace abpm::core
