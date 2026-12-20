#include "abpm/dnf/repo_loader.hpp"
#include "abpm/core/logger.hpp"
#include "abpm/core/progress_emitter.hpp"
#include <libdnf5/common/exception.hpp>
#include <libdnf5/conf/const.hpp>
#include <libdnf5/repo/download_callbacks.hpp>
#include <libdnf5/repo/repo_callbacks.hpp>
#include <libdnf5/repo/repo_query.hpp>
#include <libdnf5/repo/repo_sack.hpp>
#include <libdnf5/rpm/rpm_signature.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <sys/ioctl.h>
#include <unistd.h>

namespace abpm::dnf {

using core::Logger;
using core::ProgressEmitter;

namespace {

using Clock = std::chrono::steady_clock;

std::string format_mb(double bytes) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f", bytes / 1'000'000.0);
    return buffer;
}

// Ligne réécrite sur place. Sur stderr, pour laisser stdout propre (--json),
// et seulement dans un vrai terminal.
class LiveLine {
public:
    ~LiveLine() { clear(); }

    static bool enabled() { return !ProgressEmitter::is_enabled() && isatty(STDERR_FILENO); }

    void show(const std::string& text) {
        if (!enabled()) return;
        std::cout.flush();
        std::cerr << "\r\033[K" << fit_to_terminal(text) << std::flush;
        m_visible = true;
    }

    void clear() {
        if (!m_visible) return;
        std::cerr << "\r\033[K" << std::flush;
        m_visible = false;
    }

private:
    // Une ligne plus large que le terminal ne pourrait plus être effacée
    static std::string fit_to_terminal(const std::string& text) {
        winsize size{};
        size_t columns = 80;
        if (ioctl(STDERR_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) columns = size.ws_col;
        size_t characters = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            const bool starts_character = (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80;
            if (starts_character && ++characters >= columns) return text.substr(0, i);
        }
        return text;
    }

    bool m_visible = false;
};

// Base commune : suit chaque téléchargement et limite la fréquence d'affichage
class DownloadTracker : public libdnf5::repo::DownloadCallbacks {
public:
    void* add_new_download(void*, const char* description, double total) override {
        auto item = std::make_unique<Item>();
        item->name = description ? description : "";
        item->total = std::max(0.0, total);
        item->start = Clock::now();
        m_items.push_back(std::move(item));
        refresh(false);
        return m_items.back().get();
    }

    int progress(void* data, double total, double downloaded) override {
        if (auto* item = static_cast<Item*>(data)) {
            if (total > 0) item->total = total;
            item->downloaded = downloaded;
            refresh(false);
        }
        return OK;
    }

    int end(void* data, TransferStatus status, const char* message) override {
        auto* item = static_cast<Item*>(data);
        if (item && !item->finished) {
            item->finished = true;
            if (status != TransferStatus::ERROR) item->downloaded = item->total;
            on_end(*item, status, message ? message : "");
            refresh(true);
        }
        return OK;
    }

protected:
    struct Item {
        std::string name;
        double total = 0;
        double downloaded = 0;
        bool finished = false;
        Clock::time_point start;
    };

    virtual void display() = 0;
    virtual void on_end(const Item&, TransferStatus, const std::string&) {}

    std::vector<std::unique_ptr<Item>> m_items;
    LiveLine m_line;

private:
    void refresh(bool force) {
        const auto now = Clock::now();
        if (!force && now - m_last_display < std::chrono::milliseconds(200)) return;
        m_last_display = now;
        display();
    }

    Clock::time_point m_last_display{};
};

class RepoDownloads : public DownloadTracker {
public:
    explicit RepoDownloads(std::string message) : m_message(std::move(message)) { display(); }

protected:
    void display() override {
        // Tous les dépôts à rafraîchir sont annoncés d'un coup : on montre le plus gros en cours
        size_t finished = 0;
        const Item* current = nullptr;
        for (const auto& item : m_items) {
            if (item->finished) {
                ++finished;
            } else if (!current || item->total - item->downloaded > current->total - current->downloaded) {
                current = item.get();
            }
        }

        std::string text = m_message;
        if (current) {
            text = "Mise à jour des dépôts (" + std::to_string(finished) + "/" +
                   std::to_string(m_items.size()) + ") : " + current->name;
            if (current->total >= 100'000) {
                text += " " + format_mb(current->downloaded) + "/" + format_mb(current->total) + " Mo";
            }
        } else if (!m_items.empty()) {
            text = "Lecture des dépôts...";
        }
        m_line.show(text);

        if (text != m_last_emitted) {
            m_last_emitted = text;
            const int percent = m_items.empty() ? 1 : 1 + static_cast<int>(finished * 4 / m_items.size());
            ProgressEmitter::emit(percent, text);
        }
    }

    void on_end(const Item& item, TransferStatus status, const std::string& message) override {
        m_line.clear();
        if (status == TransferStatus::ERROR) {
            Logger::warning("Dépôt " + item.name + " : échec (" + message + ")");
        } else if (LiveLine::enabled() && item.total > 0) {
            const std::chrono::duration<double> elapsed = Clock::now() - item.start;
            char seconds[32];
            std::snprintf(seconds, sizeof(seconds), "%.1f", elapsed.count());
            std::cerr << "  • Dépôt " << item.name << " : " << format_mb(item.total) << " Mo en "
                      << seconds << " s\n";
        }
    }

private:
    std::string m_message;
    std::string m_last_emitted;
};

class PackageDownloads : public DownloadTracker {
protected:
    void display() override {
        double total = 0;
        double downloaded = 0;
        size_t finished = 0;
        for (const auto& item : m_items) {
            total += item->total;
            downloaded += item->downloaded;
            if (item->finished) ++finished;
        }
        if (total <= 0) return;

        const double ratio = std::clamp(downloaded / total, 0.0, 1.0);
        const std::string text = "Téléchargement des paquets : " + std::to_string(finished) + "/" +
                                 std::to_string(m_items.size()) + " (" + format_mb(downloaded) + "/" +
                                 format_mb(total) + " Mo)";
        m_line.show(text);

        const int percent = 15 + static_cast<int>(ratio * 35.0);
        if (percent > m_percent) {
            m_percent = percent;
            ProgressEmitter::emit(percent, text);
        }
    }

private:
    int m_percent = 15;
};

class RepoKeyCallbacks : public libdnf5::repo::RepoCallbacks {
public:
    explicit RepoKeyCallbacks(bool assumeyes) : m_assumeyes(assumeyes) {}

    bool repokey_import(const libdnf5::rpm::KeyInfo & key_info) override {
        if (LiveLine::enabled()) std::cerr << "\r\033[K"; // efface la ligne animée avant la question
        std::string owner;
        for (const auto& user : key_info.get_user_ids()) {
            owner += (owner.empty() ? "" : ", ") + user;
        }
        Logger::warning("Nouvelle clé GPG de dépôt à importer :");
        Logger::warning("  • Propriétaire : " + (owner.empty() ? "inconnu" : owner));
        Logger::warning("  • Empreinte    : " + key_info.get_fingerprint());
        Logger::warning("  • Source       : " + key_info.get_url());

        if (m_assumeyes) {
            Logger::warning("Clé acceptée automatiquement (option -y ou --progress).");
            return true;
        }
        return Logger::confirm("Faites-vous confiance à cette clé ?", false);
    }

private:
    bool m_assumeyes;
};

void load_repositories(libdnf5::Base& base, std::optional<bool> assumeyes) {
    static bool already_refreshed = false;

    // Les avis de sécurité (updateinfo) sont volumineux et abpm ne s'en sert pas
    auto& metadata_option = base.get_config().get_optional_metadata_types_option();
    auto metadata_types = metadata_option.get_value();
    if (metadata_types.erase(libdnf5::METADATA_TYPE_UPDATEINFO) > 0) {
        metadata_types.insert(""); // élément vide en tête : remplace la liste au lieu de la compléter
        metadata_option.set(metadata_types);
    }

    auto repo_sack = base.get_repo_sack();
    repo_sack->create_repos_from_system_configuration();

    libdnf5::repo::RepoQuery repos(base);
    for (const auto& repo : repos) {
        if (assumeyes) repo->set_callbacks(std::make_unique<RepoKeyCallbacks>(*assumeyes));
        if (already_refreshed) repo->set_sync_strategy(libdnf5::repo::Repo::SyncStrategy::LAZY);
    }

    base.set_download_callbacks(std::make_unique<RepoDownloads>(
        already_refreshed ? "Lecture des dépôts..." : "Vérification des dépôts..."));
    repo_sack->load_repos();
    base.set_download_callbacks(nullptr);
    already_refreshed = true;
}

std::unique_ptr<libdnf5::Base> open_once(std::optional<bool> assumeyes) {
    auto base = std::make_unique<libdnf5::Base>();
    base->load_config();
    base->setup();
    load_repositories(*base, assumeyes);
    return base;
}

} // anonymous namespace

std::unique_ptr<libdnf5::Base> open_repositories(std::optional<bool> assumeyes) {
    // Un fichier du cache qui disparaît pendant la lecture : un autre programme
    // (dnf5 makecache, un autre abpm) rafraîchit les mêmes dépôts.
    try {
        return open_once(assumeyes);
    } catch (const libdnf5::FileSystemError&) {
    } catch (const std::filesystem::filesystem_error&) {
    }
    Logger::warning("Le cache des dépôts a été modifié par un autre programme, nouvel essai...");
    std::this_thread::sleep_for(std::chrono::seconds(3));
    return open_once(assumeyes);
}

void show_package_downloads(libdnf5::Base& base) {
    base.set_download_callbacks(std::make_unique<PackageDownloads>());
}

} // namespace abpm::dnf
