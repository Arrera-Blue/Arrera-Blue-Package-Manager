Name:           abpm
Version:        2026.1.13
Release:        1%{?dist}
Summary:        Arrera Blue Package Manager - Unified package manager for Arrera Blue OS
Summary(fr):    Gestionnaire de paquets unifié pour Arrera Blue OS

License:        GPL-3.0-or-later
URL:            https://github.com/Arrera-Blue/Arrera-Blue-Package-Manager
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc-c++ >= 13
BuildRequires:  cmake >= 3.20
BuildRequires:  pkgconfig
BuildRequires:  pkgconfig(libdnf5)
BuildRequires:  pkgconfig(flatpak)
BuildRequires:  pkgconfig(glib-2.0)
BuildRequires:  pkgconfig(gio-2.0)
BuildRequires:  pkgconfig(libarchive)
BuildRequires:  pkgconfig(libcurl)
BuildRequires:  pkgconfig(json-glib-1.0)
BuildRequires: pkgconfig(appstream)
BuildRequires:  systemd-rpm-macros

Requires:       libdnf5
Requires:       flatpak
Requires:       glib2
Requires:       libarchive
Requires:       libcurl
Requires:       json-glib
Requires:       fuse-libs
Requires:       squashfs-tools
%{?systemd_requires}
Requires:       appstream

# Recommends pour l'intégration complète sous Arrera Blue OS
Recommends:     polkit

%description
Arrera Blue Package Manager (abpm) is a modern, unified package management CLI
written in C++20 for Arrera Blue OS (Fedora-based). It combines system packages
(DNF5/RPM via libdnf5), sandboxed desktop applications (Flatpak via libflatpak),
standalone AppImages, and compressed archive distributions (tar, zip via libarchive).

%description -l fr
Arrera Blue Package Manager (abpm) est un gestionnaire de paquets unifié moderne
développé en C++20 pour Arrera Blue OS (base Fedora). Il unifie les paquets
système (DNF5/RPM via libdnf5), les applications Flatpak (Flathub via libflatpak),
les applications autonomes AppImage et les archives compressées (tar, zip via libarchive).

%prep
%autosetup

%build
%cmake -DCMAKE_BUILD_TYPE=Release
%cmake_build

%install
%cmake_install

# Création des répertoires de stockage système pour les AppImages et Archives
mkdir -p %{buildroot}%{_localstatedir}/lib/abpm
mkdir -p %{buildroot}/opt/applications/.icons
mkdir -p %{buildroot}%{_sysconfdir}/abpm

# Blocage de dnf et flatpak dans le terminal (abpm est le seul à gérer les paquets)
install -Dpm 0644 data/profile.d/abpm-aliases.sh %{buildroot}%{_sysconfdir}/profile.d/abpm-aliases.sh

%post
%systemd_post abpm-auto-update.timer

%preun
%systemd_preun abpm-auto-update.timer

%postun
%systemd_postun abpm-auto-update.timer

%files
%license LICENSE
%doc README.md documentation.md
%{_bindir}/abpm
%{_unitdir}/abpm-auto-update.service
%{_unitdir}/abpm-auto-update.timer
%{_presetdir}/90-abpm.preset
%{_datadir}/polkit-1/actions/org.arrera.abpm.policy
%config(noreplace) %{_sysconfdir}/profile.d/abpm-aliases.sh
%dir %{_sysconfdir}/abpm
%dir %{_localstatedir}/lib/abpm
%dir /opt/applications
%dir /opt/applications/.icons

%changelog
* Sun Dec 20 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.13-1
- Rafraichissement des depots DNF : affichage du nom, de la taille et de la duree de chaque depot, aussi avec --progress.
- Les avis de securite (updateinfo), inutilises, ne sont plus telecharges.
- Nouvel essai si un autre programme modifie le cache DNF au meme moment (erreur repomd.xml).
- check et update n'annoncent plus que tout est a jour apres une erreur (code de sortie 1, aussi avec check --json), et les erreurs Flatpak sont affichees.
- check affiche la liste des mises a jour a la fin.
- Archives : icone lue dans un fichier .ico ou app.asar (applications Electron) s'il n'y a pas de .png, et ajoutee au lanceur fourni s'il n'en a pas.

* Sat Dec 19 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.12-1
- Securite : une archive au nom piege (ex: "...tar.gz") ne peut plus effacer le dossier personnel, et une archive ne peut plus ecrire hors du dossier de son application.
- Securite : les archives et AppImage ne remplacent plus les commandes ni les lanceurs existants.
- Securite : une AppImage n'est plus executee pour lire son icone (lecture avec unsquashfs, nouvelle dependance squashfs-tools).
- Securite : abpm repo n'utilise plus de shell et controle les identifiants, noms Copr et adresses.
- Retrait du deverrouillage du noyau Fedora pour kernel-cachyos (changement de noyau abandonne dans Lynx).
- Mises a jour automatiques reelles (service et timer systemd), reglables avec abpm config (auto-update, auto-update-frequency) et lisibles avec config list --json.
- Action polkit pour les droits administrateur depuis Blue Hub.
- Refus des archives et AppImage prevues pour une autre architecture, et noms arm64 reconnus.
- abpm install reconnait les fichiers .rpm, .AppImage et archives a leur extension.
- Flatpak : mise a jour des applications de l'utilisateur, install --user, suppression dans la bonne portee et branches autres que stable.
- DNF : une operation s'arrete si un paquet est introuvable, et le detail des cles GPG est affiche.
- Reinstallation d'une archive : l'ancienne version est gardee en cas d'echec.
- Registres archives.json et appimages.json lus et ecrits avec json-glib, sans perte en cas d'interruption.
- Codes de sortie corriges, options inconnues refusees, flux --progress sans lignes parasites.
- Prise en charge des depots Copr de groupe (@groupe/projet).
- Le blocage de dnf et flatpak dans le terminal s'applique aussi apres sudo.
- Ajout de la licence GPL 3 et des regles de contribution.

* Fri Nov 27 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.11-1
- Rend abpm remove --dnf 100 % hors-ligne (chargement uniquement du depot SYSTEM sans reseau).
- Deverrouillage securise de protected_packages pour kernel-core lorsqu'un noyau alternatif (kernel-cachyos) est installe tout en conservant protect_running_kernel.
- Amelioration du suivi temps reel --progress lors des suppressions RPM (libelles "Suppression de ..." et etapes 10 % / 50 % / 100 %).

* Sat Nov 21 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.10-1
- Support simplifie de l'ajout de depots Fedora Copr (user/project, copr:user/project, URL web Copr).
- Ciblage automatique du chroot fedora-44-<arch> pour eviter les erreurs 404 liees a VERSION_ID=2026.
- Repli automatique sur le telechargement direct du fichier .repo distant en cas d'echec.

* Mon Nov 16 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.9-1
- Support complet de l'installation et de la desinstallation multi-paquets simultanee (abpm install et abpm remove).
- Resolution globale en transaction unique pour DNF et Flatpak.
- Regroupement des messages d'avertissement de privileges root pour les actions groupées.
- Prise en compte des filtres de source (--dnf, --flatpak, --rpm, --appimage, --tar) dans remove.

* Sun Nov 08 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.8.5-1
- Ajout de l'attribut is_testing dans abpm repo list --json pour isoler les depots de test dans Blue Hub.
- Detection automatique des depots instables ou de test (mots-cles : testing, test, caution).

* Sun Nov 08 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.8-1
- Ajout du sous-systeme abpm repo (list, enable, disable, add) avec protection des depots critiques.
- Ajout du sous-systeme abpm config (get, set) et synchronisation systemd abpm-auto-update.timer.
- Creation du repertoire systeme /etc/abpm pour la configuration persistante.

* Sat Nov 07 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.7-1
- Correction du statut is_system dans abpm list --json (archives/AppImages dans /var/lib/abpm et Flatpak systeme).
- Ajout des options de portee --system et --user dans le CLI (list, install, remove).
- Fiabilisation des codes d'erreur de abpm remove (exit 1 en cas d'erreur ou d'absence de droits root).
- Support du protocole --progress et PROGRESS:ERROR pour les suppressions et installations d'Archives et d'AppImages.
- Enrichissement des manifestes JSON avec is_system, scope et icon_path.

* Sat Nov 07 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.6-1
- Ajout de l'option --json pour abpm check avec categorisation des paquets (app, utility, system) pour Blue Hub.
- Support des mises a jour ciblees dans abpm update (abpm update [PKG...]).
- Support complet du flux temps reel --progress dans abpm update.
- Indexation et extraction automatique des categories XDG depuis les fichiers .desktop.
- Support des filtres --dnf et --flatpak pour check et update.

* Mon Nov 02 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.5-1
- Ajout de l'option --progress pour abpm install conforme aux specifications Blue Hub.
- Émission temps réel non-tamponnée de PROGRESS:<0-100>:<ETAPE> et PROGRESS:ERROR:<MSG>.
- Callbacks dynamiques de téléchargement et de transaction DNF5/RPM.
- Callbacks d'avancement Flatpak (FlatpakTransactionProgress).
- Gestion de progression pour les applications AppImage et Archives (Tar, Zip).
- Suppression des bannières et formatage ANSI en mode --progress pour flux stdout propre.

* Sun Nov 01 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.4-1
- Sécurisation complète de la résolution de dépendances DNF (install, update, remove).
- Filtrage des mises à jour DNF bloquées via le solveur et signalement explicite des conflits.
- Détection des suppressions de dépendances en cascade lors de abpm remove.
- Affichage des actions détaillées de dépendances pour les paquets RPM.

* Sun Nov 01 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.3-1
- Ajout de la commande abpm clean (all, expire-cache, packages).
- Dedoublonnage automatique des mises a jour DNF lors du check.
- Amelioration du script build-rpm.sh pour empaquetage dynamique.

* Sat Oct 31 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.2-1
- Ajout de la commande abpm list --json conforme aux specifications Blue Hub.
- Ajout de l'option --apps pour lister uniquement les applications de bureau.
- Detection automatique des applications systeme protegees (is_system).
- Support des filtres --dnf, --flatpak, --appimage et --tar pour le listage.

* Thu Oct 29 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.1-2
- Intégration complète de la commande discover avec support DNF AppStream et Flathub.
- Prise en charge des filtres --dnf et --flatpak.
- Inclusion des dépendances libappstream, libcurl et json-glib.

* Thu Oct 29 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.1-1
- Ajout de la commande discover pour Blue Hub avec requêtage Flathub trending.
- Résolution prioritaire DNF5 et fallback Flatpak.
- Support des options --page, --per-page et --json.

* Tue Oct 27 2026 Baptiste Pauchet <baptiste.pauchet13@gmail.com> - 2026.1.0-1
- Version officielle 2026.1.0 pour Arrera Blue OS.
- Support natif complet DNF5, Flatpak, AppImage et Archives (tar.gz, tar.xz, zip).
- Extraction automatique des icônes et gestion centralisée dans .icons/.
- Sélection interactive des icônes candidates et nouvelle commande set-icon.
- Sécurisation de l'environnement avec redirection dnf/flatpak.
