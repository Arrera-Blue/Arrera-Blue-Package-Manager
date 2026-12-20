#include "abpm/archive/embedded_icon.hpp"
#include <json-glib/json-glib.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <tuple>

namespace abpm::archive {

namespace fs = std::filesystem;

namespace {

constexpr uint64_t MAX_ICON_SIZE = 10 * 1024 * 1024;
constexpr uint64_t MAX_ASAR_HEADER = 32 * 1024 * 1024;
constexpr int MAX_ASAR_DEPTH = 32;
constexpr uint32_t MIN_WIDTH = 32; // en dessous, ce n'est pas une icône de lanceur

struct Icon {
    std::string data;
    int score{0};
    uint32_t width{0};
};

std::string to_lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

uint32_t read_le(std::string_view data, size_t offset, size_t bytes) {
    uint32_t value = 0;
    for (size_t i = 0; i < bytes; ++i) {
        value |= static_cast<uint32_t>(static_cast<unsigned char>(data[offset + i])) << (8 * i);
    }
    return value;
}

// Largeur d'une image PNG, 0 si ce n'en est pas une
uint32_t png_width(std::string_view data) {
    using namespace std::string_view_literals;
    if (data.size() < 24 || !data.starts_with("\x89PNG\r\n\x1a\n"sv)) return 0;
    uint32_t width = 0;
    for (size_t i = 16; i < 20; ++i) width = (width << 8) | static_cast<unsigned char>(data[i]);
    return width;
}

// Lit une partie d'un fichier. Vide si elle est trop grosse ou dépasse la fin du fichier.
std::string read_part(std::ifstream& file, uint64_t file_size, uint64_t offset, uint64_t size, uint64_t max_size) {
    if (size == 0 || size > max_size || offset > file_size || size > file_size - offset) return "";
    std::string data(size, '\0');
    file.clear();
    file.seekg(static_cast<std::streamoff>(offset));
    if (!file.read(data.data(), static_cast<std::streamsize>(size))) return "";
    return data;
}

void keep_best(Icon& best, std::string data, int score) {
    const uint32_t width = png_width(data);
    if (width < MIN_WIDTH) return;
    if (std::tie(score, width) > std::tie(best.score, best.width)) best = {std::move(data), score, width};
}

// Un .ico regroupe plusieurs tailles de la même image : les grandes y sont rangées en PNG
void read_ico(const fs::path& path, const std::string& app_name, Icon& best) {
    std::error_code ec;
    const uint64_t size = fs::file_size(path, ec);
    std::ifstream file(path, std::ios::binary);
    if (ec || !file) return;

    const std::string ico = read_part(file, size, 0, size, MAX_ICON_SIZE);
    if (ico.size() < 6 || read_le(ico, 0, 2) != 0 || read_le(ico, 2, 2) != 1) return;

    // Prioritaire sur un .asar, dont l'icon.png est parfois le logo par défaut d'Electron
    const std::string name = to_lower(path.stem().string());
    const int score = (name == "icon" || name == "logo" || name == "app" || name == app_name) ? 4 : 1;

    const size_t count = read_le(ico, 4, 2);
    for (size_t i = 0; i < count && 6 + 16 * (i + 1) <= ico.size(); ++i) {
        const size_t length = read_le(ico, 6 + 16 * i + 8, 4);
        const size_t offset = read_le(ico, 6 + 16 * i + 12, 4);
        if (offset > ico.size() || length > ico.size() - offset) continue;
        keep_best(best, ico.substr(offset, length), score);
    }
}

// 0 : cette image n'est pas l'icône de l'application
int score_name(const std::string& name, const std::string& app_name) {
    if (!name.ends_with(".png") || name.find("tray") != std::string::npos) return 0;
    if (name == "icon.png" || name == "logo.png" || name == "app.png" || name == app_name + ".png") return 3;
    if (name.find("icon") != std::string::npos || name.find("logo") != std::string::npos) return 2;
    return 0;
}

struct AsarFile {
    std::ifstream stream;
    uint64_t size{0};
    uint64_t data_start{0};
};

void search_asar(JsonObject* directory, AsarFile& asar, const std::string& app_name, int depth, Icon& best) {
    JsonNode* files = json_object_get_member(directory, "files");
    if (depth > MAX_ASAR_DEPTH || !files || !JSON_NODE_HOLDS_OBJECT(files)) return;

    JsonObjectIter iter;
    const char* raw_name = nullptr;
    JsonNode* node = nullptr;
    json_object_iter_init(&iter, json_node_get_object(files));
    while (json_object_iter_next(&iter, &raw_name, &node)) {
        if (!JSON_NODE_HOLDS_OBJECT(node)) continue;
        const std::string name = to_lower(raw_name);
        JsonObject* entry = json_node_get_object(node);
        if (json_object_has_member(entry, "files")) {
            if (name != "node_modules") search_asar(entry, asar, app_name, depth + 1, best);
            continue;
        }

        const int score = score_name(name, app_name);
        JsonNode* size = json_object_get_member(entry, "size");
        JsonNode* offset = json_object_get_member(entry, "offset"); // absent si le fichier est hors du .asar
        if (score == 0 || !size || !offset || !JSON_NODE_HOLDS_VALUE(size) ||
            json_node_get_value_type(offset) != G_TYPE_STRING) continue;

        const int64_t length = json_node_get_int(size);
        const uint64_t position = std::strtoull(json_node_get_string(offset), nullptr, 10);
        if (length <= 0 || position > asar.size) continue;
        keep_best(best, read_part(asar.stream, asar.size, asar.data_start + position,
                                  static_cast<uint64_t>(length), MAX_ICON_SIZE), score);
    }
}

// Un .asar commence par la liste de ses fichiers en JSON, suivie de leur contenu
void read_asar(const fs::path& path, const std::string& app_name, Icon& best) {
    std::error_code ec;
    AsarFile asar;
    asar.size = fs::file_size(path, ec);
    asar.stream.open(path, std::ios::binary);
    if (ec || !asar.stream) return;

    const std::string sizes = read_part(asar.stream, asar.size, 0, 16, 16);
    if (sizes.empty() || read_le(sizes, 0, 4) != 4) return;
    asar.data_start = 8 + static_cast<uint64_t>(read_le(sizes, 4, 4));
    const std::string header = read_part(asar.stream, asar.size, 16, read_le(sizes, 12, 4), MAX_ASAR_HEADER);
    if (header.empty()) return;

    JsonParser* parser = json_parser_new();
    if (json_parser_load_from_data(parser, header.data(), static_cast<gssize>(header.size()), nullptr)) {
        JsonNode* root = json_parser_get_root(parser);
        if (root && JSON_NODE_HOLDS_OBJECT(root)) search_asar(json_node_get_object(root), asar, app_name, 0, best);
    }
    g_object_unref(parser);
}

} // anonymous namespace

bool extract_embedded_icon(const fs::path& root_dir, const std::string& app_name, const fs::path& destination) {
    Icon best;
    const std::string name = to_lower(app_name);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root_dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code entry_ec;
        if (it->path().filename() == "node_modules") {
            it.disable_recursion_pending();
            continue;
        }
        // Les liens sont ignorés : ils peuvent mener hors de l'application
        if (it->is_symlink(entry_ec) || !it->is_regular_file(entry_ec)) continue;
        const std::string ext = to_lower(it->path().extension().string());
        if (ext == ".asar") read_asar(it->path(), name, best);
        else if (ext == ".ico") read_ico(it->path(), name, best);
    }
    if (best.data.empty()) return false;

    std::ofstream file(destination, std::ios::binary | std::ios::trunc);
    file.write(best.data.data(), static_cast<std::streamsize>(best.data.size()));
    file.close();
    return !file.fail();
}

} // namespace abpm::archive
