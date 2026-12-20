#pragma once

#include <filesystem>
#include <string>

namespace abpm::archive {

// Cherche une icône enfermée dans un fichier .asar (applications Electron) ou .ico (Windows)
// et l'enregistre au format PNG dans 'destination'. Renvoie false si aucune ne convient.
bool extract_embedded_icon(const std::filesystem::path& root_dir, const std::string& app_name,
                           const std::filesystem::path& destination);

} // namespace abpm::archive
