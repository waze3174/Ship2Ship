// combo/rando/ComboApOptionsSchema.h
// ComboShip: the shape of every randomizer setting of both games, for the Archipelago world's typed options.
// `comborando --ap-options-schema <file>` writes this; scripts/ap/update_options_schema.py turns it, with the games'
// English texts, into apworld/ship2ship/data/options_schema.json.
//
// Each game describes its own options (SOH_DumpRandoOptionSchema, MM_DumpRandoOptionSchema), so a new or changed
// setting reaches the apworld by regenerating that one file. Defaults and value orders are the games' own.
#pragma once

#include <string>
#include <nlohmann/json.hpp>

namespace ComboRando {

inline constexpr int kApOptionsSchemaVersion = 1;

// The two games' dumps as one document. An empty result with `error` set when a dump is missing, is not JSON, or
// reports its own error (MM_DumpRandoOptionSchema does when an option has no metadata).
inline nlohmann::json BuildApOptionsSchema(const std::string& ootDump, const std::string& mmDump, std::string& error) {
    nlohmann::json oot, mm;
    try {
        oot = nlohmann::json::parse(ootDump);
        mm = nlohmann::json::parse(mmDump);
    } catch (const std::exception& e) {
        error = std::string("a game's option schema is not JSON: ") + e.what();
        return {};
    }
    if (mm.contains("error")) {
        error = "MM: " + mm["error"].get<std::string>();
        return {};
    }
    return { { "version", kApOptionsSchemaVersion }, { "oot", oot }, { "mm", mm } };
}

} // namespace ComboRando
