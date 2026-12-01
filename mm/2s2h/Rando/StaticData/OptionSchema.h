#ifndef RANDO_STATIC_DATA_OPTION_SCHEMA_H
#define RANDO_STATIC_DATA_OPTION_SCHEMA_H

#include <cstdint>
#include <map>
#include <string>

#include "Rando/Types.h"

namespace Rando {

namespace StaticData {

enum class OptionKind {
    Toggle, // 0 or 1
    Choice, // one of `labels`, by its stored value
    Range,  // a whole number from `min` to `max`
};

// What Options.cpp does not say about an option: the name, menu section and value range the rando menu shows for it.
// The Archipelago apworld builds its typed options from this and from Options.cpp (comborando --ap-options-schema).
struct RandoOptionMeta {
    const char* displayName;
    const char* section;
    OptionKind kind;
    const char* description;
    std::map<int32_t, const char*> labels; // Choice
    int32_t min;                           // Range
    int32_t max;                           // Range
    bool comboOwned;                       // set by Ship2Ship's goal, never by a player's setting
};

const std::map<RandoOptionId, RandoOptionMeta>& OptionMetaTable();

// The schema as JSON text: one entry per option of Options, or {"error": ...} when an option has no metadata or its
// default is outside its range.
std::string DumpOptionSchema();

} // namespace StaticData

} // namespace Rando

#endif // RANDO_STATIC_DATA_OPTION_SCHEMA_H
