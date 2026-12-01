// combo/gui/ComboApYamlExportPanel.cpp — see ComboApYamlExportPanel.h
#include "ComboApYamlExportPanel.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <imgui.h>
#include <libultraship/libultraship.h> // CVar bridge
#include <nlohmann/json.hpp>
#include <ship/Context.h>
#include <ship/config/Config.h>
#include <ship/window/Window.h>

#ifdef _WIN32
#include <shellapi.h> // ShellExecuteW: open the folder (windows.h comes via ComboResolve.h)
#endif

#include "ComboResolve.h"
#include "ComboWidgetStyle.h"
#include "rando/ComboApOptionsSchemaData.h"
#include "rando/ComboApYamlExport.h"
#include "rando/CrossForeign.h" // DataDir

namespace ComboRando {

namespace {

constexpr const char* kPopupTitle = "Export to Archipelago YAML";
constexpr const char* kSlotNameCVar = "gCombo.ApExport.SlotName"; // the name last exported, offered next time
constexpr const char* kFolderName = "Archipelago";
constexpr size_t kSlotNameBuffer = 96; // longer than the limit, so a too-long name is told, not cut
const ImVec4 kProblemColor(0.95f, 0.45f, 0.45f, 1.0f);
const ImVec4 kDoneColor(0.4f, 0.9f, 0.4f, 1.0f);

struct ExportState {
    char slotName[kSlotNameBuffer] = "";
    bool openPopup = false;
    bool nameLoaded = false;
    std::string resultPath;  // the file written, "" before one was
    std::string resultError; // why the last export failed, "" when it did not
    std::vector<std::string> notes;
    int typedOptions = 0;
};
ExportState sState;

void SaveSettingsNextFrame() {
    if (auto* ctx = Ship::Context::GetRawInstance(); ctx && ctx->GetWindow() && ctx->GetWindow()->GetGui()) {
        ctx->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
    }
}

// The trick CSV's tags, resolved by the game's own table (older files hold numbers).
std::vector<std::string> EnabledTrickTags() {
    using FnTagsOfCsv = const char* (*)(const char*);
    static FnTagsOfCsv tagsOfCsv = nullptr;
    if (tagsOfCsv == nullptr) {
        tagsOfCsv = reinterpret_cast<FnTagsOfCsv>(Combo_ResolveSym("soh", "SOH_TrickTagsOfCsv"));
    }
    const std::string csv = CVarGetString(ApYaml::ConfigSettings::kTricksCVar, "");
    if (tagsOfCsv == nullptr) {
        return ApYaml::TagsOfPlainCsv(csv);
    }
    return nlohmann::json::parse(tagsOfCsv(csv.c_str())).get<std::vector<std::string>>();
}

// Majora's Mask keeps its starting items list in the config file, outside the CVars, and reads it from there
// (StartingItems.cpp), so this reads the same place.
ApYaml::StartingItemsList MenuStartingItems() {
    auto* ctx = Ship::Context::GetRawInstance();
    if (ctx == nullptr || ctx->GetConfig() == nullptr) {
        return {};
    }
    const nlohmann::json config = ctx->GetConfig()->GetNestedJson();
    const nlohmann::json empty = nlohmann::json::object();
    const nlohmann::json& cvars = config.contains("CVars") ? config["CVars"] : empty;
    if (!cvars.is_object() || !cvars.contains("gRando") || !cvars["gRando"].is_object() ||
        !cvars["gRando"].contains("StartingItems")) {
        return {};
    }
    return ApYaml::ConfigSettings::StartingItemsOf(&cvars["gRando"]["StartingItems"]);
}

ApYaml::Settings MenuSettings() {
    ApYaml::Settings settings;
    settings.isSet = [](const std::string& cvar) {
        return CVarGetInteger(cvar.c_str(), 0) != 0 || CVarGetString(cvar.c_str(), "")[0] != '\0';
    };
    settings.integer = [](const std::string& cvar, int fallback) { return CVarGetInteger(cvar.c_str(), fallback); };
    settings.enabledTrickTags = EnabledTrickTags;
    settings.startingItems = MenuStartingItems;
    return settings;
}

std::filesystem::path ExportFolder() {
    return std::filesystem::absolute(DataDir() / kFolderName);
}

void OpenFolder(const std::filesystem::path& folder) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::string quoted = "'";
    for (const char c : folder.string()) {
        quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
#ifdef __APPLE__
    const char* opener = "open ";
#else
    const char* opener = "xdg-open ";
#endif
    std::system((std::string(opener) + quoted + "' >/dev/null 2>&1 &").c_str());
#endif
}

// Writes the YAML for the typed name; fills the state's result or error.
void WriteYaml(const std::string& slotName) {
    sState.resultPath.clear();
    sState.resultError.clear();
    sState.notes.clear();
    try {
        const nlohmann::json schema = nlohmann::json::parse(EmbeddedApOptionsSchemaText());
        const ApYaml::Export exported = ApYaml::Build(schema, MenuSettings(), slotName, COMBO_SHIP2SHIP_VERSION);
        const std::filesystem::path folder = ExportFolder();
        std::filesystem::create_directories(folder);
        const std::filesystem::path file = folder / ApYaml::FileNameFor(slotName);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << exported.yaml;
        out.close();
        if (!out) {
            sState.resultError = "Could not write " + file.string();
            return;
        }
        sState.resultPath = file.string();
        sState.notes = exported.notes;
        sState.typedOptions = exported.typedOptions;
        CVarSetString(kSlotNameCVar, ApYaml::TrimmedSlotName(slotName).c_str());
        SaveSettingsNextFrame();
    } catch (const std::exception& e) { sState.resultError = std::string("Export failed: ") + e.what(); }
}

void DrawPopup() {
    if (sState.openPopup) {
        ImGui::OpenPopup(kPopupTitle);
        sState.openPopup = false;
    }
    if (!ImGui::BeginPopupModal(kPopupTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::TextWrapped("Your player (Archipelago slot) name, at most %zu characters:", ApYaml::kSlotNameMaxChars);
    ComboMenu_PushInput(ComboMenu_ThemeColor());
    ImGui::SetNextItemWidth(320.0f);
    const bool enter = ImGui::InputText("##ApSlotName", sState.slotName, sizeof(sState.slotName),
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    ComboMenu_PopInput();
    const std::string problem = ApYaml::SlotNameProblem(sState.slotName);
    if (!problem.empty() && sState.slotName[0] != '\0') {
        ImGui::TextColored(kProblemColor, "%s", problem.c_str());
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!problem.empty());
    const bool exportNow = ImGui::Button("Export", ImVec2(150.0f, 0.0f)) || (enter && problem.empty());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", ImVec2(150.0f, 0.0f));
    if (exportNow) {
        WriteYaml(sState.slotName);
    }
    if (exportNow || cancel) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void DrawResult() {
    if (!sState.resultError.empty()) {
        ImGui::TextColored(kProblemColor, "%s", sState.resultError.c_str());
        return;
    }
    if (sState.resultPath.empty()) {
        return;
    }
    ImGui::SeparatorText("Exported");
    ImGui::TextColored(kDoneColor, "Saved to");
    ImGui::TextWrapped("%s", sState.resultPath.c_str());
    ImGui::TextDisabled("%d options differ from their defaults and were written.", sState.typedOptions);
    if (ImGui::Button("Open folder")) {
        OpenFolder(std::filesystem::path(sState.resultPath).parent_path());
    }
    if (!sState.notes.empty() && ImGui::TreeNode("Not exported")) {
        for (const std::string& note : sState.notes) {
            ImGui::BulletText("%s", note.c_str());
        }
        ImGui::TreePop();
    }
}

} // namespace

void DrawArchipelagoExportPanel() {
    if (!sState.nameLoaded) {
        sState.nameLoaded = true;
        std::snprintf(sState.slotName, sizeof(sState.slotName), "%s", CVarGetString(kSlotNameCVar, ""));
    }
    ImGui::TextWrapped(
        "Writes the settings on the pages of this tab, and the Generate page's, as a player file for the "
        "Ship2Ship apworld. Put the apworld in Archipelago's custom_worlds folder, then use the file "
        "to generate a multiworld, or open it in Archipelago's Options Creator.");
    ImGui::Spacing();
    ComboMenu_PushButton(ComboMenu_ThemeColor());
    if (ImGui::Button("Export current randomizer settings to Archipelago YAML", ImVec2(-1.0f, 0.0f))) {
        sState.openPopup = true;
    }
    ComboMenu_PopButton();
    DrawPopup();
    DrawResult();
}

} // namespace ComboRando
