cmake_minimum_required(VERSION 3.20)

# Le numéro de version est écrit à un seul endroit : la ligne "Version:" de abpm.spec
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/abpm.spec" ABPM_VERSION REGEX "^Version:")
string(REGEX REPLACE "^Version:[ \t]*([0-9.]+)[ \t]*$" "\\1" ABPM_VERSION "${ABPM_VERSION}")
if(NOT ABPM_VERSION MATCHES "^[0-9]+(\\.[0-9]+)*$")
    message(FATAL_ERROR "Numéro de version introuvable dans abpm.spec")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS abpm.spec)

project(abpm
    VERSION ${ABPM_VERSION}
    DESCRIPTION "Arrera Blue Package Manager"
    LANGUAGES CXX
)

# Standard C++20 requis
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Avertissements stricts du compilateur pour un code propre
add_compile_options(-Wall -Wextra -pedantic)

# Recherche des dépendances via pkg-config
find_package(PkgConfig REQUIRED)

# Détection de libdnf5, libflatpak, libarchive, libcurl et json-glib
pkg_check_modules(LIBDNF5 REQUIRED IMPORTED_TARGET libdnf5)
pkg_check_modules(FLATPAK REQUIRED IMPORTED_TARGET flatpak)
pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0 gio-2.0)
pkg_check_modules(LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive)
pkg_check_modules(LIBCURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(JSON_GLIB REQUIRED IMPORTED_TARGET json-glib-1.0)
pkg_check_modules(APPSTREAM REQUIRED IMPORTED_TARGET appstream)

# Définition de l'exécutable abpm
add_executable(abpm
    src/main.cpp
    src/core/logger.cpp
    src/cli/cli_parser.cpp
    src/flatpak/flatpak_backend.cpp
    src/dnf/dnf_backend.cpp
    src/dnf/repo_loader.cpp
    src/appimage/appimage_backend.cpp
    src/archive/archive_backend.cpp
    src/archive/embedded_icon.cpp
    src/discover/discover_backend.cpp
    src/list/list_backend.cpp
    src/core/progress_emitter.cpp
    src/core/categorizer.cpp
    src/core/manifest.cpp
    src/repo/repo_backend.cpp
    src/config/config_backend.cpp
)

# Dossier des en-têtes (#include <abpm/...>)
target_include_directories(abpm PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Numéro de version utilisé dans le code
target_compile_definitions(abpm PRIVATE ABPM_VERSION="${PROJECT_VERSION}")

# Liaison des bibliothèques C++ et C
target_link_libraries(abpm PRIVATE
    PkgConfig::LIBDNF5
    PkgConfig::FLATPAK
    PkgConfig::GLIB2
    PkgConfig::LIBARCHIVE
    PkgConfig::LIBCURL
    PkgConfig::JSON_GLIB
    PkgConfig::APPSTREAM
)

# Installation standard GNU (pour le packaging RPM et make install)
include(GNUInstallDirs)
install(TARGETS abpm DESTINATION ${CMAKE_INSTALL_BINDIR})

# Mises à jour automatiques (service, timer et activation par défaut)
install(FILES
    data/systemd/abpm-auto-update.service
    data/systemd/abpm-auto-update.timer
    DESTINATION lib/systemd/system
)
install(FILES data/systemd/90-abpm.preset DESTINATION lib/systemd/system-preset)

# Fenêtre de mot de passe de pkexec (Blue Hub)
install(FILES data/polkit/org.arrera.abpm.policy DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
