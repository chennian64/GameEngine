#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace wce {

// One map inside a campaign chain. Paths are stored relative to the campaign file
// so the whole campaign folder can be moved or zipped together.
struct CampaignMapEntry {
    std::string path;          // e.g. "chapter01.wmap"
    std::string name;          // display name shown in the campaign picker
    bool carryHeroes = true;   // keep hero units (level / exp / abilities) on transition
    bool carryItems = true;    // keep hero inventory on transition
    std::string carryVariables; // comma-separated game-cache variable names carried across maps
};

// WE "Campaign Editor" equivalent: an ordered map chain plus carry-over rules.
struct CampaignDef {
    std::string id = "campaign_1";
    std::string name = "新战役";
    std::string description;
    std::vector<CampaignMapEntry> maps;
    int32_t startMapIndex = 0;
    bool allowMapJump = false;   // WE "Campaign - Allow map jump"
    bool carryHeroLevel = true;
    std::string loadingImage;    // optional campaign loading backdrop (virtual or disk path)
    std::string buttonLabel = "进入战役";
    // Campaign-level custom object data merged before map-specific objects (optional JSON snippets).
    std::vector<std::string> customObjectDataJson;
    // Optional map-to-chapter forced tech availability or campaign notes.
    bool packIntoWmap = true;
};

bool SaveCampaignJson(const CampaignDef& campaign, const std::filesystem::path& file, std::string* outError = nullptr);
bool LoadCampaignJson(CampaignDef& campaign, const std::filesystem::path& file, std::string* outError = nullptr);

} // namespace wce
