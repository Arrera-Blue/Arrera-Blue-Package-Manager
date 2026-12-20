# TODO — abpm

Version en préparation : **2026.1.13**. Le détail des corrections est dans le `%changelog` de `abpm.spec` et dans l'historique Git.

## Avant de publier
- [x] Numéro de version et changelog (20/12/2026).
- [ ] Recompiler et vérifier que `./build/abpm --version` affiche `2026.1.13`.
- [ ] Construire le RPM avec `./build-rpm.sh` et l'installer dans une machine virtuelle.
- [ ] Faire les tests ci-dessous.
- [ ] Publier sur Copr, puis créer le tag `v2026.1.13`. Important : l'`abpm` déjà installé garde les bugs graves.

## Lenteur du rafraîchissement des dépôts (20/12/2026)
- [x] Afficher chaque dépôt (nom, taille, durée, panne) dans le terminal et avec `--progress` ; ne plus télécharger les avis de sécurité, inutiles à `abpm`.
- [x] Affichage vérifié sur la machine : 12 dépôts téléchargés en 4,3 s.
- [x] Erreur `repomd.xml` quand un autre programme modifie le cache au même moment : `abpm` attend 3 s et recommence une fois. Testé sur une copie.
- [x] Après une erreur, `check` et `update` n'annoncent plus « tout est à jour » : message « Vérification incomplète » et code de sortie 1. Les erreurs Flatpak sont affichées.
- [x] Compilé et relancé le 20/12 : `sudo ./build/abpm check` fonctionne après `clean all`, sans erreur `repomd.xml`.
- [x] `check` affiche la liste des mises à jour à la fin, et `check --dnf` ou `--flatpak` ne parle que de ce qui a été vérifié.
- [ ] Compiler et vérifier ce nouvel affichage de `check`.
- [ ] Couper le réseau, vider le cache et vérifier le message « Vérification incomplète ».
- [ ] **Cause des 66 s non trouvée** (`sudo abpm update` du 20/12) : ce ne sont pas les dépôts en temps normal. Flatpak répond en 0,25 s le même jour. Si ça revient, regarder `journalctl -u dnf5-makecache.service`.
- [x] `check --json` renvoie le code 1 si la vérification a échoué, et Blue Hub affiche « Vérification incomplète ».
- [ ] Retirer le dépôt en double : `copr-arrera-blue.repo` et `_copr:copr.fedorainfracloud.org:arrera-software:arrera-blue.repo` sont le même Copr. Vérifier aussi l'image système.

## Icônes des archives (20/12/2026)
- [x] Antigravity n'avait pas d'icône : son archive n'a aucun `.png`, seulement un `.ico` et un `app.asar`. `abpm` sait maintenant les lire (`src/archive/embedded_icon.cpp`). Installation testée sur une copie.
- [ ] Compiler, installer cet `abpm`, puis réinstaller Antigravity depuis Blue Hub et vérifier l'icône dans le menu.
- [ ] Une archive qui n'a qu'une icône `.svg` garde l'icône par défaut avec `abpm` seul (Blue Hub, lui, la propose).

## Tests en machine virtuelle
- [ ] **Archives et AppImage :** installation et suppression avec `--system`, vraie icône d'AppImage, `abpm list --json`.
- [ ] **Fichiers sans option :** `abpm install fichier.tar.gz`, puis un fichier et un paquet dans la même commande.
- [ ] **DNF :**
  - `sudo abpm install --dnf <paquet valide> nexistepas` : rien ne doit être installé.
  - `abpm remove` d'un paquet ordinaire sans réseau ; le dernier `kernel-core` doit être refusé, même avec `kernel-cachyos` installé.
  - `update python3.14`, et code de sortie de `clean all` sans root.
- [ ] **Flatpak :** `check`, `update` et `remove` avec des applications système et utilisateur ; `install --flatpak --user`, puis `flatpak list --user`.
- [ ] **Dépôts :** `repo enable`, `disable` et `add` (Copr, groupe Copr, adresse, fichier local).
- [ ] **Version Fedora sur Arrera Blue :** `abpm repo add` doit annoncer « Fedora 44 », et `$releasever` doit valoir `44` (avec `2026`, les dépôts Copr donneraient une erreur 404). À vérifier avant de nettoyer `os-release` dans `arrera-branding`.
- [ ] **Mises à jour automatiques :** activer, désactiver, changer la fréquence (`systemctl list-timers abpm-auto-update.timer`), puis `sudo systemctl start abpm-auto-update.service` et `journalctl -u abpm-auto-update.service`.
- [ ] **Polkit :** `pkexec /usr/bin/abpm clean expire-cache` deux fois de suite dans le même terminal, un seul mot de passe demandé.
- [ ] **Blocage de `dnf` et `flatpak` :** dans un nouveau terminal, avec et sans `sudo`.
- [ ] **arm64 :** `abpm` sur une vraie machine.

## Après l'installation sur les machines de l'équipe
- [ ] Le timer n'est pas activé par une mise à jour du RPM : lancer une fois `sudo abpm config set auto-update true`.

## Blue Hub, Lynx et image système
Le plan détaillé de Blue Hub est dans son propre `TODO.md` (étapes 1, 2 et 5 sur 7 appliquées le 20/12/2026).
- [ ] **Droits root dans Blue Hub :** utiliser `pkexec` seulement pour ce qui touche au système (`install`, `remove`, `update`, `repo enable/disable/add`, `clean`).
  - DNF : `pkexec /usr/bin/abpm update -y --progress --dnf`
  - Flatpak : `abpm update -y --progress --flatpak`, **sans** `pkexec`, sinon les applications de l'utilisateur ne sont pas vues.
  - Codes de `pkexec` : `126` (fenêtre fermée) et `127` (autorisation refusée).
- [x] **Réglages dans Blue Hub** (reste à tester dans la fenêtre) **:** lire avec `abpm config list --json`, modifier avec `pkexec /usr/bin/abpm config set auto-update <true|false>` et `... auto-update-frequency <daily|weekly|monthly>`.
- [x] Blue Hub ne passe aucune option inconnue d'`abpm` (vérifié le 20/12/2026).
- [ ] Vérifier la même chose dans Lynx : les options inconnues sont maintenant refusées.
- [ ] **🔴 Image système et installateur : droits root sans mot de passe (trouvé le 20/12/2026).** Deux règles polkit de la session live restent dans `/etc/polkit-1/rules.d` après l'installation :
  - `49-liveuser.rules` autorise tout, sans mot de passe, au groupe `wheel`.
  - `50-calamares.rules` autorise `pkexec` à **n'importe quel compte**, même non administrateur.
  - Corrigé le 20/12/2026 dans `arrera-release` (`installer.ks`) et `arrera-installer` (`arrera-postinstall.sh`), pour les prochaines ISO.
  - Reste à faire : supprimer les deux fichiers sur les machines de l'équipe, contrôler une machine installée avec une ISO neuve, et vérifier `/etc/sudoers.d`.
- [ ] **Retrait de CachyOS :** vérifier qu'il ne reste ni `arrera-cleanup-fedora-kernel.service`, ni appel à `abpm remove` sur `kernel*`, ni dépôt CachyOS activé par défaut.

## À décider
- [ ] Clés GPG : avec `-y` ou `--progress`, elles sont acceptées automatiquement (Blue Hub ne peut pas répondre).
- [ ] Machines déjà passées sur CachyOS : retour au noyau Fedora ou non. S'assurer qu'un noyau Fedora est installé et démarre avant de retirer CachyOS ou son dépôt.

## Plus tard
- [ ] **Tests unitaires (étape 24) :** dossier `tests/`, lancés avec `./run_tests.sh`. 31 tests écrits et réussis sur une copie le 19/12/2026, pas appliqués au projet.
- [ ] Mettre aussi à jour automatiquement les Flatpak de l'utilisateur (un service système ne voit pas son dossier personnel).
- [ ] Mise à jour automatique prévue pendant que l'ordinateur est sur batterie : elle est sautée jusqu'à la date suivante (gênant en `monthly`).
- [ ] Lettres accentuées perdues dans le nom des applications (`été` devient `t`).
- [ ] Contrôle de l'architecture : les programmes rangés seulement dans `lib/` ne sont pas examinés.
- [ ] Si l'enregistrement échoue en fin d'installation, les fichiers de l'application restent en place.
- [ ] Retour arrière si le renommage final d'une archive échoue : écrit, mais non testé.
- [ ] Faire relire `CONTRIBUTING.md` par un juriste avant toute version commerciale.

## Décisions
- **18/12/2026 :** le changement de noyau est retiré de Lynx, il causait trop de problèmes. `abpm` ne contourne plus la protection du noyau.
- **19/12/2026 :**
  - Arrera Blue n'existe qu'en x86_64 et arm64.
  - DNF garde toujours la priorité sur Flatpak, même avec `--user`.
  - Le blocage de `dnf` et `flatpak` dans le terminal est volontaire : `abpm` est le seul à gérer les paquets.
  - Licence GPL 3 ou ultérieure, copyright Baptiste Pauchet, qui garde la possibilité d'une version commerciale. `CONTRIBUTING.md` demande l'accord de chaque contributeur.
  - Pas de CI.
