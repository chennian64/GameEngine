#include "AssetPacker/Campaign.hpp"

#include <fstream>
#include <nlohmann/json.hpp>

namespace wce {

using json = nlohmann::json;

namespace {
json BuildCampaignJsonValue(const CampaignDef& campaign) {
    json j;
    j["id"] = campaign.id;
    j["name"] = campaign.name;
    j["description"] = campaign.description;
    j["start_map_index"] = campaign.startMapIndex;
    j["allow_map_jump"] = campaign.allowMapJump;
    j["carry_hero_level"] = campaign.carryHeroLevel;
    j["loading_image"] = campaign.loadingImage;
    j["button_label"] = campaign.buttonLabel;
    j["custom_object_data"] = campaign.customObjectDataJson;
    j["pack_into_wmap"] = campaign.packIntoWmap;
    json maps = json::array();
    for (const auto& m : campaign.maps) {
        maps.push_back({
            {"path", m.path},
            {"name", m.name},
            {"carry_heroes", m.carryHeroes},
            {"carry_items", m.carryItems},
            {"carry_variables", m.carryVariables}
        });
    }
    j["maps"] = std::move(maps);
    return j;
}
} // namespace

std::string BuildCampaignJsonText(const CampaignDef& campaign) {
    return BuildCampaignJsonValue(campaign).dump(2);
}

bool SaveCampaignJson(const CampaignDef& campaign, const std::filesystem::path& file, std::string* outError) {
    const json j = BuildCampaignJsonValue(campaign);
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (outError) *outError = "cannot open campaign file for writing: " + file.string();
        return false;
    }
    out << j.dump(2);
    if (!out.good()) {
        if (outError) *outError = "failed while writing campaign file: " + file.string();
        return false;
    }
    return true;
}

bool LoadCampaignJson(CampaignDef& campaign, const std::filesystem::path& file, std::string* outError) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        if (outError) *outError = "cannot open campaign file: " + file.string();
        return false;
    }
    json j;
    // Every j.value() below can throw on a type mismatch, so the whole parse stays inside the try.
    try {
        in >> j;
        if (!j.is_object()) {
            if (outError) *outError = "campaign json root must be an object";
            return false;
        }

        CampaignDef def;
        def.id = j.value("id", "campaign_1");
        def.name = j.value("name", "新战役");
        def.description = j.value("description", "");
        def.startMapIndex = j.value("start_map_index", 0);
        def.allowMapJump = j.value("allow_map_jump", false);
        def.carryHeroLevel = j.value("carry_hero_level", true);
        def.loadingImage = j.value("loading_image", "");
        def.buttonLabel = j.value("button_label", "进入战役");
        def.packIntoWmap = j.value("pack_into_wmap", true);
        if (j.contains("custom_object_data") && j["custom_object_data"].is_array()) {
            for (const auto& sj : j["custom_object_data"]) {
                if (sj.is_string()) def.customObjectDataJson.push_back(sj.get<std::string>());
            }
        }
        if (j.contains("maps") && j["maps"].is_array()) {
            for (const auto& mj : j["maps"]) {
                if (!mj.is_object()) continue;
                CampaignMapEntry m;
                m.path = mj.value("path", "");
                m.name = mj.value("name", m.path);
                m.carryHeroes = mj.value("carry_heroes", true);
                m.carryItems = mj.value("carry_items", true);
                m.carryVariables = mj.value("carry_variables", "");
                if (!m.path.empty()) def.maps.push_back(std::move(m));
            }
        }
        if (def.startMapIndex < 0 || def.startMapIndex >= static_cast<int32_t>(def.maps.size())) {
            def.startMapIndex = 0;
        }
        campaign = std::move(def);
        return true;
    } catch (const std::exception& e) {
        if (outError) *outError = std::string("invalid campaign json: ") + e.what();
        return false;
    }
}

} // namespace wce