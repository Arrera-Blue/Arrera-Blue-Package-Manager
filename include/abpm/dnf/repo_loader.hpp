#pragma once

#include <libdnf5/base/base.hpp>
#include <memory>
#include <optional>

namespace abpm::dnf {

// Prépare DNF et charge les dépôts du système en affichant l'avancement dépôt par dépôt
// (ligne animée dans un terminal, flux PROGRESS avec --progress, de 1 % à 5 %).
// assumeyes : réponse aux nouvelles clés GPG ; vide pour une simple consultation.
// Si un autre programme modifie le cache au même moment, un deuxième essai est fait.
// Au deuxième appel dans la même commande, le cache qui vient d'être rafraîchi est réutilisé.
std::unique_ptr<libdnf5::Base> open_repositories(std::optional<bool> assumeyes = std::nullopt);

// À appeler juste avant transaction.download() : avancement global de 15 % à 50 %
void show_package_downloads(libdnf5::Base& base);

} // namespace abpm::dnf
