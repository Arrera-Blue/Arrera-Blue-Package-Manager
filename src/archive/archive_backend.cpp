#include "abpm/archive/archive_backend.hpp"
#include "abpm/archive/embedded_icon.hpp"
#include "abpm/core/logger.hpp"
#include "abpm/core/app_name.hpp"
#include "abpm/core/architecture.hpp"
#include "abpm/core/integration.hpp"
#include "abpm/core/manifest.hpp"
#include "abpm/core/progress_emitter.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <iostream>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <vector>
#include <set>
#include <unistd.h>

namespace abpm::archive {

namespace fs = std::filesystem;
using core::Logger;
using core::PackageInfo;
using core::PackageSource;
using core::ProgressEmitter;

namespace {

struct ArchivePaths {
    fs::path apps_dir;
    fs::path icons_dir;
    fs::path bin_dir;
    fs::path desktop_dir;
    fs::path manifest_dir;
    fs::path manifest_file;
    bool is_system{false};
};

ArchivePaths get_paths(cli::ScopeFilter scope = cli::ScopeFilter::AUTO) {
    ArchivePaths p;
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
        p.manifest_file = p.manifest_dir / "archives.json";
    } else {
        const char* home = std::getenv("HOME");
        std::string home_str = home ? home : "";
        p.apps_dir = home_str + "/Applications";
        p.icons_dir = p.apps_dir / ".icons";
        p.bin_dir = home_str + "/.local/bin";
        p.desktop_dir = home_str + "/.local/share/applications";
        p.manifest_dir = home_str + "/.local/share/abpm";
        p.manifest_file = p.manifest_dir / "archives.json";
    }
    return p;
}

ArchivePaths get_paths(bool force_system) {
    return get_paths(force_system ? cli::ScopeFilter::SYSTEM : cli::ScopeFilter::USER);
}

// Nettoie l'extension et extrait nom + version
std::pair<std::string, std::string> parse_archive_filename(const std::string& filename) {
    std::string name = fs::path(filename).filename().string();

    // Retirer les extensions composées
    const std::vector<std::string> exts = {
        ".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tar",
        ".tgz", ".txz", ".tbz2", ".zip"
    };
    for (const auto& ext : exts) {
        if (name.size() >= ext.size() &&
            name.compare(name.size() - ext.size(), ext.size(), ext) == 0) {
            name = name.substr(0, name.size() - ext.size());
            break;
        }
    }

    // Retirer les suffixes d'architectures
    const std::vector<std::string> arch_suffixes = {
        "-linux-x64", "-linux-x86_64", "_linux_x64",
        "-x86_64", "_x86_64", ".x86_64",
        "-amd64", "_amd64", ".amd64",
        "-linux-arm64", "-linux-aarch64", "_linux_arm64",
        "-aarch64", "_aarch64", ".aarch64",
        "-arm64", "_arm64", ".arm64",
        "-i386", "-x86"
    };
    for (const auto& suffix : arch_suffixes) {
        if (name.size() >= suffix.size() &&
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            name = name.substr(0, name.size() - suffix.size());
            break;
        }
    }

    std::string app_name = name;
    std::string version = "standalone";

    size_t first_digit = name.find_first_of("0123456789");
    if (first_digit != std::string::npos && first_digit > 1) {
        char sep = name[first_digit - 1];
        if (sep == '-' || sep == '_') {
            app_name = name.substr(0, first_digit - 1);
            version = name.substr(first_digit);
        }
    }

    return {core::sanitize_app_name(app_name), version};
}

// Ramène un chemin d'archive sous dest_dir. Chemin vide si l'entrée veut en sortir.
fs::path resolve_entry_path(const fs::path& dest_dir, const char* raw) {
    if (!raw) return {};
    fs::path rel = fs::path(raw).relative_path().lexically_normal(); // retire le "/" de tête
    if (rel.empty() || *rel.begin() == "..") return {};
    return dest_dir / rel;
}

// Supprime les liens symboliques qui pointent hors du dossier d'installation
void remove_escaping_symlinks(const fs::path& root) {
    std::vector<fs::path> bad_links;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_symlink()) continue;
        std::error_code ec;
        fs::path link_target = fs::read_symlink(entry.path(), ec);
        fs::path real;
        if (!ec) real = fs::weakly_canonical(entry.path().parent_path() / link_target, ec);
        fs::path rel = ec ? fs::path() : real.lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") bad_links.push_back(entry.path());
    }
    for (const auto& link : bad_links) {
        Logger::warning("Lien sortant du dossier d'installation ignoré : " + link.filename().string());
        fs::remove(link);
    }
}

// Extraction native avec libarchive
bool extract_archive(const std::string& archive_path, const fs::path& dest_dir) {
    // Chemin réel : SECURE_SYMLINKS refuserait un lien dans les dossiers parents
    const fs::path root = fs::canonical(dest_dir);

    struct archive* a = archive_read_new();
    archive_read_support_filter_all(a);
    archive_read_support_format_all(a);

    struct archive* ext = archive_write_disk_new();
    archive_write_disk_set_options(ext, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM |
                                        ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_SYMLINKS);
    archive_write_disk_set_standard_lookup(ext);

    auto fail = [&](const std::string& msg) {
        Logger::error(msg);
        archive_read_free(a);
        archive_write_free(ext);
        return false;
    };
    auto error_text = [](struct archive* ar) {
        const char* e = archive_error_string(ar);
        return std::string(e ? e : "erreur inconnue");
    };

    if (archive_read_open_filename(a, archive_path.c_str(), 10240) != ARCHIVE_OK) {
        return fail("Impossible d'ouvrir l'archive : " + error_text(a));
    }

    struct archive_entry* entry;
    int r;
    while ((r = archive_read_next_header(a, &entry)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
        const char* raw_name = archive_entry_pathname(entry);
        fs::path full_dest = resolve_entry_path(root, raw_name);
        if (full_dest.empty()) {
            return fail("Archive refusée, chemin dangereux : " + std::string(raw_name ? raw_name : "(illisible)"));
        }
        archive_entry_copy_pathname(entry, full_dest.c_str());

        const char* raw_link = archive_entry_hardlink(entry);
        if (raw_link) {
            fs::path link_dest = resolve_entry_path(root, raw_link);
            if (link_dest.empty()) {
                return fail("Archive refusée, lien dangereux : " + std::string(raw_link));
            }
            archive_entry_copy_hardlink(entry, link_dest.c_str());
        } else {
            auto type = archive_entry_filetype(entry);
            // Ni périphériques, ni tubes, ni sockets
            if (type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK) continue;
            // Pas de setuid/setgid, ni d'écriture pour le groupe et les autres
            if (type != AE_IFLNK) {
                archive_entry_set_perm(entry, (archive_entry_perm(entry) & 0755) | (type == AE_IFDIR ? 0700 : 0600));
            }
        }

        if (archive_write_header(ext, entry) < ARCHIVE_WARN) {
            return fail("Échec d'extraction : " + error_text(ext));
        }

        const void* buff;
        size_t size;
        la_int64_t offset;
        while ((r = archive_read_data_block(a, &buff, &size, &offset)) == ARCHIVE_OK) {
            if (archive_write_data_block(ext, buff, size, offset) < ARCHIVE_WARN) {
                return fail("Échec d'écriture : " + error_text(ext));
            }
        }
        if (r != ARCHIVE_EOF) {
            return fail("Archive abîmée : " + error_text(a));
        }
        if (archive_write_finish_entry(ext) < ARCHIVE_WARN) {
            return fail("Échec d'écriture : " + error_text(ext));
        }
    }
    if (r != ARCHIVE_EOF) {
        return fail("Archive abîmée : " + error_text(a));
    }
    if (archive_write_close(ext) < ARCHIVE_WARN) {
        return fail("Échec d'écriture : " + error_text(ext));
    }

    archive_read_free(a);
    archive_write_free(ext);

    remove_escaping_symlinks(root);
    return true;
}

// Détection d'un binaire ELF compilé Linux
bool is_elf_binary(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f.is_open()) return false;
    char magic[4];
    if (!f.read(magic, 4)) return false;
    return (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F');
}

// Vérifie si un chemin se trouve dans un sous-dossier interne à ignorer
bool is_blacklisted_path(const fs::path& p) {
    std::string s = p.string();
    const std::vector<std::string> blacklisted = {
        "/node_modules/",
        "/resources/",
        "/lib/",
        "/lib64/",
        "/lib32/",
        "/site-packages/",
        "/dist-packages/",
        "/.git/",
        "/obj/",
        "/CMakeFiles/"
    };
    for (const auto& b : blacklisted) {
        if (s.find(b) != std::string::npos) return true;
    }
    if (p.filename().string().starts_with('.')) return true;
    return false;
}

// Vérifie si c'est un helper interne (bac à sable Chrome, crashpad, etc.)
bool is_helper_binary(const std::string& filename) {
    const std::vector<std::string> helpers = {
        "chrome-sandbox",
        "chrome_crashpad_handler",
        "crashpad_handler",
        "elevate",
        "xdg-open",
        "xdg-mime",
        "xdg-settings"
    };
    for (const auto& h : helpers) {
        if (filename == h) return true;
    }
    if (filename.ends_with(".so") || filename.find(".so.") != std::string::npos ||
        filename.ends_with(".a") || filename.ends_with(".js") || filename.ends_with(".json")) {
        return true;
    }
    return false;
}

// Retire les programmes prévus pour une autre architecture.
// Renvoie cette architecture si aucun programme ne peut fonctionner ici, sinon une chaîne vide.
std::string filter_by_architecture(std::vector<fs::path>& binaries) {
    std::string foreign;
    bool has_native = false;
    std::vector<fs::path> kept;
    for (const auto& binary : binaries) {
        const std::string arch = core::elf_architecture(binary);
        if (!arch.empty() && !core::can_run_architecture(arch)) {
            if (foreign.empty()) foreign = arch;
            continue;
        }
        if (!arch.empty()) has_native = true;
        kept.push_back(binary);
    }
    if (!foreign.empty() && !has_native) return foreign;
    binaries = std::move(kept);
    return "";
}

// Recherche tous les binaires exécutables légitimes dans l'archive
std::vector<fs::path> find_executable_binaries(const fs::path& root_dir, const std::string& app_name) {
    std::vector<fs::path> execs;
    try {
        for (const auto& entry : fs::recursive_directory_iterator(root_dir)) {
            if (!entry.is_regular_file()) continue;
            const auto& path = entry.path();
            if (is_blacklisted_path(path)) continue;

            std::string filename = path.filename().string();
            if (is_helper_binary(filename)) continue;

            auto perms = entry.status().permissions();
            bool has_exec = (perms & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) != fs::perms::none;
            bool is_elf = is_elf_binary(path);
            bool is_script = filename.ends_with(".sh");

            if ((is_elf || is_script) && (has_exec || is_elf)) {
                execs.push_back(path);
            }
        }
    } catch (...) {}

    // Trier pour mettre en avant le binaire portant le nom de l'application
    // et privilégier les binaires les plus proches de la racine
    auto calc_depth = [](const fs::path& p) -> size_t {
        size_t d = 0;
        for (const auto& _ : p) { (void)_; ++d; }
        return d;
    };

    std::sort(execs.begin(), execs.end(), [&](const fs::path& a, const fs::path& b) {
        std::string fa = a.filename().string();
        std::string fb = b.filename().string();
        std::transform(fa.begin(), fa.end(), fa.begin(), [](unsigned char c) { return std::tolower(c); });
        std::transform(fb.begin(), fb.end(), fb.begin(), [](unsigned char c) { return std::tolower(c); });

        bool match_a = (fa == app_name || fa == (app_name + ".sh"));
        bool match_b = (fb == app_name || fb == (app_name + ".sh"));
        if (match_a != match_b) return match_a > match_b;

        return calc_depth(a) < calc_depth(b);
    });

    return execs;
}

// Recherche de fichiers .desktop fournis directement dans l'archive
std::vector<fs::path> find_bundled_desktop_files(const fs::path& root_dir) {
    std::vector<fs::path> desktops;
    try {
        for (const auto& entry : fs::recursive_directory_iterator(root_dir)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() == ".desktop") {
                // On accepte les .desktop même dans resources s'ils sont dans un sous-dossier d'assets
                if (entry.path().string().find("/node_modules/") == std::string::npos) {
                    desktops.push_back(entry.path());
                }
            }
        }
    } catch (...) {}
    return desktops;
}

// Recherche et scoring de toutes les icônes candidates dans l'archive
std::vector<fs::path> find_candidate_icons(const fs::path& root_dir, const std::string& app_name) {
    struct ScoredIcon {
        fs::path path;
        size_t score;
        size_t depth;
    };
    std::vector<ScoredIcon> scored;
    std::error_code ec;

    auto calc_depth = [](const fs::path& p) -> size_t {
        size_t d = 0;
        for (const auto& _ : p) { (void)_; ++d; }
        return d;
    };

    // Mots-clés tirés de app_name (ex: "antigravity", "ide")
    std::vector<std::string> app_words;
    {
        std::stringstream ss(app_name);
        std::string w;
        while (ss >> w) {
            if (w.size() >= 3) app_words.push_back(w);
        }
    }

    try {
        for (const auto& entry : fs::recursive_directory_iterator(root_dir, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) continue;

            const auto& path = entry.path();
            std::string full_path = path.string();

            // Ne jamais fouiller dans node_modules, git, tests, build
            if (full_path.find("/node_modules/") != std::string::npos ||
                full_path.find("/.git/") != std::string::npos ||
                full_path.find("/test/") != std::string::npos ||
                full_path.find("/tests/") != std::string::npos ||
                full_path.find("/CMakeFiles/") != std::string::npos) {
                continue;
            }

            if (!entry.is_regular_file(ec)) continue;

            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
            // Pour les archives tar / zip, on ne prend que les icônes au format PNG (pas de SVG)
            if (ext != ".png") continue;

            std::string fname = path.filename().string();
            std::transform(fname.begin(), fname.end(), fname.begin(), [](unsigned char c) { return std::tolower(c); });

            size_t depth = calc_depth(path);
            size_t score = 10; // score de base pour toute image png légitime

            // 1. Nom exact ou partiel de l'application
            if (fname.find(app_name) != std::string::npos) {
                score += 100;
            } else {
                for (const auto& w : app_words) {
                    if (fname.find(w) != std::string::npos) {
                        score += 80;
                    }
                }
            }

            // 2. Icônes applicatives standards
            if (fname == "code.png" || fname == "app.png" || fname == "icon.png" ||
                fname == "logo.png" || fname == "app-icon.png" || fname == "code-icon.png") {
                score += 70;
            } else if (fname.find("icon") != std::string::npos || fname.find("logo") != std::string::npos) {
                score += 40;
            } else if (full_path.find("/icons/") != std::string::npos || full_path.find("/pixmaps/") != std::string::npos) {
                score += 30;
            }

            // Pénalité pour les dossiers d'extensions ou plugins internes
            if (full_path.find("/extensions/") != std::string::npos ||
                full_path.find("/plugins/") != std::string::npos ||
                full_path.find("/addons/") != std::string::npos) {
                if (score > 30) score -= 30;
                else score = 1;
            }

            scored.push_back({path, score, depth});
        }
    } catch (...) {}

    // Trier : meilleur score d'abord, puis plus proche de la racine (profondeur minimale)
    std::sort(scored.begin(), scored.end(), [](const ScoredIcon& a, const ScoredIcon& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.depth < b.depth;
    });

    std::vector<fs::path> candidates;
    for (const auto& si : scored) {
        candidates.push_back(si.path);
    }
    return candidates;
}

// Helper pour supprimer des chemins séparés par des points-virgules
void remove_semicolon_paths(const std::string& paths_str) {
    std::stringstream ss(paths_str);
    std::string item;
    while (std::getline(ss, item, ';')) {
        if (item.empty()) continue;
        try {
            if (fs::exists(item) || fs::is_symlink(item)) {
                fs::remove(item);
            }
        } catch (...) {}
    }
}

// Lecture du registre des applications installées
std::vector<ArchiveRecord> load_manifest(const fs::path& manifest_path, bool is_system) {
    std::vector<ArchiveRecord> records;
    for (auto& entry : core::read_manifest_or_warn(manifest_path)) {
        ArchiveRecord r;
        r.name = entry["name"];
        if (!entry["version"].empty()) r.version = entry["version"];
        r.install_dir = entry["install_dir"];
        r.binary_path = entry["binary_path"];
        r.symlink_path = entry["symlink_path"];
        r.desktop_path = entry["desktop_path"];
        r.icon_path = entry["icon_path"];
        r.is_system = is_system;
        r.scope = is_system ? "system" : "user";
        records.push_back(std::move(r));
    }
    return records;
}

// Sauvegarde du registre (lève une exception en cas d'échec)
void save_manifest(const fs::path& manifest_path, const std::vector<ArchiveRecord>& records, bool is_system) {
    std::vector<core::ManifestEntry> entries;
    for (const auto& r : records) {
        entries.push_back({
            {"name", r.name},
            {"version", r.version},
            {"install_dir", r.install_dir},
            {"binary_path", r.binary_path},
            {"symlink_path", r.symlink_path},
            {"desktop_path", r.desktop_path},
            {"icon_path", r.icon_path},
        });
    }
    core::write_manifest(manifest_path, entries, is_system);
}

} // anonymous namespace

bool ArchiveBackend::install(const std::string& file_path, bool assumeyes, const std::string& custom_icon, cli::ScopeFilter scope) {
    if (!fs::exists(file_path) || !fs::is_regular_file(file_path)) {
        std::string msg = "Fichier d'archive introuvable : '" + file_path + "'";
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

    ProgressEmitter::emit(10, "Vérification de l'archive...");

    auto [app_name, version] = parse_archive_filename(file_path);
    if (app_name.empty()) {
        std::string msg = "Nom de fichier invalide, impossible d'en tirer un nom d'application : '" + file_path + "'";
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }
    auto paths = get_paths(scope);

    if (!ProgressEmitter::is_enabled()) {
        std::cout << "\n--- Installation Archive (Tar / Zip) ---\n";
        std::cout << " • Application : " << app_name << "\n";
        std::cout << " • Version     : " << version << "\n";
        std::cout << " • Destination : " << (paths.is_system ? ("/opt/applications/" + app_name + "/") : ("~/Applications/" + app_name + "/")) << "\n";
        std::cout << " • Contexte    : " << (paths.is_system ? "Système (administrateur)" : "Utilisateur local") << "\n\n";
    }

    if (!assumeyes) {
        if (!Logger::confirm("Voulez-vous installer cette application depuis l'archive ?")) {
            Logger::info("Installation annulée.");
            return true;
        }
    }

    try {
        // Registre abîmé : on s'arrête avant de toucher à quoi que ce soit
        core::read_manifest(paths.manifest_file);

        ProgressEmitter::emit(30, "Préparation du répertoire d'installation...");
        fs::path target_app_dir = paths.apps_dir / app_name;
        if (!core::is_direct_child(paths.apps_dir, target_app_dir)) {
            throw std::runtime_error("dossier d'installation refusé : " + target_app_dir.string());
        }

        // Préparer les répertoires : l'extraction se fait à côté, l'ancienne version reste en place
        const fs::path staging_dir = paths.apps_dir / (".abpm-new-" + app_name);
        const fs::path backup_dir = paths.apps_dir / (".abpm-old-" + app_name);

        // Reprise après une installation interrompue pendant le remplacement
        if (fs::exists(backup_dir) && !fs::exists(target_app_dir)) {
            fs::rename(backup_dir, target_app_dir);
        }
        fs::remove_all(backup_dir);
        fs::remove_all(staging_dir);

        fs::create_directories(staging_dir);
        fs::create_directories(paths.bin_dir);
        fs::create_directories(paths.desktop_dir);

        // Extraction
        ProgressEmitter::emit(50, "Extraction native de l'archive...");
        if (!ProgressEmitter::is_enabled()) {
            Logger::info("Extraction native de l'archive en cours...");
        }
        bool extracted = false;
        try {
            extracted = extract_archive(file_path, staging_dir);
        } catch (const std::exception& e) {
            Logger::error(std::string("Erreur d'extraction : ") + e.what());
        }
        if (!extracted) {
            std::error_code cleanup_ec;
            fs::remove_all(staging_dir, cleanup_ec);
            std::string msg = "Échec de l'extraction de l'archive.";
            if (fs::exists(target_app_dir)) msg += " La version déjà installée est conservée.";
            ProgressEmitter::emit_error(msg);
            Logger::error(msg);
            return false;
        }

        // Refuser une archive prévue pour un autre processeur, avant de toucher à l'ancienne version
        auto staged_binaries = find_executable_binaries(staging_dir, app_name);
        const std::string foreign_arch = filter_by_architecture(staged_binaries);
        if (!foreign_arch.empty()) {
            std::error_code cleanup_ec;
            fs::remove_all(staging_dir, cleanup_ec);
            throw std::runtime_error("cette archive est prévue pour l'architecture " + foreign_arch +
                                     ", mais cet ordinateur est en " + core::host_architecture() + ".");
        }

        // Remplacement de l'ancienne version, avec retour arrière en cas d'échec
        const bool had_previous = fs::exists(target_app_dir);
        if (had_previous) {
            fs::rename(target_app_dir, backup_dir);
        }
        try {
            fs::rename(staging_dir, target_app_dir);
        } catch (...) {
            std::error_code restore_ec;
            if (had_previous) fs::rename(backup_dir, target_app_dir, restore_ec);
            fs::remove_all(staging_dir, restore_ec);
            throw;
        }
        std::error_code backup_ec;
        fs::remove_all(backup_dir, backup_ec);
        if (backup_ec) {
            Logger::warning("Ancienne version non supprimée : " + backup_dir.string());
        }
        
        // Recherche de fichiers .desktop déjà fournis dans l'archive
        auto bundled_desktops = find_bundled_desktop_files(target_app_dir);
        auto candidate_binaries = find_executable_binaries(target_app_dir, app_name);
        filter_by_architecture(candidate_binaries);

        std::vector<std::string> created_symlinks;
        std::vector<std::string> created_desktops;
        std::string primary_binary_str;

        // Recherche et copie de l'icône dans ~/.Applications/.icons/
        fs::create_directories(paths.icons_dir);
        fs::path chosen_icon;
        std::error_code ec;

        // 1. Si une icône a été spécifiée explicitement via --icon
        if (!custom_icon.empty()) {
            fs::path cip(custom_icon);
            if (fs::exists(cip) && fs::is_regular_file(cip)) {
                chosen_icon = cip;
                Logger::info("Utilisation de l'icône spécifiée : " + chosen_icon.string());
            } else {
                // Recherche par nom de fichier à l'intérieur de l'archive extraite
                for (const auto& entry : fs::recursive_directory_iterator(target_app_dir, fs::directory_options::skip_permission_denied, ec)) {
                    if (entry.is_regular_file(ec)) {
                        std::string entry_fname = entry.path().filename().string();
                        if (entry_fname == custom_icon || entry.path().string().ends_with(custom_icon)) {
                            chosen_icon = entry.path();
                            Logger::info("Icône spécifiée trouvée dans l'archive : " + chosen_icon.string());
                            break;
                        }
                    }
                }
                if (chosen_icon.empty()) {
                    Logger::warning("L'icône spécifiée '" + custom_icon + "' est introuvable. Recherche automatique...");
                }
            }
        }

        // 2. Recherche automatique parmi les images trouvées dans l'archive
        if (chosen_icon.empty()) {
            auto candidates = find_candidate_icons(target_app_dir, app_name);

            if (candidates.size() == 1) {
                chosen_icon = candidates[0];
                Logger::info("Icône unique détectée : " + fs::relative(chosen_icon, target_app_dir).string());
            } else if (candidates.size() > 1) {
                // Mode non interactif (-y / --yes)
                if (assumeyes) {
                    chosen_icon = candidates[0];
                    Logger::info("Sélection automatique de l'icône : " + fs::relative(chosen_icon, target_app_dir).string());
                } else {
                    // Sélection interactive par l'utilisateur
                    std::cout << "\nPlusieurs icônes potentielles ont été trouvées dans l'archive :\n";
                    size_t max_show = std::min(candidates.size(), (size_t)15);
                    for (size_t i = 0; i < max_show; ++i) {
                        fs::path rel = fs::relative(candidates[i], target_app_dir);
                        std::cout << "  [" << (i + 1) << "] " << rel.string()
                                  << (i == 0 ? " (Recommandé)" : "") << "\n";
                    }
                    if (candidates.size() > max_show) {
                        std::cout << "  ... et " << (candidates.size() - max_show) << " autre(s) image(s)\n";
                    }

                    std::cout << "Choisissez le numéro de l'icône à utiliser (1-" << max_show << ") [1] : " << std::flush;
                    std::string line;
                    std::getline(std::cin, line);
                    size_t choice = 1;
                    if (!line.empty()) {
                        try {
                            choice = std::stoul(line);
                        } catch (...) {
                            choice = 1;
                        }
                    }
                    if (choice < 1 || choice > max_show) {
                        choice = 1;
                    }
                    chosen_icon = candidates[choice - 1];
                    Logger::info("Icône sélectionnée : " + fs::relative(chosen_icon, target_app_dir).string());
                }
            }
        }

        std::string default_icon_str = "application-x-executable";

        if (!chosen_icon.empty()) {
            std::string ext = chosen_icon.extension().string();
            std::string safe_name = app_name;
            std::replace(safe_name.begin(), safe_name.end(), ' ', '-');
            fs::path dest_icon = paths.icons_dir / (safe_name + ext);
            try {
                fs::copy_file(chosen_icon, dest_icon, fs::copy_options::overwrite_existing);
                default_icon_str = dest_icon.string();
                Logger::info("Icône copiée : " + dest_icon.string());
            } catch (...) {
                default_icon_str = chosen_icon.string();
            }
        } else {
            // 3. Dernier recours : une icône enfermée dans un fichier .asar ou .ico
            std::string safe_name = app_name;
            std::replace(safe_name.begin(), safe_name.end(), ' ', '-');
            fs::path dest_icon = paths.icons_dir / (safe_name + ".png");
            if (extract_embedded_icon(target_app_dir, app_name, dest_icon)) {
                chosen_icon = dest_icon;
                default_icon_str = dest_icon.string();
                Logger::info("Icône extraite de l'application : " + dest_icon.string());
            } else {
                Logger::warning("Aucune icône trouvée dans l'archive : icône par défaut utilisée.");
            }
        }

        ProgressEmitter::emit(80, "Configuration des binaires, icônes et lanceurs bureau...");

        // Retirer les liens et lanceurs créés par la version précédente de cette application
        for (const auto& old : load_manifest(paths.manifest_file, paths.is_system)) {
            if (old.name != app_name) continue;
            std::stringstream old_links(old.symlink_path);
            std::string old_link;
            while (std::getline(old_links, old_link, ';')) {
                if (core::is_link_into(old_link, target_app_dir)) fs::remove(old_link);
            }
            remove_semicolon_paths(old.desktop_path);
        }

        // Ne crée un lien que si le nom de commande est libre
        auto link_command = [&](const fs::path& binary) {
            std::string name = binary.filename().string();
            fs::path link = paths.bin_dir / name;
            if (core::is_link_into(link, target_app_dir)) return; // déjà créé pour cette application
            if (core::path_is_taken(link) || core::command_exists_elsewhere(name, paths.bin_dir)) {
                Logger::warning("La commande '" + name + "' existe déjà : lien non créé, utilisez le lanceur bureau.");
                return;
            }
            fs::create_symlink(binary, link);
            created_symlinks.push_back(link.string());
            Logger::info("Lien symbolique créé : " + link.string());
        };

        if (!bundled_desktops.empty()) {
            if (!ProgressEmitter::is_enabled()) {
                Logger::info("Fichier(s) .desktop détecté(s) dans l'archive (" + std::to_string(bundled_desktops.size()) + ")");
            }

            for (const auto& bdf : bundled_desktops) {
                std::ifstream in_df(bdf);
                if (!in_df.is_open()) continue;

                std::string line;
                std::vector<std::string> desktop_lines;
                std::string exec_bin_name;

                while (std::getline(in_df, line)) {
                    if (line.starts_with("Exec=")) {
                        std::string exec_val = line.substr(5);
                        // Extraire le premier mot qui correspond au binaire
                        std::stringstream ss(exec_val);
                        ss >> exec_bin_name;
                        // Nettoyer si chemin
                        exec_bin_name = fs::path(exec_bin_name).filename().string();
                    }
                    desktop_lines.push_back(line);
                }

                // Trouver le binaire correspondant dans le dossier extrait
                fs::path matched_binary;
                for (const auto& cb : candidate_binaries) {
                    if (cb.filename().string() == exec_bin_name) {
                        matched_binary = cb;
                        break;
                    }
                }
                if (matched_binary.empty() && !candidate_binaries.empty()) {
                    matched_binary = candidate_binaries[0];
                }

                if (!matched_binary.empty()) {
                    fs::permissions(matched_binary,
                        fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add);

                    if (primary_binary_str.empty()) {
                        primary_binary_str = matched_binary.string();
                    }

                    // Lien symbolique
                    link_command(matched_binary);
                }

                // Générer le .desktop adapté
                fs::path target_desktop = core::choose_desktop_path(paths.desktop_dir, app_name, bdf.filename().string());
                std::ofstream out_df(target_desktop);
                const bool has_icon = std::any_of(desktop_lines.begin(), desktop_lines.end(),
                    [](const std::string& dl) { return dl.starts_with("Icon="); });
                for (const auto& dl : desktop_lines) {
                    if (dl.starts_with("[Desktop Entry]") && !has_icon) {
                        out_df << dl << "\nIcon=" << default_icon_str << "\n";
                    } else if (dl.starts_with("Exec=") && !matched_binary.empty()) {
                        out_df << "Exec=\"" << matched_binary.string() << "\" %U\n";
                    } else if (dl.starts_with("Icon=") && !chosen_icon.empty()) {
                        out_df << "Icon=" << default_icon_str << "\n";
                    } else {
                        out_df << dl << "\n";
                    }
                }
                created_desktops.push_back(target_desktop.string());
                Logger::info("Lanceur bureau configuré : " + target_desktop.string());
            }
        } else {
            // Aucun .desktop fourni : on traite les binaires exécutables détectés
            if (candidate_binaries.empty()) {
                Logger::warning("Aucun fichier exécutable évident n'a été détecté dans l'archive.");
                primary_binary_str = target_app_dir.string();
            } else {
                std::set<std::string> seen_names;
                for (size_t i = 0; i < candidate_binaries.size(); ++i) {
                    const auto& binary = candidate_binaries[i];
                    std::string bin_name = binary.filename().string();
                    if (!seen_names.insert(bin_name).second) continue; // même nom déjà traité

                    fs::permissions(binary,
                        fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add);

                    if (i == 0) {
                        primary_binary_str = binary.string();
                    }

                    // Lien symbolique dans le PATH
                    link_command(binary);

                    // Fichier .desktop
                    std::string desktop_app_name = (i == 0) ? app_name : (app_name + " (" + bin_name + ")");
                    fs::path target_desktop = core::choose_desktop_path(paths.desktop_dir, app_name, bin_name + ".desktop");

                    {
                        std::ofstream df(target_desktop);
                        df << "[Desktop Entry]\n";
                        df << "Name=" << desktop_app_name << "\n";
                        df << "Exec=\"" << binary.string() << "\"\n";
                        df << "Icon=" << default_icon_str << "\n";
                        df << "Type=Application\n";
                        df << "Terminal=false\n";
                        df << "Categories=Utility;Application;\n";
                        df << "Comment=Application installée via archive avec abpm\n";
                    }
                    created_desktops.push_back(target_desktop.string());
                    Logger::info("Lanceur bureau créé : " + target_desktop.string());
                }
            }
        }

        // Enregistrement dans le registre
        auto records = load_manifest(paths.manifest_file, paths.is_system);
        records.erase(std::remove_if(records.begin(), records.end(),
            [&](const ArchiveRecord& r) { return r.name == app_name; }), records.end());

        // Joindre les chemins avec des points-virgules pour le stockage
        std::string all_symlinks;
        for (size_t i = 0; i < created_symlinks.size(); ++i) {
            all_symlinks += created_symlinks[i] + (i + 1 < created_symlinks.size() ? ";" : "");
        }
        std::string all_desktops;
        for (size_t i = 0; i < created_desktops.size(); ++i) {
            all_desktops += created_desktops[i] + (i + 1 < created_desktops.size() ? ";" : "");
        }

        ArchiveRecord rec;
        rec.name = app_name;
        rec.install_dir = target_app_dir.string();
        rec.binary_path = primary_binary_str;
        rec.symlink_path = all_symlinks;
        rec.desktop_path = all_desktops;
        rec.icon_path = default_icon_str;
        rec.version = version;
        rec.is_system = paths.is_system;
        rec.scope = paths.is_system ? "system" : "user";
        records.push_back(std::move(rec));

        ProgressEmitter::emit(95, "Enregistrement de l'application...");
        save_manifest(paths.manifest_file, records, paths.is_system);

        ProgressEmitter::emit(100, "Installation de " + app_name + " terminée avec succès");
        if (!ProgressEmitter::is_enabled()) {
            Logger::success("Application '" + app_name + "' installée avec succès depuis l'archive !");
        }
        return true;

    } catch (const std::exception& e) {
        std::string msg = std::string("Erreur lors de l'installation de l'archive : ") + e.what();
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) {
            Logger::error(msg);
        }
        return false;
    }
}

std::vector<PackageInfo> ArchiveBackend::list_installed(cli::ScopeFilter scope) {
    std::vector<PackageInfo> results;

    // Utilisateur
    if (scope != cli::ScopeFilter::SYSTEM) {
        auto user_paths = get_paths(cli::ScopeFilter::USER);
        auto user_records = load_manifest(user_paths.manifest_file, false);
        for (const auto& r : user_records) {
            PackageInfo info;
            info.name = r.name;
            info.id = r.install_dir;
            info.version = r.version;
            info.arch = core::installed_architecture(r.binary_path);
            info.source = PackageSource::TAR;
            info.origin = "archive (user)";
            info.is_system = false;
            results.push_back(std::move(info));
        }
    }

    // Système (/opt/applications)
    if (scope != cli::ScopeFilter::USER) {
        auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
        auto sys_records = load_manifest(sys_paths.manifest_file, true);
        for (const auto& r : sys_records) {
            PackageInfo info;
            info.name = r.name;
            info.id = r.install_dir;
            info.version = r.version;
            info.arch = core::installed_architecture(r.binary_path);
            info.source = PackageSource::TAR;
            info.origin = "archive (système)";
            info.is_system = true;
            results.push_back(std::move(info));
        }
    }

    return results;
}

bool ArchiveBackend::is_installed(std::string_view name, cli::ScopeFilter scope) {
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

bool ArchiveBackend::is_system(std::string_view name) {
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

bool ArchiveBackend::remove(const std::vector<std::string>& package_names, cli::ScopeFilter scope) {
    if (package_names.empty()) return true;

    bool all_ok = true;

    for (const auto& pkg : package_names) {
        ProgressEmitter::emit(10, "Arrêt des processus et préparation...");

        bool found = false;

        // 1. Espace utilisateur
        if (scope != cli::ScopeFilter::SYSTEM) {
            auto user_paths = get_paths(cli::ScopeFilter::USER);
            auto user_records = load_manifest(user_paths.manifest_file, false);
            auto uit = std::find_if(user_records.begin(), user_records.end(),
                [&](const ArchiveRecord& r) { return r.name == pkg; });

            if (uit != user_records.end()) {
                found = true;
                try {
                    ProgressEmitter::emit(30, "Suppression des fichiers du répertoire d'installation...");
                    std::error_code ec;
                    if (fs::exists(uit->install_dir)) {
                        fs::remove_all(uit->install_dir, ec);
                        if (ec) throw std::runtime_error(ec.message());
                    }

                    ProgressEmitter::emit(60, "Suppression du raccourci de commande et du fichier .desktop...");
                    remove_semicolon_paths(uit->symlink_path);
                    remove_semicolon_paths(uit->desktop_path);
                    if (!uit->icon_path.empty() && fs::exists(uit->icon_path)) {
                        fs::remove(uit->icon_path, ec);
                    }

                    ProgressEmitter::emit(85, "Mise à jour du registre abpm...");
                    user_records.erase(uit);
                    save_manifest(user_paths.manifest_file, user_records, false);

                    ProgressEmitter::emit(100, "Application archive '" + pkg + "' désinstallée avec succès !");
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::success("Application archive utilisateur '" + pkg + "' désinstallée avec succès.");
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

        // 2. Espace système
        if (!found && scope != cli::ScopeFilter::USER) {
            auto sys_paths = get_paths(cli::ScopeFilter::SYSTEM);
            auto sys_records = load_manifest(sys_paths.manifest_file, true);
            auto sit = std::find_if(sys_records.begin(), sys_records.end(),
                [&](const ArchiveRecord& r) { return r.name == pkg; });

            if (sit != sys_records.end()) {
                found = true;
                if (geteuid() != 0) {
                    std::string err = "L'application '" + pkg + "' est installée au niveau système. Privilèges root requis.";
                    ProgressEmitter::emit_error(err);
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::warning("L'application '" + pkg + "' est installée au niveau système.");
                        Logger::info("Relancez avec sudo pour la supprimer : 'sudo abpm remove " + pkg + "'");
                    }
                    all_ok = false;
                    continue;
                }

                try {
                    ProgressEmitter::emit(30, "Suppression des fichiers du répertoire d'installation...");
                    std::error_code ec;
                    if (fs::exists(sit->install_dir)) {
                        fs::remove_all(sit->install_dir, ec);
                        if (ec) throw std::runtime_error(ec.message());
                    }

                    ProgressEmitter::emit(60, "Suppression du raccourci de commande et du fichier .desktop...");
                    remove_semicolon_paths(sit->symlink_path);
                    remove_semicolon_paths(sit->desktop_path);
                    if (!sit->icon_path.empty() && fs::exists(sit->icon_path)) {
                        fs::remove(sit->icon_path, ec);
                    }

                    ProgressEmitter::emit(85, "Mise à jour du registre abpm...");
                    sys_records.erase(sit);
                    save_manifest(sys_paths.manifest_file, sys_records, true);

                    ProgressEmitter::emit(100, "Application archive '" + pkg + "' désinstallée avec succès !");
                    if (!ProgressEmitter::is_enabled()) {
                        Logger::success("Application archive système '" + pkg + "' désinstallée avec succès.");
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
            std::string err = "Aucune application archive nommée '" + pkg + "' n'a été trouvée.";
            ProgressEmitter::emit_error(err);
            if (!ProgressEmitter::is_enabled()) {
                Logger::error(err);
            }
            all_ok = false;
        }
    }

    return all_ok;
}

bool ArchiveBackend::set_icon(const std::string& name, const std::string& icon_path) {
    if (!fs::exists(icon_path)) {
        Logger::error("Fichier d'icône introuvable : " + icon_path);
        return false;
    }

    auto user_paths = get_paths(false);
    auto user_records = load_manifest(user_paths.manifest_file, false);
    auto uit = std::find_if(user_records.begin(), user_records.end(),
        [&](const ArchiveRecord& r) { return r.name == name; });

    bool is_system = false;
    std::string desktop_paths_str;
    fs::path icons_dir;

    if (uit != user_records.end()) {
        desktop_paths_str = uit->desktop_path;
        icons_dir = user_paths.icons_dir;
    } else {
        auto sys_paths = get_paths(true);
        auto sys_records = load_manifest(sys_paths.manifest_file, true);
        auto sit = std::find_if(sys_records.begin(), sys_records.end(),
            [&](const ArchiveRecord& r) { return r.name == name; });
        if (sit != sys_records.end()) {
            is_system = true;
            desktop_paths_str = sit->desktop_path;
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

        // Mettre à jour chaque fichier .desktop associé
        std::stringstream ss(desktop_paths_str);
        std::string dt_file;
        while (std::getline(ss, dt_file, ';')) {
            if (dt_file.empty() || !fs::exists(dt_file)) continue;

            std::ifstream df_in(dt_file);
            std::string line;
            std::vector<std::string> lines;
            while (std::getline(df_in, line)) {
                if (line.starts_with("Icon=")) {
                    lines.push_back("Icon=" + dest_icon.string());
                } else {
                    lines.push_back(line);
                }
            }
            std::ofstream df_out(dt_file);
            for (const auto& l : lines) df_out << l << "\n";
        }

        Logger::success("Icône de l'application '" + name + "' mise à jour avec succès !");
        Logger::info("Nouvelle icône : " + dest_icon.string());
        return true;
    } catch (const std::exception& e) {
        Logger::error("Erreur lors du changement d'icône : " + std::string(e.what()));
        return false;
    }
}

} // namespace abpm::archive