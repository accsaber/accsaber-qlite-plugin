#include "qlite/hit_score_visualizer.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "beatsaber-hook/shared/rapidjson/include/rapidjson/document.h"
#include "scotland2/shared/loader.hpp"

namespace AccSaberQLite::HitScoreVisualizer {

namespace {

constexpr char const* SETTINGS_FILE = "/sdcard/ModData/com.beatgames.beatsaber/Configs/HitScoreVisualizer.json";
constexpr std::string_view CONFIG_FOLDER = "/sdcard/ModData/com.beatgames.beatsaber/Mods/HitScoreVisualizer/";
constexpr std::size_t MAX_BYTES = 256 * 1024;

std::string ReadFile(std::string const& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

bool IsInstalled() {
    return std::ranges::any_of(modloader::get_loaded(),
            [](modloader::ModData const& mod) { return mod.info.id == "HitScoreVisualizer"; });
}

}

std::string ReadSelectedConfig() {
    rapidjson::Document settings;
    settings.Parse(ReadFile(SETTINGS_FILE).c_str());
    if (!settings.IsObject() || !IsInstalled()) return {};

    auto enabled = settings.FindMember("isEnabled");
    if (enabled != settings.MemberEnd() && enabled->value.IsFalse()) return {};

    auto selected = settings.FindMember("selectedConfig");
    if (selected == settings.MemberEnd() || !selected->value.IsString()) return {};

    std::string path = std::filesystem::path(selected->value.GetString()).lexically_normal();
    if (!path.starts_with(CONFIG_FOLDER)) return {};

    std::string config = ReadFile(path);
    return config.size() > MAX_BYTES ? std::string() : config;
}

}
