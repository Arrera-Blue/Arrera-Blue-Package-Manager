#pragma once

#include <string>

namespace abpm::config {

class ConfigBackend {
public:
    // Récupère une valeur de configuration (ex: "auto-update")
    static std::string get(const std::string& key);

    // Définit une valeur de configuration
    static bool set(const std::string& key, const std::string& value);

    // Réglages des mises à jour automatiques, au format JSON pour Blue Hub
    static std::string to_json();
};

} // namespace abpm::config
