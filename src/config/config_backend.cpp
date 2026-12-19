#include "abpm/config/config_backend.hpp"
#include "abpm/core/logger.hpp"
#include "abpm/core/process.hpp"
#include "abpm/core/validation.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>
#include <vector>

namespace abpm::config {

namespace fs = std::filesystem;
using core::Logger;

namespace {

const std::string KEY_AUTO_UPDATE = "auto-update";
const std::string KEY_FREQUENCY = "auto-update-frequency";
const std::string TIMER = "abpm-auto-update.timer";
const std::vector<std::string> FREQUENCIES = {"daily", "weekly", "monthly"};

const fs::path SYSTEM_CONFIG = "/etc/abpm/abpm.conf";
const fs::path TIMER_OVERRIDE = "/etc/systemd/system/abpm-auto-update.timer.d/frequency.conf";

fs::path user_config_path() {
    const char* home = std::getenv("HOME");
    return (home && *home) ? fs::path(home) / ".config/abpm/abpm.conf" : fs::path();
}

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r");
    if (start == std::string::npos) return "";
    return s.substr(start, s.find_last_not_of(" \t\r") - start + 1);
}

std::map<std::string, std::string> read_config(const fs::path& path) {
    std::map<std::string, std::string> entries;
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        auto pos = line.find('=');
        if (pos == std::string::npos || trim(line).starts_with('#')) continue;
        entries[trim(line.substr(0, pos))] = trim(line.substr(pos + 1));
    }
    return entries;
}

// Écrit à côté puis renomme : le fichier n'est jamais à moitié écrit
bool write_file(const fs::path& path, const std::string& content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const fs::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::trunc);
        out << content;
        out.close();
        if (!out) {
            Logger::error("Impossible d'écrire le fichier : " + path.string());
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::rename(temp, path, ec);
    if (ec) {
        Logger::error("Impossible d'enregistrer " + path.string() + " : " + ec.message());
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

bool write_value(const fs::path& path, const std::string& key, const std::string& value) {
    auto entries = read_config(path);
    entries[key] = value;
    std::ostringstream content;
    for (const auto& [k, v] : entries) content << k << "=" << v << "\n";
    return write_file(path, content.str());
}

bool is_known_frequency(const std::string& value) {
    return std::find(FREQUENCIES.begin(), FREQUENCIES.end(), value) != FREQUENCIES.end();
}

// systemd est la seule référence : l'état affiché est toujours l'état réel
bool is_auto_update_enabled() {
    return core::run_process({"systemctl", "is-enabled", "--quiet", TIMER}, true) == 0;
}

bool set_auto_update(bool enabled) {
    if (core::run_process({"systemctl", enabled ? "enable" : "disable", "--now", TIMER}) != 0) {
        Logger::error("Échec de systemctl : les mises à jour automatiques n'ont pas été modifiées.");
        return false;
    }
    return true;
}

bool set_frequency(const std::string& value) {
    // La ligne vide efface la fréquence par défaut du timer avant d'en définir une autre
    if (!write_file(TIMER_OVERRIDE, "[Timer]\nOnCalendar=\nOnCalendar=" + value + "\n")) return false;
    if (core::run_process({"systemctl", "daemon-reload"}) != 0 ||
        (is_auto_update_enabled() && core::run_process({"systemctl", "restart", TIMER}) != 0)) {
        Logger::error("Échec de systemctl : la nouvelle fréquence n'est pas encore active.");
        return false;
    }
    return write_value(SYSTEM_CONFIG, KEY_FREQUENCY, value);
}

} // anonymous namespace

std::string ConfigBackend::get(const std::string& key) {
    if (key == KEY_AUTO_UPDATE) return is_auto_update_enabled() ? "true" : "false";

    auto system_entries = read_config(SYSTEM_CONFIG);
    if (key == KEY_FREQUENCY) {
        auto it = system_entries.find(key);
        return (it != system_entries.end() && is_known_frequency(it->second)) ? it->second : "daily";
    }

    // Le réglage de l'utilisateur passe avant celui du système
    if (geteuid() != 0) {
        auto user_entries = read_config(user_config_path());
        if (auto it = user_entries.find(key); it != user_entries.end()) return it->second;
    }
    auto it = system_entries.find(key);
    return it != system_entries.end() ? it->second : "";
}

bool ConfigBackend::set(const std::string& key, const std::string& value) {
    if (!core::has_only_safe_chars(key, "_.-") || value.find_first_of("\r\n") != std::string::npos) {
        Logger::error("Clé ou valeur de configuration invalide.");
        return false;
    }

    const bool is_system_key = (key == KEY_AUTO_UPDATE || key == KEY_FREQUENCY);
    if (key == KEY_AUTO_UPDATE && value != "true" && value != "false") {
        Logger::error("Valeur invalide pour 'auto-update' : utilisez 'true' ou 'false'.");
        return false;
    }
    if (key == KEY_FREQUENCY && !is_known_frequency(value)) {
        Logger::error("Valeur invalide pour 'auto-update-frequency' : utilisez 'daily', 'weekly' ou 'monthly'.");
        return false;
    }
    if (is_system_key && geteuid() != 0) {
        Logger::error("Ce réglage concerne tout le système : droits administrateur requis.");
        Logger::info("Relancez avec : 'sudo abpm config set " + key + " " + value + "'");
        return false;
    }

    bool ok = false;
    if (key == KEY_AUTO_UPDATE) {
        ok = set_auto_update(value == "true");
    } else if (key == KEY_FREQUENCY) {
        ok = set_frequency(value);
    } else {
        fs::path path = (geteuid() == 0) ? SYSTEM_CONFIG : user_config_path();
        if (path.empty()) {
            Logger::error("Dossier personnel introuvable (variable HOME absente).");
            return false;
        }
        ok = write_value(path, key, value);
    }

    if (ok) Logger::success("Configuration '" + key + "' définie à '" + value + "'.");
    return ok;
}

std::string ConfigBackend::to_json() {
    std::ostringstream ss;
    ss << "{\n"
       << "  \"auto_update\": " << get(KEY_AUTO_UPDATE) << ",\n"
       << "  \"auto_update_frequency\": \"" << get(KEY_FREQUENCY) << "\",\n"
       << "  \"auto_update_frequencies\": [";
    for (size_t i = 0; i < FREQUENCIES.size(); ++i) {
        ss << (i > 0 ? ", " : "") << "\"" << FREQUENCIES[i] << "\"";
    }
    ss << "]\n}\n";
    return ss.str();
}

} // namespace abpm::config
