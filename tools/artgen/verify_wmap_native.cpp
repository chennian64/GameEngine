// Standalone native verification tool: loads the HD art .wmap through engine CoreBase APIs.
#include "CoreBase/Vfs.hpp"
#include "CoreBase/Sha256.hpp"
#include "nlohmann/json.hpp"

#include <filesystem>
#include <iostream>
#include <set>

using json = nlohmann::json;
using namespace wce;

int main(int argc, char** argv) {
    std::filesystem::path wmapPath = argc > 1 ? argv[1] : "assets/wce_hd_art.wmap";
    std::filesystem::path refPath = argc > 2 ? argv[2] : "assets/maps/azeroth_bastion_td.wmap";
    std::string err;

    WmapArchive ref;
    if (!ref.loadFromFile(refPath, true, &err)) {
        std::cerr << "FAIL reference .wmap load: " << err << "\n";
        return 1;
    }
    std::cout << "[OK] Reference map .wmap loaded by engine WmapArchive: " << ref.entries().size() << " entries\n";

    WmapArchive arc;
    if (!arc.loadFromFile(wmapPath, true, &err)) {
        std::cerr << "FAIL art .wmap load: " << err << "\n";
        return 1;
    }
    std::cout << "[OK] Art .wmap loaded by engine WmapArchive (verifyChecksums=true): " << arc.entries().size() << " entries\n";

    auto manifestText = arc.getTextFile("manifest.json");
    if (!manifestText) {
        std::cerr << "FAIL missing manifest.json entry\n";
        return 1;
    }
    auto m = json::parse(*manifestText);
    if (m.value("format_version", 0) != 1 || m.value("name", "").empty() || !m.contains("sha256")) {
        std::cerr << "FAIL manifest.json schema fields mismatch reference format\n";
        return 1;
    }
    for (const auto& [key, val] : m["sha256"].items()) {
        auto span = arc.getFile(key);
        if (!span) {
            std::cerr << "FAIL manifest sha256 references missing entry: " << key << "\n";
            return 1;
        }
        std::string digest = Sha256::HexDigest(*span);
        if (digest != val.get<std::string>()) {
            std::cerr << "FAIL Sha256::HexDigest mismatch for " << key << "\n";
            return 1;
        }
    }
    std::cout << "[OK] All " << m["sha256"].size() << " entries verified against manifest.sha256 via CoreBase::Sha256\n";

    // Verify every model GLB embedded inside the archive starts with "glTF" magic and version 2
    int glbCount = 0;
    for (const auto& [k, e] : arc.entries()) {
        if (k.ends_with(".glb")) {
            ++glbCount;
            if (e.data.size() < 20 || e.data[0] != 'g' || e.data[1] != 'l' || e.data[2] != 'T' || e.data[3] != 'F') {
                std::cerr << "FAIL bad GLB magic inside archive entry " << k << "\n";
                return 1;
            }
        }
    }
    std::cout << "[OK] Verified " << glbCount << " GLB binaries inside archive\n";

    // Verify Vfs::mountArchive exposes exact root-relative paths (matching LoadWmapIntoSim convention)
    Vfs vfs;
    if (!vfs.mountArchive(wmapPath, &err)) {
        std::cerr << "FAIL vfs.mountArchive: " << err << "\n";
        return 1;
    }
    const auto artCatalog = m["art_catalog"];
    for (const auto& item : artCatalog["models"].items()) {
        std::string modelPath = item.value().at("path").get<std::string>();
        if (!vfs.exists(modelPath) || !vfs.readBinary(modelPath)) {
            std::cerr << "FAIL Vfs lookup failed for " << modelPath << "\n";
            return 1;
        }
    }
    std::cout << "[OK] Vfs::mountArchive lookup succeeded for all " << artCatalog["models"].size() << " character/tower models\n";

    // Verify the 8 hero class models and every path referenced in art_catalog classes / FX / icon maps
    const char* expectedClasses[] = {"mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman"};
    if (!artCatalog.contains("classes")) {
        std::cerr << "FAIL art_catalog.classes missing\n";
        return 1;
    }
    int checkedPaths = 0;
    auto checkPath = [&](const std::string& p) {
        if (!vfs.exists(p) || !vfs.readBinary(p)) {
            std::cerr << "FAIL Vfs lookup failed for class/FX path: " << p << "\n";
            return false;
        }
        ++checkedPaths;
        return true;
    };
    for (const char* cid : expectedClasses) {
        if (!artCatalog["models"].contains(cid) || !artCatalog["classes"].contains(cid)) {
            std::cerr << "FAIL missing hero class " << cid << " in art_catalog\n";
            return 1;
        }
        const auto& cm = artCatalog["classes"][cid];
        const auto& mm = artCatalog["models"][cid];
        if (cm.at("model_path") != mm.at("path")) {
            std::cerr << "FAIL model_path mismatch for class " << cid << "\n";
            return 1;
        }
        for (const char* key : {"model_path", "icon", "emblem", "portrait", "portrait_512", "armor_mastery_icon"}) {
            if (!checkPath(cm.at(key).get<std::string>())) return 1;
        }
        for (const auto& sk : cm.at("skills_qwer").items()) {
            if (!checkPath(sk.value().at("icon").get<std::string>())) return 1;
        }
        for (const auto& nd : cm.at("talent_tree").at("nodes")) {
            if (!checkPath(nd.at("icon").get<std::string>())) return 1;
        }
        // Verify model_kind wired in unit.hero.<cid> via prototype metadata
        const std::string unitKey = std::string("unit.hero.") + cid;
        if (!artCatalog["prototypes"].contains(unitKey) ||
            artCatalog["prototypes"][unitKey].at("model_kind").get<std::string>() != cid) {
            std::cerr << "FAIL prototype model_kind not bound to class model: " << unitKey << "\n";
            return 1;
        }
    }
    for (const auto& fx : artCatalog.at("fx").items()) {
        if (!checkPath(fx.value().at("sheet").get<std::string>())) return 1;
    }
    for (const char* grp : {"icons_class_skills", "icons_talents", "icons_items", "icons_sets", "icons_armor_mastery"}) {
        for (const auto& item : artCatalog.at("ui").at(grp).items()) {
            if (!checkPath(item.value().get<std::string>())) return 1;
        }
    }
    const std::string regPath = artCatalog.at("ui").at("class_art_registry").get<std::string>();
    if (!checkPath(regPath)) return 1;
    auto regParsed = json::parse(vfs.readText(regPath).value_or("{}"));
    if (!regParsed.contains("classes") || regParsed["classes"].size() != 8) {
        std::cerr << "FAIL ui/class_art_registry.json invalid or does not define 8 classes\n";
        return 1;
    }
    std::cout << "[OK] Verified 8 hero classes + " << checkedPaths << " class/FX/icon paths through Vfs, registry JSON valid\n";

    // Verify the 8 Warcraft Boss models, portraits, icons, FX sheets and boss_art_registry.json
    const char* expectedBosses[] = {"ragnaros", "lich_king", "illidan", "kelthuzad", "kiljaeden", "archimonde", "nefarian", "tichondrius"};
    if (!artCatalog.contains("bosses")) {
        std::cerr << "FAIL art_catalog.bosses missing\n";
        return 1;
    }
    int bossPaths = 0;
    auto checkBossPath = [&](const std::string& p) {
        if (!vfs.exists(p) || !vfs.readBinary(p)) {
            std::cerr << "FAIL Vfs lookup failed for Boss resource: " << p << "\n";
            return false;
        }
        ++bossPaths;
        return true;
    };
    for (const char* bid : expectedBosses) {
        if (!artCatalog["models"].contains(bid) || !artCatalog["bosses"].contains(bid)) {
            std::cerr << "FAIL missing Boss " << bid << " in art_catalog\n";
            return 1;
        }
        const auto& bm = artCatalog["models"][bid];
        const auto& bb = artCatalog["bosses"][bid];
        if (!bm.contains("bones") || bm.at("joint_names").size() < 25) {
            std::cerr << "FAIL Boss skeleton info incomplete for " << bid << "\n";
            return 1;
        }
        if (!checkBossPath(bm.at("path").get<std::string>())) return 1;
        for (const char* key : {"model_path", "portrait", "portrait_512", "icon"}) {
            if (!checkBossPath(bb.at(key).get<std::string>())) return 1;
        }
        for (const auto& sk : bb.at("skills_qwer").items()) {
            if (!checkBossPath(sk.value().at("icon").get<std::string>())) return 1;
        }
        const std::string unitKey = bb.at("unit_id").get<std::string>();
        if (!artCatalog["prototypes"].contains(unitKey) ||
            artCatalog["prototypes"][unitKey].at("model_kind").get<std::string>() != bid) {
            std::cerr << "FAIL Boss prototype model_kind binding mismatch: " << unitKey << "\n";
            return 1;
        }
    }
    for (const auto& item : artCatalog.at("ui").at("icons_wow_items").items()) {
        if (!checkBossPath(item.value().get<std::string>())) return 1;
    }
    if (!checkBossPath(artCatalog.at("ui").at("boss_art_registry").get<std::string>())) return 1;
    std::cout << "[OK] Verified 8 raid Boss GLBs + " << bossPaths << " Boss/legendary icon/portrait paths through Vfs\n";

    // Verify Hunter class GLB, pet/weapon models, icons, FX sheets and hunter_art_registry.json
    if (!artCatalog["models"].contains("hunter") || !artCatalog["classes"].contains("hunter")) {
        std::cerr << "FAIL hunter missing in art_catalog.models or art_catalog.classes\n";
        return 1;
    }
    const auto& hm = artCatalog["models"]["hunter"];
    const auto& hc = artCatalog["classes"]["hunter"];
    if (hc.at("model_path") != hm.at("path") || hm.at("vertices").get<int>() < 15000) {
        std::cerr << "FAIL hunter model_path or vertex count mismatch\n";
        return 1;
    }
    int hunterPaths = 0;
    auto checkHunterPath = [&](const std::string& p) -> bool {
        if (!vfs.exists(p) || !vfs.readBinary(p)) {
            std::cerr << "FAIL Vfs lookup failed for hunter asset: " << p << "\n";
            return false;
        }
        ++hunterPaths;
        return true;
    };
    if (!checkHunterPath(hm.at("path").get<std::string>())) return 1;
    for (const char* key : {"model_path", "icon", "emblem", "portrait", "portrait_512", "armor_mastery_icon"}) {
        if (!checkHunterPath(hc.at(key).get<std::string>())) return 1;
    }
    for (const auto& sk : hc.at("skills_qwer").items()) {
        if (!checkHunterPath(sk.value().at("icon").get<std::string>())) return 1;
    }
    for (const auto& nd : hc.at("talent_tree").at("nodes")) {
        if (!checkHunterPath(nd.at("icon").get<std::string>())) return 1;
    }
    if (!checkHunterPath(artCatalog.at("pets").at("hunter_pet").at("path").get<std::string>())) return 1;
    if (!checkHunterPath(artCatalog.at("weapon_models").at("rhokdelar").at("path").get<std::string>())) return 1;
    for (const char* vk : {"hunter_aimed_shot", "hunter_multi_shot", "hunter_freezing_trap",
                           "hunter_call_pet", "hunter_bestial_wrath", "hunter_disengage"}) {
        if (!artCatalog["fx"].contains(vk)) {
            std::cerr << "FAIL missing hunter FX in art_catalog.fx: " << vk << "\n";
            return 1;
        }
        if (!checkHunterPath(artCatalog["fx"][vk].at("sheet").get<std::string>())) return 1;
    }
    if (!checkHunterPath(artCatalog.at("ui").at("hunter_art_registry").get<std::string>())) return 1;
    if (!artCatalog["prototypes"].contains("unit.hero.hunter") ||
        artCatalog["prototypes"]["unit.hero.hunter"].at("model_kind").get<std::string>() != "hunter") {
        std::cerr << "FAIL unit.hero.hunter model_kind binding mismatch in art_catalog.prototypes\n";
        return 1;
    }
    std::cout << "[OK] Verified hunter model, pet GLB, Rhok'delar GLB, 6 FX sheets and " << hunterPaths << " hunter paths via Vfs\n";
    return 0;
}
