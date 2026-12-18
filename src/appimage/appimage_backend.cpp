#include "abpm/appimage/appimage_backend.hpp"
#include "abpm/dnf/dnf_backend.hpp"
#include "abpm/core/logger.hpp"
#include "abpm/core/app_name.hpp"
#include "abpm/core/integration.hpp"
#include "abpm/core/process.hpp"
#include "abpm/core/progress_emitter.hpp"
#include <iostream>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstdlib>
#include <unistd.h>

namespace abpm::appimage {

namespace fs = std::filesystem;
using core::Logger;
using core::PackageInfo;
using core::PackageSource;
using core::ProgressEmitter;

namespace {

// Récupération des chemins selon le contexte (root vs utilisateur)
struct AppImagePaths {
    fs::path apps_dir;
    fs::path icons_dir;
    fs::path bin_dir;
    fs::path desktop_dir;
    fs::path manifest_dir;
    fs::path manifest_file;
    bool is_system{false};
};

AppImagePaths get_paths(cli::ScopeFilter scope = cli::ScopeFilter::AUTO) {
    AppImagePaths p;
    if (scope == cli::ScopeFilter::SYSTEM) {
        p.is_system = true;
    } else if (scope == cli::ScopeFilter::USER) {
        p.is_system = false;
    } else {
        p.is_system = (geteuid() == 0);
    }

    if (p.is_system) {
        p.apps_dir = "/opt/applications";
        p.icons_dir = p.apps_dir / ".icons";
        p.bin_dir = "/usr/local/bin";
        p.desktop_dir = "/usr/local/share/applications";
        p.manifest_dir = "/var/lib/abpm";
        p.manifest_file = p.manifest_dir / "appimages.json";
    } else {
        const char* home = std::getenv("HOME");
        std::string home_str = home ? home : "";
        p.apps_dir = home_str + "/Applications";
        p.icons_dir = p.apps_dir / ".icons";
        p.bin_dir = home_str + "/.local/bin";
        p.desktop_dir = home_str + "/.local/share/applications";
        p.manifest_dir = home_str + "/.local/share/abpm";
        p.manifest_file = p.manifest_dir / "appimages.json";
    }
    return p;
}

AppImagePaths get_paths(bool force_system) {
    return get_paths(force_system ? cli::ScopeFilter::SYSTEM : cli::ScopeFilter::USER);
}

// Nettoie le nom de l'application à partir du nom du fichier
// Ex: "cursor-0.42.3-x86_64.AppImage" -> name: "cursor", version: "0.42.3"
std::pair<std::string, std::string> parse_appimage_filename(const std::string& filename) {
    std::string stem = fs::path(filename).stem().string();

    // Retirer les suffixes d'architectures courants
    const std::vector<std::string> arch_suffixes = {
        "-x86_64", "_x86_64", ".x86_64",
        "-amd64", "_amd64", ".amd64",
        "-aarch64", "_aarch64",
        "-i386", "-x86"
    };
    for (const auto& suffix : arch_suffixes) {
        if (stem.size() >= suffix.size() &&
            stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
            stem = stem.substr(0, stem.size() - suffix.size());
            break;
        }
    }

    // Séparer nom et version si un tiret ou underscore sépare des chiffres
    std::string name = stem;
    std::string version = "standalone";

    size_t first_digit = stem.find_first_of("0123456789");
    if (first_digit != std::string::npos && first_digit > 1) {
        char sep = stem[first_digit - 1];
        if (sep == '-' || sep == '_') {
            name = stem.substr(0, first_digit - 1);
            version = stem.substr(first_digit);
        }
    }

    return {core::sanitize_app_name(name), version};
}

// Lecture des enregistrements dans un fichier JSON simple
std::vector<AppImageRecord> load_manifest(const fs::path& manifest_path, bool is_system) {
    std::vector<AppImageRecord> records;
    if (!fs::exists(manifest_path)) return records;

    std::ifstream file(manifest_path);
    if (!file.is_open()) return records;

    std::string line;
    AppImageRecord current;
    bool in_entry = false;

    while (std::getline(file, line)) {
        if (line.find('{') != std::string::npos) {
            current = AppImageRecord{};
            current.is_system = is_system;
            current.scope = is_system ? "system" : "user";
            in_entry = true;
        } else if (line.find('}') != std::string::npos) {
            if (in_entry && !current.name.empty()) {
                records.push_back(current);
            }
            in_entry = false;
        } else if (in_entry) {
            auto extract_val = [&](const std::string& key) -> std::string {
                size_t kpos = line.find("\"" + key + "\"");
                if (kpos == std::string::npos) return "";
                size_t colon = line.find(':', kpos);
                if (colon == std::string::npos) return "";
                size_t first_quote = line.find('"', colon);
                if (first_quote == std::string::npos) return "";
                size_t second_quote = line.find('"', first_quote + 1);
                if (second_quote == std::string::npos) return "";
                return line.substr(first_quote + 1, second_quote - first_quote - 1);
            };

            if (line.find("\"name\"") != std::string::npos) current.name = extract_val("name");
            else if (line.find("\"version\"") != std::string::npos) current.version = extract_val("version");
            else if (line.find("\"file_path\"") != std::string::npos) current.file_path = extract_val("file_path");
            else if (line.find("\"symlink_path\"") != std::string::npos) current.symlink_path = extract_val("symlink_path");
            else if (line.find("\"desktop_path\"") != std::string::npos) current.desktop_path = extract_val("desktop_path");
            else if (line.find("\"icon_path\"") != std::string::npos) current.icon_path = extract_val("icon_path");
            else if (line.find("\"scope\"") != std::string::npos) {
                current.scope = extract_val("scope");
                current.is_system = (current.scope == "system");
            } else if (line.find("\"is_system\"") != std::string::npos) {
                if (line.find("true") != std::string::npos) current.is_system = true;
                else if (line.find("false") != std::string::npos) current.is_system = false;
            }
        }
    }
    return records;
}

// Sauvegarde des enregistrements
void save_manifest(const fs::path& manifest_path, const std::vector<AppImageRecord>& records) {
    fs::create_directories(manifest_path.parent_path());
    std::ofstream file(manifest_path);
    if (!file.is_open()) return;

    file << "[\n";
    for (size_t i = 0; i < records.size(); ++i) {
        const auto& r = records[i];
        file << "  {\n";
        file << "    \"name\": \"" << r.name << "\",\n";
        file << "    \"version\": \"" << r.version << "\",\n";
        file << "    \"file_path\": \"" << r.file_path << "\",\n";
        file << "    \"symlink_path\": \"" << r.symlink_path << "\",\n";
        file << "    \"desktop_path\": \"" << r.desktop_path << "\",\n";
        file << "    \"icon_path\": \"" << r.icon_path << "\",\n";
        file << "    \"is_system\": " << (r.is_system ? "true" : "false") << ",\n";
        file << "    \"scope\": \"" << (r.is_system ? "system" : "user") << "\"\n";
        file << "  }" << (i + 1 < records.size() ? "," : "") << "\n";
    }
    file << "]\n";
}

// Trouve où commence l'image SquashFS dans une AppImage de type 2 (-1 si absente)
long long find_squashfs_offset(const fs::path& appimage_path) {
    std::ifstream f(appimage_path, std::ios::binary);
    if (!f.is_open()) return -1;
    std::error_code ec;
    const unsigned long long file_size = fs::file_size(appimage_path, ec);
    if (ec) return -1;

    // Le lanceur placé devant l'image fait moins de 1 Mo : 4 Mo suffisent largement
    std::string head(4 * 1024 * 1024, '\0');
    f.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<size_t>(f.gcount()));

    auto read_le = [&](size_t pos, int bytes) {
        unsigned long long v = 0;
        for (int i = bytes - 1; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(head[pos + i]);
        return v;
    };

    for (size_t pos = head.find("hsqs"); pos != std::string::npos; pos = head.find("hsqs", pos + 1)) {
        if (pos + 96 > head.size()) break;
        // Superbloc valide : version 4.0 et taille cohérente avec le fichier
        unsigned long long image_size = read_le(pos + 40, 8);
        if (read_le(pos + 28, 2) == 4 && read_le(pos + 30, 2) == 0 &&
            image_size >= 96 && image_size <= file_size - pos) {
            return static_cast<long long>(pos);
        }
    }
    return -1;
}

// Reconnaît le format réel d'une icône (".png", ".svg" ou vide)
std::string detect_icon_extension(const fs::path& icon) {
    std::ifstream f(icon, std::ios::binary);
    std::string head(4096, '\0');
    f.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<size_t>(f.gcount()));
    if (head.starts_with("\x89PNG\r\n\x1a\n")) return ".png";
    if (head.find("<svg") != std::string::npos) return ".svg";
    return "";
}

// Extrait l'icône embarquée dans l'AppImage, sans jamais exécuter celle-ci
fs::path extract_appimage_icon(const fs::path& appimage_path, const fs::path& icons_dir, const std::string& app_name) {
    long long offset = find_squashfs_offset(appimage_path);
    if (offset < 0) return {};

    // Dossier temporaire privé, au nom imprévisible
    std::string temp_template = (fs::temp_directory_path() / "abpm_icon_XXXXXX").string();
    if (!mkdtemp(temp_template.data())) return {};
    const fs::path temp_dir = temp_template;
    const fs::path sq_root = temp_dir / "squashfs-root";

    int code = core::run_process({"unsquashfs", "-no-progress", "-no-xattrs",
                                  "-offset", std::to_string(offset),
                                  "-d", sq_root.string(), appimage_path.string(),
                                  ".DirIcon", "*.png", "*.svg", "usr/share/icons"}, true);
    if (code == -1 && !ProgressEmitter::is_enabled()) {
        Logger::warning("Outil 'unsquashfs' introuvable (paquet squashfs-tools) : icône par défaut utilisée.");
    }

    std::error_code ec;
    fs::path found_icon;
    std::string found_ext;

    if (fs::exists(sq_root, ec)) {
        const fs::path real_root = fs::canonical(sq_root, ec);

        // Une icône doit être un vrai PNG ou SVG situé dans l'image (pas un lien vers l'extérieur)
        auto icon_extension = [&](const fs::path& p) -> std::string {
            std::error_code e;
            fs::path real = fs::canonical(p, e);
            if (e || !fs::is_regular_file(real, e)) return "";
            fs::path rel = real.lexically_relative(real_root);
            if (rel.empty() || *rel.begin() == "..") return "";
            return detect_icon_extension(real);
        };

        // A. Priorité 1 : .DirIcon officiel (spécification AppImage)
        found_ext = icon_extension(sq_root / ".DirIcon");
        if (!found_ext.empty()) found_icon = sq_root / ".DirIcon";

        // B. Priorité 2 : Recherche récursive d'un .png ou .svg
        if (found_icon.empty()) {
            for (const auto& entry : fs::recursive_directory_iterator(sq_root, fs::directory_options::skip_permission_denied, ec)) {
                std::string ext = entry.path().extension().string();
                if (ext != ".png" && ext != ".svg") continue;
                std::string real_ext = icon_extension(entry.path());
                if (real_ext.empty()) continue;

                std::string fname = entry.path().filename().string();
                std::transform(fname.begin(), fname.end(), fname.begin(), [](unsigned char c) { return std::tolower(c); });
                bool good_name = fname.find(app_name) != std::string::npos || fname.find("icon") != std::string::npos;
                if (good_name || found_icon.empty()) {
                    found_icon = entry.path();
                    found_ext = real_ext;
                }
                if (good_name) break;
            }
        }
    }

    fs::path result_icon;
    if (!found_icon.empty()) {
        std::string safe_name = app_name;
        std::replace(safe_name.begin(), safe_name.end(), ' ', '-');
        fs::path dest = icons_dir / (safe_name + found_ext);

        try {
            fs::create_directories(icons_dir);
            fs::remove(dest);
            fs::copy_file(found_icon, dest);
            fs::permissions(dest, fs::perms::owner_read | fs::perms::owner_write |
                                  fs::perms::group_read | fs::perms::others_read);
            result_icon = dest;
        } catch (...) {}
    }

    fs::remove_all(temp_dir, ec);
    return result_icon;
}

} // anonymous namespace

bool AppImageBackend::install(const std::string& file_path, bool assumeyes, const std::string& custom_icon, cli::ScopeFilter scope) {
    if (!fs::exists(file_path) || !fs::is_regular_file(file_path)) {
        std::string msg = "Fichier AppImage introuvable : '" + file_path + "'";
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }

    if (scope == cli::ScopeFilter::SYSTEM && geteuid() != 0) {
        std::string msg = "L'installation au niveau système requiert les privilèges administrateur (sudo / pkexec).";
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }

    ProgressEmitter::emit(10, "Vérification du fichier AppImage...");

    auto [app_name, version] = parse_appimage_filename(file_path);
    if (app_name.empty()) {
        std::string msg = "Nom de fichier invalide, impossible d'en tirer un nom d'application : '" + file_path + "'";
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }
    auto paths = get_paths(scope);

    // Vérification intelligente de la présence de FUSE (fuse-libs)
    if (!dnf::DnfBackend::is_installed("fuse-libs")) {
        if (!ProgressEmitter::is_enabled()) {
            Logger::warning("La bibliothèque système 'fuse-libs' est requise pour exécuter les AppImages.");
        }
        if (paths.is_system) {
            if (!ProgressEmitter::is_enabled()) {
                Logger::info("Installation automatique de 'fuse-libs' via DNF...");
            }
            dnf::DnfBackend::install("fuse-libs", true);
        } else {
            if (!ProgressEmitter::is_enabled()) {
                Logger::info("Pour que votre application puisse démarrer, installez-la avec : 'sudo abpm install fuse-libs'");
            }
        }
    }

    if (!ProgressEmitter::is_enabled()) {
        std::cout << "\n--- Installation AppImage ---\n";
        std::cout << " • Application : " << app_name << "\n";
        std::cout << " • Version     : " << version << "\n";
        std::cout << " • Destination : " << (paths.is_system ? "/opt/applications/" : "~/Applications/") << "\n";
        std::cout << " • Contexte    : " << (paths.is_system ? "Système (administrateur)" : "Utilisateur local") << "\n\n";
    }

    if (!assumeyes) {
        if (!Logger::confirm("Voulez-vous installer cette application AppImage ?")) {
            Logger::info("Installation annulée.");
            return true;
        }
    }

    try {
        ProgressEmitter::emit(30, "Préparation et copie de l'application...");
        // 1. Créer les répertoires nécessaires
        fs::create_directories(paths.apps_dir);
        fs::create_directories(paths.bin_dir);
        fs::create_directories(paths.desktop_dir);

        // 2. Préparer le fichier destination
        fs::path target_appimage = paths.apps_dir / (app_name + ".AppImage");
        fs::path canonical_src = fs::canonical(file_path);

        if (!ProgressEmitter::is_enabled()) {
            Logger::info("Copie de l'AppImage vers " + target_appimage.string() + "...");
        }
        fs::copy_file(canonical_src, target_appimage, fs::copy_options::overwrite_existing);

        ProgressEmitter::emit(60, "Configuration des permissions et liens symboliques...");
        // 3. Rendre exécutable (chmod +x)
        fs::permissions(target_appimage,
            fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec |
            fs::perms::group_read | fs::perms::group_exec |
            fs::perms::others_read | fs::perms::others_exec,
            fs::perm_options::replace);

        // 4. Créer le lien symbolique dans le PATH
        fs::path target_symlink = paths.bin_dir / app_name;
        if (core::is_link_into(target_symlink, target_appimage)) {
            fs::remove(target_symlink); // lien de la version précédente
        }
        if (core::path_is_taken(target_symlink) || core::command_exists_elsewhere(app_name, paths.bin_dir)) {
            target_symlink.clear();
            if (!ProgressEmitter::is_enabled()) {
                Logger::warning("La commande '" + app_name + "' existe déjà : lien non créé, utilisez le lanceur bureau.");
            }
        } else {
            fs::create_symlink(target_appimage, target_symlink);
            if (!ProgressEmitter::is_enabled()) {
                Logger::info("Lien symbolique créé : " + target_symlink.string());
            }
        }

        ProgressEmitter::emit(80, "Extraction de l'icône et création du lanceur bureau...");
        // 5. Extraction et configuration de l'icône
        fs::create_directories(paths.icons_dir);
        fs::path extracted_icon;
        if (!custom_icon.empty() && fs::exists(custom_icon) && fs::is_regular_file(custom_icon)) {
            std::string ext = fs::path(custom_icon).extension().string();
            std::string safe_name = app_name;
            std::replace(safe_name.begin(), safe_name.end(), ' ', '-');
            fs::path dest = paths.icons_dir / (safe_name + ext);
            try {
                fs::copy_file(custom_icon, dest, fs::copy_options::overwrite_existing);
                extracted_icon = dest;
            } catch (...) {
                extracted_icon = custom_icon;
            }
        } else {
            extracted_icon = extract_appimage_icon(target_appimage, paths.icons_dir, app_name);
        }
        std::string icon_str = !extracted_icon.empty() ? extracted_icon.string() : "application-x-executable";
        if (!extracted_icon.empty() && !ProgressEmitter::is_enabled()) {
            Logger::info("Icône configurée : " + extracted_icon.string());
        }
        // 6. Créer le fichier .desktop pour le bureau
        // Retirer d'abord le lanceur créé par la version précédente
        for (const auto& old : load_manifest(paths.manifest_file, paths.is_system)) {
            if (old.name == app_name && !old.desktop_path.empty()) fs::remove(old.desktop_path);
        }
        fs::path target_desktop = core::choose_desktop_path(paths.desktop_dir, app_name, app_name + ".desktop");
        {
            std::ofstream df(target_desktop);
            df << "[Desktop Entry]\n";
            df << "Name=" << app_name << "\n";
            df << "Exec=\"" << target_appimage.string() << "\"\n";
            df << "Icon=" << icon_str << "\n";
            df << "Type=Application\n";
            df << "Terminal=false\n";
            df << "Categories=Utility;Application;\n";
            df << "Comment=Application AppImage installée via abpm\n";
        }
        if (!ProgressEmitter::is_enabled()) {
            Logger::info("Lanceur bureau créé : " + target_desktop.string());
        }

        ProgressEmitter::emit(95, "Enregistrement de l'application...");
        // 7. Mettre à jour la base de données locale
        auto records = load_manifest(paths.manifest_file, paths.is_system);
        // Supprimer si déjà présent pour mise à jour
        records.erase(std::remove_if(records.begin(), records.end(),
            [&](const AppImageRecord& r) { return r.name == app_name; }), records.end());

        AppImageRecord rec;
        rec.name = app_name;
        rec.file_path = target_appimage.string();
        rec.symlink_path = target_symlink.string();
        rec.desktop_path = target_desktop.string();
        rec.icon_path = icon_str;
        rec.version = version;
        rec.is_system = paths.is_system;
        rec.scope = paths.is_system ? "system" : "user";
        records.push_back(std::move(rec));

        save_manifest(paths.manifest_file, records);

        ProgressEmitter::emit(100, "Installation de " + app_name + " terminée avec succès");
        if (!ProgressEmitter::is_enabled()) {
            Logger::success("Application '" + app_name + "' installée avec succès !");
        }
        return true;

    } catch (const std::exception& e) {
        std::string msg = std::string("Erreur lors de l'installation AppImage : ") + e.what();
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }
}

std::vector<PackageInfo> AppImageBackend::list_installed(cli::ScopeFilter scope) {
    std::vector<PackageInfo> results;

    // Charger les AppImages utilisateur
    if (scope != cli::ScopeFilter::SYSTEM) {
        auto user_paths = get_paths(cli::ScopeFilter::USER);
        auto user_records = load_manifest(user_paths.manifest_file, false);
        for (const auto& r : user_records) {
            PackageInfo info;
            info.name = r.name;
            info.id = r.file_path;
            info.version = r.version;
            info.arch = "x86_64";
            info.source = PackageSource::APPIMAGE;
            info.origin = "appimage (user)";
            info.is_system = false;
            results.push_back(std::move(info));
        }
    }

    // Charger les AppImages système (/opt/applications)
    if (scope != cli::ScopeFilter::USER) {
        auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
        auto sys_records = load_manifest(sys_paths.manifest_file, true);
        for (const auto& r : sys_records) {
            PackageInfo info;
            info.name = r.name;
            info.id = r.file_path;
            info.version = r.version;
            info.arch = "x86_64";
            info.source = PackageSource::APPIMAGE;
            info.origin = "appimage (système)";
            info.is_system = true;
            results.push_back(std::move(info));
        }
    }

    return results;
}

bool AppImageBackend::is_installed(std::string_view name, cli::ScopeFilter scope) {
    if (scope != cli::ScopeFilter::SYSTEM) {
        auto user_paths = get_paths(cli::ScopeFilter::USER);
        auto user_records = load_manifest(user_paths.manifest_file, false);
        for (const auto& r : user_records) {
            if (r.name == name) return true;
        }
    }

    if (scope != cli::ScopeFilter::USER) {
        auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
        auto sys_records = load_manifest(sys_paths.manifest_file, true);
        for (const auto& r : sys_records) {
            if (r.name == name) return true;
        }
    }

    return false;
}

bool AppImageBackend::is_system(std::string_view name) {
    auto user_paths = get_paths(cli::ScopeFilter::USER);
    auto user_records = load_manifest(user_paths.manifest_file, false);
    for (const auto& r : user_records) {
        if (r.name == name) return false;
    }

    auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
    auto sys_records = load_manifest(sys_paths.manifest_file, true);
    for (const auto& r : sys_records) {
        if (r.name == name) return true;
    }

    return false;
}

bool AppImageBackend::remove(const std::vector<std::string>& package_names, cli::ScopeFilter scope) {
    if (package_names.empty()) return true;

    bool all_ok = true;

    for (const auto& pkg : package_names) {
        ProgressEmitter::emit(10, "Arrêt des processus et préparation...");

        bool found = false;

        // 1. Chercher dans l'espace utilisateur
        if (scope != cli::ScopeFilter::SYSTEM) {
            auto user_paths = get_paths(cli::ScopeFilter::USER);
            auto user_records = load_manifest(user_paths.manifest_file, false);
            auto uit = std::find_if(user_records.begin(), user_records.end(),
                [&](const AppImageRecord& r) { return r.name == pkg; });

            if (uit != user_records.end()) {
                found = true;
                try {
                    ProgressEmitter::emit(30, "Suppression du fichier AppImage...");
                    std::error_code ec;
                    if (fs::exists(uit->file_path)) fs::remove(uit->file_path, ec);

                    ProgressEmitter::emit(60, "Suppression du raccourci de commande et du fichier .desktop...");
                    if (fs::exists(uit->symlink_path) || fs::is_symlink(uit->symlink_path)) fs::remove(uit->symlink_path, ec);
                    if (fs::exists(uit->desktop_path)) fs::remove(uit->desktop_path, ec);
                    if (!uit->icon_path.empty() && fs::exists(uit->icon_path)) fs::remove(uit->icon_path, ec);

                    ProgressEmitter::emit(85, "Mise à jour du registre abpm...");
                    user_records.erase(uit);
                    save_manifest(user_paths.manifest_file, user_records);

                    ProgressEmitter::emit(100, "AppImage '" + pkg + "' désinstallée avec succès !");
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::success("AppImage utilisateur '" + pkg + "' désinstallée avec succès.");
                    }
                } catch (const std::exception& e) {
                    std::string err = "Erreur lors de la désinstallation de '" + pkg + "': " + e.what();
                    ProgressEmitter::emit_error(err);
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::error(err);
                    }
                    all_ok = false;
                }
            }
        }

        // 2. Chercher dans l'espace système
        if (!found && scope != cli::ScopeFilter::USER) {
            auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
            auto sys_records = load_manifest(sys_paths.manifest_file, true);
            auto sit = std::find_if(sys_records.begin(), sys_records.end(),
                [&](const AppImageRecord& r) { return r.name == pkg; });

            if (sit != sys_records.end()) {
                found = true;
                if (geteuid() != 0) {
                    std::string err = "L'AppImage '" + pkg + "' est installée au niveau système. Privilèges root requis.";
                    ProgressEmitter::emit_error(err);
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::warning("L'AppImage '" + pkg + "' est installée au niveau système.");
                        Logger::info("Relancez avec sudo pour la supprimer : 'sudo abpm remove " + pkg + "'");
                    }
                    all_ok = false;
                    continue;
                }

                try {
                    ProgressEmitter::emit(30, "Suppression du fichier AppImage...");
                    std::error_code ec;
                    if (fs::exists(sit->file_path)) fs::remove(sit->file_path, ec);

                    ProgressEmitter::emit(60, "Suppression du raccourci de commande et du fichier .desktop...");
                    if (fs::exists(sit->symlink_path) || fs::is_symlink(sit->symlink_path)) fs::remove(sit->symlink_path, ec);
                    if (fs::exists(sit->desktop_path)) fs::remove(sit->desktop_path, ec);
                    if (!sit->icon_path.empty() && fs::exists(sit->icon_path)) fs::remove(sit->icon_path, ec);

                    ProgressEmitter::emit(85, "Mise à jour du registre abpm...");
                    sys_records.erase(sit);
                    save_manifest(sys_paths.manifest_file, sys_records);

                    ProgressEmitter::emit(100, "AppImage '" + pkg + "' désinstallée avec succès !");
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::success("AppImage système '" + pkg + "' désinstallée avec succès.");
                    }
                } catch (const std::exception& e) {
                    std::string err = "Erreur lors de la désinstallation de '" + pkg + "': " + e.what();
                    ProgressEmitter::emit_error(err);
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::error(err);
                    }
                    all_ok = false;
                }
            }
        }

        if (!found) {
            std::string err = "Aucune AppImage nommée '" + pkg + "' n'a été trouvée.";
            ProgressEmitter::emit_error(err);
            if (!ProgressEmitter::is_enabled()) {
                Logger::error(err);
            }
            all_ok = false;
        }
    }

    return all_ok;
}

bool AppImageBackend::set_icon(const std::string& name, const std::string& icon_path) {
    if (!fs::exists(icon_path)) {
        Logger::error("Fichier d'icône introuvable : " + icon_path);
        return false;
    }

    auto user_paths = get_paths(false);
    auto user_records = load_manifest(user_paths.manifest_file, false);
    auto uit = std::find_if(user_records.begin(), user_records.end(),
        [&](const AppImageRecord& r) { return r.name == name; });

    bool is_system = false;
    fs::path desktop_path;
    fs::path icons_dir;

    if (uit != user_records.end()) {
        desktop_path = uit->desktop_path;
        icons_dir = user_paths.icons_dir;
    } else {
        auto sys_paths = get_paths(true);
        auto sys_records = load_manifest(sys_paths.manifest_file, true);
        auto sit = std::find_if(sys_records.begin(), sys_records.end(),
            [&](const AppImageRecord& r) { return r.name == name; });
        if (sit != sys_records.end()) {
            is_system = true;
            desktop_path = sit->desktop_path;
            icons_dir = sys_paths.icons_dir;
        } else {
            return false;
        }
    }

    if (is_system && geteuid() != 0) {
        Logger::warning("L'application '" + name + "' est installée au niveau système.");
        Logger::info("Relancez avec sudo : 'sudo abpm set-icon " + name + " " + icon_path + "'");
        return false;
    }

    try {
        fs::create_directories(icons_dir);
        std::string ext = fs::path(icon_path).extension().string();
        std::string safe_name = name;
        std::replace(safe_name.begin(), safe_name.end(), ' ', '-');
        fs::path dest_icon = icons_dir / (safe_name + ext);
        fs::copy_file(icon_path, dest_icon, fs::copy_options::overwrite_existing);

        // Mettre à jour le fichier .desktop
        if (fs::exists(desktop_path)) {
            std::ifstream df_in(desktop_path);
            std::string line;
            std::vector<std::string> lines;
            while (std::getline(df_in, line)) {
                if (line.starts_with("Icon=")) {
                    lines.push_back("Icon=" + dest_icon.string());
                } else {
                    lines.push_back(line);
                }
            }
            std::ofstream df_out(desktop_path);
            for (const auto& l : lines) df_out << l << "\n";
        }

        Logger::success("Icône de l'AppImage '" + name + "' mise à jour avec succès !");
        Logger::info("Nouvelle icône : " + dest_icon.string());
        return true;
    } catch (const std::exception& e) {
        Logger::error("Erreur lors du changement d'icône : " + std::string(e.what()));
        return false;
    }
}

} // namespace abpm::appimage