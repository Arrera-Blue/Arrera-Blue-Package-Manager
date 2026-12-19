#include "abpm/core/manifest.hpp"
#include "abpm/core/logger.hpp"

#include <glib.h>
#include <json-glib/json-glib.h>
#include <stdexcept>

namespace abpm::core {

namespace fs = std::filesystem;

std::vector<ManifestEntry> read_manifest(const fs::path& path) {
    std::vector<ManifestEntry> entries;
    std::error_code ec;
    if (!fs::exists(path, ec) && !ec) return entries;

    const std::string prefix = "Registre illisible : " + path.string();
    g_autoptr(JsonParser) parser = json_parser_new();
    g_autoptr(GError) error = nullptr;
    if (!json_parser_load_from_file(parser, path.c_str(), &error)) {
        throw std::runtime_error(prefix + " (" + (error ? error->message : "erreur inconnue") + ")");
    }

    JsonNode* root = json_parser_get_root(parser);
    if (!root) return entries; // fichier vide
    if (!JSON_NODE_HOLDS_ARRAY(root)) throw std::runtime_error(prefix + " (liste attendue)");

    JsonArray* array = json_node_get_array(root);
    for (guint i = 0; i < json_array_get_length(array); ++i) {
        JsonNode* node = json_array_get_element(array, i);
        if (!JSON_NODE_HOLDS_OBJECT(node)) throw std::runtime_error(prefix + " (entrée invalide)");

        ManifestEntry entry;
        JsonObjectIter iter;
        const gchar* key = nullptr;
        JsonNode* value = nullptr;
        json_object_iter_init(&iter, json_node_get_object(node));
        while (json_object_iter_next(&iter, &key, &value)) {
            if (JSON_NODE_HOLDS_VALUE(value) && json_node_get_value_type(value) == G_TYPE_STRING) {
                entry[key] = json_node_get_string(value);
            }
        }
        if (!entry["name"].empty()) entries.push_back(std::move(entry));
    }
    return entries;
}

std::vector<ManifestEntry> read_manifest_or_warn(const fs::path& path) {
    try {
        return read_manifest(path);
    } catch (const std::exception& e) {
        Logger::warning(e.what());
        return {};
    }
}

void write_manifest(const fs::path& path, const std::vector<ManifestEntry>& entries, bool is_system) {
    read_manifest(path);

    g_autoptr(JsonBuilder) builder = json_builder_new();
    json_builder_begin_array(builder);
    for (const auto& entry : entries) {
        json_builder_begin_object(builder);
        for (const auto& [key, value] : entry) {
            if (key == "scope" || key == "is_system") continue;
            // Un texte non UTF-8 rendrait tout le registre illisible
            if (!g_utf8_validate(value.c_str(), -1, nullptr)) {
                throw std::runtime_error("Nom de fichier non UTF-8, impossible à enregistrer (" + key + ").");
            }
            json_builder_set_member_name(builder, key.c_str());
            json_builder_add_string_value(builder, value.c_str());
        }
        json_builder_set_member_name(builder, "is_system");
        json_builder_add_boolean_value(builder, is_system);
        json_builder_set_member_name(builder, "scope");
        json_builder_add_string_value(builder, is_system ? "system" : "user");
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);

    g_autoptr(JsonNode) root = json_builder_get_root(builder);
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, root);
    json_generator_set_pretty(generator, TRUE);
    g_autofree gchar* data = json_generator_to_data(generator, nullptr);

    // g_file_set_contents écrit à côté puis renomme : jamais de fichier à moitié écrit
    fs::create_directories(path.parent_path());
    g_autoptr(GError) error = nullptr;
    if (!g_file_set_contents(path.c_str(), data, -1, &error)) {
        throw std::runtime_error("Impossible d'enregistrer le registre : " + std::string(error ? error->message : path.string()));
    }
}

} // namespace abpm::core
