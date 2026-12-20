# Arrera Blue Package Manager (abpm)

## Arguments et Commandes

### Update & Check

- `update` : Met à jour les dépôts et effectue toutes les mises à jour.
- `update [PAQUET...]` : Met à jour un ou plusieurs paquets ou applications ciblés.
- `update --dnf [PAQUET...]` : Met à jour uniquement les paquets DNF (tous ou paquets ciblés).
- `update --flatpak [APPLICATION...]` : Met à jour uniquement les applications Flatpak (toutes ou ciblées).
- `update [OPTIONS] --progress [PAQUET...]` : Émet le flux de progression en temps réel non tamponné (`PROGRESS:<0-100>:<ETAPE>`) pour Blue Hub.
- `check` : Met à jour les dépôts et affiche la liste des applications à mettre à jour, peu importe si elles proviennent de Flathub ou de DNF.
- `check --json` : Sortie brute en JSON standardisé sur `stdout` pour **Blue Hub** avec classification automatique (`app`, `utility`, `system`). Le code de sortie `1` indique une vérification incomplète : la liste peut être vide sans que le système soit à jour.
- `check --json --dnf` / `check --json --flatpak` : Vérifie les mises à jour pour une source spécifique en sortie JSON.

### Install

- `install [PAQUET...]` : Lance le programme d'installation pour un ou plusieurs paquets/applications. Cherche en priorité dans DNF, puis dans Flathub pour les applications non trouvées. Affiche un récapitulatif complet et demande confirmation avant l'installation groupée. Les fichiers `.rpm`, `.AppImage` et les archives sont reconnus à leur extension.
- `install --dnf [PAQUET...]` : Installe un ou plusieurs paquets en ciblant uniquement DNF en une seule transaction.
- `install --flatpak [PAQUET...]` : Installe une ou plusieurs applications en ciblant uniquement Flatpak / Flathub. Avec `--user`, l'installation ne concerne que votre compte (sans sudo).
- `install --rpm [FICHIER_RPM...]` : Installation d'un ou plusieurs paquets RPM locaux en une seule transaction.
- `install --appimage [FICHIER_APPIMAGE...]` : Installation et intégration d'une ou plusieurs applications au format AppImage (avec extraction automatique des icônes dans `.icons/`).
- `install --tar [FICHIER_ARCHIVE...]` : Installation d'une ou plusieurs applications distribuées sous forme d'archive tar ou zip (`.tar.gz`, `.tar.xz`, `.tar.bz2`, `.tar`, `.zip`). Détecte les binaires et propose la sélection d'icônes. Sans image `.png`, l'icône est lue dans un fichier `.ico` ou `app.asar` (applications Electron).
- `install [OPTIONS] --icon [FICHIER_IMAGE] [APPLICATION]` : Permet de spécifier directement une icône lors de l'installation d'une archive ou d'une AppImage sans passer par la détection automatique.
- `install [OPTIONS] --progress [PAQUET...]` : Émet un flux textuel non tamponné (`PROGRESS:<PCT>:<MESSAGE>` ou `PROGRESS:ERROR:<MSG>`) sans style ANSI ni bannières, permettant aux interfaces graphiques (**Blue Hub**) d'afficher la progression en temps réel. Active implicitement le mode non interactif (`-y`).

### Set-Icon

- `set-icon [PAQUET] [FICHIER_IMAGE]` : Modifie l'icône d'une application déjà installée (AppImage ou Archive). Copie l'image dans le dossier `.icons/` et met à jour automatiquement le ou les fichiers `.desktop` associés. (Alias : `icon`).

### Remove

- `remove [PAQUET...]` : Désinstalle les applications, peu importe leur provenance (Flatpak, DNF ou autre). Permet de spécifier plusieurs paquets à la suite comme avec DNF. Retourne le code de sortie `1` en cas d'erreur (paquet introuvable, permissions root manquantes pour une application système, échec d'effacement).
- `remove --progress [PAQUET...]` : Émet le flux de progression en temps réel (`PROGRESS:<0-100>:<ETAPE>` et `PROGRESS:ERROR:<MSG>`) pour les interfaces graphiques (Blue Hub).
- `remove --system [PAQUET...]` : Cible explicitement l'environnement système (`/opt/applications`, `/var/lib/abpm`, root requis).
- `remove --user [PAQUET...]` : Cible explicitement l'environnement utilisateur local (`~/Applications`, `~/.local/share/abpm`).

### Search

- `search [PAQUET]` : Cherche les paquets disponibles, que ce soit sur DNF ou sur Flathub.
- `search --dnf [PAQUET]` : Cherche les paquets disponibles uniquement sur DNF.
- `search --flatpak [PAQUET]` : Cherche les paquets disponibles uniquement sur Flathub.

### Discover

- `discover` : Découvre et affiche les applications populaires et tendances du moment en mode mixte (50% paquets DNF via AppStream et 50% tendances Flathub).
- `discover --dnf` : Découvre uniquement les applications graphiques disponibles sur DNF via le catalogue AppStream.
- `discover --flatpak` : Découvre uniquement les applications populaires et tendances de Flathub.
- `discover --page [N]` : Spécifie le numéro de la page à afficher (par défaut : `1`).
- `discover --per-page [N]` : Spécifie le nombre d'applications retournées par page (par défaut : `6`).
- `discover --json` : Sortie brute en JSON standardisé sur `stdout` sans styles ANSI pour intégration directe dans **Blue Hub** (Software Center d'Arrera Blue OS).

### List

- `list` : Liste tous les paquets Flatpak et DNF installés (mode complet).
- `list --apps` : Liste uniquement les véritables applications installées (avec lanceurs `.desktop`), ignorant les paquets système bas niveau.
- `list --json` : Sortie brute en JSON standardisé de toutes les applications installées (pour **Blue Hub**).
- `list --dnf` : Liste tous les paquets DNF installés (ou les applications DNF si combiné avec `--apps` ou `--json`).
- `list --flatpak` : Liste les applications Flatpak installées.
- `list --rpm` : Liste tous les paquets installés via un fichier RPM local.
- `list --appimage` : Liste toutes les applications installées au format AppImage.
- `list --tar` : Liste toutes les applications installées via une archive (tar, zip).

### Clean & Cache

- `clean` ou `clean all` : Nettoie l'intégralité du cache système DNF (`/var/cache/libdnf5`). *(Nécessite sudo)*
- `clean expire-cache` : Force l'expiration immédiate du cache local pour actualiser instantanément les nouveaux paquets des dépôts (ex: Copr).
- `clean packages` : Supprime les paquets `.rpm` mis en cache pour libérer de l'espace disque. *(Nécessite sudo)*

### Dépôts Logiciels (Repo)

- `repo list` : Liste tous les dépôts logiciels configurés (DNF/RPM et remotes Flatpak) avec leur état (activé/désactivé), statut de protection et badge de test/instabilité (`[Test/Instable]`).
- `repo list --json` : Sortie brute en JSON standardisé pour les Préférences de **Blue Hub** (champs `id`, `name`, `type`, `enabled`, `is_protected`, `is_testing`, `url`).
- `repo enable [ID]` : Active un dépôt logiciel RPM ou remote Flatpak désactivé. *(Nécessite sudo)*
- `repo disable [ID]` : Désactive un dépôt logiciel. Refuse strictement l'opération si le dépôt est indispensable au système Arrera Blue (`is_protected: true`). *(Nécessite sudo)*
- `repo add [CIBLE]` : Ajoute un dépôt Fedora Copr (`user/projet`, `@groupe/projet`, `copr:user/projet`, URL web Copr) ou un dépôt RPM classique (URL ou fichier `.repo`). Pour Copr, cible automatiquement le socle Fedora 44 (`fedora-44-<arch>`) afin de contourner l'identifiant de version `2026` d'Arrera Blue OS. *(Nécessite sudo)*

### Configuration & Mises à Jour Automatiques (Config)

- `config list [--json]` : Affiche les réglages des mises à jour automatiques (le JSON est destiné à **Blue Hub**).
- `config get [CLE]` : Affiche la valeur courante d'une clé de configuration (ex: `config get auto-update`).
- `config set auto-update [true|false]` : Active ou désactive les mises à jour automatiques (timer systemd `abpm-auto-update.timer`). *(Nécessite sudo)*
- `config set auto-update-frequency [daily|weekly|monthly]` : Choisit leur fréquence. *(Nécessite sudo)*

Les mises à jour automatiques couvrent les paquets DNF et les Flatpak système, pas les Flatpak installés par un utilisateur. Elles ne démarrent pas sur batterie.

### Options de Portée (Scope)

- `--system` : Cible explicitement l'environnement système (`/opt/applications`, `/var/lib/abpm`, dépôts système). Requiert les privilèges administrateur (root / sudo).
- `--user` : Cible explicitement l'environnement utilisateur local (`~/Applications`, `~/.local/share/abpm`, Flatpak utilisateur).

### Droits administrateur depuis une interface graphique

Le RPM installe une action polkit : `pkexec /usr/bin/abpm ...` affiche une fenêtre de mot de passe claire, puis ne le redemande pas pendant quelques minutes. À réserver aux opérations système : lancé par `pkexec`, `abpm` ne voit ni les Flatpak ni les applications de l'utilisateur.

### Options Générales

- `-y`, `--yes` : Répond automatiquement oui à toutes les confirmations d'installation/désinstallation et sélectionne l'icône recommandée pour les archives.
- `--progress` : Active le mode de progression temps réel sur `stdout` (`PROGRESS:<0-100>:<MESSAGE>`) pour intégration avec Blue Hub.
- `-h`, `--help` : Affiche l'aide de l'outil et les commandes disponibles.
- `-v`, `--version` : Affiche la version d'abpm et les technologies sous-jacentes (libdnf5, libflatpak).

## Convention d'Affichage et Messages

Un module centralisé (`Logger` / `Terminal`) en C++ assure un affichage clair, coloré et cohérent dans le terminal :

- `[INFO]` *(en bleu Arrera / cyan)* : Pour les étapes en cours (*ex: « Recherche dans les dépôts DNF... »*).
- `[SUCCÈS]` *(en vert)* : Pour les opérations réussies (*ex: « Paquet vlc installé avec succès ! »*).
- `[ATTENTION]` *(en jaune)* : Pour les avertissements sans blocage (*ex: « Flathub ne répond pas, bascule sur le cache local... »*).
- `[ERREUR]` *(en rouge)* : Pour les erreurs bloquantes avec message explicite (*ex: « Erreur : Le paquet 'xyz' est introuvable ni dans DNF ni sur Flathub »*).


## Compilation et Packaging RPM (Fedora Copr)

### 1. Installation des dépendances

Le script d'installation configure automatiquement les bibliothèques C++ et les outils de packaging RPM :
```bash
./install-dev-deps.sh
```

### 2. Compilation locale avec CMake

```bash
./build_local.sh
./build/abpm --version
```

### 3. Génération automatique du RPM et publication sur Copr

Le script `build-rpm.sh` automatise la création de l'arborescence `~/rpmbuild`, l'archive source tarball et les fichiers `.rpm` et `.src.rpm` :

```bash
# Compilation complète locale (génère le SRPM et le binaire RPM)
./build-rpm.sh

# Générer uniquement le paquet source (.src.rpm) pour Copr
./build-rpm.sh --srpm-only

# Générer le SRPM et l'envoyer directement sur Fedora Copr
./build-rpm.sh --copr <utilisateur>/<projet>
```

Une fois publié sur Copr, l'installation sur Arrera Blue OS / Fedora se fait simplement :
```bash
sudo dnf copr enable <utilisateur>/<projet>
sudo dnf install abpm
```

## Licence

Copyright (C) 2026 Baptiste Pauchet

`abpm` est un logiciel libre, distribué sous licence [GPL 3 ou ultérieure](LICENSE). Vous pouvez l'utiliser, le modifier et le redistribuer. Si vous distribuez une version modifiée, vous devez le faire sous la même licence et fournir son code source.

`abpm` est fourni sans aucune garantie.

L'auteur se réserve le droit de proposer aussi `abpm` sous une autre licence, y compris commerciale. Pour contribuer, lisez [CONTRIBUTING.md](CONTRIBUTING.md).
