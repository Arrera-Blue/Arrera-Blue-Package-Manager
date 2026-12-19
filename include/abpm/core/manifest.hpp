#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace abpm::core {

// Une application enregistrée : clé -> valeur (name, version, desktop_path...)
using ManifestEntry = std::map<std::string, std::string>;

// Lit un registre (archives.json, appimages.json). Un fichier absent donne une liste vide.
// Lève std::runtime_error si le fichier existe mais est illisible.
std::vector<ManifestEntry> read_manifest(const std::filesystem::path& path);

// Comme read_manifest(), mais affiche un avertissement au lieu de lever une erreur
std::vector<ManifestEntry> read_manifest_or_warn(const std::filesystem::path& path);

// Remplace le registre en une seule opération. Lève std::runtime_error en cas d'échec,
// ou si le registre en place est abîmé (pour ne pas effacer ce qu'il contient).
void write_manifest(const std::filesystem::path& path, const std::vector<ManifestEntry>& entries, bool is_system);

} // namespace abpm::core
