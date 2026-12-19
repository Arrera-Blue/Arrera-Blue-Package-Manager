# TODO — `Arrera-Blue-Package-Manager` (`abpm`) : Support du remplacement du noyau Fedora par CachyOS & Désinstallation hors-ligne

Ce document détaille les modifications à apporter dans `abpm` pour permettre à l'assistant de premier démarrage **`arrera-blue-lynx`** de désinstaller proprement le noyau Fedora (`kernel`, `kernel-core`, `kernel-modules`, etc.) après l'installation de **`kernel-cachyos`**, avec suivi de progression temps réel (`--progress`).

---

## 1. Analyse du blocage actuel au redémarrage dans `DnfBackend::remove` (`src/dnf/dnf_backend.cpp`)

La désinstallation du noyau Fedora s'exécute **au redémarrage suivant** via `arrera-cleanup-fedora-kernel.service` (une fois que le système a effectivement démarré sur le noyau CachyOS : `uname -r == *cachyos*`).

Or, au redémarrage, lorsque le service appelle `abpm remove --dnf -y kernel kernel-core kernel-modules ...` :
1. **Chargement réseau bloquant au démarrage (`repo_sack->load_repos()`)** :
   - Dans `DnfBackend::remove` ([src/dnf/dnf_backend.cpp](file:///Users/baptistep/Documents/arrera-blue/Arrera-Blue-Package-Manager/src/dnf/dnf_backend.cpp#L668-L670)), `abpm` appelle :
     ```cpp
     repo_sack->create_repos_from_system_configuration();
     repo_sack->load_repos();
     ```
   - Cela force `libdnf5` à charger les dépôts distants sur Internet pour une simple désinstallation locale. Comme `arrera-cleanup-fedora-kernel.service` s'exécute tôt au boot (`After=local-fs.target`, avant la connexion Wi-Fi/DHCP), la commande échoue faute de réseau.
   - Une désinstallation RPM ne nécessite que la base RPM système locale : `repo_sack->load_repos(libdnf5::repo::Repo::Type::SYSTEM)`.
2. **Protection `protected_packages` dans `libdnf5` sur le nom `kernel-core`** :
   - Même une fois démarré sur `kernel-cachyos` (le noyau Fedora n'est donc plus le noyau actif), `libdnf5` protège le nom de paquet `kernel-core` dans `protected_packages` (`/etc/dnf/protected.d/`). Comme le noyau CachyOS s'appelle `kernel-cachyos-core` (et non `kernel-core`), `libdnf5` refuse de supprimer le dernier paquet nommé `kernel-core`.
3. **Émission du flux `--progress` dans `DnfBackend::remove`** :
   - En mode `--progress`, `AbpmTransactionCallbacks::elem_progress` affiche `"Installation de ..."` au lieu de `"Suppression de ..."` lors d'une transaction de désinstallation.

---

## 2. Modifications à effectuer dans `Arrera-Blue-Package-Manager`

### [ ] A. Permettre à `abpm remove --dnf` de désinstaller `kernel-core` au redémarrage sur CachyOS (hors-ligne) (`src/dnf/dnf_backend.cpp`)
- **Fichier** : [src/dnf/dnf_backend.cpp](file:///Users/baptistep/Documents/arrera-blue/Arrera-Blue-Package-Manager/src/dnf/dnf_backend.cpp) (fonction `DnfBackend::remove`)
- **Actions** :
  1. **Chargement 100 % local sans réseau** :
     Remplacer `repo_sack->create_repos_from_system_configuration(); repo_sack->load_repos();` par :
     ```cpp
     base.get_repo_sack()->load_repos(libdnf5::repo::Repo::Type::SYSTEM);
     ```
     (Rend `abpm remove` instantané et fonctionnel dès `local-fs.target` au démarrage sans connexion Internet).
  2. **Déverrouillage de `protected_packages` pour `kernel*` si `kernel-cachyos` est installé et actif** :
     - Si la liste `package_names` cible le noyau Fedora (`kernel`, `kernel-core`, `kernel-modules`, `kernel-modules-core`, `kernel-modules-extra`, `kernel-uki-virt`, etc.) :
     - Vérifier via `libdnf5::rpm::PackageQuery` qu'un autre noyau (ex. `kernel-cachyos` / `kernel-cachyos-core`) est installé sur le système.
     - Retirer alors `kernel`, `kernel-core`, `kernel-modules`, `kernel-modules-core` de `base.get_config().get_protected_packages_option()` (avec `libdnf5::Option::Priority::RUNTIME`) tout en conservant `protect_running_kernel = true` (ainsi, le noyau en cours d'exécution ne peut jamais être supprimé par erreur, et le noyau Fedora n'est supprimé qu'après avoir redémarré sur CachyOS).

### [ ] B. Améliorer le suivi `--progress` pour `abpm remove` (`src/dnf/dnf_backend.cpp`)
- **Fichier** : [src/dnf/dnf_backend.cpp](file:///Users/baptistep/Documents/arrera-blue/Arrera-Blue-Package-Manager/src/dnf/dnf_backend.cpp)
- **Actions** :
  1. Dans `DnfBackend::remove`, émettre `ProgressEmitter::emit(10, "Préparation de la désinstallation DNF...")` avant la résolution et `ProgressEmitter::emit(50, "Suppression des paquets RPM...")` avant `transaction.run()`.
  2. Dans `AbpmTransactionCallbacks::elem_progress`, adapter le libellé selon `item.get_action()` (`"Suppression de "` si l'action est `REMOVE` / `ERASE`, `"Installation de "` sinon).

### [ ] C. Incrémenter la version du paquet RPM (`CMakeLists.txt`, `src/cli/cli_parser.cpp`, `abpm.spec`)
- **Actions** :
  1. Passer la version de `2026.1.10` à **`2026.1.11`**.
  2. Mettre à jour le `%changelog` dans `abpm.spec` et recompiler le paquet sur le Copr `arrera-software/arrera-blue`.


---

# Relecture complète du 14/12/2026

> **Décision du 18/12/2026 :** le changement de noyau est retiré d'Arrera Blue Lynx, car il causait trop de problèmes. Les sections 1 et 2 ci-dessus sont donc **abandonnées** et gardées seulement pour l'historique. Voir « Retirer le support CachyOS » ci-dessous.

🔴 grave · 🟠 important · 🟡 qualité. **[testé]** = reproduit avec le vrai `archive_backend.cpp` dans un faux dossier personnel, **[lu]** = vu dans le code seulement.

## 🟠 Retirer le support CachyOS [lu]
- [x] **Supprimer le déverrouillage du noyau** (fait et relu le 18/12/2026)
  - **Où :** `src/dnf/dnf_backend.cpp`, dans `DnfBackend::remove()`
  - **Retiré :** `is_fedora_kernel_pkg`, `targets_fedora_kernel`, la recherche des paquets `kernel-cachyos*` et la modification de `protected_packages`.
  - **Pourquoi :** c'est une exception à une protection du système, qui ne sert plus à rien.
- [x] **Garder** ce qui sert à tous les paquets : chargement du seul dépôt `SYSTEM` (suppression hors ligne), libellés « Suppression de ... », étapes `--progress` et recherche par NEVRA dans `is_installed()`.
- [x] **Compiler** tout le projet après ce retrait et les correctifs `...tar.gz`, extraction et réinstallation (binaire du 18/12/2026, 20 h 57).
- [x] **Recompiler** avec le correctif sur les commandes et lanceurs (binaire du 18/12/2026, 21 h 04).
- [ ] **Vérifier dans les autres dépôts** (Lynx, image système) qu'il ne reste ni `arrera-cleanup-fedora-kernel.service`, ni appel à `abpm remove` sur `kernel*`, ni dépôt CachyOS activé par défaut.
- [ ] **Machines déjà passées sur CachyOS :** décider de leur sort (retour au noyau Fedora ou non). S'assurer qu'un noyau Fedora est installé et démarre avant de retirer CachyOS ou son dépôt.
- [ ] **Tester :** `abpm remove` fonctionne toujours hors ligne sur un paquet ordinaire, et refuse de supprimer le dernier `kernel-core`, même avec `kernel-cachyos` installé.
- [ ] Incrémenter la version et noter le retrait dans le `%changelog` de `abpm.spec` (sans modifier l'entrée 2026.1.11).
- [ ] Une fois terminé, supprimer les sections 1 et 2 de ce fichier.

## Étapes restantes (au 19/12/2026)
- [x] 16. `install --flatpak --user` pour le seul utilisateur
- [x] 17. Adresses Copr de groupe (`/coprs/g/<groupe>/<projet>/`)
- [x] 18. Action polkit
- [x] 19. `abpm-aliases.sh` : blocage de `dnf` et `flatpak` gardé, et étendu à `sudo dnf` et `sudo flatpak`
- [x] 20. Numéro de version écrit à un seul endroit
- [x] 21. Finitions : documentation de `discover`, `LICENSE`, `build_local.sh`
- [ ] 22. **(Prochaine étape)** CI : compilation automatique
- [ ] 23. Nouvelle version : numéro, changelog, nettoyage de ce fichier
- [ ] 24. Tests unitaires

## 🔴 À corriger en premier
- [x] **Un fichier nommé `...tar.gz` efface le dossier personnel** [testé] (corrigé le 18/12/2026)
  - **Où :** `src/archive/archive_backend.cpp`, `install()` et `parse_archive_filename()`
  - **Problème :** le nom d'application calculé est `..`, donc `fs::remove_all("~/Applications/..")` supprime tout `~`. En mode `--system`, la cible devient `/opt`.
  - **Corrigé :** `include/abpm/core/app_name.hpp` nettoie le nom (archives et AppImage) et refuse un nom vide. Pour les archives, le dossier cible doit être directement sous `apps_dir` avant tout `remove_all`. Testé dans un faux dossier personnel : `...tar.gz` est refusé, les archives normales s'installent.
  - [ ] Tester l'installation réelle d'une AppImage.
  - [ ] Publier rapidement une version corrective : l'`abpm` déjà installé garde le bug.
  - [ ] Lettres accentuées perdues dans le nom (`été` devient `t`) : mineur.
- [x] **Une archive peut écrire n'importe où** [testé : chemin absolu et lien symbolique] (corrigé le 18/12/2026)
  - **Où :** `extract_archive()`
  - **Problème :** `dest_dir / "/etc/x"` donne `/etc/x`, et `ARCHIVE_EXTRACT_SECURE_SYMLINKS` manque. Avec `pkexec ... --system`, l'écriture se fait en root.
  - **Corrigé :** chemins et liens physiques ramenés sous le dossier de l'application, entrées `..` refusées, écriture à travers un lien symbolique refusée, liens sortants supprimés, setuid/setgid et fichiers spéciaux écartés. Testé avec 10 archives dans un faux dossier personnel.
  - [ ] Tester une installation `--system` en root (machine virtuelle).
- [x] **Une archive remplace des commandes du système** [testé avec `ls` et `sudo`] (corrigé le 18/12/2026)
  - **Problème :** chaque binaire trouvé obtient un lien dans `~/.local/bin` ou `/usr/local/bin`, en supprimant l'existant. Les `.desktop` de `/usr/share/applications` sont aussi écrasés, puis supprimés à la désinstallation.
  - **Corrigé :** `include/abpm/core/integration.hpp`. Un lien n'est créé que si la commande n'existe pas déjà, un lanceur en conflit devient `abpm-<app>-<nom>.desktop`, et les liens et lanceurs de la version précédente sont nettoyés. En mode système, les lanceurs vont dans `/usr/local/share/applications`.
- [x] **Même problème pour les AppImage** [testé avec de fausses AppImage] (corrigé le 18/12/2026)
  - **Où :** `src/appimage/appimage_backend.cpp`, `install()`
  - **Problème :** le lien `bin_dir/<app>` et le lanceur `<app>.desktop` existants sont remplacés sans vérification.
  - **Corrigé :** mêmes règles que pour les archives grâce à `integration.hpp`, lanceurs dans `/usr/local/share/applications` en mode système, chemin `Exec=` entre guillemets (noms avec espace).
  - [x] Recompiler tout le projet avec ce correctif (compilation réussie le 18/12/2026).
- [x] **Injection shell en root** [lu] (corrigé le 18/12/2026)
  - **Où :** `src/repo/repo_backend.cpp:166, 173, 203, 210, 357, 370, 385`
  - **Problème :** identifiants, URL et noms Copr insérés dans `std::system()`.
  - **Corrigé :** plus aucun shell dans `repo_backend.cpp` (`process.hpp`), identifiants, noms Copr et adresses contrôlés par `include/abpm/core/validation.hpp`. Les jokers (`fed*`), qui contournaient la protection des dépôts, et les dépôts inconnus sont refusés. Contrôles testés, syntaxe vérifiée.
  - [x] Recompiler tout le projet, étapes AppImage comprises (compilation réussie le 18/12/2026).
  - [ ] Tester en machine virtuelle `repo enable`, `disable` et `add` (Copr, adresse, fichier local).
  - [x] Groupes Copr : une adresse `/coprs/g/<groupe>/<projet>/` était lue comme `g/<groupe>`. Elle donne maintenant `@groupe/projet` (19/12/2026, lecture des adresses testée, syntaxe vérifiée).
    - [x] Recompiler (réussi le 19/12/2026).
    - [ ] Tester `sudo abpm repo add` avec un dépôt de groupe.
  - [ ] Vérifier sur Arrera Blue que `$releasever` vaut `44` : les fichiers `.repo` de Copr l'utilisent, et `2026` donnerait une erreur 404.
- [x] **Une AppImage est exécutée en root** [lu] (corrigé le 18/12/2026)
  - **Où :** `src/appimage/appimage_backend.cpp:187-203`
  - **Problème :** en mode système, `--appimage-extract` lance le fichier téléchargé avec les droits root, juste pour lire son icône, depuis un dossier `/tmp` prévisible.
  - **Corrigé :** lecture avec `unsquashfs` (nouvelle dépendance `squashfs-tools`), lancé sans shell par `include/abpm/core/process.hpp`, dossier `mkdtemp`, et seuls de vrais PNG/SVG situés dans l'image sont copiés. Vérifié : position de l'image sur une vraie AppImage, icône par défaut sans image.
  - [ ] Tester l'extraction d'une vraie icône avec `unsquashfs` installé.
  - [x] Recompiler tout le projet avec ce correctif (compilation réussie le 18/12/2026).
  - Limite : les AppImage de type 1 (anciennes) ou sans SquashFS ont l'icône par défaut.

## 🟠 Important [lu, sauf mention]
- [x] **Les mises à jour automatiques n'existaient pas** (code appliqué le 19/12/2026, syntaxe vérifiée) : `config set auto-update` pilote `abpm-auto-update.timer`, absent de tous les dépôts. L'erreur est masquée et un succès est affiché.
  - **Décision du 19/12/2026 :** abpm fournit le service et le timer systemd. Activation et fréquence (`daily`, `weekly`, `monthly`) réglables avec `abpm config`, et depuis Blue Hub.
  - [x] Recompiler tout le projet avec ce code (réussi le 19/12/2026).
  - [ ] Tester avec le RPM installé : activer, désactiver, changer la fréquence (`systemctl list-timers abpm-auto-update.timer`), puis lancer `sudo systemctl start abpm-auto-update.service` et lire `journalctl -u abpm-auto-update.service`.
  - [ ] Machines ayant déjà abpm : le timer n'est pas activé par la mise à jour du RPM, lancer une fois `sudo abpm config set auto-update true`.
  - [ ] Limite : une mise à jour prévue pendant que l'ordinateur est sur batterie est sautée jusqu'à la date suivante (gênant en `monthly`).
  - [ ] **Dans Blue Hub :** lire les réglages avec `abpm config list --json`, les modifier avec `pkexec /usr/bin/abpm config set auto-update <true|false>` et `... auto-update-frequency <daily|weekly|monthly>`.
  - [ ] Plus tard : mettre aussi à jour les Flatpak de l'utilisateur (un service système ne voit pas son dossier personnel).
- [x] `config` : un utilisateur écrivait dans `~/.config` mais relisait `/etc/abpm/abpm.conf` en premier. Son réglage passe maintenant avant celui du système (testé le 19/12/2026).
- [x] **Paquets introuvables ignorés** : `install`, `install --rpm`, `remove` et `update` ciblé s'arrêtent si `transaction.get_problems()` signale un problème, avec l'explication (code du 19/12/2026, syntaxe vérifiée avec les vrais en-têtes).
  - [x] Recompiler (réussi le 19/12/2026).
  - [ ] Tester `sudo abpm install --dnf <paquet valide> nexistepas` : rien ne doit être installé.
- [x] **Version Fedora** : `get_fedora_base_version()` utilise le `releasever` de libdnf5, puis `os-release` en repli. Plus de « 44 » en dur, et `2026` est écarté.
  - [ ] Vérifier sur Arrera Blue que `abpm repo add` annonce bien « Fedora 44 », avant de nettoyer `os-release` dans `arrera-branding`.
- [x] `repokey_import` affiche le propriétaire, l'empreinte et la source de la clé, et demande confirmation.
  - [ ] À décider : avec `-y` ou `--progress`, la clé est acceptée automatiquement (Blue Hub ne peut pas répondre).
- [x] Mise à jour globale sans droits root : les mises à jour DNF ignorées sont annoncées, Flatpak est traité, et le code de sortie est `1`.
  - [ ] **Dans Blue Hub :** demander les droits root (fenêtre de mot de passe) avec `pkexec`, seulement pour ce qui touche au système.
    - DNF : `pkexec /usr/bin/abpm update -y --progress --dnf`
    - Flatpak : `abpm update -y --progress --flatpak`, **sans** `pkexec`, sinon les applications de l'utilisateur ne sont pas vues (root a son propre dossier personnel).
    - Même règle pour `install`, `remove`, `repo enable/disable/add` et `clean`.
    - Gérer les codes de `pkexec` : `126` (fenêtre fermée) et `127` (autorisation refusée).
  - [x] Action polkit fournie avec abpm : `data/polkit/org.arrera.abpm.policy`, message clair et mot de passe gardé quelques minutes (19/12/2026, fichier XML vérifié).
    - [ ] Tester avec le RPM installé : `pkexec /usr/bin/abpm clean expire-cache`, deux fois de suite depuis le même terminal. Le mot de passe ne doit être demandé que la première fois.
- [x] `abpm update a.b` : un nom avec un point partait toujours vers Flatpak. Les paquets RPM installés (ex: `python3.14`) vont maintenant à DNF (syntaxe vérifiée le 19/12/2026).
  - [x] Recompiler (réussi le 19/12/2026).
  - [ ] Tester `update python3.14` et le code de sortie de `clean all` sans root.
- [x] Architecture des archives et AppImage : elle était affichée `x86_64` en dur. Elle est maintenant lue dans l'en-tête ELF (`include/abpm/core/architecture.hpp`, appliqué le 19/12/2026). Arrera Blue n'existe qu'en x86_64 et arm64.
  - [x] Une archive ou une AppImage prévue pour un autre processeur est refusée, et l'ancienne version gardée. Testé avec le vrai code des archives ; syntaxe seulement pour les AppImage.
  - [x] Noms arm64 reconnus (`app-linux-arm64.tar.gz` donne `app`).
  - [x] Recompiler tout le projet avec ce code (réussi le 19/12/2026).
  - [ ] Limite : des programmes rangés seulement dans `lib/` ne sont pas examinés.
  - [ ] Tester `abpm` sur une vraie machine arm64.
- [x] Fichiers `archives.json`/`appimages.json` : ils étaient lus ligne par ligne et écrits sans échappement. Corrigé le 19/12/2026 avec json-glib dans `src/core/manifest.cpp` (écriture atomique, échec signalé, registre abîmé jamais écrasé). Testé avec le vrai code des archives dans un faux dossier personnel ; syntaxe seulement pour les AppImage et `abpm list`.
  - [x] Recompiler tout le projet avec ce code (binaire du 19/12/2026, 10 h 53).
  - [ ] Tester `abpm list --json`, puis l'installation et la suppression d'une AppImage.
  - [ ] Si l'enregistrement échoue en fin d'installation, les fichiers de l'application restent en place : mineur.
- [x] Extraction : les erreurs en cours de lecture étaient ignorées, une archive abîmée pouvait être annoncée comme installée. Corrigé le 18/12/2026, ainsi que l'arrêt silencieux sur un nom de fichier accentué.
- [x] Codes de sortie : `clean` en échec, commande inconnue et option invalide renvoient `1`.
- [x] **Flatpak utilisateur jamais mis à jour** : `update()` traite maintenant l'installation système puis l'installation utilisateur (code du 18/12/2026, syntaxe vérifiée).
  - [x] Recompiler (réussi le 19/12/2026).
  - [ ] Tester `check`, `update` et `remove` avec de vrais Flatpak système et utilisateur.
- [x] **`remove --user` pouvait supprimer la version système d'un Flatpak** : la portée est transmise, et chaque application n'est retirée que d'une installation (utilisateur d'abord).
- [x] Branche Flatpak `stable` codée en dur : la vraie branche est utilisée à la désinstallation ; à l'installation, `stable` est préférée, sinon la branche disponible.
- [x] `abpm install fichier.tar.gz` sans `--tar` cherchait un paquet de ce nom : les `.rpm`, `.AppImage` et archives sont maintenant reconnus à leur extension (appliqué le 19/12/2026, reconnaissance testée, syntaxe vérifiée).
  - [x] Recompiler tout le projet avec ce code (réussi le 19/12/2026).
  - [ ] Tester l'installation d'un fichier sans option, et d'un fichier avec un paquet dans la même commande.
- [x] `install --flatpak --user` installait quand même au niveau système : la portée est maintenant transmise, et Flathub est ajouté au compte de l'utilisateur s'il manque (appliqué le 19/12/2026, syntaxe vérifiée). Refusé avec `sudo`.
  - **Décision du 19/12/2026 :** sans `--flatpak`, DNF garde toujours la priorité sur Flatpak, même avec `--user`.
  - [x] Recompiler tout le projet avec ce code (réussi le 19/12/2026).
  - [ ] Tester `abpm install --flatpak --user <application>`, puis `flatpak list --user`, puis `abpm remove --user <application>`.
- [x] **Réinstallation d'une archive** : l'ancienne version était effacée avant l'extraction, donc perdue en cas d'échec. Corrigé le 18/12/2026 : extraction dans `.abpm-new-<app>`, puis remplacement ; reprise après une interruption testée.
  - [ ] Retour arrière si le renommage final échoue : écrit, mais non testé.
- [x] Flux `--progress` : plus de lignes `[INFO]` ni `[SUCCÈS]` sur stdout, et les avertissements vont toujours sur stderr (les sorties `--json` restent propres).

## 🟡 Qualité
- [x] `abpm-aliases.sh` :
  - **Décision du 19/12/2026 :** le blocage de `dnf` et `flatpak` est volontaire et reste en place, `abpm` doit être le seul à gérer les paquets.
  - [x] `sudo dnf ...` et `sudo flatpak ...` passaient à travers : bloqués aussi (19/12/2026, testé avec un faux `sudo`). Le script est maintenant dans `data/profile.d/`.
  - [ ] Vérifier avec le RPM installé, dans un nouveau terminal.
- [x] Options inconnues refusées (`--foo`), et `--` accepté.
  - [ ] Vérifier que Blue Hub et Lynx ne passent aucune option inconnue d'`abpm`.
- [x] Numéro de version répété dans plusieurs fichiers : il n'est plus écrit que dans `abpm.spec` (ligne `Version:`), et CMake le transmet au code (19/12/2026).
  - [ ] Recompiler et vérifier `./build/abpm --version`.
- [x] `documentation.md` : `discover` y est décrit avec une priorité DNF, alors que le code mélange 50 % DNF et 50 % Flathub.
- [x] `LICENSE` (texte officiel de la GPL 3) et `%license` ajoutés (19/12/2026).
  - **Décision du 19/12/2026 :** GPL 3 ou ultérieure, copyright Baptiste Pauchet, qui garde la possibilité d'une version commerciale. `CONTRIBUTING.md` demande donc l'accord de chaque contributeur.
  - [ ] Faire relire `CONTRIBUTING.md` par un juriste avant toute version commerciale.
- [x] `bluid_local.sh` renommé en `build_local.sh`, avec shebang et configuration automatique.
- [ ] **CI (étape 22) :** compiler `abpm` automatiquement à chaque push.
- [ ] **Tests unitaires (étape 24) :** dossier `tests/`, lancés avec `ctest`, puis par la CI. Toujours dans un faux dossier personnel, jamais dans le vrai.
  - [ ] Noms d'archives et d'AppImage (`...tar.gz`, versions, suffixes x86_64 et arm64).
  - [ ] Extraction : chemins absolus, `..`, liens symboliques, archive abîmée.
  - [ ] Installation, réinstallation et suppression d'une archive, sans remplacer une commande existante.
  - [ ] Registres JSON : caractères spéciaux, ancien format, fichier abîmé.
  - [ ] Architecture : arm64 refusé sur x86_64, archive contenant plusieurs architectures.
  - [ ] Ligne de commande : options inconnues, `--`, fichiers reconnus à leur extension.
  - [ ] Contrôles des dépôts (identifiants, noms Copr, adresses) et réglages de `config`.
