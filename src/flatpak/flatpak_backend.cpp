#include "abpm/flatpak/flatpak_backend.hpp"
#include "abpm/core/logger.hpp"
#include "abpm/core/process.hpp"
#include "abpm/core/progress_emitter.hpp"
#include "abpm/core/categorizer.hpp"
#include <flatpak.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <filesystem>
#include <unistd.h>

namespace abpm::flatpak {

    namespace fs = std::filesystem;

using core::PackageInfo;
using core::PackageSource;
using core::Logger;
using core::UpdateInfo;
using core::ProgressEmitter;
using core::Categorizer;

static void collect_from_installation(FlatpakInstallation* installation, 
                                      const std::string& origin_label,
                                      std::vector<PackageInfo>& out_packages) {
    if (!installation) return;

    g_autoptr(GError) error = nullptr;
    g_autoptr(GPtrArray) refs = flatpak_installation_list_installed_refs_by_kind(
        installation, FLATPAK_REF_KIND_APP, nullptr, &error);

    if (!refs) {
        if (error) {
            Logger::warning(std::string("Flatpak (") + origin_label + ") : " + error->message);
        }
        return;
    }

    for (guint i = 0; i < refs->len; ++i) {
        auto* ref = FLATPAK_INSTALLED_REF(g_ptr_array_index(refs, i));
        
        const char* raw_id = flatpak_ref_get_name(FLATPAK_REF(ref));
        const char* raw_name = flatpak_installed_ref_get_appdata_name(ref);
        const char* raw_version = flatpak_installed_ref_get_appdata_version(ref);
        const char* raw_arch = flatpak_ref_get_arch(FLATPAK_REF(ref));

        PackageInfo pkg;
        pkg.id = raw_id ? raw_id : "";
        pkg.name = raw_name ? raw_name : pkg.id;
        pkg.version = raw_version ? raw_version : "inconnue";
        pkg.arch = raw_arch ? raw_arch : "";
        pkg.source = PackageSource::FLATPAK;
        pkg.origin = origin_label;

        out_packages.push_back(std::move(pkg));
    }
}

std::vector<PackageInfo> FlatpakBackend::list_installed() {
    std::vector<PackageInfo> results;

    // 1. Applications système
    g_autoptr(GError) err_sys = nullptr;
    g_autoptr(FlatpakInstallation) sys_inst = flatpak_installation_new_system(nullptr, &err_sys);
    collect_from_installation(sys_inst, "system", results);

    // 2. Applications utilisateur (~/.local/share/flatpak)
    g_autoptr(GError) err_user = nullptr;
    g_autoptr(FlatpakInstallation) user_inst = flatpak_installation_new_user(nullptr, &err_user);
    collect_from_installation(user_inst, "user", results);

    return results;
}

static std::string to_lower(std::string_view str) {
    std::string lower(str);
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    return lower;
}
std::vector<PackageInfo> FlatpakBackend::search(std::string_view term) {
    std::vector<PackageInfo> results;
    std::string needle = to_lower(term);
    g_autoptr(GError) err = nullptr;
    g_autoptr(FlatpakInstallation) inst = flatpak_installation_new_system(nullptr, &err);
    if (!inst) return results;
    // Lister les dépôts distants configurés (ex: flathub)
    g_autoptr(GPtrArray) remotes = flatpak_installation_list_remotes(inst, nullptr, &err);
    if (!remotes) return results;
    const char* default_arch = flatpak_get_default_arch();
    for (guint r = 0; r < remotes->len; ++r) {
        auto* remote = FLATPAK_REMOTE(g_ptr_array_index(remotes, r));
        const char* remote_name = flatpak_remote_get_name(remote);
        if (flatpak_remote_get_disabled(remote)) continue;
        // Récupérer les paquets distants (avec fallback sur le cache si hors-ligne)
        g_autoptr(GError) r_err = nullptr;
        g_autoptr(GPtrArray) refs = flatpak_installation_list_remote_refs_sync_full(
            inst, remote_name, FLATPAK_QUERY_FLAGS_ONLY_CACHED, nullptr, &r_err);
        if (!refs) continue;
        for (guint i = 0; i < refs->len; ++i) {
            auto* ref = FLATPAK_REF(g_ptr_array_index(refs, i));
            
            // On ne cherche que les vraies applications (pas les runtimes/sources)
            if (flatpak_ref_get_kind(ref) != FLATPAK_REF_KIND_APP) continue;
            const char* arch = flatpak_ref_get_arch(ref);
            if (arch && default_arch && std::strcmp(arch, default_arch) != 0) continue;
            const char* raw_id = flatpak_ref_get_name(ref);
            if (!raw_id) continue;
            std::string id_str = raw_id;
            if (to_lower(id_str).find(needle) != std::string::npos) {
                PackageInfo info;
                info.id = id_str;
                info.name = id_str;
                info.version = flatpak_ref_get_branch(ref) ? flatpak_ref_get_branch(ref) : "";
                info.arch = arch ? arch : "";
                info.source = PackageSource::FLATPAK;
                info.origin = remote_name ? remote_name : "flathub";
                results.push_back(std::move(info));
            }
        }
    }
    return results;
}

// Renvoie false si la recherche a échoué (réseau, dépôt Flatpak illisible...)
static bool collect_updates_from_installation(FlatpakInstallation* inst,
                                              const std::string& default_origin,
                                              std::vector<UpdateInfo>& out_updates) {
    if (!inst) return true;
    g_autoptr(GError) err = nullptr;
    g_autoptr(GPtrArray) refs = flatpak_installation_list_installed_refs_for_update(inst, nullptr, &err);
    if (!refs) {
        Logger::error("Erreur vérification Flatpak, " + default_origin + " : " + (err ? err->message : "inconnue"));
        return false;
    }

    const char* home = std::getenv("HOME");
    std::string home_str = home ? home : "";

    for (guint i = 0; i < refs->len; ++i) {
        auto* ref = FLATPAK_INSTALLED_REF(g_ptr_array_index(refs, i));
        const char* raw_id = flatpak_ref_get_name(FLATPAK_REF(ref));
        const char* raw_name = flatpak_installed_ref_get_appdata_name(ref);
        const char* raw_ver = flatpak_installed_ref_get_appdata_version(ref);
        const char* raw_summary = flatpak_installed_ref_get_appdata_summary(ref);
        const char* origin = flatpak_installed_ref_get_origin(ref);
        const char* arch = flatpak_ref_get_arch(FLATPAK_REF(ref));
        FlatpakRefKind kind = flatpak_ref_get_kind(FLATPAK_REF(ref));

        UpdateInfo info;
        std::string id = raw_id ? raw_id : "";
        info.id = id;
        info.package = id;
        info.current_ver = raw_ver ? raw_ver : "actuelle";
        info.new_ver = "disponible";
        info.arch = arch ? arch : "";
        info.source = PackageSource::FLATPAK;
        info.origin = origin ? origin : default_origin;

        // Détection runtimes / composants système
        if (kind == FLATPAK_REF_KIND_RUNTIME || id.find("Platform") != std::string::npos ||
            id.find(".Locale") != std::string::npos || id.find("Sdk") != std::string::npos) {
            info.category = "system";
            if (id.find(".Locale") != std::string::npos) {
                info.icon = "preferences-desktop-locale";
                info.summary = "Fichiers linguistiques de l'application";
                size_t last_dot = id.rfind(".Locale");
                std::string base_id = id.substr(0, last_dot);
                size_t prev_dot = base_id.rfind('.');
                std::string app_part = (prev_dot != std::string::npos) ? base_id.substr(prev_dot + 1) : base_id;
                info.name = (raw_name && strlen(raw_name) > 0) ? (std::string(raw_name) + " (Traductions)") : (app_part + " (Traductions)");
            } else {
                info.icon = "system-component";
                info.summary = raw_summary ? raw_summary : ("Composant d'exécution Flatpak (" + id + ")");
                info.name = (raw_name && strlen(raw_name) > 0) ? raw_name : id;
            }
        } else {
            // Application Flatpak (FLATPAK_REF_KIND_APP)
            core::DesktopMeta meta;
            fs::path sys_desktop = "/var/lib/flatpak/exports/share/applications/" + id + ".desktop";
            fs::path user_desktop = home_str + "/.local/share/flatpak/exports/share/applications/" + id + ".desktop";

            bool parsed = false;
            if (fs::exists(sys_desktop)) {
                parsed = Categorizer::parse_desktop_file(sys_desktop, meta);
            } else if (!home_str.empty() && fs::exists(user_desktop)) {
                parsed = Categorizer::parse_desktop_file(user_desktop, meta);
            }

            if (parsed) {
                info.name = (raw_name && strlen(raw_name) > 0) ? raw_name : meta.name;
                info.category = meta.category; // "utility" ou "app"
                info.icon = !meta.icon.empty() ? meta.icon : id;
                info.summary = raw_summary ? raw_summary : (!meta.summary.empty() ? meta.summary : "Application Flatpak");
            } else {
                info.name = (raw_name && strlen(raw_name) > 0) ? raw_name : id;
                info.category = "app";
                info.icon = id;
                info.summary = raw_summary ? raw_summary : "Application Flatpak";
            }
        }

        out_updates.push_back(std::move(info));
    }
    return true;
}


std::vector<UpdateInfo> FlatpakBackend::check_updates(bool* failed) {
    std::vector<UpdateInfo> updates;
    // 1. Mises à jour système
    g_autoptr(GError) err_sys = nullptr;
    g_autoptr(FlatpakInstallation) sys_inst = flatpak_installation_new_system(nullptr, &err_sys);
    const bool sys_ok = collect_updates_from_installation(sys_inst, "flathub (system)", updates);
    // 2. Mises à jour utilisateur
    g_autoptr(GError) err_user = nullptr;
    g_autoptr(FlatpakInstallation) user_inst = flatpak_installation_new_user(nullptr, &err_user);
    const bool user_ok = collect_updates_from_installation(user_inst, "flathub (user)", updates);
    if (failed && (!sys_ok || !user_ok)) *failed = true;
    return updates;
}

namespace {

// Part de la barre de progression réservée à une transaction
struct ProgressRange {
    int start;
    int span;
};

struct UpdateResult {
    bool ok{true};
    size_t matched{0}; // mises à jour retenues
};

// Met à jour une installation Flatpak (système ou utilisateur)
UpdateResult update_installation(FlatpakInstallation* inst, const std::string& label,
                                 const std::vector<std::string>& target_apps, ProgressRange range) {
    UpdateResult result;

    auto fail = [&](const std::string& msg) {
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) Logger::error(msg);
        result.ok = false;
        return result;
    };

    g_autoptr(GError) refs_err = nullptr;
    g_autoptr(GPtrArray) refs = flatpak_installation_list_installed_refs_for_update(inst, nullptr, &refs_err);
    if (!refs) {
        return fail("Recherche des mises à jour Flatpak (" + label + ") impossible : " + (refs_err ? refs_err->message : "inconnue"));
    }
    if (refs->len == 0) return result;

    g_autoptr(GError) tx_err = nullptr;
    g_autoptr(FlatpakTransaction) tx = flatpak_transaction_new_for_installation(inst, nullptr, &tx_err);
    if (!tx) {
        return fail("Impossible d'initialiser la transaction Flatpak (" + label + ") : " + (tx_err ? tx_err->message : "inconnue"));
    }
    // Une application utilisateur peut dépendre d'un runtime installé au niveau système
    if (flatpak_installation_get_is_user(inst)) {
        flatpak_transaction_add_default_dependency_sources(tx);
    }

    for (guint i = 0; i < refs->len; ++i) {
        auto* ref = FLATPAK_INSTALLED_REF(g_ptr_array_index(refs, i));
        const char* formatted_ref = flatpak_ref_format_ref_cached(FLATPAK_REF(ref));
        const char* name = flatpak_ref_get_name(FLATPAK_REF(ref));
        if (!formatted_ref) continue;

        // Si des cibles sont spécifiées, ne garder que les refs correspondantes
        if (!target_apps.empty()) {
            bool matches = std::any_of(target_apps.begin(), target_apps.end(), [&](const std::string& target) {
                return name && (target == name || std::string(name).ends_with("." + target) || target == formatted_ref);
            });
            if (!matches) continue;
        }

        g_autoptr(GError) add_err = nullptr;
        if (flatpak_transaction_add_update(tx, formatted_ref, nullptr, nullptr, &add_err)) {
            result.matched++;
        } else if (add_err && !ProgressEmitter::is_enabled()) {
            Logger::warning(std::string("Impossible d'ajouter ") + formatted_ref + " : " + add_err->message);
        }
    }

    if (flatpak_transaction_is_empty(tx)) return result;

    // Afficher chaque opération en cours et brancher le suivi de progression
    g_signal_connect(tx, "new-operation", G_CALLBACK(+[](FlatpakTransaction*, FlatpakTransactionOperation* op, FlatpakTransactionProgress* progress, gpointer data) {
        const char* r = flatpak_transaction_operation_get_ref(op);
        if (!ProgressEmitter::is_enabled()) {
            Logger::info(std::string("Mise à jour en cours : ") + (r ? r : ""));
        }
        if (progress) {
            flatpak_transaction_progress_set_update_frequency(progress, 250);
            g_signal_connect(progress, "changed", G_CALLBACK(+[](FlatpakTransactionProgress* p, gpointer range_data) {
                if (!ProgressEmitter::is_enabled()) return;
                const auto* r = static_cast<const ProgressRange*>(range_data);
                int pct = r->start + flatpak_transaction_progress_get_progress(p) * r->span / 100;
                char* status = flatpak_transaction_progress_get_status(p);
                std::string msg = (status && strlen(status) > 0) ? status : "Mise à jour Flatpak en cours...";
                g_free(status);
                ProgressEmitter::emit(pct, msg);
            }), data);
        }
    }), &range);

    if (!ProgressEmitter::is_enabled()) {
        Logger::info("Exécution de la transaction Flatpak (" + label + ")...");
    }
    g_autoptr(GError) run_err = nullptr;
    if (!flatpak_transaction_run(tx, nullptr, &run_err)) {
        return fail("Échec de la transaction Flatpak (" + label + ") : " + (run_err ? run_err->message : "inconnue"));
    }
    return result;
}

} // anonymous namespace

bool FlatpakBackend::update(const std::vector<std::string>& target_apps) {
    ProgressEmitter::emit(0, "Initialisation de la mise à jour Flatpak...");

    g_autoptr(GError) err_sys = nullptr;
    g_autoptr(FlatpakInstallation) sys_inst = flatpak_installation_new_system(nullptr, &err_sys);
    g_autoptr(GError) err_user = nullptr;
    g_autoptr(FlatpakInstallation) user_inst = flatpak_installation_new_user(nullptr, &err_user);
    if (!sys_inst && !user_inst) {
        std::string err_msg = std::string("Erreur d'accès à Flatpak : ") + (err_sys ? err_sys->message : "inconnue");
        ProgressEmitter::emit_error(err_msg);
        if (!ProgressEmitter::is_enabled()) Logger::error(err_msg);
        return false;
    }

    ProgressEmitter::emit(10, "Recherche des mises à jour Flatpak...");
    UpdateResult sys_result;
    UpdateResult user_result;
    if (sys_inst) sys_result = update_installation(sys_inst, "système", target_apps, {15, 40});
    if (user_inst) user_result = update_installation(user_inst, "utilisateur", target_apps, {55, 40});

    if (!sys_result.ok || !user_result.ok) return false;

    if (sys_result.matched + user_result.matched == 0) {
        if (!target_apps.empty()) {
            std::string err_msg = "Aucune mise à jour disponible pour les applications Flatpak spécifiées.";
            ProgressEmitter::emit_error(err_msg);
            if (!ProgressEmitter::is_enabled()) Logger::error(err_msg);
            return false;
        }
        if (!ProgressEmitter::is_enabled()) {
            Logger::success("Toutes les applications Flatpak sont déjà à jour !");
        }
        ProgressEmitter::emit(100, "Toutes les applications Flatpak sont déjà à jour");
        return true;
    }

    ProgressEmitter::emit(100, "Mises à jour Flatpak appliquées avec succès");
    if (!ProgressEmitter::is_enabled()) {
        Logger::success("Mises à jour Flatpak appliquées avec succès !");
    }
    return true;
}

bool FlatpakBackend::install(std::string_view app_name, bool assumeyes, cli::ScopeFilter scope) {
    return install(std::vector<std::string>{std::string(app_name)}, assumeyes, scope);
}

static bool has_remote(FlatpakInstallation* inst, const std::string& name) {
    g_autoptr(GError) err = nullptr;
    g_autoptr(FlatpakRemote) remote = flatpak_installation_get_remote_by_name(inst, name.c_str(), nullptr, &err);
    return remote != nullptr;
}

bool FlatpakBackend::install(const std::vector<std::string>& app_names, bool assumeyes, cli::ScopeFilter scope) {
    if (app_names.empty()) return true;

    const bool for_user = (scope == cli::ScopeFilter::USER);
    if (for_user && geteuid() == 0) {
        std::string err_msg = "L'option --user s'utilise sans sudo : l'application serait installée pour root.";
        ProgressEmitter::emit_error(err_msg);
        Logger::error(err_msg);
        return false;
    }

    g_autoptr(GError) err = nullptr;
    g_autoptr(FlatpakInstallation) inst = for_user ? flatpak_installation_new_user(nullptr, &err)
                                                   : flatpak_installation_new_system(nullptr, &err);
    if (!inst) {
        std::string err_msg = std::string("Impossible d'accéder à Flatpak : ") + (err ? err->message : "inconnu");
        ProgressEmitter::emit_error(err_msg);
        Logger::error(err_msg);
        return false;
    }

    ProgressEmitter::emit(5, "Recherche des applications sur Flathub...");

    std::vector<PackageInfo> chosen_apps;
    std::vector<std::string> not_found;

    for (const auto& app_name : app_names) {
        auto candidates = search(app_name);
        if (for_user) {
            // Seul Flathub peut être ajouté automatiquement au compte de l'utilisateur
            std::erase_if(candidates, [&](const PackageInfo& c) {
                return c.origin != "flathub" && !has_remote(inst, c.origin);
            });
        }
        if (candidates.empty()) {
            not_found.push_back(app_name);
            continue;
        }
        PackageInfo chosen = candidates[0];
        std::string needle = to_lower(app_name);
        bool has_match = false;
        for (const auto& c : candidates) {
            std::string lower_id = to_lower(c.id);
            if (lower_id != needle && !lower_id.ends_with("." + needle)) continue;
            // À nom égal, préférer la branche stable (search() range la branche dans version)
            if (!has_match || c.version == "stable") {
                chosen = c;
                has_match = true;
            }
            if (c.version == "stable") break;
        }
        chosen_apps.push_back(chosen);
    }

    if (!not_found.empty()) {
        for (const auto& nf : not_found) {
            Logger::warning("L'application Flatpak '" + nf + "' est introuvable sur Flathub.");
        }
    }

    if (chosen_apps.empty()) {
        Logger::error("Aucune des applications Flatpak spécifiées n'a été trouvée.");
        return false;
    }

    // 2. Afficher ce qui va être installé
    if (!ProgressEmitter::is_enabled()) {
        std::cout << "\n--- Application(s) Flatpak à installer (" << chosen_apps.size() << ", "
                  << (for_user ? "pour vous seulement" : "pour tout le système") << ") ---\n";
        for (const auto& app : chosen_apps) {
            std::cout << " • " << app.name << " [" << app.id << " / " << app.origin << " v" << app.version << "]\n";
        }
        std::cout << "\n";
    }

    // 3. Demander confirmation
    if (!assumeyes) {
        if (!Logger::confirm("Voulez-vous installer ces applications Flatpak ?")) {
            Logger::info("Installation annulée.");
            return true;
        }
    }

    ProgressEmitter::emit(15, "Préparation de l'installation Flatpak...");

    // 4. Flathub est souvent configuré pour le système, mais pas pour l'utilisateur
    const bool needs_flathub = std::any_of(chosen_apps.begin(), chosen_apps.end(),
        [](const PackageInfo& app) { return app.origin == "flathub"; });
    if (for_user && needs_flathub && !has_remote(inst, "flathub")) {
        Logger::info("Ajout du dépôt Flathub à votre compte...");
        if (core::run_process({"flatpak", "remote-add", "--user", "--if-not-exists", "flathub",
                               "https://dl.flathub.org/repo/flathub.flatpakrepo"}, ProgressEmitter::is_enabled()) != 0) {
            std::string err_msg = "Impossible d'ajouter Flathub à votre compte. Vérifiez votre connexion Internet.";
            ProgressEmitter::emit_error(err_msg);
            Logger::error(err_msg);
            return false;
        }
        flatpak_installation_drop_caches(inst, nullptr, nullptr);
    }

    // 5. Lancer la transaction d'installation
    g_autoptr(GError) tx_err = nullptr;
    g_autoptr(FlatpakTransaction) tx = flatpak_transaction_new_for_installation(inst, nullptr, &tx_err);
    if (!tx) {
        std::string err_msg = std::string("Impossible d'initialiser la transaction Flatpak : ") + (tx_err ? tx_err->message : "inconnu");
        ProgressEmitter::emit_error(err_msg);
        Logger::error(err_msg);
        return false;
    }
    // Réutiliser les environnements d'exécution du système au lieu de les télécharger à nouveau
    if (for_user) flatpak_transaction_add_default_dependency_sources(tx);

    // Formater et ajouter les refs
    const char* default_arch = flatpak_get_default_arch();
    for (const auto& app : chosen_apps) {
        std::string full_ref = "app/" + app.id + "/" + (default_arch ? default_arch : "x86_64") + "/" +
                               (app.version.empty() ? "stable" : app.version);
        g_autoptr(GError) add_err = nullptr;
        if (!flatpak_transaction_add_install(tx, app.origin.c_str(), full_ref.c_str(), nullptr, &add_err)) {
            std::string err_msg = std::string("Erreur préparation Flatpak pour " + app.id + " : ") + (add_err ? add_err->message : "inconnue");
            Logger::warning(err_msg);
        }
    }

    if (flatpak_transaction_is_empty(tx)) {
        Logger::error("Aucune opération à exécuter dans la transaction Flatpak.");
        return false;
    }

    // Connexion aux événements de progression Flatpak
    g_signal_connect(tx, "new-operation", G_CALLBACK(+[](FlatpakTransaction*, FlatpakTransactionOperation* op, FlatpakTransactionProgress* progress, gpointer) {
        const char* r = flatpak_transaction_operation_get_ref(op);
        if (!ProgressEmitter::is_enabled()) {
            Logger::info(std::string("Installation en cours : ") + (r ? r : ""));
        }
        if (progress) {
            flatpak_transaction_progress_set_update_frequency(progress, 250);
            g_signal_connect(progress, "changed", G_CALLBACK(+[](FlatpakTransactionProgress* p, gpointer) {
                if (ProgressEmitter::is_enabled()) {
                    int p_val = flatpak_transaction_progress_get_progress(p);
                    int global_pct = 15 + static_cast<int>(p_val * 0.80);
                    char* status = flatpak_transaction_progress_get_status(p);
                    std::string msg = (status && strlen(status) > 0) ? status : "Téléchargement et installation Flatpak...";
                    g_free(status);
                    ProgressEmitter::emit(global_pct, msg);
                }
            }), nullptr);
        }
    }), nullptr);

    if (!ProgressEmitter::is_enabled()) {
        Logger::info("Téléchargement et installation des applications Flatpak...");
    }
    g_autoptr(GError) run_err = nullptr;
    if (!flatpak_transaction_run(tx, nullptr, &run_err)) {
        std::string err_msg = std::string("Échec de l'installation Flatpak : ") + (run_err ? run_err->message : "inconnue");
        ProgressEmitter::emit_error(err_msg);
        Logger::error(err_msg);
        return false;
    }
    ProgressEmitter::emit(100, "Installation Flatpak terminée avec succès");
    if (!ProgressEmitter::is_enabled()) {
        Logger::success("Applications Flatpak installées avec succès !");
    }
    return true;
}

// Cherche une application dans une installation et renvoie sa ref complète (branche réelle comprise)
static std::string find_ref_in_installation(FlatpakInstallation* inst, const std::string& needle) {
    if (!inst) return "";
    g_autoptr(GError) err = nullptr;
    g_autoptr(GPtrArray) refs = flatpak_installation_list_installed_refs_by_kind(
        inst, FLATPAK_REF_KIND_APP, nullptr, &err);
    if (!refs) return "";

    for (guint i = 0; i < refs->len; ++i) {
        auto* ref = FLATPAK_INSTALLED_REF(g_ptr_array_index(refs, i));
        const char* raw_id = flatpak_ref_get_name(FLATPAK_REF(ref));
        const char* raw_name = flatpak_installed_ref_get_appdata_name(ref);
        const char* formatted = flatpak_ref_format_ref_cached(FLATPAK_REF(ref));
        if (!raw_id || !formatted) continue;

        std::string id = to_lower(raw_id);
        if (id == needle || id.ends_with("." + needle) ||
            (raw_name && to_lower(raw_name) == needle) || to_lower(formatted) == needle) {
            return formatted;
        }
    }
    return "";
}

std::string FlatpakBackend::find_installed_ref(std::string_view name_or_id, cli::ScopeFilter scope) {
    std::string needle = to_lower(name_or_id);

    // L'espace utilisateur est prioritaire, comme pour les archives et AppImages
    if (scope != cli::ScopeFilter::SYSTEM) {
        g_autoptr(GError) err = nullptr;
        g_autoptr(FlatpakInstallation) inst = flatpak_installation_new_user(nullptr, &err);
        std::string ref = find_ref_in_installation(inst, needle);
        if (!ref.empty()) return ref;
    }
    if (scope != cli::ScopeFilter::USER) {
        g_autoptr(GError) err = nullptr;
        g_autoptr(FlatpakInstallation) inst = flatpak_installation_new_system(nullptr, &err);
        return find_ref_in_installation(inst, needle);
    }
    return "";
}

bool FlatpakBackend::is_system_ref(std::string_view name_or_id) {
    auto installed = list_installed();
    std::string needle = to_lower(name_or_id);

    // Si trouvé en utilisateur, priorité user
    for (const auto& app : installed) {
        if (app.origin == "user" &&
            (to_lower(app.id) == needle || to_lower(app.name) == needle || to_lower(app.id).ends_with("." + needle))) {
            return false;
        }
    }

    // Sinon si trouvé en système
    for (const auto& app : installed) {
        if (app.origin == "system" &&
            (to_lower(app.id) == needle || to_lower(app.name) == needle || to_lower(app.id).ends_with("." + needle))) {
            return true;
        }
    }

    return false;
}

bool FlatpakBackend::remove(const std::vector<std::string>& formatted_refs, cli::ScopeFilter scope) {
    if (formatted_refs.empty()) return true;

    g_autoptr(GError) err_user = nullptr;
    g_autoptr(FlatpakInstallation) user_inst = flatpak_installation_new_user(nullptr, &err_user);
    g_autoptr(GError) err_sys = nullptr;
    g_autoptr(FlatpakInstallation) sys_inst = flatpak_installation_new_system(nullptr, &err_sys);

    auto fail = [](const std::string& msg) {
        ProgressEmitter::emit_error(msg);
        if (!ProgressEmitter::is_enabled()) Logger::error(msg);
        return false;
    };

    // Répartir chaque application dans une seule installation : utilisateur d'abord, sinon système
    std::vector<std::string> user_refs;
    std::vector<std::string> sys_refs;
    bool all_ok = true;
    for (const auto& ref : formatted_refs) {
        std::string needle = to_lower(ref);
        if (scope != cli::ScopeFilter::SYSTEM && !find_ref_in_installation(user_inst, needle).empty()) {
            user_refs.push_back(ref);
        } else if (scope != cli::ScopeFilter::USER && !find_ref_in_installation(sys_inst, needle).empty()) {
            sys_refs.push_back(ref);
        } else {
            all_ok = fail("Application Flatpak introuvable dans la portée demandée : " + ref);
        }
    }

    auto remove_from_inst = [&](FlatpakInstallation* inst, const std::vector<std::string>& refs, const std::string& label) -> bool {
        if (refs.empty()) return true;

        g_autoptr(GError) tx_err = nullptr;
        g_autoptr(FlatpakTransaction) tx = flatpak_transaction_new_for_installation(inst, nullptr, &tx_err);
        if (!tx) {
            return fail("Impossible d'initialiser la transaction Flatpak (" + label + ") : " + (tx_err ? tx_err->message : "inconnue"));
        }

        bool added_all = true;
        for (const auto& ref : refs) {
            g_autoptr(GError) add_err = nullptr;
            if (!flatpak_transaction_add_uninstall(tx, ref.c_str(), &add_err)) {
                added_all = fail("Impossible de désinstaller " + ref + " : " + (add_err ? add_err->message : "inconnue"));
            }
        }
        if (flatpak_transaction_is_empty(tx)) return false;

        g_signal_connect(tx, "new-operation", G_CALLBACK(+[](FlatpakTransaction*, FlatpakTransactionOperation* op, FlatpakTransactionProgress*, gpointer) {
            const char* r = flatpak_transaction_operation_get_ref(op);
            if (!ProgressEmitter::is_enabled()) {
                Logger::info(std::string("Désinstallation en cours : ") + (r ? r : ""));
            }
        }), nullptr);

        ProgressEmitter::emit(50, "Suppression des applications Flatpak (" + label + ")...");
        if (!ProgressEmitter::is_enabled()) {
            Logger::info("Suppression des applications Flatpak (" + label + ")...");
        }
        g_autoptr(GError) run_err = nullptr;
        if (!flatpak_transaction_run(tx, nullptr, &run_err)) {
            return fail("Échec de la désinstallation Flatpak (" + label + ") : " + (run_err ? run_err->message : "erreur"));
        }
        return added_all;
    };

    all_ok = remove_from_inst(user_inst, user_refs, "utilisateur") && all_ok;
    all_ok = remove_from_inst(sys_inst, sys_refs, "système") && all_ok;

    if (all_ok) ProgressEmitter::emit(100, "Applications Flatpak désinstallées avec succès");
    return all_ok;
}

} // namespace abpm::flatpak
