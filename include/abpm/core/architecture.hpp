#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <sys/utsname.h>

namespace abpm::core {

// Architecture d'un programme, lue dans son en-tête ELF (vide si ce n'est pas un programme ELF)
inline std::string elf_architecture(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    unsigned char header[20];
    if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) return "";
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F') return "";

    switch (header[18] | header[19] << 8) {
        case 62:  return "x86_64";
        case 183: return "aarch64"; // arm64
        case 3:   return "i686";    // 32 bits, accepté sur x86_64
        case 40:  return "armv7";   // ARM 32 bits
        default:  return "inconnue";
    }
}

// Architecture de cet ordinateur ("x86_64" ou "aarch64" sur Arrera Blue)
inline std::string host_architecture() {
    utsname info{};
    return uname(&info) == 0 ? info.machine : "";
}

// Un processeur x86_64 exécute aussi les programmes 32 bits
inline bool can_run_architecture(const std::string& arch) {
    const std::string host = host_architecture();
    return host.empty() || arch == host || (arch == "i686" && host == "x86_64");
}

// Architecture à afficher pour une application installée
inline std::string installed_architecture(const std::filesystem::path& binary) {
    const std::string arch = elf_architecture(binary);
    return arch.empty() ? host_architecture() : arch;
}

} // namespace abpm::core
