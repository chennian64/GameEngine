#include "WorldEditor/EditorState.hpp"
#include "WowUi/WowBuffBar.hpp"
#include "ObjectDB/Reputation.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce::editor {
namespace {

// ---------------------------------------------------------------------------
// Common Helpers (Field Resolution, Undo/Redo Commits, StringTable Editing)
// ---------------------------------------------------------------------------

int VisInputTextCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* str = static_cast<std::string*>(data->UserData);
        str->resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = str->data();
    }
    return 0;
}

bool VisInputStdString(const char* label, std::string& value, ImGuiInputTextFlags flags = 0) {
    flags |= ImGuiInputTextFlags_CallbackResize;
    if (value.capacity() < 64) value.reserve(64);
    return ImGui::InputText(label, value.data(), value.capacity() + 1, flags, VisInputTextCallback, &value);
}

std::string ResolveStr(const ObjectDatabase& db, const std::string& id, const std::string& key, const std::string& fb = "") {
    auto v = db.resolveField(id, key);
    if (const auto* s = std::get_if<std::string>(&v)) return *s;
    return fb;
}

double ResolveFloat(const ObjectDatabase& db, const std::string& id, const std::string& key, double fb = 0.0) {
    auto v = db.resolveField(id, key);
    if (const auto* d = std::get_if<double>(&v)) return *d;
    if (const auto* i = std::get_if<int64_t>(&v)) return static_cast<double>(*i);
    return fb;
}

int64_t ResolveInt(const ObjectDatabase& db, const std::string& id, const std::string& key, int64_t fb = 0) {
    auto v = db.resolveField(id, key);
    if (const auto* i = std::get_if<int64_t>(&v)) return *i;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<int64_t>(std::llround(*d));
    return fb;
}

bool ResolveBool(const ObjectDatabase& db, const std::string& id, const std::string& key, bool fb = false) {
    auto v = db.resolveField(id, key);
    if (const auto* b = std::get_if<bool>(&v)) return *b;
    return fb;
}

std::string ResolveDisplayName(const ObjectDatabase& db, const std::string& id) {
    const std::string nk = ResolveStr(db, id, "name_key", id);
    std::string disp = db.stringTable().lookup(nk);
    return disp.empty() ? id : disp;
}

std::string ResolveDescText(const ObjectDatabase& db, const std::string& id) {
    const std::string dk = ResolveStr(db, id, "desc_key", "");
    if (dk.empty()) return "";
    std::string disp = db.stringTable().lookup(dk);
    return (disp.empty() || disp == dk) ? "" : disp;
}

std::string ResolveTipText(const ObjectDatabase& db, const std::string& id) {
    const std::string tk = ResolveStr(db, id, "tip_key", "");
    if (tk.empty()) return "";
    std::string disp = db.stringTable().lookup(tk);
    return (disp.empty() || disp == tk) ? "" : disp;
}

std::string MakeUniqueVisualId(const ObjectDatabase& db, const std::string& prefix) {
    for (int n = 1; n < 10000; ++n) {
        std::string cand = prefix + "_" + std::to_string(n);
        if (!db.find(cand)) return cand;
    }
    return prefix + "_custom";
}

void CommitField(EditorState& st, const std::string& oid, const std::string& key, const FieldValue& newVal, const std::string& desc = "") {
    const FieldValue oldVal = st.project.objectDb.resolveField(oid, key);
    const bool hadOverride = st.project.objectDb.isFieldOverridden(oid, key);
    const std::string label = desc.empty() ? ("修改 " + key) : desc;
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        label,
        [&st, oid, key, newVal]() {
            st.project.objectDb.setField(oid, key, newVal);
            st.projectDirty = true;
        },
        [&st, oid, key, oldVal, hadOverride]() {
            if (hadOverride) st.project.objectDb.setField(oid, key, oldVal);
            else st.project.objectDb.resetFieldToDefault(oid, key);
            st.projectDirty = true;
        }
    ));
}

void CommitDisplayName(EditorState& st, const std::string& oid, const std::string& newName) {
    const std::string locale = st.project.objectDb.stringTable().activeLocale();
    const std::string oldKey = ResolveStr(st.project.objectDb, oid, "name_key", "");
    const bool hadKeyOverride = st.project.objectDb.isFieldOverridden(oid, "name_key");
    const std::string oldText = st.project.objectDb.stringTable().lookup(oldKey, locale);
    // Give custom object its own string key if it was still sharing a base prototype key
    std::string targetKey = oldKey;
    if (!hadKeyOverride || targetKey.empty() || !targetKey.starts_with("str.custom.")) {
        targetKey = "str.custom." + oid;
    }
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        "重命名显示名称 " + newName,
        [&st, oid, locale, targetKey, newName]() {
            st.project.objectDb.setField(oid, "name_key", targetKey);
            st.project.objectDb.stringTable().set(locale, targetKey, newName);
            st.projectDirty = true;
        },
        [&st, oid, locale, oldKey, hadKeyOverride, oldText, targetKey]() {
            if (hadKeyOverride) st.project.objectDb.setField(oid, "name_key", oldKey);
            else st.project.objectDb.resetFieldToDefault(oid, "name_key");
            if (!oldKey.empty()) st.project.objectDb.stringTable().set(locale, oldKey, oldText);
            if (targetKey != oldKey) st.project.objectDb.stringTable().set(locale, targetKey, oldText);
            st.projectDirty = true;
        }
    ));
}

void CommitDescText(EditorState& st, const std::string& oid, const std::string& newDesc) {
    const std::string locale = st.project.objectDb.stringTable().activeLocale();
    const std::string oldKey = ResolveStr(st.project.objectDb, oid, "desc_key", "");
    const bool hadKeyOverride = st.project.objectDb.isFieldOverridden(oid, "desc_key");
    const std::string oldText = oldKey.empty() ? "" : st.project.objectDb.stringTable().lookup(oldKey, locale);
    std::string targetKey = oldKey;
    if (!hadKeyOverride || targetKey.empty() || !targetKey.starts_with("str.custom.")) {
        targetKey = "str.custom." + oid + ".desc";
    }
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        "修改描述文本 " + oid,
        [&st, oid, locale, targetKey, newDesc]() {
            st.project.objectDb.setField(oid, "desc_key", targetKey);
            st.project.objectDb.stringTable().set(locale, targetKey, newDesc);
            st.projectDirty = true;
        },
        [&st, oid, locale, oldKey, hadKeyOverride, oldText, targetKey]() {
            if (hadKeyOverride) st.project.objectDb.setField(oid, "desc_key", oldKey);
            else st.project.objectDb.resetFieldToDefault(oid, "desc_key");
            if (!oldKey.empty()) st.project.objectDb.stringTable().set(locale, oldKey, oldText);
            if (targetKey != oldKey) st.project.objectDb.stringTable().set(locale, targetKey, oldText);
            st.projectDirty = true;
        }
    ));
}

void CommitTipText(EditorState& st, const std::string& oid, const std::string& newTip) {
    const std::string locale = st.project.objectDb.stringTable().activeLocale();
    const std::string oldKey = ResolveStr(st.project.objectDb, oid, "tip_key", "");
    const bool hadKeyOverride = st.project.objectDb.isFieldOverridden(oid, "tip_key");
    const std::string oldText = oldKey.empty() ? "" : st.project.objectDb.stringTable().lookup(oldKey, locale);
    std::string targetKey = oldKey;
    if (!hadKeyOverride || targetKey.empty() || !targetKey.starts_with("str.custom.")) {
        targetKey = "str.custom." + oid + ".tip";
    }
    st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
        "修改状态提示 " + oid,
        [&st, oid, locale, targetKey, newTip]() {
            st.project.objectDb.setField(oid, "tip_key", targetKey);
            st.project.objectDb.stringTable().set(locale, targetKey, newTip);
            st.projectDirty = true;
        },
        [&st, oid, locale, oldKey, hadKeyOverride, oldText, targetKey]() {
            if (hadKeyOverride) st.project.objectDb.setField(oid, "tip_key", oldKey);
            else st.project.objectDb.resetFieldToDefault(oid, "tip_key");
            if (!oldKey.empty()) st.project.objectDb.stringTable().set(locale, oldKey, oldText);
            if (targetKey != oldKey) st.project.objectDb.stringTable().set(locale, targetKey, oldText);
            st.projectDirty = true;
        }
    ));
}

void TrackObjectFieldEdit(EditorState& st, const std::string& oid, const std::string& key,
                          const FieldValue& frameBefore, bool frameHadOverride, const std::string& desc) {
    struct PendingFieldEdit {
        std::string oid;
        std::string key;
        FieldValue val;
        bool hadOverride = false;
        std::string desc;
    };
    static ImGuiID activeItem = 0;
    static PendingFieldEdit pending;
    const ImGuiID iid = ImGui::GetItemID();
    auto commitPending = [&](const FieldValue& afterVal) {
        if (afterVal == pending.val && pending.hadOverride) return;
        std::string o = pending.oid;
        std::string k = pending.key;
        FieldValue oldV = pending.val;
        bool hadOv = pending.hadOverride;
        std::string lbl = pending.desc;
        st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
            std::move(lbl),
            [&st, o, k, afterVal]() {
                st.project.objectDb.setField(o, k, afterVal);
                st.projectDirty = true;
            },
            [&st, o, k, oldV, hadOv]() {
                if (hadOv) st.project.objectDb.setField(o, k, oldV);
                else st.project.objectDb.resetFieldToDefault(o, k);
                st.projectDirty = true;
            }
        ));
    };
    if (ImGui::IsItemActivated()) {
        if (activeItem != 0 && activeItem != iid) {
            commitPending(st.project.objectDb.resolveField(pending.oid, pending.key));
        }
        activeItem = iid;
        pending = {oid, key, frameBefore, frameHadOverride, desc};
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && activeItem == iid) {
        commitPending(st.project.objectDb.resolveField(oid, key));
        activeItem = 0;
    }
}

std::string DeriveCustomObject(EditorState& st, const std::string& baseId, const std::string& prefix,
                               const std::string& customDisplayName = "") {
    const std::string newId = MakeUniqueVisualId(st.project.objectDb, prefix);
    std::string err;
    if (!st.project.objectDb.createDerived(newId, baseId, &err)) {
        st.visStatusMsg = "派生失败: " + err;
        return "";
    }
    const std::string locale = st.project.objectDb.stringTable().activeLocale();
    const std::string strKey = "str.custom." + newId;
    const std::string disp = customDisplayName.empty() ? (ResolveDisplayName(st.project.objectDb, baseId) + " (自定义)") : customDisplayName;
    st.project.objectDb.setField(newId, "name_key", strKey);
    st.project.objectDb.stringTable().set(locale, strKey, disp);
    st.cmdStack.pushExecuted(std::make_unique<LambdaEditorCommand>(
        "派生自定义对象 " + newId,
        [&st, newId, baseId, locale, strKey, disp]() {
            st.project.objectDb.createDerived(newId, baseId);
            st.project.objectDb.setField(newId, "name_key", strKey);
            st.project.objectDb.stringTable().set(locale, strKey, disp);
            st.projectDirty = true;
        },
        [&st, newId]() {
            st.project.objectDb.deleteObject(newId, true);
            st.projectDirty = true;
        }
    ));
    st.projectDirty = true;
    st.visStatusMsg = "已派生自定义对象: " + newId;
    return newId;
}

void JumpToObjectDb(EditorState& st, const std::string& kind, const std::string& objId) {
    st.objFilterKind = kind;
    st.selectedObjId = objId;
    std::strncpy(st.objRenameBuf, objId.c_str(), sizeof(st.objRenameBuf) - 1);
    ImGui::SetWindowFocus(kWinObjectDB);
}

std::string FormatHexColorRgb(const float rgb[3]) {
    int r = std::clamp(static_cast<int>(std::round(rgb[0] * 255.0f)), 0, 255);
    int g = std::clamp(static_cast<int>(std::round(rgb[1] * 255.0f)), 0, 255);
    int b = std::clamp(static_cast<int>(std::round(rgb[2] * 255.0f)), 0, 255);
    return std::format("#{:02x}{:02x}{:02x}", r, g, b);
}

// ---------------------------------------------------------------------------
// Palette & Lookup Tables
// ---------------------------------------------------------------------------

struct ClassInfo { const char* key; const char* zh; ImVec4 col; };
constexpr ClassInfo kClassList[] = {
    {"",        "通用/全职业", ImVec4(0.92f, 0.80f, 0.44f, 1.0f)},
    {"mage",    "法师",        ImVec4(0.41f, 0.80f, 0.94f, 1.0f)},
    {"priest",  "牧师",        ImVec4(0.96f, 0.96f, 1.00f, 1.0f)},
    {"warrior", "战士",        ImVec4(0.78f, 0.61f, 0.43f, 1.0f)},
    {"rogue",   "盗贼",        ImVec4(1.00f, 0.96f, 0.41f, 1.0f)},
    {"warlock", "术士",        ImVec4(0.62f, 0.52f, 0.86f, 1.0f)},
    {"paladin", "圣骑士",      ImVec4(0.96f, 0.55f, 0.73f, 1.0f)},
    {"druid",   "德鲁伊",      ImVec4(1.00f, 0.49f, 0.04f, 1.0f)},
    {"shaman",  "萨满",        ImVec4(0.14f, 0.58f, 0.98f, 1.0f)},
    {"hunter",  "猎人",        ImVec4(0.67f, 0.83f, 0.45f, 1.0f)},
};
constexpr int kClassCount = 10;

const ClassInfo& FindClassInfo(std::string_view key) {
    for (const auto& c : kClassList) {
        if (key == c.key) return c;
    }
    return kClassList[0];
}

struct RarityInfo { const char* key; const char* zh; ImVec4 col; ImU32 col32; };
constexpr RarityInfo kRarityList[] = {
    {"common",    "普通", ImVec4(0.92f, 0.92f, 0.92f, 1.0f), IM_COL32(215, 215, 215, 255)},
    {"uncommon",  "优秀", ImVec4(0.18f, 0.92f, 0.24f, 1.0f), IM_COL32(46,  235, 62,  255)},
    {"rare",      "稀有", ImVec4(0.24f, 0.58f, 1.00f, 1.0f), IM_COL32(62,  148, 255, 255)},
    {"epic",      "史诗", ImVec4(0.72f, 0.34f, 0.98f, 1.0f), IM_COL32(184, 86,  250, 255)},
    {"legendary", "传奇", ImVec4(1.00f, 0.56f, 0.12f, 1.0f), IM_COL32(255, 144, 30,  255)},
    {"mythic",    "神话", ImVec4(1.00f, 0.28f, 0.32f, 1.0f), IM_COL32(255, 72,  82,  255)},
};
constexpr int kRarityCount = 6;

const RarityInfo& FindRarityInfo(std::string_view key) {
    for (const auto& r : kRarityList) {
        if (key == r.key) return r;
    }
    return kRarityList[0];
}

struct SlotInfo { const char* key; const char* zh; };
constexpr SlotInfo kSlotList[] = {
    {"none",      "无部位"},
    {"main_hand", "主手武器"},
    {"off_hand",  "副手/盾牌"},
    {"head",      "头部"},
    {"neck",      "项链"},
    {"shoulder",  "肩部"},
    {"chest",     "胸甲"},
    {"hands",     "手部"},
    {"legs",      "腿部"},
    {"feet",      "脚部"},
    {"ring",      "指环1"},
    {"ring2",     "指环2"},
    {"accessory", "饰品"},
};
constexpr int kSlotCount = 13;

const char* SlotLabelZh(std::string_view key) {
    if (key == "ring1") return "指环1";
    for (const auto& s : kSlotList) {
        if (key == s.key) return s.zh;
    }
    return "无部位";
}

constexpr SlotInfo kArmorList[] = {
    {"none",    "无材质"},
    {"cloth",   "布甲"},
    {"leather", "皮甲"},
    {"mail",    "锁甲"},
    {"plate",   "板甲"},
};

const char* ArmorLabelZh(std::string_view key) {
    for (const auto& a : kArmorList) {
        if (key == a.key) return a.zh;
    }
    return "无材质";
}

constexpr SlotInfo kHandedList[] = {
    {"none",            "无"},
    {"one_hand",        "单手"},
    {"two_hand",        "双手"},
    {"off_hand_shield", "副手盾牌"},
};

const char* HandedLabelZh(std::string_view key) {
    for (const auto& h : kHandedList) {
        if (key == h.key) return h.zh;
    }
    return "无";
}

constexpr SlotInfo kWeaponTypeList[] = {
    {"",         "自动推断"},
    {"sword_1h", "单手剑"},
    {"sword_2h", "双手剑"},
    {"axe_1h",   "单手斧"},
    {"axe_2h",   "双手斧"},
    {"mace_1h",  "单手锤"},
    {"mace_2h",  "双手锤"},
    {"dagger",   "匕首"},
    {"staff",    "法杖"},
    {"polearm",  "长柄武器"},
    {"fist",     "拳套"},
    {"bow",      "弓"},
    {"crossbow", "弩"},
    {"gun",      "火枪"},
    {"wand",     "魔杖"},
};

const char* WeaponTypeLabelZh(std::string_view key, bool forSkillBonus = false) {
    if (key.empty()) return forSkillBonus ? "全武器通用" : "自动推断";
    for (const auto& w : kWeaponTypeList) {
        if (key == w.key) return w.zh;
    }
    return forSkillBonus ? "全武器通用" : "自动推断";
}

// ---------------------------------------------------------------------------
// Reputation Standing, Rune/Glyph Styles, Model & Visual Icon Pickers
// ---------------------------------------------------------------------------

ImVec4 StandingColor(ob::ReputationStanding s) {
    switch (s) {
        case ob::ReputationStanding::Hated:      return ImVec4(0.86f, 0.22f, 0.18f, 1.0f);
        case ob::ReputationStanding::Hostile:    return ImVec4(0.92f, 0.36f, 0.20f, 1.0f);
        case ob::ReputationStanding::Unfriendly: return ImVec4(0.86f, 0.60f, 0.26f, 1.0f);
        case ob::ReputationStanding::Neutral:    return ImVec4(0.88f, 0.88f, 0.88f, 1.0f);
        case ob::ReputationStanding::Friendly:   return ImVec4(0.42f, 0.86f, 0.38f, 1.0f);
        case ob::ReputationStanding::Honored:    return ImVec4(0.32f, 0.78f, 0.52f, 1.0f);
        case ob::ReputationStanding::Revered:    return ImVec4(0.36f, 0.66f, 0.98f, 1.0f);
        case ob::ReputationStanding::Exalted:    return ImVec4(0.78f, 0.52f, 1.00f, 1.0f);
        default:                                 return ImVec4(0.75f, 0.75f, 0.75f, 1.0f);
    }
}

struct RuneTypeStyle { const char* key; const char* zh; ImVec4 col; ImU32 col32; };
constexpr RuneTypeStyle kRuneTypeStyles[] = {
    {"offense",   "攻击", ImVec4(0.96f, 0.34f, 0.28f, 1.0f), IM_COL32(245, 86,  72,  255)},
    {"defense",   "防御", ImVec4(0.32f, 0.66f, 0.98f, 1.0f), IM_COL32(82,  168, 250, 255)},
    {"utility",   "辅助", ImVec4(0.32f, 0.88f, 0.52f, 1.0f), IM_COL32(82,  224, 132, 255)},
    {"prismatic", "棱彩", ImVec4(0.86f, 0.58f, 1.00f, 1.0f), IM_COL32(220, 148, 255, 255)},
};
constexpr int kRuneTypeCount = 4;

const RuneTypeStyle& FindRuneTypeStyle(std::string_view key) {
    for (const auto& rt : kRuneTypeStyles) {
        if (key == rt.key) return rt;
    }
    return kRuneTypeStyles[0];
}

struct IconEntry {
    std::string virtualPath;
    std::string label;
    std::string subFolder;
    int categoryIdx = 6; // 1=技能 2=物品 3=职业/徽章 4=套装/天赋 5=状态/首领 6=其他
};

const std::vector<IconEntry>& GetCachedHdIconCatalog(const EditorState& st) {
    static std::size_t cachedArchiveCount = 0;
    static std::size_t cachedImportedCount = 0;
    static std::vector<IconEntry> catalog;

    const auto& entries = st.renderer.hdArtPack().archive().entries();
    const std::size_t arcCount = entries.size();
    const std::size_t impCount = st.project.importedAssets.size();
    if (arcCount == cachedArchiveCount && impCount == cachedImportedCount && !catalog.empty()) {
        return catalog;
    }
    cachedArchiveCount = arcCount;
    cachedImportedCount = impCount;
    catalog.clear();

    auto classifySub = [](std::string_view sub) -> int {
        if (sub == "abilities" || sub == "class_skills" || sub == "hunter_skills") return 1;
        if (sub == "class_items" || sub == "hunter_items" || sub == "items") return 2;
        if (sub == "classes" || sub == "armor_mastery") return 3;
        if (sub == "sets" || sub == "talents") return 4;
        if (sub == "buffs" || sub == "bosses") return 5;
        return 6;
    };

    for (const auto& [vp, _] : entries) {
        if (!vp.starts_with("ui/icons/") || !vp.ends_with(".png")) continue;
        // Skip *_256.png duplicates when the base .png exists in the archive
        if (vp.size() > 8 && vp.ends_with("_256.png")) {
            std::string base = vp.substr(0, vp.size() - 8) + ".png";
            if (entries.contains(base)) continue;
        }
        IconEntry ie;
        ie.virtualPath = vp;
        std::string_view rest = std::string_view(vp).substr(9); // strip "ui/icons/"
        auto slash = rest.find('/');
        if (slash != std::string_view::npos) {
            ie.subFolder = std::string(rest.substr(0, slash));
        }
        auto lastSlash = vp.rfind('/');
        std::string fname = (lastSlash != std::string::npos) ? vp.substr(lastSlash + 1) : vp;
        if (fname.ends_with(".png")) fname.resize(fname.size() - 4);
        ie.label = fname;
        ie.categoryIdx = classifySub(ie.subFolder);
        catalog.push_back(std::move(ie));
    }

    for (const auto& ia : st.project.importedAssets) {
        if (!ia.virtualPath.ends_with(".png")) continue;
        IconEntry ie;
        ie.virtualPath = ia.virtualPath;
        ie.subFolder = "imported";
        auto lastSlash = ia.virtualPath.rfind('/');
        std::string fname = (lastSlash != std::string::npos) ? ia.virtualPath.substr(lastSlash + 1) : ia.virtualPath;
        if (fname.ends_with(".png")) fname.resize(fname.size() - 4);
        ie.label = fname;
        ie.categoryIdx = 6;
        catalog.push_back(std::move(ie));
    }

    std::sort(catalog.begin(), catalog.end(), [](const IconEntry& a, const IconEntry& b) {
        if (a.categoryIdx != b.categoryIdx) return a.categoryIdx < b.categoryIdx;
        if (a.subFolder != b.subFolder) return a.subFolder < b.subFolder;
        return a.label < b.label;
    });
    return catalog;
}

} // namespace

void DrawIconVisualPicker(EditorState& st, const std::string& oid, const char* widgetId = "icon", const char* fieldKey = "icon") {
    auto& db = st.project.objectDb;
    std::string curIcon = ResolveStr(db, oid, fieldKey, "");
    uint64_t curTex = curIcon.empty() ? 0 : st.renderer.getHdUiTexture(curIcon);

    ImGui::PushID(widgetId);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (curTex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(curTex)),
                            p0, ImVec2(p0.x + 28.0f, p0.y + 28.0f),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        dl->AddRect(p0, ImVec2(p0.x + 28.0f, p0.y + 28.0f), IM_COL32(195, 165, 95, 220), 4.0f, 0, 1.4f);
    } else {
        dl->AddRectFilled(p0, ImVec2(p0.x + 28.0f, p0.y + 28.0f), IM_COL32(28, 32, 42, 230), 4.0f);
        dl->AddRect(p0, ImVec2(p0.x + 28.0f, p0.y + 28.0f), IM_COL32(105, 112, 128, 180), 4.0f, 0, 1.0f);
        dl->AddText(ImVec2(p0.x + 8.0f, p0.y + 6.0f), IM_COL32(140, 150, 165, 200), "?");
    }
    ImGui::Dummy(ImVec2(28.0f, 28.0f));
    if (ImGui::IsItemHovered() && curTex) {
        ImGui::BeginTooltip();
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(curTex)), ImVec2(64, 64));
        ImGui::TextDisabled("%s", curIcon.c_str());
        ImGui::EndTooltip();
    }

    ImGui::SameLine(0.0f, 6.0f);
    std::string previewLbl = curIcon.empty() ? "<无自定义图标 · 点击选择>" : curIcon;
    if (!curIcon.empty()) {
        if (auto sl = curIcon.rfind('/'); sl != std::string::npos) {
            previewLbl = curIcon.substr(sl + 1) + "  (" + curIcon.substr(0, sl) + ")";
        }
    }
    float comboW = std::max(120.0f, ImGui::GetContentRegionAvail().x - (curIcon.empty() ? 0.0f : 32.0f));
    ImGui::SetNextItemWidth(comboW);
    ImGui::SetNextWindowSizeConstraints(ImVec2(390.0f, 340.0f), ImVec2(520.0f, 480.0f));
    if (ImGui::BeginCombo("##IconCombo", previewLbl.c_str())) {
        static const char* kIconCats[] = {"全部分类", "技能图标", "物品/装备", "职业/徽章", "套装/天赋", "状态/首领", "指令/其他"};
        ImGui::SetNextItemWidth(112.0f);
        ImGui::Combo("##IconCat", &st.visIconPickerCatIdx, kIconCats, 7);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 56.0f);
        ImGui::InputTextWithHint("##IconSearch", "搜索图标文件名/目录...", st.visIconPickerSearchBuf, sizeof(st.visIconPickerSearchBuf));
        ImGui::SameLine();
        if (ImGui::SmallButton("清空")) {
            CommitField(st, oid, fieldKey, std::string(""), "清空图标");
            ImGui::CloseCurrentPopup();
        }

        const auto& catalog = GetCachedHdIconCatalog(st);
        std::vector<const IconEntry*> matches;
        matches.reserve(catalog.size());
        for (const auto& ie : catalog) {
            if (st.visIconPickerCatIdx > 0 && ie.categoryIdx != st.visIconPickerCatIdx) continue;
            if (st.visIconPickerSearchBuf[0] != '\0' &&
                !ContainsCaseInsensitive(ie.label, st.visIconPickerSearchBuf) &&
                !ContainsCaseInsensitive(ie.virtualPath, st.visIconPickerSearchBuf)) continue;
            matches.push_back(&ie);
        }
        ImGui::TextDisabled("匹配 %zu / %zu 个高清图标（悬停可放大预览）", matches.size(), catalog.size());
        ImGui::Separator();

        if (ImGui::BeginChild("##IconGridScroll", ImVec2(0.0f, 250.0f), false)) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(matches.size()), 32.0f);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const IconEntry* ie = matches[static_cast<std::size_t>(i)];
                    const bool sel = (curIcon == ie->virtualPath);
                    ImGui::PushID(i);
                    ImVec2 rp = ImGui::GetCursorScreenPos();
                    float rw = ImGui::GetContentRegionAvail().x;
                    if (ImGui::Selectable("##icrow", sel, 0, ImVec2(rw, 28.0f))) {
                        CommitField(st, oid, fieldKey, ie->virtualPath, "选择图标 " + ie->label);
                        ImGui::CloseCurrentPopup();
                    }
                    uint64_t rowTex = st.renderer.getHdUiTexture(ie->virtualPath);
                    ImDrawList* rdl = ImGui::GetWindowDrawList();
                    if (rowTex) {
                        rdl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(rowTex)),
                                             ImVec2(rp.x + 2, rp.y + 1), ImVec2(rp.x + 28, rp.y + 27),
                                             ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 3.0f);
                    }
                    rdl->AddRect(ImVec2(rp.x + 2, rp.y + 1), ImVec2(rp.x + 28, rp.y + 27),
                                 sel ? IM_COL32(255, 215, 90, 255) : IM_COL32(110, 120, 140, 180), 3.0f);
                    rdl->AddText(ImVec2(rp.x + 34, rp.y + 2), IM_COL32(236, 240, 248, 255), ie->label.c_str());
                    rdl->AddText(ImVec2(rp.x + 34, rp.y + 15), IM_COL32(145, 155, 172, 210), ie->subFolder.c_str());
                    if (ImGui::IsItemHovered()) {
                        ImGui::BeginTooltip();
                        if (rowTex) ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(rowTex)), ImVec2(64, 64));
                        ImGui::Text("%s", ie->label.c_str());
                        ImGui::TextDisabled("%s", ie->virtualPath.c_str());
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        ImGui::EndCombo();
    }
    if (!curIcon.empty()) {
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::SmallButton("×##clrIcon")) {
            CommitField(st, oid, fieldKey, std::string(""), "清除图标");
        }
        HelpTooltip("清除自定义图标");
    }

    // Manual override path (for imported textures or custom virtual paths)
    std::string manualIcon = curIcon;
    ImGui::SetNextItemWidth(-1);
    if (VisInputStdString("##ManualIconPath", manualIcon, ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (manualIcon != curIcon) CommitField(st, oid, fieldKey, manualIcon, "手动设置图标路径");
    }
    HelpTooltip("图标虚拟路径（回车生效，也可从上方可视化下拉框直接选择）");
    ImGui::PopID();
}

namespace {

constexpr float kVisPreviewPi = 3.14159265358979323846f;

// Draw an offscreen preview texture FBO into ImGui::Image with OpenGL/RT vertical-flip handling.
// Must be called AFTER the matching render*Preview call for the current frame.
bool DrawPreviewTextureImage(SceneRenderer& renderer, uint64_t tex, float w, float h) {
    if (!tex) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(20, 22, 28, 255), 4.0f);
        dl->AddRect(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(110, 120, 140, 200), 4.0f, 0, 1.2f);
        dl->AddText(ImVec2(p0.x + 10.0f, p0.y + h * 0.5f - 8.0f), IM_COL32(170, 180, 195, 220), "3D 预览帧缓冲未就绪");
        ImGui::Dummy(ImVec2(w, h));
        return false;
    }
    const bool flipV = renderer.uiRtFlipV();
    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(w, h),
                 ImVec2(0.0f, flipV ? 1.0f : 0.0f), ImVec2(1.0f, flipV ? 0.0f : 1.0f));
    return true;
}

bool DrawModelPreviewImage(SceneRenderer& renderer, float w, float h) {
    return DrawPreviewTextureImage(renderer, renderer.modelPreviewTextureId(), w, h);
}

void DrawModelVisualCombo(EditorState& st, const std::string& oid, const char* fieldKey, const char* label) {
    auto& db = st.project.objectDb;
    std::string curModel = ResolveStr(db, oid, fieldKey, "");
    std::vector<std::string> models;
    for (const auto& [k, _] : st.renderer.hdArtPack().models()) models.push_back(k);
    for (const auto& [k, _] : st.assets.meshes()) models.push_back(k);
    std::sort(models.begin(), models.end());
    models.erase(std::unique(models.begin(), models.end()), models.end());

    std::string preview = curModel.empty() ? "<自动/默认程序模型>" : curModel;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        if (ImGui::Selectable("<自动/默认程序模型>", curModel.empty())) {
            CommitField(st, oid, fieldKey, std::string(""), "清空模型绑定");
        }
        for (const auto& m : models) {
            std::string cat = st.renderer.hdArtPack().modelCategory(m);
            std::string rowLbl = std::format("{}  [{}]##{}", m, cat, m);
            if (ImGui::Selectable(rowLbl.c_str(), curModel == m)) {
                CommitField(st, oid, fieldKey, m, "修改模型 " + m);
            }
            if (ImGui::IsItemHovered() && !curModel.empty()) {
                // Lightweight 2D thumbnail tooltip while browsing the dropdown; never renders offscreen FBOs.
                uint64_t tipTex = st.renderer.getHdUiTexture("previews/thumbs/" + m + ".png");
                if (!tipTex) tipTex = st.renderer.getHdPortraitTexture(m);
                if (tipTex) {
                    ImGui::BeginTooltip();
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tipTex)), ImVec2(96, 96));
                    ImGui::EndTooltip();
                }
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("WCE_ASSET_DOODAD")) {
            std::string dropped(static_cast<const char*>(payload->Data));
            CommitField(st, oid, fieldKey, dropped, "拖放绑定模型 " + dropped);
        }
        ImGui::EndDragDropTarget();
    }

    // Inline thumbnail strip (2D cached texture only, no per-row offscreen FBO cost or texture cross-talk).
    ImGui::PushID((std::string("ModelThumb_") + fieldKey + "_" + oid).c_str());
    uint64_t thumbTex = curModel.empty() ? 0 : st.renderer.getHdUiTexture("previews/thumbs/" + curModel + ".png");
    if (!thumbTex && !curModel.empty()) thumbTex = st.renderer.getHdPortraitTexture(curModel);
    const ImVec2 t0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (thumbTex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(thumbTex)),
                            ImVec2(t0.x + 1, t0.y + 1), ImVec2(t0.x + 45, t0.y + 45),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
    } else {
        dl->AddRectFilled(t0, ImVec2(t0.x + 46, t0.y + 46), IM_COL32(30, 34, 44, 255), 4.0f);
        dl->AddText(ImVec2(t0.x + 12, t0.y + 14), IM_COL32(145, 155, 170, 220), curModel.empty() ? "-" : "3D");
    }
    dl->AddRect(t0, ImVec2(t0.x + 46, t0.y + 46), IM_COL32(160, 140, 90, 220), 4.0f, 0, 1.2f);
    ImGui::Dummy(ImVec2(46, 46));
    if (ImGui::IsItemHovered() && thumbTex) {
        ImGui::BeginTooltip();
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(thumbTex)), ImVec2(128, 128));
        ImGui::TextDisabled("%s", curModel.c_str());
        ImGui::EndTooltip();
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginGroup();
    ImGui::TextDisabled("当前模型: %s", curModel.empty() ? "<自动/程序模型>" : curModel.c_str());
    const std::string modalId = std::string("3D 模型预览##ModelVisModal_") + oid + "_" + fieldKey;
    if (ImGui::SmallButton("预览模型")) {
        ImGui::OpenPopup(modalId.c_str());
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(点击打开可旋转 3D 大图)");
    ImGui::EndGroup();

    // Dedicated modal popup renders via characterPreviewFbo_ (previewMode="doodad") so it NEVER shares
    // modelPreviewFbo_ with any inline model preview panel on screen (zero texture cross-talk).
    ImGui::SetNextWindowSize(ImVec2(430, 450), ImGuiCond_FirstUseEver);
    if (ImGui::BeginPopupModal(modalId.c_str(), nullptr, 0)) {
        ImGui::Text("模型 3D 预览: %s", curModel.empty() ? "<未指定>" : curModel.c_str());
        ImGui::TextDisabled("左键拖拽预览图旋转 · 滚轮缩放");
        static float s_modalYaw = 0.35f, s_modalZoom = 1.0f;
        static bool s_modalSpin = true;
        if (s_modalSpin) s_modalYaw += ImGui::GetIO().DeltaTime * 0.8f;
        ImGui::Checkbox("自动旋转##mrot", &s_modalSpin);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::SliderFloat("yaw##myaw", &s_modalYaw, -kVisPreviewPi, kVisPreviewPi, "%.2f rad");

        if (!curModel.empty()) {
            CharacterPreviewParams cp;
            cp.modelKind = curModel;
            cp.previewMode = "doodad";
            cp.tint = Color4{1.0f, 1.0f, 1.0f, 1.0f};
            cp.yawRad = s_modalYaw;
            cp.zoom = s_modalZoom;
            st.renderer.renderCharacterPreview(cp, 360, 320);
            DrawPreviewTextureImage(st.renderer, st.renderer.characterPreviewTextureId(), 360.0f, 320.0f);
            if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                s_modalYaw += ImGui::GetIO().MouseDelta.x * 0.012f;
            }
            if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
                s_modalZoom = std::clamp(s_modalZoom - ImGui::GetIO().MouseWheel * 0.06f, 0.6f, 1.6f);
            }
        } else {
            ImGui::TextDisabled("未绑定模型，无独立 3D 网格可预览。");
        }
        if (ImGui::Button("关闭", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void DrawFactionRefCombo(EditorState& st, const std::string& oid, const char* fieldKey, const char* label, bool showJumpBtn = true) {
    auto& db = st.project.objectDb;
    auto factions = db.listByKind("faction");
    std::string curFac = ResolveStr(db, oid, fieldKey, "");
    std::string facLbl = curFac.empty() ? "<无声望阵营>" : ResolveDisplayName(db, curFac);
    if (showJumpBtn && !curFac.empty()) {
        ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
    }
    if (ImGui::BeginCombo(label, facLbl.c_str())) {
        if (ImGui::Selectable("<无声望阵营>", curFac.empty())) {
            CommitField(st, oid, fieldKey, std::string(""), "清除阵营要求");
        }
        for (const auto* f : factions) {
            Color4 fc = ObjectDatabase::ParseHexColor(ResolveStr(db, f->id, "color_hex", "#d4af37"));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(fc.r, fc.g, fc.b, 1.0f));
            std::string row = std::format("■ {} ({})##{}", ResolveDisplayName(db, f->id), f->id, f->id);
            if (ImGui::Selectable(row.c_str(), curFac == f->id)) {
                CommitField(st, oid, fieldKey, f->id, "绑定阵营 " + f->id);
            }
            ImGui::PopStyleColor();
        }
        ImGui::EndCombo();
    }
    if (showJumpBtn && !curFac.empty() && db.find(curFac)) {
        ImGui::SameLine();
        if (ImGui::SmallButton("编辑阵营")) {
            st.visSelectedFactionId = curFac;
            st.requestedVisualSystemTab = 5;
        }
    }
}

void DrawStandingMinCombo(EditorState& st, const std::string& oid, const char* fieldKey, const char* label) {
    auto& db = st.project.objectDb;
    std::string curKey = ResolveStr(db, oid, fieldKey, "");
    ob::ReputationStanding parsed{};
    const bool valid = ob::ReputationStandingParseKey(curKey, &parsed);
    std::string preview = valid
        ? std::format("{} ({})", ob::ReputationStandingNameZh(parsed), curKey)
        : "<无阶层限制>";
    if (valid) ImGui::PushStyleColor(ImGuiCol_Text, StandingColor(parsed));
    bool opened = ImGui::BeginCombo(label, preview.c_str());
    if (valid) ImGui::PopStyleColor();
    if (opened) {
        if (ImGui::Selectable("<无阶层限制>", curKey.empty())) {
            CommitField(st, oid, fieldKey, std::string(""), "清除声望阶层限制");
        }
        for (int i = 0; i < ob::ReputationStandingCount; ++i) {
            auto s = static_cast<ob::ReputationStanding>(i);
            const char* k = ob::ReputationStandingKey(s);
            ImGui::PushStyleColor(ImGuiCol_Text, StandingColor(s));
            std::string row = std::format("{} ({})##{}", ob::ReputationStandingNameZh(s), k, k);
            if (ImGui::Selectable(row.c_str(), curKey == k)) {
                CommitField(st, oid, fieldKey, std::string(k), "修改最低声望阶层");
            }
            ImGui::PopStyleColor();
        }
        ImGui::EndCombo();
    }
}

struct BranchTheme { ImU32 topBg; ImU32 botBg; ImU32 accent; };
BranchTheme ResolveTalentBranchTheme(std::string_view branch) {
    if (branch == "冰霜") return {IM_COL32(18, 36, 58, 225), IM_COL32(10, 16, 26, 240), IM_COL32(92, 206, 255, 255)};
    if (branch == "火焰") return {IM_COL32(54, 24, 14, 225), IM_COL32(22, 11, 8, 240),  IM_COL32(255, 132, 48, 255)};
    if (branch == "奥术" || branch == "秘法") return {IM_COL32(28, 24, 54, 225), IM_COL32(13, 11, 24, 240), IM_COL32(168, 146, 255, 255)};
    if (branch == "神圣" || branch == "惩戒") return {IM_COL32(50, 40, 16, 225), IM_COL32(22, 17, 8, 240), IM_COL32(255, 214, 96, 255)};
    if (branch == "暗影" || branch == "恶魔学识" || branch == "敏锐") return {IM_COL32(36, 18, 54, 225), IM_COL32(15, 9, 24, 240), IM_COL32(192, 112, 255, 255)};
    if (branch == "武器" || branch == "狂怒" || branch == "毁灭" || branch == "战斗" || branch == "战技")
        return {IM_COL32(52, 22, 18, 225), IM_COL32(22, 10, 10, 240), IM_COL32(242, 112, 76, 255)};
    if (branch == "防护" || branch == "元素" || branch == "增强" || branch == "戒律")
        return {IM_COL32(22, 36, 54, 225), IM_COL32(11, 16, 24, 240), IM_COL32(112, 186, 255, 255)};
    if (branch == "刺杀" || branch == "恢复" || branch == "痛苦" || branch == "射击" || branch == "生存" || branch == "坚韧" || branch == "野性")
        return {IM_COL32(20, 44, 26, 225), IM_COL32(10, 19, 12, 240), IM_COL32(104, 228, 124, 255)};
    if (branch == "野兽控制" || branch == "平衡")
        return {IM_COL32(44, 30, 16, 225), IM_COL32(18, 13, 8, 240), IM_COL32(246, 172, 78, 255)};
    return {IM_COL32(34, 28, 20, 225), IM_COL32(16, 13, 10, 240), IM_COL32(228, 186, 86, 255)};
}

std::string TrimShortTalentCaption(const std::string& s) {
    if (auto pos = s.find("（"); pos != std::string::npos && pos > 0) return s.substr(0, pos);
    return s;
}

bool WouldCreateTalentCycle(const ObjectDatabase& db, const std::string& targetId, const std::string& proposedPrereqId) {
    if (targetId == proposedPrereqId) return true;
    std::set<std::string> visited;
    std::string cur = proposedPrereqId;
    while (!cur.empty() && !visited.contains(cur)) {
        visited.insert(cur);
        if (cur == targetId) return true;
        cur = ResolveStr(db, cur, "prereq_talent", "");
    }
    return false;
}

// ===========================================================================
// 1. TALENT TREE VISUAL EDITOR
// ===========================================================================

struct TalentStatSpec { const char* key; const char* label; bool isPct; bool isInt; float step; float maxVal; };
constexpr TalentStatSpec kTalentStatSpecs[] = {
    {"str_per_rank",          "力量",     false, false, 1.0f,  200.0f},
    {"agi_per_rank",          "敏捷",     false, false, 1.0f,  200.0f},
    {"int_per_rank",          "智力",     false, false, 1.0f,  200.0f},
    {"sta_per_rank",          "耐力",     false, false, 1.0f,  200.0f},
    {"spi_per_rank",          "精神",     false, false, 1.0f,  200.0f},
    {"hp_per_rank",           "生命值",   false, false, 10.0f, 3000.0f},
    {"armor_per_rank",        "护甲",     false, false, 1.0f,  100.0f},
    {"attack_power_per_rank", "攻击强度", false, false, 2.0f,  500.0f},
    {"spell_damage_per_rank", "法术强度", false, false, 2.0f,  500.0f},
    {"dmg_pct_per_rank",      "伤害加成", true,  false, 1.0f,  100.0f},
    {"spell_pwr_per_rank",    "法强倍率", true,  false, 1.0f,  100.0f},
    {"crit_per_rank",         "暴击率",   true,  false, 0.5f,  5.0f},
    {"dodge_per_rank",        "闪避率",   true,  false, 0.5f,  50.0f},
    {"hit_per_rank",          "物理命中", true,  false, 0.5f,  50.0f},
    {"spell_hit_per_rank",    "法术命中", true,  false, 0.5f,  50.0f},
    {"spell_haste_per_rank",  "法术急速", true,  false, 0.5f,  50.0f},
    {"melee_haste_per_rank",  "近战急速", true,  false, 0.5f,  50.0f},
    {"ranged_haste_per_rank", "远程急速", true,  false, 0.5f,  50.0f},
    {"haste_per_rank",        "全急速",   true,  false, 0.5f,  50.0f},
    {"weapon_skill_per_rank", "武器技能", false, true,  1.0f,  15.0f},
    {"parry_per_rank",        "招架率",   true,  false, 0.5f,  50.0f},
    {"block_chance_per_rank", "格挡率",   true,  false, 0.5f,  50.0f},
    {"block_value_per_rank",  "格挡值",   false, false, 1.0f,  80.0f},
    {"heal_pct_per_rank",     "治疗效果", true,  false, 1.0f,  100.0f},
    {"spell_duration_pct_per_rank", "法术持续时间", true, false, 1.0f, 100.0f},
    {"mp5_per_rank",          "五秒回蓝", false, false, 1.0f,  40.0f},
    {"threat_pct_per_rank",   "仇恨加成", true,  false, 1.0f,  100.0f},
};

void DrawTalentTooltipPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string branch = ResolveStr(db, rec.id, "branch", "战斗");
    const std::string cls = ResolveStr(db, rec.id, "class_restriction", "");
    const int tier = static_cast<int>(ResolveInt(db, rec.id, "tier", 1));
    const int maxRank = static_cast<int>(ResolveInt(db, rec.id, "max_rank", 3));
    const int reqLv = static_cast<int>(ResolveInt(db, rec.id, "req_hero_level", 1));
    const int reqPts = static_cast<int>(ResolveInt(db, rec.id, "req_branch_points", 0));
    const std::string prereq = ResolveStr(db, rec.id, "prereq_talent", "");
    const std::string enhAb = ResolveStr(db, rec.id, "enhance_ability_id", "");
    const std::string unlAb = ResolveStr(db, rec.id, "unlock_ability_id", "");

    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.05f, 0.055f, 0.085f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, !unlAb.empty() ? ImVec4(1.0f, 0.80f, 0.24f, 1.0f) : ImVec4(0.45f, 0.72f, 0.96f, 0.95f));
    ImGui::BeginTooltip();

    if (uint64_t tex = st.renderer.getHdTalentIconTexture(rec.id)) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(32, 32));
        ImGui::SameLine(0.0f, 8.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(!unlAb.empty() ? ImVec4(1.0f, 0.84f, 0.30f, 1.0f) : ImVec4(0.98f, 0.96f, 0.88f, 1.0f),
                       "%s%s", !unlAb.empty() ? "★ " : "", disp.c_str());
    ImGui::TextColored(ImVec4(0.76f, 0.72f, 0.56f, 1.0f), "%s · %s系 · 第 %d 层 · 上限 %d 级 %s",
                       FindClassInfo(cls).zh, branch.c_str(), tier, maxRank, rec.readOnly ? "[内置原型]" : "[自定义]");
    ImGui::EndGroup();
    ImGui::Separator();

    bool anyStat = false;
    for (const auto& sp : kTalentStatSpecs) {
        double val = ResolveFloat(db, rec.id, sp.key, 0.0);
        if (val > 0.0001) {
            anyStat = true;
            if (sp.isPct) {
                ImGui::TextColored(ImVec4(0.30f, 0.95f, 0.42f, 1.0f), "  • 每级 %s +%.1f%% (满级 +%.1f%%)",
                                   sp.label, val * 100.0, val * 100.0 * maxRank);
            } else if (sp.isInt) {
                int iv = static_cast<int>(std::llround(val));
                ImGui::TextColored(ImVec4(0.30f, 0.95f, 0.42f, 1.0f), "  • 每级 %s +%d (满级 +%d)",
                                   sp.label, iv, iv * maxRank);
            } else {
                ImGui::TextColored(ImVec4(0.30f, 0.95f, 0.42f, 1.0f), "  • 每级 %s +%.1f (满级 +%.1f)",
                                   sp.label, val, val * maxRank);
            }
        }
    }
    if (!enhAb.empty()) {
        anyStat = true;
        ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f), "  ✦ 强化技能: %s", enhAb.c_str());
        double ad = ResolveFloat(db, rec.id, "ability_dmg_pct_per_rank", 0.0);
        double ac = ResolveFloat(db, rec.id, "ability_cd_pct_per_rank", 0.0);
        double am = ResolveFloat(db, rec.id, "ability_mana_pct_per_rank", 0.0);
        double acr = ResolveFloat(db, rec.id, "ability_crit_per_rank", 0.0);
        if (ad > 0.0001) ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f), "      伤害/治疗 +%.0f%%/级", ad * 100.0);
        if (ac > 0.0001) ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f), "      冷却缩减 -%.0f%%/级", ac * 100.0);
        if (am > 0.0001) ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f), "      消耗降低 -%.0f%%/级", am * 100.0);
        if (acr > 0.0001) ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f), "      技能暴击 +%.1f%%/级", acr * 100.0);
    }
    if (!unlAb.empty()) {
        anyStat = true;
        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.24f, 1.0f), "  ★ 解锁新技能: %s (%s)",
                           ResolveDisplayName(db, unlAb).c_str(), unlAb.c_str());
    }
    if (!anyStat) ImGui::TextDisabled("  (尚未配置属性或技能效果)");

    ImGui::Separator();
    ImGui::TextDisabled("需求: Lv.%d | 本系 %d 点%s", reqLv, reqPts,
                        prereq.empty() ? "" : (" | 前置: " + ResolveDisplayName(db, prereq)).c_str());
    ImGui::TextDisabled("ID: %s  (右键可连线前置/调整层数/派生)", rec.id.c_str());
    ImGui::EndTooltip();
    ImGui::PopStyleColor(2);
}

void DrawTalentTreeVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allTalents = db.listByKind("talent");

    // Top bar: Class Selector Pills + Search + Create Button
    for (int i = 0; i < kClassCount; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 4.0f);
        bool active = (st.visTalentClassIdx == i);
        ImVec4 c = kClassList[i].col;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(c.x * 0.42f, c.y * 0.42f, c.z * 0.42f, 0.95f));
        else ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.16f, 0.20f, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_Text, active ? c : ImVec4(0.78f, 0.80f, 0.84f, 1.0f));
        if (ImGui::SmallButton(kClassList[i].zh)) {
            st.visTalentClassIdx = i;
            st.visTalentLinkSourceId.clear();
        }
        ImGui::PopStyleColor(2);
    }
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("##VisTalSearch", "搜索天赋名/ID...", st.visTalentSearchBuf, sizeof(st.visTalentSearchBuf));
    ImGui::SameLine();
    if (!st.visTalentLinkSourceId.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.52f, 0.12f, 1.0f));
        if (ImGui::SmallButton(("取消连线 (" + ResolveDisplayName(db, st.visTalentLinkSourceId) + ")").c_str())) {
            st.visTalentLinkSourceId.clear();
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("+ 新建天赋节点")) {
        const std::string clsKey = (st.visTalentClassIdx >= 0 && st.visTalentClassIdx < kClassCount) ? kClassList[st.visTalentClassIdx].key : "";
        std::string baseId = !st.visSelectedTalentId.empty() && db.find(st.visSelectedTalentId)
                           ? st.visSelectedTalentId
                           : (allTalents.empty() ? "" : allTalents.front()->id);
        if (!baseId.empty()) {
            std::string newId = DeriveCustomObject(st, baseId, "talent.custom.node", "新自定义天赋");
            if (!newId.empty()) {
                db.setField(newId, "class_restriction", clsKey);
                st.visSelectedTalentId = newId;
            }
        }
    }
    HelpTooltip("基于当前选中天赋快速派生一个可编辑的新天赋节点，自动归属到当前选中职业");
    ImGui::Separator();

    // Group filtered talents by branch -> tier
    const std::string activeClassKey = (st.visTalentClassIdx >= 0 && st.visTalentClassIdx < kClassCount)
                                     ? kClassList[st.visTalentClassIdx].key : "";
    std::vector<std::string> branchOrder;
    std::unordered_map<std::string, std::vector<const ObjectRecord*>> byBranch;
    for (const auto* rec : allTalents) {
        const std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
        if (cls != activeClassKey) continue;
        const std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visTalentSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visTalentSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visTalentSearchBuf)) continue;
        const std::string br = ResolveStr(db, rec->id, "branch", "默认分支");
        if (!byBranch.contains(br)) branchOrder.push_back(br);
        byBranch[br].push_back(rec);
    }

    // Ensure a valid selection
    if (st.visSelectedTalentId.empty() || !db.find(st.visSelectedTalentId) || db.find(st.visSelectedTalentId)->kind != "talent") {
        if (!branchOrder.empty() && !byBranch[branchOrder.front()].empty()) {
            st.visSelectedTalentId = byBranch[branchOrder.front()].front()->id;
        } else if (!allTalents.empty()) {
            st.visSelectedTalentId = allTalents.front()->id;
        }
    }

    // Left/Center: Interactive Multi-Branch Talent Tree Canvas
    const float inspectorW = 355.0f;
    const float canvasW = std::max(360.0f, ImGui::GetContentRegionAvail().x - inspectorW - 8.0f);
    ImGui::BeginChild("TalentCanvasPane", ImVec2(canvasW, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
    if (branchOrder.empty()) {
        ImGui::TextDisabled("当前职业下暂无匹配的天赋节点。点击上方 [+ 新建天赋节点] 创建。");
    } else {
        if (!st.visTalentLinkSourceId.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
                               "连线模式：点击任意自定义天赋节点，将 [%s] 设为其前置天赋（右键或点上方按钮取消）",
                               ResolveDisplayName(db, st.visTalentLinkSourceId).c_str());
        }

        const float colWidth = std::max(255.0f, (canvasW - 24.0f) / static_cast<float>(std::min<std::size_t>(branchOrder.size(), 3)));
        constexpr float kHeaderH = 44.0f;
        constexpr float kRowH = 82.0f;
        constexpr float kIconSz = 44.0f;
        constexpr int kMaxTier = 7;
        const float colHeight = kHeaderH + kRowH * kMaxTier + 24.0f;

        ImVec2 baseOrigin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Store screen center of every node for drawing prerequisite arrows
        struct NodeRect { ImVec2 min; ImVec2 max; ImVec2 center; const ObjectRecord* rec; };
        std::unordered_map<std::string, NodeRect> nodeRects;

        // Pass 1: Draw branch backgrounds & compute node layout
        for (std::size_t bi = 0; bi < branchOrder.size(); ++bi) {
            const std::string& brName = branchOrder[bi];
            const auto& brNodes = byBranch[brName];
            const BranchTheme theme = ResolveTalentBranchTheme(brName);

            ImVec2 c0(baseOrigin.x + static_cast<float>(bi) * (colWidth + 10.0f), baseOrigin.y);
            ImVec2 c1(c0.x + colWidth, c0.y + colHeight);

            dl->AddRectFilledMultiColor(c0, c1, theme.topBg, theme.topBg, theme.botBg, theme.botBg);
            dl->AddRect(c0, c1, theme.accent, 6.0f, 0, 1.4f);

            // Branch header
            int totalPts = 0;
            for (const auto* r : brNodes) totalPts += static_cast<int>(ResolveInt(db, r->id, "max_rank", 3));
            std::string hdr = std::format("{} 系 ({} 节点 / 满点 {})", brName, brNodes.size(), totalPts);
            dl->AddRectFilled(c0, ImVec2(c1.x, c0.y + kHeaderH), IM_COL32(10, 12, 16, 140), 6.0f, ImDrawFlags_RoundCornersTop);
            dl->AddText(ImVec2(c0.x + 12.0f, c0.y + 13.0f), theme.accent, hdr.c_str());

            // Tier grid guide lines & labels
            std::array<std::vector<const ObjectRecord*>, kMaxTier + 1> tiers{};
            for (const auto* r : brNodes) {
                int t = std::clamp(static_cast<int>(ResolveInt(db, r->id, "tier", 1)), 1, kMaxTier);
                tiers[t].push_back(r);
            }
            for (int t = 1; t <= kMaxTier; ++t) {
                float ry = c0.y + kHeaderH + static_cast<float>(t - 1) * kRowH;
                dl->AddLine(ImVec2(c0.x + 6.0f, ry), ImVec2(c1.x - 6.0f, ry), IM_COL32(255, 255, 255, 22), 1.0f);
                std::string tLbl = std::format("T{}", t);
                dl->AddText(ImVec2(c0.x + 6.0f, ry + 6.0f), IM_COL32(170, 175, 190, 130), tLbl.c_str());

                const auto& row = tiers[t];
                int cnt = static_cast<int>(row.size());
                if (cnt == 0) continue;
                float slotW = (colWidth - 28.0f) / static_cast<float>(cnt);
                for (int k = 0; k < cnt; ++k) {
                    float cx = c0.x + 20.0f + slotW * (static_cast<float>(k) + 0.5f);
                    float cy = ry + 34.0f;
                    ImVec2 p0(cx - kIconSz * 0.5f, cy - kIconSz * 0.5f);
                    ImVec2 p1(cx + kIconSz * 0.5f, cy + kIconSz * 0.5f);
                    nodeRects[row[k]->id] = {p0, p1, ImVec2(cx, cy), row[k]};
                }
            }
        }

        // Pass 2: Draw Prerequisite Arrows between nodes
        for (const auto& [nid, nr] : nodeRects) {
            std::string preId = ResolveStr(db, nid, "prereq_talent", "");
            if (preId.empty()) continue;
            auto pit = nodeRects.find(preId);
            if (pit != nodeRects.end()) {
                ImVec2 a(pit->second.center.x, pit->second.max.y + 2.0f);
                ImVec2 b(nr.center.x, nr.min.y - 3.0f);
                bool selectedEdge = (nid == st.visSelectedTalentId || preId == st.visSelectedTalentId);
                ImU32 lineCol = selectedEdge ? IM_COL32(255, 218, 88, 255) : IM_COL32(128, 206, 245, 200);
                float thickness = selectedEdge ? 2.8f : 2.0f;
                if (std::abs(a.x - b.x) < 2.0f) {
                    dl->AddLine(a, b, lineCol, thickness);
                } else {
                    float midY = 0.5f * (a.y + b.y);
                    dl->AddLine(a, ImVec2(a.x, midY), lineCol, thickness);
                    dl->AddLine(ImVec2(a.x, midY), ImVec2(b.x, midY), lineCol, thickness);
                    dl->AddLine(ImVec2(b.x, midY), b, lineCol, thickness);
                }
                // Arrowhead pointing into target node
                dl->AddTriangleFilled(b, ImVec2(b.x - 5.0f, b.y - 8.0f), ImVec2(b.x + 5.0f, b.y - 8.0f), lineCol);
            } else {
                // External or missing prereq indicator
                dl->AddCircleFilled(ImVec2(nr.center.x, nr.min.y - 5.0f), 4.0f, IM_COL32(255, 86, 72, 230));
            }
        }

        // Pass 3: Draw Interactive Talent Nodes
        for (const auto& [nid, nr] : nodeRects) {
            const ObjectRecord* rec = nr.rec;
            const bool isSelected = (nid == st.visSelectedTalentId);
            const bool isLinkSrc = (nid == st.visTalentLinkSourceId);
            const std::string unlAb = ResolveStr(db, nid, "unlock_ability_id", "");
            const std::string enhAb = ResolveStr(db, nid, "enhance_ability_id", "");
            const int maxRank = static_cast<int>(ResolveInt(db, nid, "max_rank", 3));
            const std::string caption = TrimShortTalentCaption(ResolveDisplayName(db, nid));

            ImGui::SetCursorScreenPos(nr.min);
            ImGui::PushID(nid.c_str());
            if (ImGui::InvisibleButton("##tnode", ImVec2(kIconSz, kIconSz))) {
                if (!st.visTalentLinkSourceId.empty() && st.visTalentLinkSourceId != nid) {
                    if (rec->readOnly) {
                        st.visStatusMsg = "内置只读天赋不能直接修改前置，请先右键派生为自定义天赋。";
                    } else if (WouldCreateTalentCycle(db, nid, st.visTalentLinkSourceId)) {
                        st.visStatusMsg = "无法连接：会形成循环前置依赖！";
                    } else {
                        CommitField(st, nid, "prereq_talent", st.visTalentLinkSourceId, "设置前置天赋");
                        st.visStatusMsg = "已连接前置天赋: " + ResolveDisplayName(db, st.visTalentLinkSourceId) + " -> " + ResolveDisplayName(db, nid);
                    }
                    st.visTalentLinkSourceId.clear();
                } else {
                    st.visSelectedTalentId = nid;
                }
            }
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) DrawTalentTooltipPreview(st, *rec);

            // Context menu on node
            if (ImGui::BeginPopupContextItem("##tnode_ctx")) {
                if (ImGui::MenuItem("设为前置连线起点 (点击目标节点连接)")) {
                    st.visTalentLinkSourceId = nid;
                }
                if (!st.visTalentLinkSourceId.empty() && st.visTalentLinkSourceId != nid && !rec->readOnly) {
                    if (ImGui::MenuItem("将已选起点设为本节点的前置天赋")) {
                        if (!WouldCreateTalentCycle(db, nid, st.visTalentLinkSourceId)) {
                            CommitField(st, nid, "prereq_talent", st.visTalentLinkSourceId, "设置前置天赋");
                        }
                        st.visTalentLinkSourceId.clear();
                    }
                }
                if (!rec->readOnly && !ResolveStr(db, nid, "prereq_talent", "").empty()) {
                    if (ImGui::MenuItem("清除前置连线")) {
                        CommitField(st, nid, "prereq_talent", std::string(""), "清除前置天赋");
                    }
                }
                ImGui::Separator();
                if (!rec->readOnly) {
                    int curTier = static_cast<int>(ResolveInt(db, nid, "tier", 1));
                    if (curTier > 1 && ImGui::MenuItem("上移一层 (Tier - 1)")) {
                        CommitField(st, nid, "tier", static_cast<int64_t>(curTier - 1), "上移天赋层");
                    }
                    if (curTier < 7 && ImGui::MenuItem("下移一层 (Tier + 1)")) {
                        CommitField(st, nid, "tier", static_cast<int64_t>(curTier + 1), "下移天赋层");
                    }
                }
                if (ImGui::MenuItem("派生为可编辑自定义天赋")) {
                    std::string newId = DeriveCustomObject(st, nid, "talent.custom.node");
                    if (!newId.empty()) st.visSelectedTalentId = newId;
                }
                if (!rec->readOnly && ImGui::MenuItem("删除此自定义天赋")) {
                    std::vector<ReferenceHit> refs = db.findReferencesTo(nid);
                    if (!refs.empty()) {
                        st.visStatusMsg = "无法删除：被 " + refs.front().sourceObjectId + " 引用";
                    } else {
                        ObjectRecord backup = *rec;
                        st.cmdStack.execute(std::make_unique<LambdaEditorCommand>(
                            "删除自定义天赋 " + nid,
                            [&st, nid]() { st.project.objectDb.deleteObject(nid, true); if (st.visSelectedTalentId == nid) st.visSelectedTalentId.clear(); st.projectDirty = true; },
                            [&st, backup]() { st.project.objectDb.restoreRecord(backup); st.visSelectedTalentId = backup.id; st.projectDirty = true; }
                        ));
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();

            // Render node icon box
            dl->AddRectFilled(nr.min, nr.max, IM_COL32(14, 14, 18, 245), 6.0f);
            if (uint64_t tex = st.renderer.getHdTalentIconTexture(nid)) {
                dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                    ImVec2(nr.min.x + 2, nr.min.y + 2), ImVec2(nr.max.x - 2, nr.max.y - 2),
                                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 5.0f);
            }
            ImU32 bdCol = isLinkSrc ? IM_COL32(255, 165, 32, 255)
                        : isSelected ? IM_COL32(255, 224, 92, 255)
                        : hovered ? IM_COL32(140, 220, 255, 255)
                        : !unlAb.empty() ? IM_COL32(236, 186, 68, 240)
                        : !rec->readOnly ? IM_COL32(96, 224, 128, 220)
                        : IM_COL32(118, 132, 152, 200);
            dl->AddRect(nr.min, nr.max, bdCol, 6.0f, 0, (isSelected || isLinkSrc) ? 2.6f : 1.6f);

            // Max rank badge (bottom-right)
            std::string rkTxt = std::format("0/{}", maxRank);
            ImVec2 rkSz = ImGui::CalcTextSize(rkTxt.c_str());
            ImVec2 rb0(nr.max.x - rkSz.x - 6.0f, nr.max.y - rkSz.y - 2.0f);
            dl->AddRectFilled(rb0, nr.max, IM_COL32(10, 12, 16, 225), 3.0f);
            dl->AddText(ImVec2(rb0.x + 3.0f, rb0.y + 1.0f), IM_COL32(255, 224, 110, 255), rkTxt.c_str());

            // Keystone / Skill / Custom tag (top-left)
            if (!unlAb.empty()) {
                dl->AddRectFilled(nr.min, ImVec2(nr.min.x + 16.0f, nr.min.y + 16.0f), IM_COL32(190, 132, 18, 235), 3.0f);
                dl->AddText(ImVec2(nr.min.x + 2.0f, nr.min.y), IM_COL32(255, 248, 210, 255), "★");
            } else if (!enhAb.empty()) {
                dl->AddRectFilled(nr.min, ImVec2(nr.min.x + 16.0f, nr.min.y + 16.0f), IM_COL32(24, 122, 178, 235), 3.0f);
                dl->AddText(ImVec2(nr.min.x + 2.0f, nr.min.y), IM_COL32(220, 248, 255, 255), "✦");
            }

            // Caption below icon
            ImVec2 capSz = ImGui::CalcTextSize(caption.c_str());
            float capX = nr.center.x - std::min(capSz.x, colWidth * 0.45f) * 0.5f;
            dl->AddText(ImVec2(capX, nr.max.y + 3.0f),
                        isSelected ? IM_COL32(255, 235, 135, 255) : IM_COL32(225, 230, 238, 230),
                        caption.c_str());
        }

        // Advance cursor to reserve full canvas scroll area
        const float totalW = static_cast<float>(branchOrder.size()) * (colWidth + 10.0f);
        ImGui::SetCursorScreenPos(baseOrigin);
        ImGui::Dummy(ImVec2(totalW, colHeight + 8.0f));
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right Pane: Visual Talent Inspector
    ImGui::BeginChild("TalentInspectorPane", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedTalentId); rec && rec->kind == "talent") {
        if (uint64_t tex = st.renderer.getHdTalentIconTexture(rec->id)) {
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(44, 44));
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::Text("%s", ResolveDisplayName(db, rec->id).c_str());
        ImGui::TextDisabled("%s", rec->id.c_str());
        if (ImGui::SmallButton("在物编表格查看")) JumpToObjectDb(st, "talent", rec->id);
        ImGui::EndGroup();

        if (rec->readOnly) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义天赋", ImVec2(-1, 0))) {
                std::string newId = DeriveCustomObject(st, rec->id, "talent.custom.node");
                if (!newId.empty()) st.visSelectedTalentId = newId;
            }
            ImGui::PopStyleColor();
            ImGui::TextDisabled("内置只读原型不可直接修改，请先派生。");
        }
        ImGui::Separator();

        ImGui::BeginDisabled(rec->readOnly);

        // Localized display name direct edit
        std::string dispName = ResolveDisplayName(db, rec->id);
        ImGui::SetNextItemWidth(-1);
        if (VisInputStdString("##TalDispName", dispName, ImGuiInputTextFlags_EnterReturnsTrue)) {
            if (!dispName.empty()) CommitDisplayName(st, rec->id, dispName);
        }
        HelpTooltip("按回车保存天赋显示名称（自动写入当前语言 StringTable，不影响基类原型）");

        if (ImGui::CollapsingHeader("树形定位与解锁条件", ImGuiTreeNodeFlags_DefaultOpen)) {
            // Class restriction combo
            std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
            if (ImGui::BeginCombo("职业限定", FindClassInfo(cls).zh)) {
                for (int i = 0; i < kClassCount; ++i) {
                    if (ImGui::Selectable(kClassList[i].zh, cls == kClassList[i].key)) {
                        CommitField(st, rec->id, "class_restriction", std::string(kClassList[i].key), "修改天赋职业");
                    }
                }
                ImGui::EndCombo();
            }

            // Branch input with quick presets from existing branches
            std::string branch = ResolveStr(db, rec->id, "branch", "战斗");
            if (VisInputStdString("所属分支", branch, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!branch.empty()) CommitField(st, rec->id, "branch", branch, "修改天赋分支");
            }
            if (!branchOrder.empty()) {
                ImGui::TextDisabled("快速归属:");
                for (const auto& br : branchOrder) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton((br + "##brpick").c_str())) {
                        CommitField(st, rec->id, "branch", br, "归属天赋分支");
                    }
                }
            }

            int tier = static_cast<int>(ResolveInt(db, rec->id, "tier", 1));
            if (ImGui::SliderInt("所在层数 (Tier)", &tier, 1, 7)) {
                CommitField(st, rec->id, "tier", static_cast<int64_t>(tier), "修改天赋层数");
            }
            int maxRank = static_cast<int>(ResolveInt(db, rec->id, "max_rank", 3));
            if (ImGui::SliderInt("最大等级", &maxRank, 1, 5)) {
                CommitField(st, rec->id, "max_rank", static_cast<int64_t>(maxRank), "修改天赋上限");
            }
            int reqLv = static_cast<int>(ResolveInt(db, rec->id, "req_hero_level", 1));
            if (ImGui::InputInt("需求英雄等级", &reqLv)) {
                reqLv = std::clamp(reqLv, 1, 50);
                CommitField(st, rec->id, "req_hero_level", static_cast<int64_t>(reqLv), "修改需求等级");
            }
            int reqPts = static_cast<int>(ResolveInt(db, rec->id, "req_branch_points", 0));
            if (ImGui::SliderInt("本系前置点数", &reqPts, 0, 35)) {
                CommitField(st, rec->id, "req_branch_points", static_cast<int64_t>(reqPts), "修改本系需求点数");
            }

            // Prereq talent combo
            std::string pre = ResolveStr(db, rec->id, "prereq_talent", "");
            std::string preLabel = pre.empty() ? "<无前置天赋>" : ResolveDisplayName(db, pre);
            if (ImGui::BeginCombo("前置天赋", preLabel.c_str())) {
                if (ImGui::Selectable("<无前置天赋>", pre.empty())) {
                    CommitField(st, rec->id, "prereq_talent", std::string(""), "清空前置天赋");
                }
                for (const auto* cand : allTalents) {
                    if (cand->id == rec->id) continue;
                    if (ResolveStr(db, cand->id, "class_restriction", "") != cls) continue;
                    std::string cLbl = std::format("[T{}] {} ({})",
                                                   ResolveInt(db, cand->id, "tier", 1),
                                                   ResolveDisplayName(db, cand->id),
                                                   ResolveStr(db, cand->id, "branch", ""));
                    if (ImGui::Selectable((cLbl + "##" + cand->id).c_str(), pre == cand->id)) {
                        if (!WouldCreateTalentCycle(db, rec->id, cand->id)) {
                            CommitField(st, rec->id, "prereq_talent", cand->id, "设置前置天赋");
                        } else {
                            st.visStatusMsg = "无法设置：会产生循环前置依赖！";
                        }
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("每级属性加成", ImGuiTreeNodeFlags_DefaultOpen)) {
            int activeStats = 0;
            for (const auto& sp : kTalentStatSpecs) {
                double val = ResolveFloat(db, rec->id, sp.key, 0.0);
                if (val <= 0.0001) continue;
                ++activeStats;
                ImGui::PushID(sp.key);
                float uiVal = static_cast<float>(sp.isPct ? val * 100.0 : val);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 32.0f);
                if (sp.isInt) {
                    int iv = static_cast<int>(std::llround(val));
                    if (ImGui::DragInt(sp.label, &iv, 0.25f, 0, static_cast<int>(sp.maxVal), "+%d")) {
                        db.setField(rec->id, sp.key, static_cast<int64_t>(iv));
                        st.projectDirty = true;
                    }
                } else if (ImGui::DragFloat(sp.label, &uiVal, sp.step * 0.25f, 0.0f, sp.maxVal, sp.isPct ? "%.1f%%" : "%.1f")) {
                    double storeVal = sp.isPct ? static_cast<double>(uiVal) * 0.01 : static_cast<double>(uiVal);
                    db.setField(rec->id, sp.key, storeVal);
                    st.projectDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) {
                    if (sp.isInt) CommitField(st, rec->id, sp.key, static_cast<int64_t>(0), std::string("移除 ") + sp.label);
                    else CommitField(st, rec->id, sp.key, 0.0, std::string("移除 ") + sp.label);
                }
                ImGui::PopID();
            }
            if (activeStats == 0) ImGui::TextDisabled("暂无属性加成，点击下方添加");
            if (ImGui::BeginCombo("+ 添加属性词条", "选择要添加的属性...")) {
                for (const auto& sp : kTalentStatSpecs) {
                    if (ResolveFloat(db, rec->id, sp.key, 0.0) > 0.0001) continue;
                    if (ImGui::Selectable(sp.label)) {
                        if (sp.isInt) {
                            CommitField(st, rec->id, sp.key, static_cast<int64_t>(2), std::string("添加 ") + sp.label);
                        } else {
                            double initVal = sp.isPct ? (sp.step * 0.01) : static_cast<double>(sp.step * 5.0f);
                            CommitField(st, rec->id, sp.key, initVal, std::string("添加 ") + sp.label);
                        }
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("技能强化与顶点解锁")) {
            auto abilities = db.listByKind("ability");
            std::string enh = ResolveStr(db, rec->id, "enhance_ability_id", "");
            std::string enhLbl = enh.empty() ? "<无>" : (ResolveDisplayName(db, enh) + " (" + enh + ")");
            if (ImGui::BeginCombo("强化目标技能", enhLbl.c_str())) {
                if (ImGui::Selectable("<清空>", enh.empty())) CommitField(st, rec->id, "enhance_ability_id", std::string(""));
                for (const auto* ab : abilities) {
                    std::string l = ResolveDisplayName(db, ab->id) + " (" + ab->id + ")";
                    if (ImGui::Selectable(l.c_str(), enh == ab->id)) CommitField(st, rec->id, "enhance_ability_id", ab->id);
                }
                ImGui::EndCombo();
            }
            if (!enh.empty()) {
                auto pctSlider = [&](const char* lbl, const char* fk, float maxPct) {
                    float v = static_cast<float>(ResolveFloat(db, rec->id, fk, 0.0) * 100.0);
                    if (ImGui::SliderFloat(lbl, &v, 0.0f, maxPct, "%.1f%%")) {
                        db.setField(rec->id, fk, static_cast<double>(v) * 0.01);
                        st.projectDirty = true;
                    }
                };
                pctSlider("伤害/治疗 +%/级", "ability_dmg_pct_per_rank", 100.0f);
                pctSlider("冷却缩减 -%/级", "ability_cd_pct_per_rank", 50.0f);
                pctSlider("资源消耗 -%/级", "ability_mana_pct_per_rank", 50.0f);
                pctSlider("暴击率 +%/级", "ability_crit_per_rank", 25.0f);
                pctSlider("范围半径 +%/级", "ability_radius_pct_per_rank", 50.0f);
                pctSlider("施法距离 +%/级", "ability_range_pct_per_rank", 50.0f);
                pctSlider("吟唱缩减 -%/级", "ability_cast_time_pct_per_rank", 50.0f);
            }

            ImGui::Separator();
            std::string unl = ResolveStr(db, rec->id, "unlock_ability_id", "");
            std::string unlLbl = unl.empty() ? "<无解锁技能>" : (ResolveDisplayName(db, unl) + " (" + unl + ")");
            if (ImGui::BeginCombo("顶点解锁新技能", unlLbl.c_str())) {
                if (ImGui::Selectable("<无>", unl.empty())) CommitField(st, rec->id, "unlock_ability_id", std::string(""));
                for (const auto* ab : abilities) {
                    std::string l = ResolveDisplayName(db, ab->id) + " (" + ab->id + ")";
                    if (ImGui::Selectable(l.c_str(), unl == ab->id)) CommitField(st, rec->id, "unlock_ability_id", ab->id);
                }
                ImGui::EndCombo();
            }
        }

        ImGui::EndDisabled();
    } else {
        ImGui::TextDisabled("请在左侧天赋树画布点击选择一个天赋节点。");
    }
    ImGui::EndChild();
}

// ===========================================================================
// 2. ITEM & EQUIPMENT VISUAL EDITOR
// ===========================================================================

struct ItemStatSpec { const char* key; const char* label; bool isPct; bool isPrimary; float step; float maxVal; };
constexpr ItemStatSpec kItemStatSpecs[] = {
    {"bonus_str",          "力量",     false, true,  1.0f,  2000.0f},
    {"bonus_agi",          "敏捷",     false, true,  1.0f,  2000.0f},
    {"bonus_int",          "智力",     false, true,  1.0f,  2000.0f},
    {"bonus_sta",          "耐力",     false, true,  1.0f,  2000.0f},
    {"bonus_spi",          "精神",     false, true,  1.0f,  2000.0f},
    {"bonus_hp",           "生命值",   false, false, 10.0f, 50000.0f},
    {"bonus_mana",         "法力值",   false, false, 10.0f, 50000.0f},
    {"bonus_damage",       "攻击力",   false, false, 2.0f,  5000.0f},
    {"bonus_attack_power", "攻击强度", false, false, 2.0f,  5000.0f},
    {"bonus_spell_damage", "法术强度", false, false, 2.0f,  5000.0f},
    {"bonus_armor",        "护甲",     false, false, 2.0f,  5000.0f},
    {"bonus_crit",         "暴击率",   true,  false, 0.5f,  100.0f},
    {"bonus_crit_damage",  "暴击伤害", true,  false, 1.0f,  200.0f},
    {"bonus_aspd_pct",     "攻击速度", true,  false, 1.0f,  200.0f},
    {"bonus_speed_pct",    "移动速度", true,  false, 1.0f,  100.0f},
    {"bonus_dodge",        "闪避率",   true,  false, 0.5f,  80.0f},
    {"bonus_hit",          "物理命中", true,  false, 0.5f,  50.0f},
    {"bonus_spell_hit",    "法术命中", true,  false, 0.5f,  50.0f},
    {"bonus_spell_haste",  "法术急速", true,  false, 0.5f,  200.0f},
    {"bonus_melee_haste",  "近战急速", true,  false, 0.5f,  200.0f},
    {"bonus_ranged_haste", "远程急速", true,  false, 0.5f,  200.0f},
    {"bonus_haste",        "全急速",   true,  false, 0.5f,  200.0f},
    {"bonus_magic_resist", "魔法抗性", true,  false, 1.0f,  80.0f},
    {"bonus_resilience",   "PvP 韧性", true,  false, 0.5f,  80.0f},
};

// ---------------------------------------------------------------------------
// Shared 3D Model / Character Try-On Preview Helpers (Item & Mount tabs)
// ---------------------------------------------------------------------------

ArmorClass VisArmorClassFromString(std::string_view s) {
    if (s == "cloth") return ArmorClass::Cloth;
    if (s == "leather") return ArmorClass::Leather;
    if (s == "mail") return ArmorClass::Mail;
    if (s == "plate") return ArmorClass::Plate;
    return ArmorClass::None;
}

ItemRarity VisItemRarityFromString(std::string_view s) {
    if (s == "uncommon") return ItemRarity::Uncommon;
    if (s == "rare") return ItemRarity::Rare;
    if (s == "epic") return ItemRarity::Epic;
    if (s == "legendary") return ItemRarity::Legendary;
    if (s == "mythic") return ItemRarity::Mythic;
    return ItemRarity::Common;
}

WeaponHandedness VisHandednessFromString(std::string_view s) {
    if (s == "one_hand") return WeaponHandedness::OneHand;
    if (s == "two_hand") return WeaponHandedness::TwoHand;
    if (s == "off_hand_shield") return WeaponHandedness::OffHandShield;
    return WeaponHandedness::None;
}

ArmorSlotVisual MakeItemArmorVisual(const ObjectDatabase& db, const std::string& itemId) {
    ArmorSlotVisual vis;
    if (itemId.empty() || !db.find(itemId)) return vis;
    vis.equipped = true;
    vis.itemId = itemId;
    vis.setId = ResolveStr(db, itemId, "set_id", "");
    vis.armorClass = VisArmorClassFromString(ResolveStr(db, itemId, "armor_class", "none"));
    vis.rarity = VisItemRarityFromString(ResolveStr(db, itemId, "rarity", "common"));
    vis.itemLevel = static_cast<int32_t>(ResolveInt(db, itemId, "item_level", 10));
    return vis;
}

ArmorSlotVisual* MutableArmorSlot(HeroArmorVisuals& av, std::string_view slot) {
    if (slot == "head") return &av.head;
    if (slot == "shoulder") return &av.shoulder;
    if (slot == "chest") return &av.chest;
    if (slot == "legs") return &av.legs;
    if (slot == "hands") return &av.hands;
    if (slot == "feet") return &av.feet;
    return nullptr;
}

bool IsPaperdollArmorSlot(std::string_view slot) {
    return slot == "head" || slot == "shoulder" || slot == "chest" ||
           slot == "legs" || slot == "hands" || slot == "feet";
}

// Resolve a standalone 3D model key for an item preview.
// Priority: explicit weapon_model / model_kind field -> ResolveWeaponAttachment(itemId,...) -> none.
std::string ResolveItemPreviewModelKey(const ObjectDatabase& db, const std::string& itemId) {
    const std::string wm = ResolveStr(db, itemId, "weapon_model", "");
    if (!wm.empty()) return wm;
    const std::string mk = ResolveStr(db, itemId, "model_kind", "");
    if (!mk.empty()) return mk;

    const std::string wtype = ResolveStr(db, itemId, "weapon_type", "");
    const std::string handed = ResolveStr(db, itemId, "weapon_handedness", "none");
    const std::string slot = ResolveStr(db, itemId, "equip_slot", "none");
    WeaponHandedness wh = VisHandednessFromString(handed);
    if (wh == WeaponHandedness::None) {
        if (handed == "shield" || handed == "off_hand") wh = WeaponHandedness::OffHandShield;
        else if (slot == "main_hand") wh = WeaponHandedness::OneHand;
    }
    if (handed == "off_hand" && slot != "main_hand") wh = WeaponHandedness::OffHandShield;
    WeaponType wt = ParseWeaponType(wtype);
    if (wt == WeaponType::None && (wh != WeaponHandedness::None || (!wtype.empty() && wtype != "none"))) {
        wt = InferWeaponTypeFromItem(itemId, ResolveStr(db, itemId, "name_key", ""), wh,
                                     static_cast<float>(ResolveFloat(db, itemId, "weapon_range_bonus", 0.0)));
    }
    WeaponAttachmentDescriptor desc;
    if (SceneRenderer::ResolveWeaponAttachment(itemId, wt, wh, slot == "off_hand", desc) && !desc.modelKey.empty()) {
        return desc.modelKey;
    }
    return "";
}

WeaponType ResolveItemWeaponType(const ObjectDatabase& db, const std::string& itemId, WeaponHandedness wh) {
    const std::string wtype = ResolveStr(db, itemId, "weapon_type", "");
    WeaponType wt = ParseWeaponType(wtype);
    if (wt == WeaponType::None && wh != WeaponHandedness::None && wh != WeaponHandedness::OffHandShield) {
        wt = InferWeaponTypeFromItem(itemId, ResolveStr(db, itemId, "name_key", ""), wh,
                                     static_cast<float>(ResolveFloat(db, itemId, "weapon_range_bonus", 0.0)));
    }
    return wt;
}

std::string PickPreviewHumanoidModelKind(SceneRenderer& renderer, const ObjectDatabase& db) {
    const std::string heroMk = ResolveStr(db, "unit.base.hero", "model_kind", "");
    const auto& hdModels = renderer.hdArtPack().models();
    if (!heroMk.empty() && hdModels.count(heroMk)) return heroMk;
    for (const char* cand : {"footman", "hero", "mage", "warrior", "paladin", "knight"}) {
        if (hdModels.count(cand)) return cand;
    }
    if (!hdModels.empty()) return hdModels.begin()->first;
    return heroMk.empty() ? std::string("footman") : heroMk;
}

struct ModelPreviewUiState {
    float tintRgb[3] = {1.0f, 1.0f, 1.0f};
    std::string tintOwnerId;
    bool weaponsUnsheathed = true;
    bool hideHelm = false;
    int animIdx = 0; // 0 Idle, 1 Move, 2 Attack, 3 Cast
    std::string mainHandItemId = "item.base.sword_1h";
    std::string offHandItemId;
    std::string baseModelKind; // empty = auto hero/footman
    std::string vfxKind = "proc_sheen";
    int vfxSchoolIdx = 1;
    int modePref = 0; // 0=auto, 1=standalone, 2=character
    std::string lastEquippedItemId;
    std::string quickSetId;
    std::map<std::string, std::string> setPreviewSlots; // armor slot key -> item proto id
};

ModelPreviewUiState& GetModelPreviewUiState() {
    static ModelPreviewUiState s_state;
    return s_state;
}

void DrawModelPreviewControlBar(EditorState& st, ModelPreviewUiState& ui, bool isCharacterMode) {
    ImGui::Checkbox("自动旋转##mpSpin", &st.modelPreviewAutoRotate);
    if (st.modelPreviewAutoRotate) {
        st.modelPreviewYaw += ImGui::GetIO().DeltaTime * 0.8f;
        if (st.modelPreviewYaw > kVisPreviewPi * 2.0f) st.modelPreviewYaw -= kVisPreviewPi * 2.0f;
    }
    float yawDeg = st.modelPreviewYaw * 180.0f / kVisPreviewPi;
    float pitchDeg = st.modelPreviewPitch * 180.0f / kVisPreviewPi;
    ImGui::SetNextItemWidth(190.0f);
    if (ImGui::SliderFloat("偏航角 yaw (°)##mpYaw", &yawDeg, -180.0f, 180.0f, "%.0f°")) {
        st.modelPreviewYaw = yawDeg * kVisPreviewPi / 180.0f;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    if (ImGui::SliderFloat("俯仰角 pitch (°)##mpPitch", &pitchDeg, -45.0f, 45.0f, "%.0f°")) {
        st.modelPreviewPitch = std::clamp(pitchDeg, -45.0f, 45.0f) * kVisPreviewPi / 180.0f;
    }
    ImGui::SetNextItemWidth(190.0f);
    ImGui::SliderFloat("缩放 zoom##mpZoom", &st.modelPreviewZoom, 0.6f, 1.6f, "%.2fx");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    ImGui::ColorEdit3("预览染色 tint##mpTint", ui.tintRgb, ImGuiColorEditFlags_NoInputs);

    if (isCharacterMode) {
        ImGui::Checkbox("手持武器 (取消为背挂/腰挂收刀)##mpSheath", &ui.weaponsUnsheathed);
        ImGui::SameLine();
        ImGui::Checkbox("隐藏头盔##mpHideHelm", &ui.hideHelm);
        static const char* kAnimLabels[] = {"Idle 待机", "Move 移动", "Attack 攻击", "Cast 施法"};
        ImGui::SetNextItemWidth(170.0f);
        ImGui::Combo("动作预览##mpAnim", &ui.animIdx, kAnimLabels, 4);
    }
}

// Tint -> color_hex writeback (via CommitField undo stack) and main-viewport one-shot VFX trigger.
void DrawModelPreviewExtraActions(EditorState& st, const std::string& oid, ModelPreviewUiState& ui) {
    if (ImGui::Button("重置旋转缩放##mpReset")) {
        st.modelPreviewYaw = 0.35f;
        st.modelPreviewPitch = 0.0f;
        st.modelPreviewZoom = 1.0f;
    }
    ImGui::SameLine();
    if (ImGui::Button("应用染色到 color_hex##mpApplyTint")) {
        auto* target = st.project.objectDb.find(oid);
        if (!target || target->readOnly) {
            st.visStatusMsg = "内置原型为只读，请先派生为自定义物品后再写入 color_hex。";
        } else {
            CommitField(st, oid, "color_hex", FormatHexColorRgb(ui.tintRgb), "应用预览染色 color_hex");
            st.visStatusMsg = "已将当前预览染色写入物品的 color_hex（支持撤销）。";
        }
    }
    HelpTooltip("把预览 tint 写回物品的 color_hex 字段（走撤销栈）");
    ImGui::SameLine();
    if (ImGui::Button("重置白色##mpWhite")) {
        ui.tintRgb[0] = ui.tintRgb[1] = ui.tintRgb[2] = 1.0f;
    }

    // One-shot spell VFX preview in the main 3D viewport around the current camera target.
    ImGui::SetNextItemWidth(165.0f);
    if (ImGui::BeginCombo("场景特效##mpVfxKind", ui.vfxKind.c_str())) {
        for (const char* vk : {"proc_sheen", "frost_nova", "fire_storm", "arcane_explosion", "thunder_clap", "pyroblast", "shadow_nova"}) {
            if (ImGui::Selectable(vk, ui.vfxKind == vk)) ui.vfxKind = vk;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    static const char* kSchoolNames[] = {"物理", "冰霜", "火焰", "自然", "暗影", "奥术"};
    ImGui::SetNextItemWidth(85.0f);
    ImGui::Combo("系别##mpVfxSchool", &ui.vfxSchoolIdx, kSchoolNames, 6);
    ImGui::SameLine();
    if (ImGui::Button("在主视口播放特效##mpPlayVfx")) {
        static const DamageSchool kSchools[] = {
            DamageSchool::Physical, DamageSchool::Frost, DamageSchool::Fire,
            DamageSchool::Nature, DamageSchool::Shadow, DamageSchool::Arcane
        };
        const DamageSchool school = kSchools[std::clamp(ui.vfxSchoolIdx, 0, 5)];
        st.renderer.playPreviewVfx(ui.vfxKind, st.camera.target, school, 3.0f);
        st.visStatusMsg = "已在主 3D 视口相机焦点处触发特效：" + ui.vfxKind;
    }
}

void DrawTryOnItemCombo(EditorState& st, const char* label, std::string& selectedId, bool shieldOrOffhand) {
    auto& db = st.project.objectDb;
    std::string curLabel = selectedId.empty() ? "<无>" : (ResolveDisplayName(db, selectedId) + " (" + selectedId + ")");
    ImGui::SetNextItemWidth(265.0f);
    if (ImGui::BeginCombo(label, curLabel.c_str())) {
        if (ImGui::Selectable("<无>", selectedId.empty())) selectedId.clear();
        for (const auto* it : db.listByKind("item")) {
            const std::string wtype = ResolveStr(db, it->id, "weapon_type", "");
            const std::string handed = ResolveStr(db, it->id, "weapon_handedness", "none");
            const std::string slot = ResolveStr(db, it->id, "equip_slot", "none");
            const bool isShield = (handed == "off_hand_shield");
            const bool isWeapon = !wtype.empty() && wtype != "none" && handed != "off_hand_shield";
            const bool isFocus = (slot == "off_hand" && handed == "none");
            bool match = false;
            if (!shieldOrOffhand) {
                match = isWeapon;
            } else {
                match = isShield || (isWeapon && handed == "one_hand") || isFocus;
            }
            if (!match) continue;
            std::string txt = std::format("{}  ({})##{}", ResolveDisplayName(db, it->id), WeaponTypeLabelZh(wtype), it->id);
            if (ImGui::Selectable(txt.c_str(), selectedId == it->id)) selectedId = it->id;
        }
        ImGui::EndCombo();
    }
}


// Fixed single-preview 3D panel for the Item tab. Standalone previews use modelPreviewTextureId()
// and character try-on uses characterPreviewTextureId(), so the two FBOs never overwrite each other.
void DrawItemModelTryOnPanel(EditorState& st, const ObjectRecord& rec) {
    if (!ImGui::CollapsingHeader("3D 外观与角色试穿预览", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto& db = st.project.objectDb;
    ModelPreviewUiState& ui = GetModelPreviewUiState();
    if (ui.tintOwnerId != rec.id) {
        ui.tintOwnerId = rec.id;
        const std::string ch = ResolveStr(db, rec.id, "color_hex", "");
        if (!ch.empty() && ch[0] == '#') {
            Color4 c = ObjectDatabase::ParseHexColor(ch);
            ui.tintRgb[0] = c.r; ui.tintRgb[1] = c.g; ui.tintRgb[2] = c.b;
        } else {
            ui.tintRgb[0] = ui.tintRgb[1] = ui.tintRgb[2] = 1.0f;
        }
    }

    const std::string slot = ResolveStr(db, rec.id, "equip_slot", "none");
    const std::string wtype = ResolveStr(db, rec.id, "weapon_type", "");
    const std::string wmodel = ResolveStr(db, rec.id, "weapon_model", "");
    const std::string mkind = ResolveStr(db, rec.id, "model_kind", "");
    const std::string armorStr = ResolveStr(db, rec.id, "armor_class", "none");

    const bool isWeapon = (wtype != "" && wtype != "none") || !wmodel.empty();
    const bool isArmor = (!isWeapon && IsPaperdollArmorSlot(slot)) || armorStr != "none";

    st.modelPreviewPhase += ImGui::GetIO().DeltaTime;

    ImGui::SetNextItemWidth(230.0f);
    ImGui::Combo("预览模式##itemPrevMode", &ui.modePref,
                 "自动（按物品类型）\0独立 3D 模型\0英雄角色试穿\0");

    bool wantStandalone = false;
    bool wantCharacter = false;
    if (ui.modePref == 1) wantStandalone = true;
    else if (ui.modePref == 2) wantCharacter = true;
    else {
        wantStandalone = isWeapon || !mkind.empty() || !wmodel.empty();
        wantCharacter = isArmor;
    }

    // Equip whole set dropdown (fills matching armorVisuals slots from set members).
    if (wantCharacter || isArmor || isWeapon) {
        ImGui::PushID("ItemTryOnSet");
        auto sets = db.listByKind("set");
        const std::string curSetLabel = ui.quickSetId.empty() ? "<选择套装一键穿戴>" : ResolveDisplayName(db, ui.quickSetId);
        ImGui::SetNextItemWidth(230.0f);
        if (ImGui::BeginCombo("快速穿戴套装##mpSet", curSetLabel.c_str())) {
            for (const auto* s : sets) {
                if (ImGui::Selectable((ResolveDisplayName(db, s->id) + "##" + s->id).c_str(), ui.quickSetId == s->id)) {
                    ui.quickSetId = s->id;
                    int filled = 0;
                    for (const auto* it : db.listByKind("item")) {
                        if (ResolveStr(db, it->id, "set_id", "") != s->id) continue;
                        const std::string islot = ResolveStr(db, it->id, "equip_slot", "none");
                        if (IsPaperdollArmorSlot(islot)) {
                            ui.setPreviewSlots[islot] = it->id;
                            ++filled;
                        }
                    }
                    st.visStatusMsg = std::format("已将套装「{}」的 {} 个护甲部件填入角色试穿。", ResolveDisplayName(db, s->id), filled);
                    if (!wantCharacter) ui.modePref = 2;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("卸下套装部件##mpClearSet")) {
            ui.setPreviewSlots.clear();
        }
        HelpTooltip("从 ObjectDB 的 set 原型中选择一套，将其成员装备（set_id 匹配且部位属于头/肩/胸/腿/手/脚）填入纸娃娃对应槽位。");
        ImGui::PopID();
    }

    // Sync current item into its matching paperdoll slot (armor) or weapon hand slot on selection change.
    if (ui.lastEquippedItemId != rec.id) {
        ui.lastEquippedItemId = rec.id;
        if (IsPaperdollArmorSlot(slot)) {
            ui.setPreviewSlots[slot] = rec.id;
        } else if (isWeapon) {
            const std::string handed = ResolveStr(db, rec.id, "weapon_handedness", "none");
            if (handed == "off_hand_shield" || slot == "off_hand") ui.offHandItemId = rec.id;
            else ui.mainHandItemId = rec.id;
        }
    }

    Color4 tint{ui.tintRgb[0], ui.tintRgb[1], ui.tintRgb[2], 1.0f};
    if (wantStandalone) {
        const std::string previewKey = ResolveItemPreviewModelKey(db, rec.id);
        if (previewKey.empty()) {
            ImGui::TextDisabled("该物品为纯属性/消耗品，无 3D 模型（左侧高清物品图标与属性卡已可预览外观）。");
            DrawModelPreviewControlBar(st, ui, false);
            DrawModelPreviewExtraActions(st, rec.id, ui);
            return;
        }
        st.renderer.renderModelPreview(previewKey, st.modelPreviewYaw, st.modelPreviewPitch, st.modelPreviewZoom,
                                       tint, 200, 220);
        ImGui::BeginGroup();
        DrawModelPreviewImage(st.renderer, 200.0f, 220.0f);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            const ImVec2 md = ImGui::GetIO().MouseDelta;
            st.modelPreviewYaw += md.x * 0.012f;
            st.modelPreviewPitch = std::clamp(st.modelPreviewPitch + md.y * 0.008f, -0.785f, 0.785f);
        }
        ImGui::TextDisabled("模型键: %s", previewKey.c_str());
        ImGui::TextDisabled("%s", st.renderer.previewHasHdModel(previewKey) ? "HD PBR 模型已加载" : "未命中 HD 模型缓存（检查模型键或使用程序回退）");
        ImGui::EndGroup();
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::BeginGroup();
        DrawModelPreviewControlBar(st, ui, false);
        ImGui::EndGroup();
        DrawModelPreviewExtraActions(st, rec.id, ui);
        return;
    }

    if (wantCharacter) {
        CharacterPreviewParams cp;
        cp.modelKind = !ui.baseModelKind.empty() ? ui.baseModelKind : PickPreviewHumanoidModelKind(st.renderer, db);
        cp.protoId = "unit.base.hero";
        cp.tint = tint;
        static constexpr AnimState kAnims[4] = {AnimState::Idle, AnimState::Move, AnimState::Attack, AnimState::Cast};
        cp.anim = kAnims[std::clamp(ui.animIdx, 0, 3)];
        cp.animPhaseSec = st.modelPreviewPhase;
        cp.yawRad = st.modelPreviewYaw;
        cp.zoom = st.modelPreviewZoom;
        cp.useHdArt = true;
        cp.isHero = true;
        cp.weaponVisualKind = 0;
        cp.hasEquipmentSlots = true;

        if (!ui.mainHandItemId.empty() && db.find(ui.mainHandItemId)) {
            cp.mainHandHandedness = VisHandednessFromString(ResolveStr(db, ui.mainHandItemId, "weapon_handedness", "none"));
            if (cp.mainHandHandedness == WeaponHandedness::None) cp.mainHandHandedness = WeaponHandedness::OneHand;
            cp.mainHandWeaponType = ResolveItemWeaponType(db, ui.mainHandItemId, cp.mainHandHandedness);
            cp.mainHandItemId = ui.mainHandItemId;
        }
        if (!ui.offHandItemId.empty() && db.find(ui.offHandItemId)) {
            cp.offHandHandedness = VisHandednessFromString(ResolveStr(db, ui.offHandItemId, "weapon_handedness", "none"));
            cp.offHandWeaponType = ResolveItemWeaponType(db, ui.offHandItemId, cp.offHandHandedness);
            cp.offHandItemId = ui.offHandItemId;
            cp.hasShield = (cp.offHandHandedness == WeaponHandedness::OffHandShield);
        } else {
            cp.offHandWeaponType = WeaponType::None;
            cp.offHandHandedness = WeaponHandedness::None;
            cp.offHandItemId.clear();
            cp.hasShield = false;
        }
        cp.weaponsUnsheathed = ui.weaponsUnsheathed;
        cp.hideHelm = ui.hideHelm;

        auto assignArmor = [&](const char* slotKey, ArmorSlotVisual& outSlot) {
            auto it = ui.setPreviewSlots.find(slotKey);
            if (it != ui.setPreviewSlots.end() && !it->second.empty()) outSlot = MakeItemArmorVisual(db, it->second);
        };
        assignArmor("head", cp.armorVisuals.head);
        assignArmor("shoulder", cp.armorVisuals.shoulder);
        assignArmor("chest", cp.armorVisuals.chest);
        assignArmor("legs", cp.armorVisuals.legs);
        assignArmor("hands", cp.armorVisuals.hands);
        assignArmor("feet", cp.armorVisuals.feet);
        // Always reflect the currently edited armor item on its slot.
        if (IsPaperdollArmorSlot(slot)) {
            if (auto* target = MutableArmorSlot(cp.armorVisuals, slot)) *target = MakeItemArmorVisual(db, rec.id);
        }

        st.renderer.renderCharacterPreview(cp, 260, 320);
        ImGui::BeginGroup();
        DrawPreviewTextureImage(st.renderer, st.renderer.characterPreviewTextureId(), 260.0f, 320.0f);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            st.modelPreviewYaw += ImGui::GetIO().MouseDelta.x * 0.012f;
        }
        ImGui::TextDisabled("角色模型: %s · 主手 %s", cp.modelKind.c_str(), WeaponTypeNameZh(cp.mainHandWeaponType));
        ImGui::EndGroup();
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::BeginGroup();
        DrawModelPreviewControlBar(st, ui, true);

        ImGui::SetNextItemWidth(265.0f);
        if (ImGui::BeginCombo("角色基础模型##mpBaseBody", cp.modelKind.c_str())) {
            for (const auto& [mk, _] : st.renderer.hdArtPack().models()) {
                if (ImGui::Selectable(mk.c_str(), ui.baseModelKind == mk)) ui.baseModelKind = mk;
            }
            ImGui::EndCombo();
        }
        DrawTryOnItemCombo(st, "主手武器试穿##mpMh", ui.mainHandItemId, false);
        DrawTryOnItemCombo(st, "副手/盾牌试穿##mpOh", ui.offHandItemId, true);
        ImGui::EndGroup();
        DrawModelPreviewExtraActions(st, rec.id, ui);
        return;
    }

    const std::string fallbackKey = ResolveItemPreviewModelKey(db, rec.id);
    if (!fallbackKey.empty()) {
        st.renderer.renderModelPreview(fallbackKey, st.modelPreviewYaw, st.modelPreviewPitch, st.modelPreviewZoom,
                                       tint, 200, 220);
        DrawModelPreviewImage(st.renderer, 200.0f, 220.0f);
        if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            st.modelPreviewYaw += ImGui::GetIO().MouseDelta.x * 0.012f;
        }
        ImGui::TextDisabled("模型键: %s", fallbackKey.c_str());
    } else {
        ImGui::TextDisabled("该物品为纯属性/消耗品，无 3D 模型。");
        if (ImGui::Button("切换为英雄角色试穿##mpForceChar")) ui.modePref = 2;
    }
    DrawModelPreviewControlBar(st, ui, false);
    DrawModelPreviewExtraActions(st, rec.id, ui);
}

void DrawWowItemCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string kind = ResolveStr(db, rec.id, "item_kind", "equipment");
    const std::string rarity = ResolveStr(db, rec.id, "rarity", "common");
    const auto& rInfo = FindRarityInfo(rarity);
    const int iLvl = static_cast<int>(ResolveInt(db, rec.id, "item_level", 10));
    const std::string slot = ResolveStr(db, rec.id, "equip_slot", "none");
    const std::string armor = ResolveStr(db, rec.id, "armor_class", "none");
    const std::string handed = ResolveStr(db, rec.id, "weapon_handedness", "none");
    const std::string cls = ResolveStr(db, rec.id, "class_restriction", "");
    const std::string setId = ResolveStr(db, rec.id, "set_id", "");

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.045f, 0.052f, 0.078f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Border, rInfo.col);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.8f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 7.0f);
    ImGui::BeginChild("WowItemCardBox", ImVec2(0, 0), true);

    // Header: Icon + Name + iLvl
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 ip0 = ImGui::GetCursorScreenPos();
    constexpr float kIc = 48.0f;
    dl->AddRectFilled(ip0, ImVec2(ip0.x + kIc, ip0.y + kIc), IM_COL32(14, 14, 18, 245), 5.0f);
    if (uint64_t tex = st.renderer.getHdItemIconTexture(rec.id)) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                            ImVec2(ip0.x + 2, ip0.y + 2), ImVec2(ip0.x + kIc - 2, ip0.y + kIc - 2),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
    }
    dl->AddRect(ip0, ImVec2(ip0.x + kIc, ip0.y + kIc), rInfo.col32, 5.0f, 0, 2.0f);
    ImGui::Dummy(ImVec2(kIc, kIc));
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::BeginGroup();
    ImGui::TextColored(rInfo.col, "%s", disp.c_str());
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "物品等级 %d  |  %s", iLvl, rInfo.zh);
    ImGui::TextDisabled("%s%s",
                        kind == "consumable" ? "消耗品" : (kind == "material" ? "材料" : SlotLabelZh(slot)),
                        (armor != "none" && !armor.empty()) ? (std::string(" · ") + ArmorLabelZh(armor)).c_str() : "");
    ImGui::EndGroup();

    ImGui::Separator();

    // Weapon Damage & DPS
    const std::string weaponType = ResolveStr(db, rec.id, "weapon_type", "");
    double minD = ResolveFloat(db, rec.id, "weapon_min_dmg", 0.0);
    double maxD = ResolveFloat(db, rec.id, "weapon_max_dmg", 0.0);
    double aspd = ResolveFloat(db, rec.id, "weapon_attack_speed", 0.0);
    double rangeBonus = ResolveFloat(db, rec.id, "weapon_range_bonus", 0.0);
    if (maxD > 0.01 || !weaponType.empty()) {
        if (handed != "none" && !weaponType.empty()) {
            ImGui::Text("%s · %s", HandedLabelZh(handed), WeaponTypeLabelZh(weaponType));
        } else if (handed != "none") {
            ImGui::Text("%s", HandedLabelZh(handed));
        } else if (!weaponType.empty()) {
            ImGui::Text("%s", WeaponTypeLabelZh(weaponType));
        }
        if (maxD > 0.01) {
            ImGui::Text("%.0f - %.0f 伤害", minD, maxD);
            if (aspd > 0.01) {
                double dps = 0.5 * (minD + maxD) / aspd;
                ImGui::SameLine();
                ImGui::TextDisabled("  攻速 %.2f秒/次", aspd);
                ImGui::TextColored(ImVec4(0.95f, 0.92f, 0.72f, 1.0f), "(每秒伤害 %.1f)", dps);
            }
        }
        if (rangeBonus > 0.01) {
            ImGui::TextColored(ImVec4(0.68f, 0.88f, 1.0f, 1.0f), "攻击距离 +%.1f 码", rangeBonus);
        }
    }

    // Block / Armor
    double blkCh = ResolveFloat(db, rec.id, "block_chance", 0.0);
    double blkVal = ResolveFloat(db, rec.id, "block_value", 0.0);
    if (blkCh > 0.001 || blkVal > 0.01) {
        ImGui::Text("格挡几率 +%.1f%%  格挡值 %.0f", blkCh * 100.0, blkVal);
    }

    // Primary stats (white) then Secondary stats (green)
    for (const auto& sp : kItemStatSpecs) {
        if (!sp.isPrimary) continue;
        double val = ResolveFloat(db, rec.id, sp.key, 0.0);
        if (val > 0.001) ImGui::Text("+%.0f %s", val, sp.label);
    }
    for (const auto& sp : kItemStatSpecs) {
        if (sp.isPrimary) continue;
        double val = ResolveFloat(db, rec.id, sp.key, 0.0);
        if (val > 0.0001) {
            if (sp.isPct) ImGui::TextColored(ImVec4(0.24f, 0.96f, 0.36f, 1.0f), "装备：提高%s %.1f%%", sp.label, val * 100.0);
            else ImGui::TextColored(ImVec4(0.24f, 0.96f, 0.36f, 1.0f), "装备：提高%s %.0f 点", sp.label, val);
        }
    }
    const int bonusWs = static_cast<int>(ResolveInt(db, rec.id, "bonus_weapon_skill", 0));
    const std::string bonusWsType = ResolveStr(db, rec.id, "bonus_weapon_skill_type", "");
    if (bonusWs != 0) {
        ImGui::TextColored(ImVec4(0.24f, 0.96f, 0.36f, 1.0f), "装备：提高%s武器技能 %+d",
                           WeaponTypeLabelZh(bonusWsType, true), bonusWs);
    }
    const std::string grantAb = ResolveStr(db, rec.id, "grant_ability_id", "");
    if (!grantAb.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.30f, 1.0f), "装备：解锁武器技能 [%s]",
                           ResolveDisplayName(db, grantAb).c_str());
    }

    // Consumable / Special effects
    double healUse = ResolveFloat(db, rec.id, "heal_on_use", 0.0);
    double manaUse = ResolveFloat(db, rec.id, "mana_on_use", 0.0);
    std::string useBuff = ResolveStr(db, rec.id, "use_buff", "");
    std::string teachMount = ResolveStr(db, rec.id, "teaches_mount", "");
    std::string teachGlyph = ResolveStr(db, rec.id, "teaches_glyph", "");
    std::string sockRune = ResolveStr(db, rec.id, "socket_rune", "");
    if (healUse > 0.01) ImGui::TextColored(ImVec4(0.26f, 0.96f, 0.42f, 1.0f), "使用：立即恢复 %.0f 点生命值", healUse);
    if (manaUse > 0.01) ImGui::TextColored(ImVec4(0.32f, 0.74f, 1.0f, 1.0f), "使用：立即恢复 %.0f 点法力值", manaUse);
    if (!useBuff.empty()) ImGui::TextColored(ImVec4(0.30f, 0.94f, 0.56f, 1.0f), "使用：获得状态 [%s]", ResolveDisplayName(db, useBuff).c_str());
    if (!teachMount.empty()) ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.30f, 1.0f), "使用：学会召唤坐骑 [%s]", ResolveDisplayName(db, teachMount).c_str());
    if (!teachGlyph.empty()) ImGui::TextColored(ImVec4(0.76f, 0.58f, 1.0f, 1.0f), "使用：领悟雕文 [%s]", ResolveDisplayName(db, teachGlyph).c_str());
    if (!sockRune.empty()) ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f), "镶嵌：附带符文 [%s]", ResolveDisplayName(db, sockRune).c_str());

    // Rune Sockets
    int sockets = static_cast<int>(ResolveInt(db, rec.id, "rune_sockets", 0));
    if (kind == "equipment" && sockets > 0) {
        ImGui::Spacing();
        ImGui::TextDisabled("符文插槽:");
        for (int s = 0; s < std::min(sockets, 3); ++s) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.42f, 0.76f, 0.98f, 1.0f), "◇");
        }
    }

    // Class Restriction
    if (!cls.empty()) {
        const auto& ci = FindClassInfo(cls);
        ImGui::Spacing();
        ImGui::TextColored(ci.col, "职业限定：%s", ci.zh);
    }

    // Reputation Gate
    std::string reqFac = ResolveStr(db, rec.id, "req_faction", "");
    std::string reqStand = ResolveStr(db, rec.id, "req_standing_min", "");
    if (!reqFac.empty()) {
        ob::ReputationStanding rs{};
        bool hasStand = ob::ReputationStandingParseKey(reqStand, &rs);
        ImVec4 col = hasStand ? StandingColor(rs) : ImVec4(0.92f, 0.78f, 0.36f, 1.0f);
        ImGui::TextColored(col, "需要声望：%s%s%s",
                           ResolveDisplayName(db, reqFac).c_str(),
                           hasStand ? " - " : "",
                           hasStand ? ob::ReputationStandingNameZh(rs) : "");
    }

    // Set Bonus Preview
    if (!setId.empty() && db.find(setId)) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.36f, 1.0f), "套装：%s", ResolveDisplayName(db, setId).c_str());
        double p2hp = ResolveFloat(db, setId, "pieces_2_hp", 0.0);
        double p2ap = ResolveFloat(db, setId, "pieces_2_attack_power", 0.0);
        double p2sp = ResolveFloat(db, setId, "pieces_2_spell_damage", 0.0);
        double p2h  = ResolveFloat(db, setId, "pieces_2_haste", 0.0);
        double p2sh = ResolveFloat(db, setId, "pieces_2_spell_haste", 0.0);
        double p2res = ResolveFloat(db, setId, "pieces_2_resilience", 0.0);
        double p4dmg = ResolveFloat(db, setId, "pieces_4_dmg_pct", 0.0);
        double p4h   = ResolveFloat(db, setId, "pieces_4_haste", 0.0);
        double p4sh  = ResolveFloat(db, setId, "pieces_4_spell_haste", 0.0);
        double p4res = ResolveFloat(db, setId, "pieces_4_resilience", 0.0);
        double p6dmg = ResolveFloat(db, setId, "pieces_6_dmg_pct", 0.0);
        double p6h   = ResolveFloat(db, setId, "pieces_6_haste", 0.0);
        double p6sh  = ResolveFloat(db, setId, "pieces_6_spell_haste", 0.0);
        double p6res = ResolveFloat(db, setId, "pieces_6_resilience", 0.0);
        if (p2hp > 0 || p2ap > 0 || p2sp > 0 || p2h > 0.001 || p2sh > 0.001 || p2res > 0.001) {
            std::string s2 = "  (2) 件：";
            if (p2hp > 0) s2 += std::format("生命+{:.0f} ", p2hp);
            if (p2ap > 0) s2 += std::format("攻强+{:.0f} ", p2ap);
            if (p2sp > 0) s2 += std::format("法强+{:.0f} ", p2sp);
            if (p2h > 0.001) s2 += std::format("全急速+{:.0f}% ", p2h * 100.0);
            if (p2sh > 0.001) s2 += std::format("法术急速+{:.0f}% ", p2sh * 100.0);
            if (p2res > 0.001) s2 += std::format("PvP韧性+{:.1f}% ", p2res * 100.0);
            ImGui::TextDisabled("%s", s2.c_str());
        }
        if (p4dmg > 0.001 || p4h > 0.001 || p4sh > 0.001 || p4res > 0.001) {
            std::string s4 = "  (4) 件：";
            if (p4dmg > 0.001) s4 += std::format("全伤害+{:.0f}% ", p4dmg * 100.0);
            if (p4h > 0.001) s4 += std::format("全急速+{:.0f}% ", p4h * 100.0);
            if (p4sh > 0.001) s4 += std::format("法术急速+{:.0f}% ", p4sh * 100.0);
            if (p4res > 0.001) s4 += std::format("PvP韧性+{:.1f}% ", p4res * 100.0);
            ImGui::TextDisabled("%s", s4.c_str());
        }
        if (p6dmg > 0.001 || p6h > 0.001 || p6sh > 0.001 || p6res > 0.001) {
            std::string s6 = "  (6) 件：";
            if (p6dmg > 0.001) s6 += std::format("全伤害+{:.0f}% ", p6dmg * 100.0);
            if (p6h > 0.001) s6 += std::format("全急速+{:.0f}% ", p6h * 100.0);
            if (p6sh > 0.001) s6 += std::format("法术急速+{:.0f}% ", p6sh * 100.0);
            if (p6res > 0.001) s6 += std::format("PvP韧性+{:.1f}% ", p6res * 100.0);
            ImGui::TextDisabled("%s", s6.c_str());
        }
    }

    // Economy & Stack
    ImGui::Spacing();
    ImGui::Separator();
    int gold = static_cast<int>(ResolveInt(db, rec.id, "gold_cost", 0));
    int lumber = static_cast<int>(ResolveInt(db, rec.id, "lumber_cost", 0));
    int maxStack = static_cast<int>(ResolveInt(db, rec.id, "max_stack", 1));
    ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.24f, 1.0f), "售价: %d 金币", gold);
    if (lumber > 0) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.45f, 0.86f, 0.45f, 1.0f), " %d 木材", lumber);
    }
    if (maxStack > 1) {
        ImGui::SameLine();
        ImGui::TextDisabled(" | 堆叠上限 %d", maxStack);
    }

    ImGui::Spacing();
    if (ImGui::Button("设为 3D 视口物品摆放笔刷", ImVec2(-1, 0))) {
        st.placeItemProto = rec.id;
        st.activeTool = ViewportTool::PlaceItem;
        st.visStatusMsg = "已切换为地面物品摆放笔刷: " + disp;
    }
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "item", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawItemVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allItems = db.listByKind("item");

    // Top Filter Bar
    ImGui::SetNextItemWidth(165.0f);
    ImGui::InputTextWithHint("##VisItemSearch", "搜索物品名/ID...", st.visItemSearchBuf, sizeof(st.visItemSearchBuf));
    ImGui::SameLine();
    static const char* kKindOpts[] = {"全部类型", "装备", "消耗品", "材料"};
    ImGui::SetNextItemWidth(92.0f);
    ImGui::Combo("##VisItemKind", &st.visItemKindFilter, kKindOpts, 4);
    ImGui::SameLine();
    // Rarity filter pills
    if (ImGui::SmallButton(st.visItemRarityFilter == -1 ? "[全部品质]" : "全部品质")) st.visItemRarityFilter = -1;
    for (int i = 0; i < kRarityCount; ++i) {
        ImGui::SameLine(0.0f, 3.0f);
        bool act = (st.visItemRarityFilter == i);
        ImGui::PushStyleColor(ImGuiCol_Text, kRarityList[i].col);
        if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.28f, 0.36f, 1.0f));
        if (ImGui::SmallButton(kRarityList[i].zh)) st.visItemRarityFilter = act ? -1 : i;
        if (act) ImGui::PopStyleColor();
        ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(98.0f);
    if (ImGui::BeginCombo("##VisSlotFilter", st.visItemSlotFilter == 0 ? "全部部位" : kSlotList[st.visItemSlotFilter].zh)) {
        if (ImGui::Selectable("全部部位", st.visItemSlotFilter == 0)) st.visItemSlotFilter = 0;
        for (int i = 1; i < kSlotCount; ++i) {
            if (ImGui::Selectable(kSlotList[i].zh, st.visItemSlotFilter == i)) st.visItemSlotFilter = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建物品")) {
        std::string baseId = !st.visSelectedItemId.empty() && db.find(st.visSelectedItemId)
                           ? st.visSelectedItemId
                           : (allItems.empty() ? "" : allItems.front()->id);
        if (!baseId.empty()) {
            std::string newId = DeriveCustomObject(st, baseId, "item.custom.gear", "新自定义装备");
            if (!newId.empty()) st.visSelectedItemId = newId;
        }
    }
    ImGui::Separator();

    // Filter items
    std::vector<const ObjectRecord*> filtered;
    filtered.reserve(allItems.size());
    for (const auto* rec : allItems) {
        std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visItemSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visItemSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visItemSearchBuf)) continue;
        std::string ik = ResolveStr(db, rec->id, "item_kind", "equipment");
        if (st.visItemKindFilter == 1 && ik != "equipment") continue;
        if (st.visItemKindFilter == 2 && ik != "consumable") continue;
        if (st.visItemKindFilter == 3 && ik != "material") continue;
        if (st.visItemRarityFilter >= 0 && ResolveStr(db, rec->id, "rarity", "common") != kRarityList[st.visItemRarityFilter].key) continue;
        if (st.visItemSlotFilter > 0) {
            const std::string itemSlot = ResolveStr(db, rec->id, "equip_slot", "none");
            const std::string filterSlot = kSlotList[st.visItemSlotFilter].key;
            const bool ringAlias = (filterSlot == "ring" && itemSlot == "ring1");
            if (itemSlot != filterSlot && !ringAlias) continue;
        }
        filtered.push_back(rec);
    }

    if (st.visSelectedItemId.empty() || !db.find(st.visSelectedItemId) || db.find(st.visSelectedItemId)->kind != "item") {
        if (!filtered.empty()) st.visSelectedItemId = filtered.front()->id;
        else if (!allItems.empty()) st.visSelectedItemId = allItems.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.34f, 220.0f, 340.0f);
    const float cardW = std::clamp(availW * 0.28f, 230.0f, 310.0f);

    // Left: Visual Item Gallery List
    ImGui::BeginChild("ItemGalleryPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 件物品", filtered.size(), allItems.size());
    ImGui::Separator();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(filtered.size()), 46.0f);
    while (clipper.Step()) {
        for (int idx = clipper.DisplayStart; idx < clipper.DisplayEnd; ++idx) {
            const ObjectRecord* rec = filtered[static_cast<std::size_t>(idx)];
            const std::string disp = ResolveDisplayName(db, rec->id);
            const auto& rInfo = FindRarityInfo(ResolveStr(db, rec->id, "rarity", "common"));
            const int iLvl = static_cast<int>(ResolveInt(db, rec->id, "item_level", 10));
            const std::string slot = ResolveStr(db, rec->id, "equip_slot", "none");
            const bool selected = (rec->id == st.visSelectedItemId);

            ImGui::PushID(rec->id.c_str());
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            float rowW = ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable("##itrow", selected, 0, ImVec2(rowW, 42.0f))) {
                st.visSelectedItemId = rec->id;
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (uint64_t tex = st.renderer.getHdItemIconTexture(rec->id)) {
                dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                    ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
            }
            dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), rInfo.col32, 4.0f, 0, 1.5f);
            dl->AddText(ImVec2(p0.x + 46, p0.y + 4), rInfo.col32, disp.c_str());
            std::string sub = std::format("iLvl {} · {} · {}", iLvl, SlotLabelZh(slot), rec->readOnly ? "原型" : "自定义");
            dl->AddText(ImVec2(p0.x + 46, p0.y + 22), IM_COL32(165, 175, 190, 210), sub.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Live WoW Item Card Preview
    ImGui::BeginChild("ItemPreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedItemId); rec && rec->kind == "item") {
        DrawWowItemCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Grouped Visual Property Editor
    ImGui::BeginChild("ItemPropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedItemId); rec && rec->kind == "item") {
        DrawItemModelTryOnPanel(st, *rec);
        ImGui::Separator();
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义物品", ImVec2(-1, 0))) {
                std::string newId = DeriveCustomObject(st, rec->id, "item.custom.gear");
                if (!newId.empty()) st.visSelectedItemId = newId;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }

        ImGui::BeginDisabled(rec->readOnly);

        std::string disp = ResolveDisplayName(db, rec->id);
        ImGui::SetNextItemWidth(-1);
        if (VisInputStdString("##ItemDispName", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
            if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
        }
        HelpTooltip("按回车保存物品显示名称");

        // Rarity color selector buttons
        std::string rarity = ResolveStr(db, rec->id, "rarity", "common");
        for (int i = 0; i < kRarityCount; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 3.0f);
            bool cur = (rarity == kRarityList[i].key);
            ImGui::PushStyleColor(ImGuiCol_Text, kRarityList[i].col);
            if (cur) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.30f, 0.40f, 1.0f));
            if (ImGui::SmallButton((std::string(kRarityList[i].zh) + "##ir").c_str())) {
                CommitField(st, rec->id, "rarity", std::string(kRarityList[i].key), "修改物品稀有度");
            }
            if (cur) ImGui::PopStyleColor();
            ImGui::PopStyleColor();
        }

        if (ImGui::CollapsingHeader("基础分类与经济", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string ik = ResolveStr(db, rec->id, "item_kind", "equipment");
            const char* ikZh = (ik == "consumable") ? "消耗品" : (ik == "material" ? "材料" : "装备");
            if (ImGui::BeginCombo("物品类型", ikZh)) {
                if (ImGui::Selectable("装备", ik == "equipment")) CommitField(st, rec->id, "item_kind", std::string("equipment"));
                if (ImGui::Selectable("消耗品", ik == "consumable")) CommitField(st, rec->id, "item_kind", std::string("consumable"));
                if (ImGui::Selectable("材料", ik == "material")) CommitField(st, rec->id, "item_kind", std::string("material"));
                ImGui::EndCombo();
            }

            std::string slot = ResolveStr(db, rec->id, "equip_slot", "none");
            if (ImGui::BeginCombo("装备部位", SlotLabelZh(slot))) {
                for (int i = 0; i < kSlotCount; ++i) {
                    if (ImGui::Selectable(kSlotList[i].zh, slot == kSlotList[i].key)) {
                        CommitField(st, rec->id, "equip_slot", std::string(kSlotList[i].key));
                    }
                }
                ImGui::EndCombo();
            }

            std::string armor = ResolveStr(db, rec->id, "armor_class", "none");
            if (ImGui::BeginCombo("护甲材质", ArmorLabelZh(armor))) {
                for (const auto& a : kArmorList) {
                    if (ImGui::Selectable(a.zh, armor == a.key)) CommitField(st, rec->id, "armor_class", std::string(a.key));
                }
                ImGui::EndCombo();
            }

            std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
            if (ImGui::BeginCombo("职业限定", FindClassInfo(cls).zh)) {
                for (int i = 0; i < kClassCount; ++i) {
                    if (ImGui::Selectable(kClassList[i].zh, cls == kClassList[i].key)) {
                        CommitField(st, rec->id, "class_restriction", std::string(kClassList[i].key));
                    }
                }
                ImGui::EndCombo();
            }

            int iLvl = static_cast<int>(ResolveInt(db, rec->id, "item_level", 10));
            if (ImGui::SliderInt("物品等级 (iLvl)", &iLvl, 1, 100)) CommitField(st, rec->id, "item_level", static_cast<int64_t>(iLvl));

            int gold = static_cast<int>(ResolveInt(db, rec->id, "gold_cost", 150));
            if (ImGui::InputInt("金币价格", &gold, 10, 100)) {
                CommitField(st, rec->id, "gold_cost", static_cast<int64_t>(std::max(0, gold)));
            }
            int sockets = static_cast<int>(ResolveInt(db, rec->id, "rune_sockets", 0));
            if (ImGui::SliderInt("符文插槽数", &sockets, 0, 3)) CommitField(st, rec->id, "rune_sockets", static_cast<int64_t>(sockets));
        }

        if (ImGui::CollapsingHeader("武器伤害与格挡")) {
            std::string handed = ResolveStr(db, rec->id, "weapon_handedness", "none");
            if (ImGui::BeginCombo("握持方式", HandedLabelZh(handed))) {
                for (const auto& h : kHandedList) {
                    if (ImGui::Selectable(h.zh, handed == h.key)) CommitField(st, rec->id, "weapon_handedness", std::string(h.key));
                }
                ImGui::EndCombo();
            }
            std::string wtype = ResolveStr(db, rec->id, "weapon_type", "");
            if (ImGui::BeginCombo("武器类型", WeaponTypeLabelZh(wtype))) {
                for (const auto& w : kWeaponTypeList) {
                    if (ImGui::Selectable(w.zh, wtype == w.key)) CommitField(st, rec->id, "weapon_type", std::string(w.key));
                }
                ImGui::EndCombo();
            }
            float minD = static_cast<float>(ResolveFloat(db, rec->id, "weapon_min_dmg", 0.0));
            float maxD = static_cast<float>(ResolveFloat(db, rec->id, "weapon_max_dmg", 0.0));
            float aspd = static_cast<float>(ResolveFloat(db, rec->id, "weapon_attack_speed", 0.0));
            float rangeBonus = static_cast<float>(ResolveFloat(db, rec->id, "weapon_range_bonus", 0.0));
            if (ImGui::DragFloat("最小伤害", &minD, 1.0f, 0.0f, 9999.0f, "%.1f")) { db.setField(rec->id, "weapon_min_dmg", static_cast<double>(minD)); st.projectDirty = true; }
            if (ImGui::DragFloat("最大伤害", &maxD, 1.0f, 0.0f, 9999.0f, "%.1f")) { db.setField(rec->id, "weapon_max_dmg", static_cast<double>(maxD)); st.projectDirty = true; }
            if (ImGui::DragFloat("攻击间隔 (秒/次)", &aspd, 0.05f, 0.0f, 5.0f, "%.2f")) { db.setField(rec->id, "weapon_attack_speed", static_cast<double>(aspd)); st.projectDirty = true; }
            if (ImGui::DragFloat("攻击距离加成", &rangeBonus, 0.25f, 0.0f, 20.0f, "+%.1f 码")) { db.setField(rec->id, "weapon_range_bonus", static_cast<double>(rangeBonus)); st.projectDirty = true; }
            if (maxD > 0.0f && aspd > 0.0f) {
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f), "自动估算 DPS: %.1f", 0.5f * (minD + maxD) / aspd);
            }
            float blkCh = static_cast<float>(ResolveFloat(db, rec->id, "block_chance", 0.0) * 100.0);
            float blkVal = static_cast<float>(ResolveFloat(db, rec->id, "block_value", 0.0));
            if (ImGui::DragFloat("格挡几率", &blkCh, 0.5f, 0.0f, 85.0f, "%.1f%%")) { db.setField(rec->id, "block_chance", static_cast<double>(blkCh) * 0.01); st.projectDirty = true; }
            if (ImGui::DragFloat("格挡值", &blkVal, 1.0f, 0.0f, 2000.0f, "%.0f")) { db.setField(rec->id, "block_value", static_cast<double>(blkVal)); st.projectDirty = true; }
        }

        if (ImGui::CollapsingHeader("装备属性词条", ImGuiTreeNodeFlags_DefaultOpen)) {
            int cnt = 0;
            for (const auto& sp : kItemStatSpecs) {
                double val = ResolveFloat(db, rec->id, sp.key, 0.0);
                if (val <= 0.0001) continue;
                ++cnt;
                ImGui::PushID(sp.key);
                float uiVal = static_cast<float>(sp.isPct ? val * 100.0 : val);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 32.0f);
                if (ImGui::DragFloat(sp.label, &uiVal, sp.step * 0.5f, 0.0f, sp.maxVal, sp.isPct ? "%.1f%%" : "%.0f")) {
                    db.setField(rec->id, sp.key, sp.isPct ? static_cast<double>(uiVal) * 0.01 : static_cast<double>(uiVal));
                    st.projectDirty = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) CommitField(st, rec->id, sp.key, 0.0);
                ImGui::PopID();
            }
            if (cnt == 0) ImGui::TextDisabled("暂无属性词条");
            if (ImGui::BeginCombo("+ 添加属性词条##itstat", "选择属性词条...")) {
                for (const auto& sp : kItemStatSpecs) {
                    if (ResolveFloat(db, rec->id, sp.key, 0.0) > 0.0001) continue;
                    if (ImGui::Selectable(sp.label)) {
                        double initV = sp.isPct ? (sp.step * 0.02) : static_cast<double>(sp.step * 10.0f);
                        CommitField(st, rec->id, sp.key, initV);
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("武器技能加值与主动技能解锁", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string wsType = ResolveStr(db, rec->id, "bonus_weapon_skill_type", "");
            if (ImGui::BeginCombo("武器技能适用类型", WeaponTypeLabelZh(wsType, true))) {
                for (const auto& w : kWeaponTypeList) {
                    const char* lbl = (w.key[0] == '\0') ? "全武器通用" : w.zh;
                    if (ImGui::Selectable(lbl, wsType == w.key)) {
                        CommitField(st, rec->id, "bonus_weapon_skill_type", std::string(w.key));
                    }
                }
                ImGui::EndCombo();
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "bonus_weapon_skill");
                const bool had = db.isFieldOverridden(rec->id, "bonus_weapon_skill");
                int wsVal = static_cast<int>(ResolveInt(db, rec->id, "bonus_weapon_skill", 0));
                if (ImGui::SliderInt("武器技能加值", &wsVal, -50, 50, "%+d")) {
                    db.setField(rec->id, "bonus_weapon_skill", static_cast<int64_t>(wsVal));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "bonus_weapon_skill", bef, had, "修改武器技能加值");
            }
            auto abilities = db.listByKind("ability");
            std::string grantAb = ResolveStr(db, rec->id, "grant_ability_id", "");
            std::string grantLbl = grantAb.empty() ? "<无武器主动技能>" : (ResolveDisplayName(db, grantAb) + " (" + grantAb + ")");
            if (ImGui::BeginCombo("装备解锁技能", grantLbl.c_str())) {
                if (ImGui::Selectable("<无武器主动技能>", grantAb.empty())) {
                    CommitField(st, rec->id, "grant_ability_id", std::string(""));
                }
                for (const auto* ab : abilities) {
                    std::string l = ResolveDisplayName(db, ab->id) + " (" + ab->id + ")##gab_" + ab->id;
                    if (ImGui::Selectable(l.c_str(), grantAb == ab->id)) {
                        CommitField(st, rec->id, "grant_ability_id", ab->id);
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("套装归属与使用效果")) {
            auto sets = db.listByKind("set");
            std::string setId = ResolveStr(db, rec->id, "set_id", "");
            std::string setLbl = setId.empty() ? "<无套装>" : ResolveDisplayName(db, setId);
            if (ImGui::BeginCombo("所属套装", setLbl.c_str())) {
                if (ImGui::Selectable("<无套装>", setId.empty())) CommitField(st, rec->id, "set_id", std::string(""));
                for (const auto* s : sets) {
                    if (ImGui::Selectable((ResolveDisplayName(db, s->id) + "##" + s->id).c_str(), setId == s->id)) {
                        CommitField(st, rec->id, "set_id", s->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!setId.empty()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑套装")) {
                    st.visSelectedSetId = setId;
                    st.requestedVisualSystemTab = 2;
                }
            }

            float healUse = static_cast<float>(ResolveFloat(db, rec->id, "heal_on_use", 0.0));
            float manaUse = static_cast<float>(ResolveFloat(db, rec->id, "mana_on_use", 0.0));
            if (ImGui::DragFloat("使用回血", &healUse, 10.0f, 0.0f, 50000.0f, "%.0f")) { db.setField(rec->id, "heal_on_use", static_cast<double>(healUse)); st.projectDirty = true; }
            if (ImGui::DragFloat("使用回蓝", &manaUse, 10.0f, 0.0f, 50000.0f, "%.0f")) { db.setField(rec->id, "mana_on_use", static_cast<double>(manaUse)); st.projectDirty = true; }

            auto buffs = db.listByKind("buff");
            std::string useBuff = ResolveStr(db, rec->id, "use_buff", "");
            std::string buffLbl = useBuff.empty() ? "<无使用状态>" : ResolveDisplayName(db, useBuff);
            if (!useBuff.empty() && db.find(useBuff)) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("使用赋予状态", buffLbl.c_str())) {
                if (ImGui::Selectable("<无使用状态>", useBuff.empty())) CommitField(st, rec->id, "use_buff", std::string(""));
                for (const auto* b : buffs) {
                    if (ImGui::Selectable((ResolveDisplayName(db, b->id) + " (" + b->id + ")##" + b->id).c_str(), useBuff == b->id)) {
                        CommitField(st, rec->id, "use_buff", b->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!useBuff.empty() && db.find(useBuff)) {
                if (rec->readOnly) ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑状态##item_ub")) {
                    st.visSelectedBuffId = useBuff;
                    st.requestedVisualSystemTab = 9;
                }
                if (rec->readOnly) ImGui::BeginDisabled(true);
            }
        }

        if (ImGui::CollapsingHeader("成长联动与声望门槛 (坐骑/雕文/符文/声望)", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto mounts = db.listByKind("mount");
            std::string teachMount = ResolveStr(db, rec->id, "teaches_mount", "");
            std::string mountLbl = teachMount.empty() ? "<无>" : ResolveDisplayName(db, teachMount);
            if (!teachMount.empty()) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("解锁坐骑", mountLbl.c_str())) {
                if (ImGui::Selectable("<无>", teachMount.empty())) CommitField(st, rec->id, "teaches_mount", std::string(""));
                for (const auto* m : mounts) {
                    if (ImGui::Selectable((ResolveDisplayName(db, m->id) + " (" + m->id + ")##" + m->id).c_str(), teachMount == m->id)) {
                        CommitField(st, rec->id, "teaches_mount", m->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!teachMount.empty() && db.find(teachMount)) {
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑坐骑")) {
                    st.visSelectedMountId = teachMount;
                    st.requestedVisualSystemTab = 4;
                }
            }

            auto glyphs = db.listByKind("glyph");
            std::string teachGlyph = ResolveStr(db, rec->id, "teaches_glyph", "");
            std::string glyphLbl = teachGlyph.empty() ? "<无>" : ResolveDisplayName(db, teachGlyph);
            if (!teachGlyph.empty()) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("领悟雕文", glyphLbl.c_str())) {
                if (ImGui::Selectable("<无>", teachGlyph.empty())) CommitField(st, rec->id, "teaches_glyph", std::string(""));
                for (const auto* g : glyphs) {
                    if (ImGui::Selectable((ResolveDisplayName(db, g->id) + " (" + g->id + ")##" + g->id).c_str(), teachGlyph == g->id)) {
                        CommitField(st, rec->id, "teaches_glyph", g->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!teachGlyph.empty() && db.find(teachGlyph)) {
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑雕文")) {
                    st.visSelectedGlyphId = teachGlyph;
                    st.requestedVisualSystemTab = 6;
                }
            }

            auto runes = db.listByKind("rune");
            std::string sockRune = ResolveStr(db, rec->id, "socket_rune", "");
            std::string runeLbl = sockRune.empty() ? "<无>" : ResolveDisplayName(db, sockRune);
            if (!sockRune.empty()) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("镶嵌符文", runeLbl.c_str())) {
                if (ImGui::Selectable("<无>", sockRune.empty())) CommitField(st, rec->id, "socket_rune", std::string(""));
                for (const auto* r : runes) {
                    const auto& rts = FindRuneTypeStyle(ResolveStr(db, r->id, "rune_type", "offense"));
                    ImGui::PushStyleColor(ImGuiCol_Text, rts.col);
                    if (ImGui::Selectable((ResolveDisplayName(db, r->id) + " (" + r->id + ")##" + r->id).c_str(), sockRune == r->id)) {
                        CommitField(st, rec->id, "socket_rune", r->id);
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndCombo();
            }
            if (!sockRune.empty() && db.find(sockRune)) {
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑符文")) {
                    st.visSelectedRuneId = sockRune;
                    st.requestedVisualSystemTab = 7;
                }
            }

            ImGui::Separator();
            DrawFactionRefCombo(st, rec->id, "req_faction", "需求声望阵营", true);
            DrawStandingMinCombo(st, rec->id, "req_standing_min", "最低声望阶层");
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// 3. SET & ENCHANT VISUAL EDITOR
// ===========================================================================

void DrawSetAndEnchantVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    if (ImGui::BeginTabBar("SetEnchantSubTabs")) {
        // ---- Sub-tab A: Equipment Sets ----
        if (ImGui::BeginTabItem("🛡️ 套装可视化编辑器")) {
            auto sets = db.listByKind("set");
            auto items = db.listByKind("item");
            if (st.visSelectedSetId.empty() || !db.find(st.visSelectedSetId)) {
                if (!sets.empty()) st.visSelectedSetId = sets.front()->id;
            }

            ImGui::BeginChild("SetListPane", ImVec2(220, 0), true);
            if (ImGui::Button("+ 新建套装", ImVec2(-1, 0)) && !sets.empty()) {
                std::string nid = DeriveCustomObject(st, sets.front()->id, "set.custom.tier", "新自定义套装");
                if (!nid.empty()) st.visSelectedSetId = nid;
            }
            ImGui::Separator();
            for (const auto* s : sets) {
                bool sel = (s->id == st.visSelectedSetId);
                std::string lbl = (s->readOnly ? "[原型] " : "[自定义] ") + ResolveDisplayName(db, s->id) + "##" + s->id;
                if (ImGui::Selectable(lbl.c_str(), sel)) st.visSelectedSetId = s->id;
            }
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("SetEditPane", ImVec2(0, 0), true);
            if (const auto* rec = db.find(st.visSelectedSetId); rec && rec->kind == "set") {
                if (uint64_t tex = st.renderer.getHdSetIconTexture(rec->id)) {
                    ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(42, 42));
                    ImGui::SameLine();
                }
                ImGui::BeginGroup();
                ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "%s", ResolveDisplayName(db, rec->id).c_str());
                ImGui::TextDisabled("%s", rec->id.c_str());
                ImGui::EndGroup();
                if (rec->readOnly) {
                    ImGui::SameLine();
                    if (ImGui::Button("⚡ 派生为可编辑套装")) {
                        std::string nid = DeriveCustomObject(st, rec->id, "set.custom.tier");
                        if (!nid.empty()) st.visSelectedSetId = nid;
                    }
                }
                ImGui::Separator();

                // Reverse lookup: Items belonging to this set
                std::vector<const ObjectRecord*> members;
                for (const auto* it : items) {
                    if (ResolveStr(db, it->id, "set_id", "") == rec->id) members.push_back(it);
                }
                if (ImGui::CollapsingHeader(std::format("套装部件清单 ({} 件装备)", members.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (const auto* m : members) {
                        const auto& rInfo = FindRarityInfo(ResolveStr(db, m->id, "rarity", "common"));
                        if (uint64_t tex = st.renderer.getHdItemIconTexture(m->id)) {
                            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(22, 22));
                            ImGui::SameLine();
                        }
                        ImGui::TextColored(rInfo.col, "%s", ResolveDisplayName(db, m->id).c_str());
                        ImGui::SameLine();
                        ImGui::TextDisabled("[%s]", SlotLabelZh(ResolveStr(db, m->id, "equip_slot", "none")));
                        ImGui::SameLine();
                        if (ImGui::SmallButton(("查看##m" + m->id).c_str())) {
                            st.visSelectedItemId = m->id;
                            st.requestedVisualSystemTab = 1;
                        }
                        if (!m->readOnly) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton(("移出##rm" + m->id).c_str())) {
                                CommitField(st, m->id, "set_id", std::string(""), "移出套装成员");
                            }
                        }
                    }
                    // Add custom item to this set
                    if (ImGui::BeginCombo("+ 将自定义装备加入此套装", "选择自定义物品...")) {
                        for (const auto* it : items) {
                            if (it->readOnly) continue;
                            if (ResolveStr(db, it->id, "set_id", "") == rec->id) continue;
                            if (ImGui::Selectable((ResolveDisplayName(db, it->id) + " (" + it->id + ")").c_str())) {
                                CommitField(st, it->id, "set_id", rec->id, "加入套装成员");
                            }
                        }
                        ImGui::EndCombo();
                    }
                }

                ImGui::BeginDisabled(rec->readOnly);
                std::string disp = ResolveDisplayName(db, rec->id);
                if (VisInputStdString("套装名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
                }

                auto bonusFloat = [&](const char* lbl, const char* fk, bool isPct, float maxV) {
                    float v = static_cast<float>(ResolveFloat(db, rec->id, fk, 0.0) * (isPct ? 100.0 : 1.0));
                    if (ImGui::DragFloat(lbl, &v, isPct ? 0.5f : 5.0f, 0.0f, maxV, isPct ? "%.1f%%" : "%.0f")) {
                        db.setField(rec->id, fk, static_cast<double>(v) * (isPct ? 0.01 : 1.0));
                        st.projectDirty = true;
                    }
                };
                if (ImGui::CollapsingHeader("(2) 件套效果", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bonusFloat("生命值##p2", "pieces_2_hp", false, 50000.0f);
                    bonusFloat("护甲##p2", "pieces_2_armor", false, 500.0f);
                    bonusFloat("攻击强度##p2", "pieces_2_attack_power", false, 2000.0f);
                    bonusFloat("法术强度##p2", "pieces_2_spell_damage", false, 2000.0f);
                    bonusFloat("暴击率##p2", "pieces_2_crit", true, 100.0f);
                    bonusFloat("物理命中##p2", "pieces_2_hit", true, 100.0f);
                    bonusFloat("法术命中##p2", "pieces_2_spell_hit", true, 100.0f);
                    bonusFloat("攻击速度##p2", "pieces_2_aspd_pct", true, 300.0f);
                    bonusFloat("全急速##p2", "pieces_2_haste", true, 100.0f);
                    bonusFloat("法术急速##p2", "pieces_2_spell_haste", true, 100.0f);
                    bonusFloat("PvP 韧性##p2", "pieces_2_resilience", true, 80.0f);
                }
                if (ImGui::CollapsingHeader("(4) 件套效果", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bonusFloat("全伤害加成##p4", "pieces_4_dmg_pct", true, 500.0f);
                    bonusFloat("暴击伤害##p4", "pieces_4_crit_damage", true, 200.0f);
                    bonusFloat("移动速度##p4", "pieces_4_speed_pct", true, 200.0f);
                    bonusFloat("魔法抗性##p4", "pieces_4_magic_res", true, 90.0f);
                    bonusFloat("攻击强度##p4", "pieces_4_attack_power", false, 2000.0f);
                    bonusFloat("法术强度##p4", "pieces_4_spell_damage", false, 2000.0f);
                    bonusFloat("物理命中##p4", "pieces_4_hit", true, 100.0f);
                    bonusFloat("法术命中##p4", "pieces_4_spell_hit", true, 100.0f);
                    bonusFloat("全急速##p4", "pieces_4_haste", true, 100.0f);
                    bonusFloat("法术急速##p4", "pieces_4_spell_haste", true, 100.0f);
                    bonusFloat("PvP 韧性##p4", "pieces_4_resilience", true, 80.0f);
                }
                if (ImGui::CollapsingHeader("(6) 件套终极效果", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bonusFloat("全伤害加成##p6", "pieces_6_dmg_pct", true, 500.0f);
                    bonusFloat("生命值##p6", "pieces_6_hp", false, 50000.0f);
                    bonusFloat("攻击强度##p6", "pieces_6_attack_power", false, 3000.0f);
                    bonusFloat("法术强度##p6", "pieces_6_spell_damage", false, 3000.0f);
                    bonusFloat("暴击率##p6", "pieces_6_crit", true, 100.0f);
                    bonusFloat("暴击伤害##p6", "pieces_6_crit_damage", true, 200.0f);
                    bonusFloat("物理命中##p6", "pieces_6_hit", true, 100.0f);
                    bonusFloat("法术命中##p6", "pieces_6_spell_hit", true, 100.0f);
                    bonusFloat("全急速##p6", "pieces_6_haste", true, 100.0f);
                    bonusFloat("法术急速##p6", "pieces_6_spell_haste", true, 100.0f);
                    bonusFloat("PvP 韧性##p6", "pieces_6_resilience", true, 80.0f);
                }
                ImGui::EndDisabled();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        // ---- Sub-tab B: Enchants ----
        if (ImGui::BeginTabItem("✨ 附魔可视化编辑器")) {
            auto enchants = db.listByKind("enchant");
            if (st.visSelectedEnchantId.empty() || !db.find(st.visSelectedEnchantId)) {
                if (!enchants.empty()) st.visSelectedEnchantId = enchants.front()->id;
            }

            ImGui::BeginChild("EnchListPane", ImVec2(220, 0), true);
            if (ImGui::Button("+ 新建附魔", ImVec2(-1, 0)) && !enchants.empty()) {
                std::string nid = DeriveCustomObject(st, enchants.front()->id, "enchant.custom.fx", "新自定义附魔");
                if (!nid.empty()) st.visSelectedEnchantId = nid;
            }
            ImGui::Separator();
            for (const auto* e : enchants) {
                bool sel = (e->id == st.visSelectedEnchantId);
                Color4 gc = ObjectDatabase::ParseHexColor(ResolveStr(db, e->id, "glow_color", "#ff6622"));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(gc.r, gc.g, gc.b, 1.0f));
                if (ImGui::Selectable(("● " + ResolveDisplayName(db, e->id) + "##" + e->id).c_str(), sel)) {
                    st.visSelectedEnchantId = e->id;
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();

            ImGui::SameLine();

            ImGui::BeginChild("EnchEditPane", ImVec2(0, 0), true);
            if (const auto* rec = db.find(st.visSelectedEnchantId); rec && rec->kind == "enchant") {
                Color4 gc = ObjectDatabase::ParseHexColor(ResolveStr(db, rec->id, "glow_color", "#ff6622"));
                // Glow emblem preview
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImVec2 p0 = ImGui::GetCursorScreenPos();
                ImVec2 center(p0.x + 28, p0.y + 28);
                dl->AddCircleFilled(center, 24.0f, ImGui::ColorConvertFloat4ToU32(ImVec4(gc.r, gc.g, gc.b, 0.28f)));
                dl->AddCircleFilled(center, 14.0f, ImGui::ColorConvertFloat4ToU32(ImVec4(gc.r, gc.g, gc.b, 0.88f)));
                dl->AddCircle(center, 24.0f, ImGui::ColorConvertFloat4ToU32(ImVec4(gc.r, gc.g, gc.b, 1.0f)), 0, 2.0f);
                ImGui::Dummy(ImVec2(56, 56));
                ImGui::SameLine();
                ImGui::BeginGroup();
                ImGui::TextColored(ImVec4(gc.r, gc.g, gc.b, 1.0f), "%s", ResolveDisplayName(db, rec->id).c_str());
                ImGui::TextDisabled("ID: %s | 目标: %s", rec->id.c_str(),
                                    ResolveStr(db, rec->id, "target_category", "weapon") == "weapon" ? "武器附魔" : "护甲附魔");
                if (rec->readOnly && ImGui::SmallButton("⚡ 派生为可编辑附魔")) {
                    std::string nid = DeriveCustomObject(st, rec->id, "enchant.custom.fx");
                    if (!nid.empty()) st.visSelectedEnchantId = nid;
                }
                ImGui::EndGroup();
                ImGui::Separator();

                ImGui::BeginDisabled(rec->readOnly);
                std::string disp = ResolveDisplayName(db, rec->id);
                if (VisInputStdString("附魔名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                    if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
                }
                std::string cat = ResolveStr(db, rec->id, "target_category", "weapon");
                if (ImGui::BeginCombo("附魔部位", cat == "weapon" ? "武器" : "护甲")) {
                    if (ImGui::Selectable("武器", cat == "weapon")) CommitField(st, rec->id, "target_category", std::string("weapon"));
                    if (ImGui::Selectable("护甲", cat == "armor")) CommitField(st, rec->id, "target_category", std::string("armor"));
                    ImGui::EndCombo();
                }
                float rgb[3] = {gc.r, gc.g, gc.b};
                if (ImGui::ColorEdit3("光效颜色", rgb)) {
                    db.setField(rec->id, "glow_color", FormatHexColorRgb(rgb));
                    st.projectDirty = true;
                }
                auto eFloat = [&](const char* lbl, const char* fk, bool isPct, float maxV) {
                    float v = static_cast<float>(ResolveFloat(db, rec->id, fk, 0.0) * (isPct ? 100.0 : 1.0));
                    if (ImGui::DragFloat(lbl, &v, isPct ? 0.5f : 2.0f, 0.0f, maxV, isPct ? "%.1f%%" : "%.0f")) {
                        db.setField(rec->id, fk, static_cast<double>(v) * (isPct ? 0.01 : 1.0));
                        st.projectDirty = true;
                    }
                };
                eFloat("攻击力", "bonus_damage", false, 500.0f);
                eFloat("攻击强度", "bonus_attack_power", false, 1000.0f);
                eFloat("法术强度", "bonus_spell_damage", false, 1000.0f);
                eFloat("暴击率", "bonus_crit", true, 50.0f);
                eFloat("暴击伤害", "bonus_crit_damage", true, 200.0f);
                eFloat("攻击速度", "bonus_aspd_pct", true, 100.0f);
                eFloat("法术急速", "bonus_spell_haste", true, 100.0f);
                eFloat("近战急速", "bonus_melee_haste", true, 100.0f);
                eFloat("远程急速", "bonus_ranged_haste", true, 100.0f);
                eFloat("全急速", "bonus_haste", true, 100.0f);
                {
                    const FieldValue bef = db.resolveField(rec->id, "bonus_weapon_skill");
                    const bool had = db.isFieldOverridden(rec->id, "bonus_weapon_skill");
                    int ews = static_cast<int>(ResolveInt(db, rec->id, "bonus_weapon_skill", 0));
                    if (ImGui::SliderInt("武器技能", &ews, 0, 30, "+%d")) {
                        db.setField(rec->id, "bonus_weapon_skill", static_cast<int64_t>(ews));
                        st.projectDirty = true;
                    }
                    TrackObjectFieldEdit(st, rec->id, "bonus_weapon_skill", bef, had, "修改附魔武器技能");
                }
                eFloat("护甲", "bonus_armor", false, 500.0f);
                eFloat("生命值", "bonus_hp", false, 5000.0f);
                eFloat("命中吸血", "on_hit_lifesteal", false, 5000.0f);
                ImGui::Separator();
                auto enchBuffs = db.listByKind("buff");
                auto buffCombo = [&](const char* lbl, const char* fk) {
                    std::string cur = ResolveStr(db, rec->id, fk, "");
                    std::string curLbl = cur.empty() ? "<无>" : ResolveDisplayName(db, cur);
                    if (!cur.empty() && db.find(cur)) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
                    if (ImGui::BeginCombo(lbl, curLbl.c_str())) {
                        if (ImGui::Selectable("<无>", cur.empty())) CommitField(st, rec->id, fk, std::string(""));
                        for (const auto* b : enchBuffs) {
                            if (ImGui::Selectable((ResolveDisplayName(db, b->id) + " (" + b->id + ")##" + fk + "_" + b->id).c_str(), cur == b->id)) {
                                CommitField(st, rec->id, fk, b->id);
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (!cur.empty() && db.find(cur)) {
                        if (rec->readOnly) ImGui::EndDisabled();
                        ImGui::SameLine();
                        if (ImGui::SmallButton((std::string("编辑状态##eb_") + fk).c_str())) {
                            st.visSelectedBuffId = cur;
                            st.requestedVisualSystemTab = 9;
                        }
                        if (rec->readOnly) ImGui::BeginDisabled(true);
                    }
                };
                buffCombo("命中敌方状态", "on_hit_buff");
                buffCombo("Proc自身增益", "proc_self_buff");
                eFloat("Proc概率(0=必定)", "proc_chance", true, 100.0f);
                eFloat("Proc内置CD(秒)", "proc_cooldown_sec", false, 600.0f);
                eFloat("Proc持续流光(秒)", "proc_glow_sec", false, 120.0f);
                ImGui::EndDisabled();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

// ===========================================================================
// 4. LOOT TABLE VISUAL EDITOR
// ===========================================================================

struct LootRow { std::string itemId; float chance; };

std::vector<LootRow> ParseLootEntries(const std::string& raw) {
    std::vector<LootRow> out;
    std::stringstream ss(raw);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        auto trim = [](std::string s) {
            auto a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return std::string{};
            auto b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        };
        tok = trim(tok);
        if (tok.empty()) continue;
        auto colon = tok.rfind(':');
        if (colon != std::string::npos) {
            std::string id = trim(tok.substr(0, colon));
            float ch = 0.25f;
            try { ch = std::stof(trim(tok.substr(colon + 1))); } catch (...) {}
            if (!id.empty()) out.push_back({id, std::clamp(ch, 0.0f, 1.0f)});
        } else {
            out.push_back({tok, 1.0f});
        }
    }
    return out;
}

std::string SerializeLootEntries(const std::vector<LootRow>& rows) {
    std::string out;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i > 0) out += ",";
        out += std::format("{}:{:.3f}", rows[i].itemId, std::clamp(rows[i].chance, 0.0f, 1.0f));
    }
    return out;
}

void DrawLootTableVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto tables = db.listByKind("loot_table");
    auto allItems = db.listByKind("item");

    if (st.visSelectedLootId.empty() || !db.find(st.visSelectedLootId)) {
        if (!tables.empty()) st.visSelectedLootId = tables.front()->id;
    }

    ImGui::BeginChild("LootListPane", ImVec2(230, 0), true);
    if (ImGui::Button("+ 新建掉落表", ImVec2(-1, 0)) && !tables.empty()) {
        std::string nid = DeriveCustomObject(st, tables.front()->id, "loot.custom.table", "新自定义掉落表");
        if (!nid.empty()) st.visSelectedLootId = nid;
    }
    ImGui::Separator();
    for (const auto* lt : tables) {
        bool sel = (lt->id == st.visSelectedLootId);
        int cnt = static_cast<int>(ParseLootEntries(ResolveStr(db, lt->id, "entries", "")).size());
        std::string lbl = std::format("{} {} ({}项)##{}", lt->readOnly ? "[原型]" : "[自定义]",
                                      ResolveDisplayName(db, lt->id), cnt, lt->id);
        if (ImGui::Selectable(lbl.c_str(), sel)) st.visSelectedLootId = lt->id;
    }
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("LootEditPane", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedLootId); rec && rec->kind == "loot_table") {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.32f, 1.0f), "🎁 %s", ResolveDisplayName(db, rec->id).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", rec->id.c_str());
        if (rec->readOnly) {
            ImGui::SameLine();
            if (ImGui::SmallButton("⚡ 派生为可编辑掉落表")) {
                std::string nid = DeriveCustomObject(st, rec->id, "loot.custom.table");
                if (!nid.empty()) st.visSelectedLootId = nid;
            }
        }
        ImGui::Separator();

        auto rows = ParseLootEntries(ResolveStr(db, rec->id, "entries", ""));
        int rolls = static_cast<int>(ResolveInt(db, rec->id, "drop_rolls", 1));
        float sumProb = 0.0f;
        for (const auto& r : rows) sumProb += r.chance;

        ImGui::BeginDisabled(rec->readOnly);
        std::string disp = ResolveDisplayName(db, rec->id);
        ImGui::SetNextItemWidth(260.0f);
        if (VisInputStdString("掉落表名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
            if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::SliderInt("掷骰次数", &rolls, 1, 5)) {
            CommitField(st, rec->id, "drop_rolls", static_cast<int64_t>(rolls), "修改掉落掷骰次数");
        }
        ImGui::EndDisabled();

        ImGui::TextColored(ImVec4(0.65f, 0.88f, 1.0f, 1.0f),
                           "统计: 共 %zu 条掉落项 | 单轮期望掉落 %.2f 件 | %d 轮总期望 %.2f 件",
                           rows.size(), sumProb, rolls, sumProb * static_cast<float>(rolls));
        ImGui::Separator();

        // Visual Probability Bar List
        bool mutated = false;
        int removeIdx = -1;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            auto& row = rows[static_cast<std::size_t>(i)];
            const ObjectRecord* itemRec = db.find(row.itemId);
            const auto& rInfo = itemRec ? FindRarityInfo(ResolveStr(db, itemRec->id, "rarity", "common")) : kRarityList[0];

            ImGui::PushID(i);
            if (uint64_t tex = st.renderer.getHdItemIconTexture(row.itemId)) {
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(26, 26));
                ImGui::SameLine();
            }
            ImGui::BeginGroup();
            ImGui::TextColored(itemRec ? rInfo.col : ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s",
                               itemRec ? ResolveDisplayName(db, row.itemId).c_str() : (row.itemId + " [无效物品!]").c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", row.itemId.c_str());

            // Progress bar + slider
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, rInfo.col);
            ImGui::ProgressBar(row.chance, ImVec2(180.0f, 14.0f), std::format("{:.1f}%", row.chance * 100.0f).c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::BeginDisabled(rec->readOnly);
            float pct = row.chance * 100.0f;
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::SliderFloat("##pct", &pct, 0.0f, 100.0f, "%.1f%%")) {
                row.chance = std::clamp(pct * 0.01f, 0.0f, 1.0f);
                mutated = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("删除")) removeIdx = i;
            ImGui::EndDisabled();
            ImGui::EndGroup();
            ImGui::PopID();
        }
        if (removeIdx >= 0) {
            rows.erase(rows.begin() + removeIdx);
            mutated = true;
        }
        if (mutated && !rec->readOnly) {
            CommitField(st, rec->id, "entries", SerializeLootEntries(rows), "编辑掉落表条目");
        }

        // Add new item to loot table
        if (!rec->readOnly) {
            ImGui::Spacing();
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputTextWithHint("##LootAddSearch", "筛选物品...", st.visLootAddSearchBuf, sizeof(st.visLootAddSearchBuf));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(260.0f);
            if (ImGui::BeginCombo("+ 添加掉落物品", "选择要加入的物品...")) {
                for (const auto* it : allItems) {
                    std::string d = ResolveDisplayName(db, it->id);
                    if (st.visLootAddSearchBuf[0] != '\0' &&
                        !ContainsCaseInsensitive(d, st.visLootAddSearchBuf) &&
                        !ContainsCaseInsensitive(it->id, st.visLootAddSearchBuf)) continue;
                    const auto& ri = FindRarityInfo(ResolveStr(db, it->id, "rarity", "common"));
                    ImGui::PushStyleColor(ImGuiCol_Text, ri.col);
                    if (ImGui::Selectable((d + " (" + it->id + ")").c_str())) {
                        rows.push_back({it->id, 0.25f});
                        CommitField(st, rec->id, "entries", SerializeLootEntries(rows), "添加掉落物品 " + d);
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndCombo();
            }
        }

        // Reverse references: units using this loot table
        ImGui::Spacing();
        ImGui::Separator();
        auto refs = db.findReferencesTo(rec->id);
        if (ImGui::CollapsingHeader(std::format("绑定此掉落表的单位/对象 ({} 个)", refs.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            if (refs.empty()) {
                ImGui::TextDisabled("暂无单位直接引用此掉落表");
            } else {
                for (const auto& h : refs) {
                    ImGui::BulletText("%s (%s · 字段 %s)",
                                      ResolveDisplayName(db, h.sourceObjectId).c_str(),
                                      h.sourceObjectId.c_str(), h.fieldKey.c_str());
                }
            }
        }
    }
    ImGui::EndChild();
}

// ===========================================================================
// 5. MOUNT VISUAL EDITOR
// ===========================================================================

void DrawMountCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string desc = ResolveDescText(db, rec.id);
    const std::string icon = ResolveStr(db, rec.id, "icon", "");
    const std::string modelKind = ResolveStr(db, rec.id, "model_kind", "");
    const double speedPct = ResolveFloat(db, rec.id, "speed_pct", 0.6);
    const double castSec = ResolveFloat(db, rec.id, "cast_time_sec", 1.5);
    const double riderH = ResolveFloat(db, rec.id, "rider_height", 0.55);
    const double scale = ResolveFloat(db, rec.id, "scale", 1.0);
    const bool canFly = ResolveBool(db, rec.id, "can_fly", false);
    const bool disDmg = ResolveBool(db, rec.id, "dismount_on_damage", true);
    const bool disCbt = ResolveBool(db, rec.id, "dismount_in_combat", true);
    const int reqLv = static_cast<int>(ResolveInt(db, rec.id, "level_required", 1));
    const std::string reqFac = ResolveStr(db, rec.id, "req_faction", "");
    const std::string reqStand = ResolveStr(db, rec.id, "req_standing_min", "");

    ImVec4 accentCol = canFly ? ImVec4(0.45f, 0.86f, 1.0f, 1.0f)
                              : (speedPct >= 0.9 ? ImVec4(0.78f, 0.48f, 1.0f, 1.0f)
                                                 : ImVec4(0.96f, 0.80f, 0.36f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.062f, 0.088f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, accentCol);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 2.0f);
    ImGui::BeginChild("MountCardPreview", ImVec2(0, 0), true);

    uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
    if (tex) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    } else {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + 48, p0.y + 48), IM_COL32(30, 36, 52, 240), 6.0f);
        dl->AddRect(p0, ImVec2(p0.x + 48, p0.y + 48), ImGui::ColorConvertFloat4ToU32(accentCol), 6.0f, 0, 1.6f);
        dl->AddText(ImVec2(p0.x + 14, p0.y + 15), ImGui::ColorConvertFloat4ToU32(accentCol), "坐骑");
        ImGui::Dummy(ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(accentCol, "%s", disp.c_str());
    ImGui::TextDisabled("%s · %s", rec.id.c_str(), rec.readOnly ? "只读原型" : "自定义");
    ImGui::TextColored(ImVec4(0.42f, 0.94f, 0.56f, 1.0f), "移速 +%.0f%%  ·  读条 %.1fs", speedPct * 100.0, castSec);
    ImGui::EndGroup();
    ImGui::Separator();

    if (!desc.empty()) {
        ImGui::TextWrapped("%s", desc.c_str());
        ImGui::Spacing();
    }

    ImGui::TextColored(ImVec4(0.86f, 0.90f, 0.96f, 1.0f), "3D 模型: %s",
                       modelKind.empty() ? "自动/程序模型" : modelKind.c_str());
    ImGui::TextDisabled("骑乘高度 %.2f m  |  缩放 %.2fx", riderH, scale);
    ImGui::TextColored(canFly ? ImVec4(0.45f, 0.86f, 1.0f, 1.0f) : ImVec4(0.68f, 0.72f, 0.78f, 1.0f),
                       "类型: %s", canFly ? "飞行坐骑 (v1预留)" : "地面坐骑");
    ImGui::TextDisabled("规则: %s / %s",
                        disDmg ? "受伤下马" : "受伤不下马",
                        disCbt ? "进战下马" : "可战斗骑乘");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("等级需求: Lv.%d", reqLv);
    if (!reqFac.empty()) {
        ob::ReputationStanding rs{};
        bool hasSt = ob::ReputationStandingParseKey(reqStand, &rs);
        ImGui::TextColored(hasSt ? StandingColor(rs) : ImVec4(0.95f, 0.82f, 0.40f, 1.0f),
                           "声望门槛: %s%s%s",
                           ResolveDisplayName(db, reqFac).c_str(),
                           hasSt ? " - " : "",
                           hasSt ? ob::ReputationStandingNameZh(rs) : "");
    } else {
        ImGui::TextDisabled("声望门槛: 无");
    }

    // Reverse references: items teaching this mount
    ImGui::Spacing();
    ImGui::Separator();
    auto refs = db.findReferencesTo(rec.id);
    ImGui::TextColored(ImVec4(0.68f, 0.86f, 1.0f, 1.0f), "关联缰绳/引用 (%zu)", refs.size());
    if (refs.empty()) {
        ImGui::TextDisabled("暂无物品教授此坐骑（可在物品页签绑定）");
    } else {
        for (const auto& h : refs) {
            ImGui::PushID(h.sourceObjectId.c_str());
            if (ImGui::SmallButton(ResolveDisplayName(db, h.sourceObjectId).c_str())) {
                if (const auto* sr = db.find(h.sourceObjectId); sr && sr->kind == "item") {
                    st.visSelectedItemId = sr->id;
                    st.requestedVisualSystemTab = 1;
                } else {
                    JumpToObjectDb(st, "item", h.sourceObjectId);
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", h.fieldKey.c_str());
            ImGui::PopID();
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "mount", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawMountVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allMounts = db.listByKind("mount");

    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##VisMountSearch", "搜索坐骑名称/ID...", st.visMountSearchBuf, sizeof(st.visMountSearchBuf));
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建坐骑") && !allMounts.empty()) {
        std::string baseId = (!st.visSelectedMountId.empty() && db.find(st.visSelectedMountId))
                           ? st.visSelectedMountId : allMounts.front()->id;
        std::string nid = DeriveCustomObject(st, baseId, "mount.custom.steed", "新自定义坐骑");
        if (!nid.empty()) st.visSelectedMountId = nid;
    }
    ImGui::Separator();

    std::vector<const ObjectRecord*> filtered;
    for (const auto* rec : allMounts) {
        std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visMountSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visMountSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visMountSearchBuf)) continue;
        filtered.push_back(rec);
    }
    if (st.visSelectedMountId.empty() || !db.find(st.visSelectedMountId) || db.find(st.visSelectedMountId)->kind != "mount") {
        if (!filtered.empty()) st.visSelectedMountId = filtered.front()->id;
        else if (!allMounts.empty()) st.visSelectedMountId = allMounts.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.30f, 210.0f, 300.0f);
    const float cardW = std::clamp(availW * 0.30f, 240.0f, 330.0f);

    // Left: Mount Gallery
    ImGui::BeginChild("MountListPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 个坐骑", filtered.size(), allMounts.size());
    ImGui::Separator();
    for (const auto* rec : filtered) {
        const std::string disp = ResolveDisplayName(db, rec->id);
        const double spd = ResolveFloat(db, rec->id, "speed_pct", 0.6);
        const int lv = static_cast<int>(ResolveInt(db, rec->id, "level_required", 1));
        const std::string icon = ResolveStr(db, rec->id, "icon", "");
        const bool sel = (rec->id == st.visSelectedMountId);
        ImGui::PushID(rec->id.c_str());
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable("##mrow", sel, 0, ImVec2(rw, 42.0f))) st.visSelectedMountId = rec->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), IM_COL32(34, 42, 60, 230), 4.0f);
            dl->AddText(ImVec2(p0.x + 12, p0.y + 13), IM_COL32(245, 205, 95, 255), "马");
        }
        dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                    sel ? IM_COL32(255, 215, 90, 255) : IM_COL32(130, 145, 175, 190), 4.0f);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 4), IM_COL32(248, 224, 145, 255), disp.c_str());
        std::string sub = std::format("+{:.0f}% 移速 · Lv.{} · {}", spd * 100.0, lv, rec->readOnly ? "原型" : "自定义");
        dl->AddText(ImVec2(p0.x + 46, p0.y + 22), IM_COL32(165, 178, 196, 215), sub.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Card Preview
    ImGui::BeginChild("MountPreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedMountId); rec && rec->kind == "mount") {
        DrawMountCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Properties
    ImGui::BeginChild("MountPropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedMountId); rec && rec->kind == "mount") {
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义坐骑", ImVec2(-1, 0))) {
                std::string nid = DeriveCustomObject(st, rec->id, "mount.custom.steed");
                if (!nid.empty()) st.visSelectedMountId = nid;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        ImGui::BeginDisabled(rec->readOnly);

        if (ImGui::CollapsingHeader("基础信息与图标", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string disp = ResolveDisplayName(db, rec->id);
            if (VisInputStdString("坐骑名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
            }
            std::string desc = ResolveDescText(db, rec->id);
            if (VisInputStdString("描述文本", desc, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitDescText(st, rec->id, desc);
            }
            ImGui::TextDisabled("坐骑图标:");
            DrawIconVisualPicker(st, rec->id, "mount_icon");
        }

        if (ImGui::CollapsingHeader("外观表现", ImGuiTreeNodeFlags_DefaultOpen)) {
            DrawModelVisualCombo(st, rec->id, "model_kind", "3D 模型");
            {
                const std::string mountModel = ResolveStr(db, rec->id, "model_kind", "");
                ImGui::TextDisabled("坐骑 3D 模型预览（左键按住拖拽旋转 · 滚轮缩放）:");
                static float s_mountTintRgb[3] = {1.0f, 1.0f, 1.0f};
                ImGui::Checkbox("自动旋转##mountSpin", &st.modelPreviewAutoRotate);
                if (st.modelPreviewAutoRotate) st.modelPreviewYaw += ImGui::GetIO().DeltaTime * 0.8f;
                ImGui::SameLine();
                ImGui::SetNextItemWidth(150.0f);
                ImGui::ColorEdit3("坐骑染色##mountTint", s_mountTintRgb, ImGuiColorEditFlags_NoInputs);
                ImGui::SetNextItemWidth(200.0f);
                float mYawDeg = st.modelPreviewYaw * 180.0f / kVisPreviewPi;
                if (ImGui::SliderFloat("yaw##mountYaw", &mYawDeg, -180.0f, 180.0f, "%.0f°")) {
                    st.modelPreviewYaw = mYawDeg * kVisPreviewPi / 180.0f;
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(170.0f);
                ImGui::SliderFloat("缩放##mountZoom", &st.modelPreviewZoom, 0.6f, 1.6f, "%.2fx");

                if (!mountModel.empty()) {
                    Color4 mtint{s_mountTintRgb[0], s_mountTintRgb[1], s_mountTintRgb[2], 1.0f};
                    st.renderer.renderModelPreview(mountModel, st.modelPreviewYaw, st.modelPreviewPitch,
                                                   st.modelPreviewZoom, mtint, 200, 180);
                    DrawModelPreviewImage(st.renderer, 200.0f, 180.0f);
                    if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                        const ImVec2 md = ImGui::GetIO().MouseDelta;
                        st.modelPreviewYaw += md.x * 0.012f;
                        st.modelPreviewPitch = std::clamp(st.modelPreviewPitch + md.y * 0.008f, -0.785f, 0.785f);
                    }
                    if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
                        st.modelPreviewZoom = std::clamp(st.modelPreviewZoom - ImGui::GetIO().MouseWheel * 0.06f, 0.6f, 1.6f);
                    }
                    ImGui::SameLine();
                    ImGui::BeginGroup();
                    ImGui::TextDisabled("model_kind: %s", mountModel.c_str());
                    ImGui::TextDisabled("%s", st.renderer.previewHasHdModel(mountModel) ? "HD 模型已加载" : "未命中 HD 模型缓存（请检查模型键）");
                    if (ImGui::SmallButton("重置视角##mReset")) {
                        st.modelPreviewYaw = 0.35f;
                        st.modelPreviewPitch = 0.0f;
                        st.modelPreviewZoom = 1.0f;
                    }
                    ImGui::EndGroup();
                } else {
                    ImGui::TextDisabled("未设置 model_kind，无法预览坐骑 3D 模型。");
                }
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "rider_height");
                const bool had = db.isFieldOverridden(rec->id, "rider_height");
                float v = static_cast<float>(ResolveFloat(db, rec->id, "rider_height", 0.55));
                if (ImGui::SliderFloat("骑乘高度 (m)", &v, 0.0f, 2.0f, "%.2f")) {
                    db.setField(rec->id, "rider_height", static_cast<double>(v));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "rider_height", bef, had, "修改坐骑骑乘高度");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "scale");
                const bool had = db.isFieldOverridden(rec->id, "scale");
                float v = static_cast<float>(ResolveFloat(db, rec->id, "scale", 1.0));
                if (ImGui::SliderFloat("模型缩放", &v, 0.5f, 2.5f, "%.2fx")) {
                    db.setField(rec->id, "scale", static_cast<double>(v));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "scale", bef, had, "修改坐骑模型缩放");
            }
        }

        if (ImGui::CollapsingHeader("数值与骑乘规则", ImGuiTreeNodeFlags_DefaultOpen)) {
            {
                const FieldValue bef = db.resolveField(rec->id, "speed_pct");
                const bool had = db.isFieldOverridden(rec->id, "speed_pct");
                float pct = static_cast<float>(ResolveFloat(db, rec->id, "speed_pct", 0.6) * 100.0);
                if (ImGui::SliderFloat("移速加成", &pct, 0.0f, 150.0f, "+%.0f%%")) {
                    db.setField(rec->id, "speed_pct", static_cast<double>(pct) * 0.01);
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "speed_pct", bef, had, "修改坐骑移速加成");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "cast_time_sec");
                const bool had = db.isFieldOverridden(rec->id, "cast_time_sec");
                float v = static_cast<float>(ResolveFloat(db, rec->id, "cast_time_sec", 1.5));
                if (ImGui::SliderFloat("召唤读条 (秒)", &v, 0.0f, 10.0f, "%.1f s")) {
                    db.setField(rec->id, "cast_time_sec", static_cast<double>(v));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "cast_time_sec", bef, had, "修改坐骑召唤读条");
            }
            bool canFly = ResolveBool(db, rec->id, "can_fly", false);
            if (ImGui::Checkbox("飞行坐骑标签 (v1数据预留)", &canFly)) CommitField(st, rec->id, "can_fly", canFly);
            bool disDmg = ResolveBool(db, rec->id, "dismount_on_damage", true);
            if (ImGui::Checkbox("受到伤害自动下马", &disDmg)) CommitField(st, rec->id, "dismount_on_damage", disDmg);
            bool disCbt = ResolveBool(db, rec->id, "dismount_in_combat", true);
            if (ImGui::Checkbox("进入战斗自动下马", &disCbt)) CommitField(st, rec->id, "dismount_in_combat", disCbt);
        }

        if (ImGui::CollapsingHeader("解锁门槛", ImGuiTreeNodeFlags_DefaultOpen)) {
            {
                const FieldValue bef = db.resolveField(rec->id, "level_required");
                const bool had = db.isFieldOverridden(rec->id, "level_required");
                int lv = static_cast<int>(ResolveInt(db, rec->id, "level_required", 1));
                if (ImGui::SliderInt("需求英雄等级", &lv, 1, 60, "Lv.%d")) {
                    db.setField(rec->id, "level_required", static_cast<int64_t>(lv));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "level_required", bef, had, "修改坐骑需求等级");
            }
            DrawFactionRefCombo(st, rec->id, "req_faction", "需求声望阵营", true);
            DrawStandingMinCombo(st, rec->id, "req_standing_min", "最低声望阶层");
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// 6. REPUTATION FACTION VISUAL EDITOR
// ===========================================================================

void DrawFactionCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string desc = ResolveDescText(db, rec.id);
    const std::string icon = ResolveStr(db, rec.id, "icon", "");
    const std::string group = ResolveStr(db, rec.id, "group", "主要阵营");
    const Color4 fc = ObjectDatabase::ParseHexColor(ResolveStr(db, rec.id, "color_hex", "#d4af37"));
    const int32_t initRep = ob::ClampReputation(static_cast<int32_t>(ResolveInt(db, rec.id, "initial_rep", 0)));
    const bool visible = ResolveBool(db, rec.id, "visible", true);

    const ob::ReputationStanding stand = ob::ReputationStandingFromValue(initRep);
    const ImVec4 standCol = StandingColor(stand);
    const float priceMul = ob::ReputationPriceMultiplier(stand);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.060f, 0.082f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(fc.r, fc.g, fc.b, 0.95f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 2.0f);
    ImGui::BeginChild("FactionCardPreview", ImVec2(0, 0), true);

    uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
    if (tex) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    } else {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImU32 fillCol = IM_COL32(static_cast<int>(fc.r * 255), static_cast<int>(fc.g * 255), static_cast<int>(fc.b * 255), 220);
        dl->AddRectFilled(p0, ImVec2(p0.x + 48, p0.y + 48), fillCol, 6.0f);
        dl->AddRect(p0, ImVec2(p0.x + 48, p0.y + 48), IM_COL32(255, 240, 200, 220), 6.0f, 0, 1.6f);
        dl->AddText(ImVec2(p0.x + 14, p0.y + 15), IM_COL32(15, 15, 20, 255), "阵营");
        ImGui::Dummy(ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(fc.r, fc.g, fc.b, 1.0f), "%s", disp.c_str());
    ImGui::TextDisabled("%s · %s", group.c_str(), visible ? "面板可见" : "隐藏阵营");
    ImGui::TextDisabled("%s (%s)", rec.id.c_str(), rec.readOnly ? "原型" : "自定义");
    ImGui::EndGroup();
    ImGui::Separator();

    if (!desc.empty()) {
        ImGui::TextWrapped("%s", desc.c_str());
        ImGui::Spacing();
    }

    // Initial Reputation Tier & Bar
    ImGui::TextColored(standCol, "初始声望: [%s] %d", ob::ReputationStandingNameZh(stand), initRep);
    const int32_t floorV = ob::ReputationStandingFloor(stand);
    float frac = 1.0f;
    std::string barTxt;
    if (stand == ob::ReputationStanding::Exalted) {
        frac = 1.0f;
        barTxt = "崇拜满级 (42000)";
    } else {
        auto nextSt = static_cast<ob::ReputationStanding>(static_cast<int>(stand) + 1);
        const int32_t ceilV = ob::ReputationStandingFloor(nextSt);
        frac = std::clamp(static_cast<float>(initRep - floorV) / static_cast<float>(std::max(1, ceilV - floorV)), 0.0f, 1.0f);
        barTxt = std::format("{} / {} ({})", initRep - floorV, ceilV - floorV, ob::ReputationStandingNameZh(stand));
    }
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, standCol);
    ImGui::ProgressBar(frac, ImVec2(-1, 18.0f), barTxt.c_str());
    ImGui::PopStyleColor();

    if (priceMul < 0.999f) {
        ImGui::TextColored(ImVec4(0.45f, 0.94f, 0.55f, 1.0f), "初始商店折扣: -%.0f%% (%.2fx)", (1.0f - priceMul) * 100.0f, priceMul);
    } else {
        ImGui::TextDisabled("初始商店价格: 原价 (1.00x，友善起享折扣)");
    }

    // Reverse References: Quests + ObjectDB (items / mounts / units)
    ImGui::Spacing();
    ImGui::Separator();
    int questRefCnt = 0;
    for (const auto& q : st.project.quests) {
        if (q.rewardRepFaction == rec.id) ++questRefCnt;
    }
    auto dbRefs = db.findReferencesTo(rec.id);
    ImGui::TextColored(ImVec4(0.68f, 0.86f, 1.0f, 1.0f), "关联玩法内容 (任务 %d / 对象 %zu)", questRefCnt, dbRefs.size());
    for (const auto& q : st.project.quests) {
        if (q.rewardRepFaction == rec.id) {
            ImGui::BulletText("[任务] %s (%+d 声望)", q.title.c_str(), q.rewardRepAmount);
        }
    }
    for (const auto& h : dbRefs) {
        const auto* sr = db.find(h.sourceObjectId);
        if (!sr) continue;
        ImGui::PushID(h.sourceObjectId.c_str());
        if (ImGui::SmallButton(ResolveDisplayName(db, sr->id).c_str())) {
            if (sr->kind == "item") { st.visSelectedItemId = sr->id; st.requestedVisualSystemTab = 1; }
            else if (sr->kind == "mount") { st.visSelectedMountId = sr->id; st.requestedVisualSystemTab = 4; }
            else JumpToObjectDb(st, sr->kind, sr->id);
        }
        ImGui::SameLine();
        if (sr->kind == "unit") {
            int rk = static_cast<int>(ResolveInt(db, sr->id, "rep_kill_amount", 0));
            ImGui::TextDisabled("[单位 击杀%+d]", rk);
        } else {
            ImGui::TextDisabled("[%s · %s]", sr->kind.c_str(), h.fieldKey.c_str());
        }
        ImGui::PopID();
    }
    if (questRefCnt == 0 && dbRefs.empty()) {
        ImGui::TextDisabled("暂无任务/物品/坐骑/单位引用此阵营");
    }

    ImGui::Spacing();
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "faction", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawFactionVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allFactions = db.listByKind("faction");

    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##VisFactionSearch", "搜索阵营名/分组/ID...", st.visFactionSearchBuf, sizeof(st.visFactionSearchBuf));
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建声望阵营") && !allFactions.empty()) {
        std::string baseId = (!st.visSelectedFactionId.empty() && db.find(st.visSelectedFactionId))
                           ? st.visSelectedFactionId : allFactions.front()->id;
        std::string nid = DeriveCustomObject(st, baseId, "faction.custom.order", "新自定义阵营");
        if (!nid.empty()) st.visSelectedFactionId = nid;
    }
    ImGui::Separator();

    std::vector<const ObjectRecord*> filtered;
    for (const auto* rec : allFactions) {
        std::string disp = ResolveDisplayName(db, rec->id);
        std::string grp = ResolveStr(db, rec->id, "group", "");
        if (st.visFactionSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visFactionSearchBuf) &&
            !ContainsCaseInsensitive(grp, st.visFactionSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visFactionSearchBuf)) continue;
        filtered.push_back(rec);
    }
    if (st.visSelectedFactionId.empty() || !db.find(st.visSelectedFactionId) || db.find(st.visSelectedFactionId)->kind != "faction") {
        if (!filtered.empty()) st.visSelectedFactionId = filtered.front()->id;
        else if (!allFactions.empty()) st.visSelectedFactionId = allFactions.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.30f, 210.0f, 300.0f);
    const float cardW = std::clamp(availW * 0.32f, 250.0f, 350.0f);

    // Left: Faction list
    ImGui::BeginChild("FactionListPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 个声望阵营", filtered.size(), allFactions.size());
    ImGui::Separator();
    for (const auto* rec : filtered) {
        const std::string disp = ResolveDisplayName(db, rec->id);
        const std::string grp = ResolveStr(db, rec->id, "group", "主要阵营");
        const std::string icon = ResolveStr(db, rec->id, "icon", "");
        const Color4 fc = ObjectDatabase::ParseHexColor(ResolveStr(db, rec->id, "color_hex", "#d4af37"));
        const int32_t rep = ob::ClampReputation(static_cast<int32_t>(ResolveInt(db, rec->id, "initial_rep", 0)));
        const auto stand = ob::ReputationStandingFromValue(rep);
        const bool sel = (rec->id == st.visSelectedFactionId);

        ImGui::PushID(rec->id.c_str());
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable("##frow", sel, 0, ImVec2(rw, 42.0f))) st.visSelectedFactionId = rec->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImU32 fCol = IM_COL32(static_cast<int>(fc.r * 255), static_cast<int>(fc.g * 255), static_cast<int>(fc.b * 255), 255);
        uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), fCol, 4.0f);
        }
        dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), fCol, 4.0f, 0, sel ? 2.0f : 1.2f);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 4), fCol, disp.c_str());
        std::string sub = std::format("{} · [{}] ({})", grp, ob::ReputationStandingNameZh(stand), rep);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 22), ImGui::ColorConvertFloat4ToU32(StandingColor(stand)), sub.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Card Preview
    ImGui::BeginChild("FactionPreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedFactionId); rec && rec->kind == "faction") {
        DrawFactionCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Properties
    ImGui::BeginChild("FactionPropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedFactionId); rec && rec->kind == "faction") {
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义阵营", ImVec2(-1, 0))) {
                std::string nid = DeriveCustomObject(st, rec->id, "faction.custom.order");
                if (!nid.empty()) st.visSelectedFactionId = nid;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        ImGui::BeginDisabled(rec->readOnly);

        if (ImGui::CollapsingHeader("基础信息、配色与图标", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string disp = ResolveDisplayName(db, rec->id);
            if (VisInputStdString("阵营名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
            }
            std::string desc = ResolveDescText(db, rec->id);
            if (VisInputStdString("阵营简介", desc, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitDescText(st, rec->id, desc);
            }
            ImGui::TextDisabled("阵营徽章图标:");
            DrawIconVisualPicker(st, rec->id, "faction_icon");

            std::string grp = ResolveStr(db, rec->id, "group", "主要阵营");
            if (VisInputStdString("所属分组", grp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitField(st, rec->id, "group", grp, "修改阵营分组");
            }
            static const char* kGroupPresets[] = {"联盟阵营", "部落阵营", "中立阵营", "敌对势力", "主要阵营"};
            for (int i = 0; i < 5; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 3.0f);
                if (ImGui::SmallButton(kGroupPresets[i])) {
                    CommitField(st, rec->id, "group", std::string(kGroupPresets[i]), "设置阵营分组");
                }
            }

            {
                const FieldValue bef = db.resolveField(rec->id, "color_hex");
                const bool had = db.isFieldOverridden(rec->id, "color_hex");
                Color4 fc = ObjectDatabase::ParseHexColor(ResolveStr(db, rec->id, "color_hex", "#d4af37"));
                float rgb[3] = {fc.r, fc.g, fc.b};
                if (ImGui::ColorEdit3("阵营主题色", rgb)) {
                    db.setField(rec->id, "color_hex", FormatHexColorRgb(rgb));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "color_hex", bef, had, "修改阵营主题色");
            }

            bool vis = ResolveBool(db, rec->id, "visible", true);
            if (ImGui::Checkbox("在玩家声望窗口 [U] 中显示", &vis)) CommitField(st, rec->id, "visible", vis);
        }

        if (ImGui::CollapsingHeader("初始声望与 8 阶快速定位", ImGuiTreeNodeFlags_DefaultOpen)) {
            {
                const FieldValue bef = db.resolveField(rec->id, "initial_rep");
                const bool had = db.isFieldOverridden(rec->id, "initial_rep");
                int rep = static_cast<int>(ResolveInt(db, rec->id, "initial_rep", 0));
                if (ImGui::SliderInt("初始声望值", &rep, ob::kRepMin, ob::kRepMax)) {
                    db.setField(rec->id, "initial_rep", static_cast<int64_t>(ob::ClampReputation(rep)));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "initial_rep", bef, had, "修改初始声望值");
            }
            ImGui::TextDisabled("点击阶层直接设置对应下限声望:");
            for (int i = 0; i < ob::ReputationStandingCount; ++i) {
                if (i > 0 && i != 4) ImGui::SameLine(0.0f, 4.0f);
                auto s = static_cast<ob::ReputationStanding>(i);
                ImGui::PushStyleColor(ImGuiCol_Text, StandingColor(s));
                if (ImGui::SmallButton(ob::ReputationStandingNameZh(s))) {
                    CommitField(st, rec->id, "initial_rep", static_cast<int64_t>(ob::ReputationStandingFloor(s)), "设置初始声望阶层");
                }
                ImGui::PopStyleColor();
            }
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// 7. GLYPH VISUAL EDITOR
// ===========================================================================

struct GlyphModSpec { const char* key; const char* label; const char* fmtSign; float minPct; float maxPct; };
constexpr GlyphModSpec kGlyphAbilityMods[] = {
    {"ability_dmg_pct",       "技能伤害",     "+%.0f%%", -90.0f, 200.0f},
    {"ability_cd_pct",        "冷却缩减",     "-%.0f%%", -90.0f, 200.0f},
    {"ability_mana_pct",      "法力消耗缩减", "-%.0f%%", -90.0f, 200.0f},
    {"ability_crit",          "技能暴击率",   "+%.1f%%", -100.0f, 100.0f},
    {"ability_radius_pct",    "作用半径",     "+%.0f%%", -90.0f, 200.0f},
    {"ability_range_pct",     "施法距离",     "+%.0f%%", -90.0f, 200.0f},
    {"ability_cast_time_pct", "施法时间缩减", "-%.0f%%", -90.0f, 200.0f},
};

struct SimpleStatSpec { const char* key; const char* label; bool isPct; float minVal; float maxVal; float step; };
constexpr SimpleStatSpec kGlyphPassiveSpecs[] = {
    {"bonus_str",        "力量",     false, -500.0f,  500.0f,  1.0f},
    {"bonus_agi",        "敏捷",     false, -500.0f,  500.0f,  1.0f},
    {"bonus_int",        "智力",     false, -500.0f,  500.0f,  1.0f},
    {"bonus_sta",        "耐力",     false, -500.0f,  500.0f,  1.0f},
    {"bonus_spi",        "精神",     false, -500.0f,  500.0f,  1.0f},
    {"bonus_hp",         "生命值",   false, -5000.0f, 5000.0f, 10.0f},
    {"bonus_damage_pct", "伤害倍率", true,  -90.0f,   100.0f,  1.0f},
    {"bonus_crit",       "暴击率",   true,  -100.0f,  100.0f,  0.5f},
};

void DrawGlyphCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string desc = ResolveDescText(db, rec.id);
    const std::string icon = ResolveStr(db, rec.id, "icon", "");
    const std::string gType = ResolveStr(db, rec.id, "glyph_type", "major");
    const std::string cls = ResolveStr(db, rec.id, "class_restriction", "");
    const int reqLv = static_cast<int>(ResolveInt(db, rec.id, "req_hero_level", 1));
    const std::string enhAb = ResolveStr(db, rec.id, "enhance_ability_id", "");
    const std::string unlAb = ResolveStr(db, rec.id, "unlock_ability_id", "");

    const bool isMajor = (gType != "minor");
    const ImVec4 borderCol = isMajor ? ImVec4(0.98f, 0.78f, 0.28f, 1.0f) : ImVec4(0.38f, 0.82f, 0.98f, 1.0f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.052f, 0.058f, 0.086f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 2.0f);
    ImGui::BeginChild("GlyphCardPreview", ImVec2(0, 0), true);

    uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
    if (!tex && !enhAb.empty()) tex = st.renderer.getHdAbilityIconTexture(enhAb, cls);
    if (!tex && !unlAb.empty()) tex = st.renderer.getHdAbilityIconTexture(unlAb, cls);
    if (tex) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    } else {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + 48, p0.y + 48), IM_COL32(28, 32, 48, 240), 6.0f);
        dl->AddRect(p0, ImVec2(p0.x + 48, p0.y + 48), ImGui::ColorConvertFloat4ToU32(borderCol), 6.0f, 0, 1.8f);
        dl->AddText(ImVec2(p0.x + 14, p0.y + 15), ImGui::ColorConvertFloat4ToU32(borderCol), isMajor ? "主雕" : "次雕");
        ImGui::Dummy(ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(borderCol, "%s", disp.c_str());
    ImGui::TextColored(isMajor ? ImVec4(1.0f, 0.86f, 0.42f, 1.0f) : ImVec4(0.55f, 0.90f, 1.0f, 1.0f),
                       "%s · 需求 Lv.%d", isMajor ? "主雕文" : "次级雕文", reqLv);
    const auto& ci = FindClassInfo(cls);
    ImGui::TextColored(ci.col, "职业: %s", ci.zh);
    ImGui::EndGroup();
    ImGui::Separator();

    if (!desc.empty()) {
        ImGui::TextWrapped("%s", desc.c_str());
        ImGui::Spacing();
    }

    if (!enhAb.empty()) {
        ImGui::TextColored(ImVec4(0.42f, 0.94f, 0.62f, 1.0f), "强化技能: %s", ResolveDisplayName(db, enhAb).c_str());
    }
    if (!unlAb.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.34f, 1.0f), "解锁技能: %s", ResolveDisplayName(db, unlAb).c_str());
    }
    for (const auto& m : kGlyphAbilityMods) {
        double v = ResolveFloat(db, rec.id, m.key, 0.0);
        if (std::abs(v) > 0.0001) {
            ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.50f, 1.0f), "  %s %+.1f%%", m.label, v * 100.0);
        }
    }

    bool anyPassive = false;
    for (const auto& sp : kGlyphPassiveSpecs) {
        double v = ResolveFloat(db, rec.id, sp.key, 0.0);
        if (std::abs(v) > 0.0001) {
            if (!anyPassive) {
                ImGui::Spacing();
                ImGui::TextDisabled("被动属性加成:");
                anyPassive = true;
            }
            if (sp.isPct) ImGui::TextColored(ImVec4(0.70f, 0.88f, 1.0f, 1.0f), "  %+.1f%% %s", v * 100.0, sp.label);
            else ImGui::TextColored(ImVec4(0.70f, 0.88f, 1.0f, 1.0f), "  %+.0f %s", v, sp.label);
        }
    }

    // Reverse references
    ImGui::Spacing();
    ImGui::Separator();
    auto refs = db.findReferencesTo(rec.id);
    ImGui::TextColored(ImVec4(0.76f, 0.62f, 1.0f, 1.0f), "关联卷轴/引用 (%zu)", refs.size());
    if (refs.empty()) {
        ImGui::TextDisabled("暂无物品教授此雕文");
    } else {
        for (const auto& h : refs) {
            ImGui::PushID(h.sourceObjectId.c_str());
            if (ImGui::SmallButton(ResolveDisplayName(db, h.sourceObjectId).c_str())) {
                if (const auto* sr = db.find(h.sourceObjectId); sr && sr->kind == "item") {
                    st.visSelectedItemId = sr->id;
                    st.requestedVisualSystemTab = 1;
                } else {
                    JumpToObjectDb(st, "item", h.sourceObjectId);
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", h.fieldKey.c_str());
            ImGui::PopID();
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "glyph", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawGlyphVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allGlyphs = db.listByKind("glyph");
    auto allAbilities = db.listByKind("ability");

    // Top Filter Bar
    ImGui::SetNextItemWidth(175.0f);
    ImGui::InputTextWithHint("##VisGlyphSearch", "搜索雕文名/ID...", st.visGlyphSearchBuf, sizeof(st.visGlyphSearchBuf));
    ImGui::SameLine();
    static const char* kGTypes[] = {"全部类型", "主雕文", "次级雕文"};
    ImGui::SetNextItemWidth(92.0f);
    ImGui::Combo("##VisGlyphTypeF", &st.visGlyphTypeFilter, kGTypes, 3);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(104.0f);
    const char* clsPreview = (st.visGlyphClassFilter == 0) ? "全部职业"
                           : kClassList[std::clamp(st.visGlyphClassFilter - 1, 0, kClassCount - 1)].zh;
    if (ImGui::BeginCombo("##VisGlyphClsF", clsPreview)) {
        if (ImGui::Selectable("全部职业", st.visGlyphClassFilter == 0)) st.visGlyphClassFilter = 0;
        for (int i = 0; i < kClassCount; ++i) {
            ImGui::PushStyleColor(ImGuiCol_Text, kClassList[i].col);
            if (ImGui::Selectable(kClassList[i].zh, st.visGlyphClassFilter == i + 1)) st.visGlyphClassFilter = i + 1;
            ImGui::PopStyleColor();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建雕文") && !allGlyphs.empty()) {
        std::string baseId = (!st.visSelectedGlyphId.empty() && db.find(st.visSelectedGlyphId))
                           ? st.visSelectedGlyphId : allGlyphs.front()->id;
        std::string nid = DeriveCustomObject(st, baseId, "glyph.custom.scroll", "新自定义雕文");
        if (!nid.empty()) st.visSelectedGlyphId = nid;
    }
    ImGui::Separator();

    std::vector<const ObjectRecord*> filtered;
    for (const auto* rec : allGlyphs) {
        std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visGlyphSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visGlyphSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visGlyphSearchBuf)) continue;
        std::string gt = ResolveStr(db, rec->id, "glyph_type", "major");
        if (st.visGlyphTypeFilter == 1 && gt != "major") continue;
        if (st.visGlyphTypeFilter == 2 && gt != "minor") continue;
        if (st.visGlyphClassFilter > 0) {
            std::string clsKey = kClassList[st.visGlyphClassFilter - 1].key;
            if (ResolveStr(db, rec->id, "class_restriction", "") != clsKey) continue;
        }
        filtered.push_back(rec);
    }
    if (st.visSelectedGlyphId.empty() || !db.find(st.visSelectedGlyphId) || db.find(st.visSelectedGlyphId)->kind != "glyph") {
        if (!filtered.empty()) st.visSelectedGlyphId = filtered.front()->id;
        else if (!allGlyphs.empty()) st.visSelectedGlyphId = allGlyphs.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.30f, 210.0f, 300.0f);
    const float cardW = std::clamp(availW * 0.30f, 240.0f, 330.0f);

    // Left: List
    ImGui::BeginChild("GlyphListPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 个雕文", filtered.size(), allGlyphs.size());
    ImGui::Separator();
    for (const auto* rec : filtered) {
        const std::string disp = ResolveDisplayName(db, rec->id);
        const bool isMajor = ResolveStr(db, rec->id, "glyph_type", "major") != "minor";
        const std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
        const std::string icon = ResolveStr(db, rec->id, "icon", "");
        const std::string enhAb = ResolveStr(db, rec->id, "enhance_ability_id", "");
        const int lv = static_cast<int>(ResolveInt(db, rec->id, "req_hero_level", 1));
        const bool sel = (rec->id == st.visSelectedGlyphId);
        const ImU32 gCol = isMajor ? IM_COL32(250, 200, 72, 255) : IM_COL32(96, 210, 250, 255);

        ImGui::PushID(rec->id.c_str());
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable("##grow", sel, 0, ImVec2(rw, 42.0f))) st.visSelectedGlyphId = rec->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
        if (!tex && !enhAb.empty()) tex = st.renderer.getHdAbilityIconTexture(enhAb, cls);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), IM_COL32(28, 34, 48, 235), 4.0f);
            dl->AddText(ImVec2(p0.x + 12, p0.y + 13), gCol, isMajor ? "主" : "次");
        }
        dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), gCol, 4.0f, 0, sel ? 2.0f : 1.3f);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 4), gCol, disp.c_str());
        std::string sub = std::format("{} · {} · Lv.{}", isMajor ? "主雕文" : "次级", FindClassInfo(cls).zh, lv);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 22), IM_COL32(165, 178, 196, 215), sub.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Card Preview
    ImGui::BeginChild("GlyphPreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedGlyphId); rec && rec->kind == "glyph") {
        DrawGlyphCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Properties
    ImGui::BeginChild("GlyphPropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedGlyphId); rec && rec->kind == "glyph") {
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义雕文", ImVec2(-1, 0))) {
                std::string nid = DeriveCustomObject(st, rec->id, "glyph.custom.scroll");
                if (!nid.empty()) st.visSelectedGlyphId = nid;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        ImGui::BeginDisabled(rec->readOnly);

        if (ImGui::CollapsingHeader("基础信息与图标", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string disp = ResolveDisplayName(db, rec->id);
            if (VisInputStdString("雕文名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
            }
            std::string desc = ResolveDescText(db, rec->id);
            if (VisInputStdString("效果描述", desc, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitDescText(st, rec->id, desc);
            }
            ImGui::TextDisabled("雕文图标 (留空时自动借用强化技能图标):");
            DrawIconVisualPicker(st, rec->id, "glyph_icon");
        }

        if (ImGui::CollapsingHeader("雕文规则与职业", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string gt = ResolveStr(db, rec->id, "glyph_type", "major");
            bool isMaj = (gt != "minor");
            if (isMaj) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.42f, 0.14f, 1.0f));
            if (ImGui::SmallButton("主雕文 (major)")) CommitField(st, rec->id, "glyph_type", std::string("major"));
            if (isMaj) ImGui::PopStyleColor();
            ImGui::SameLine();
            if (!isMaj) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.45f, 0.62f, 1.0f));
            if (ImGui::SmallButton("次级雕文 (minor)")) CommitField(st, rec->id, "glyph_type", std::string("minor"));
            if (!isMaj) ImGui::PopStyleColor();

            std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
            if (ImGui::BeginCombo("职业限定", FindClassInfo(cls).zh)) {
                for (int i = 0; i < kClassCount; ++i) {
                    ImGui::PushStyleColor(ImGuiCol_Text, kClassList[i].col);
                    if (ImGui::Selectable(kClassList[i].zh, cls == kClassList[i].key)) {
                        CommitField(st, rec->id, "class_restriction", std::string(kClassList[i].key));
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndCombo();
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "req_hero_level");
                const bool had = db.isFieldOverridden(rec->id, "req_hero_level");
                int lv = static_cast<int>(ResolveInt(db, rec->id, "req_hero_level", 1));
                if (ImGui::SliderInt("需求英雄等级", &lv, 1, 60, "Lv.%d")) {
                    db.setField(rec->id, "req_hero_level", static_cast<int64_t>(lv));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "req_hero_level", bef, had, "修改雕文需求等级");
            }
        }

        if (ImGui::CollapsingHeader("技能绑定与强化参数", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto drawAbilityCombo = [&](const char* fk, const char* lbl) {
                std::string cur = ResolveStr(db, rec->id, fk, "");
                std::string prev = cur.empty() ? "<无>" : ResolveDisplayName(db, cur);
                if (ImGui::BeginCombo(lbl, prev.c_str())) {
                    if (ImGui::Selectable("<无>", cur.empty())) CommitField(st, rec->id, fk, std::string(""));
                    for (const auto* ab : allAbilities) {
                        std::string row = std::format("{} ({})##{}", ResolveDisplayName(db, ab->id), ab->id, ab->id);
                        if (ImGui::Selectable(row.c_str(), cur == ab->id)) {
                            CommitField(st, rec->id, fk, ab->id);
                        }
                    }
                    ImGui::EndCombo();
                }
            };
            drawAbilityCombo("enhance_ability_id", "强化目标技能");
            drawAbilityCombo("unlock_ability_id", "额外解锁技能");

            for (const auto& m : kGlyphAbilityMods) {
                const FieldValue bef = db.resolveField(rec->id, m.key);
                const bool had = db.isFieldOverridden(rec->id, m.key);
                float pct = static_cast<float>(ResolveFloat(db, rec->id, m.key, 0.0) * 100.0);
                if (ImGui::SliderFloat(m.label, &pct, m.minPct, m.maxPct, "%+.1f%%")) {
                    db.setField(rec->id, m.key, static_cast<double>(pct) * 0.01);
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, m.key, bef, had, std::string("修改雕文 ") + m.label);
            }
        }

        if (ImGui::CollapsingHeader("被动属性加成", ImGuiTreeNodeFlags_DefaultOpen)) {
            int cnt = 0;
            for (const auto& sp : kGlyphPassiveSpecs) {
                double val = ResolveFloat(db, rec->id, sp.key, 0.0);
                if (std::abs(val) <= 0.0001) continue;
                ++cnt;
                ImGui::PushID(sp.key);
                const FieldValue bef = db.resolveField(rec->id, sp.key);
                const bool had = db.isFieldOverridden(rec->id, sp.key);
                float uiV = static_cast<float>(sp.isPct ? val * 100.0 : val);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 32.0f);
                if (ImGui::DragFloat(sp.label, &uiV, sp.step, sp.minVal, sp.maxVal, sp.isPct ? "%+.1f%%" : "%+.0f")) {
                    db.setField(rec->id, sp.key, sp.isPct ? static_cast<double>(uiV) * 0.01 : static_cast<double>(uiV));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, sp.key, bef, had, std::string("修改雕文 ") + sp.label);
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) CommitField(st, rec->id, sp.key, 0.0);
                ImGui::PopID();
            }
            if (cnt == 0) ImGui::TextDisabled("暂无被动属性加成");
            if (ImGui::BeginCombo("+ 添加被动属性##gstat", "选择属性词条...")) {
                for (const auto& sp : kGlyphPassiveSpecs) {
                    if (std::abs(ResolveFloat(db, rec->id, sp.key, 0.0)) > 0.0001) continue;
                    if (ImGui::Selectable(sp.label)) {
                        double initV = sp.isPct ? 0.05 : static_cast<double>(sp.step * 5.0f);
                        CommitField(st, rec->id, sp.key, initV);
                    }
                }
                ImGui::EndCombo();
            }
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// 8. RUNE VISUAL EDITOR
// ===========================================================================

constexpr SimpleStatSpec kRuneStatSpecs[] = {
    {"bonus_damage",       "攻击力",     false, -5000.0f, 5000.0f, 2.0f},
    {"bonus_attack_power", "攻击强度",   false, -5000.0f, 5000.0f, 2.0f},
    {"bonus_spell_damage", "法术强度",   false, -5000.0f, 5000.0f, 2.0f},
    {"bonus_aspd_pct",     "攻击速度",   true,  -1000.0f, 1000.0f, 1.0f},
    {"bonus_armor",        "护甲",       false, -5000.0f, 5000.0f, 5.0f},
    {"bonus_hp",           "生命值",     false, -5000.0f, 5000.0f, 10.0f},
    {"bonus_magic_resist", "魔法抗性",   false, -5000.0f, 5000.0f, 2.0f},
    {"bonus_str",          "力量",       false, -500.0f,  500.0f,  1.0f},
    {"bonus_agi",          "敏捷",       false, -500.0f,  500.0f,  1.0f},
    {"bonus_sta",          "耐力",       false, -500.0f,  500.0f,  1.0f},
    {"bonus_spi",          "精神",       false, -500.0f,  500.0f,  1.0f},
    {"bonus_int",          "智力",       false, -500.0f,  500.0f,  1.0f},
    {"bonus_mp5",          "回蓝/5秒",   false, -500.0f,  500.0f,  1.0f},
    {"bonus_speed_pct",    "移动速度",   true,  -1000.0f, 1000.0f, 1.0f},
    {"bonus_crit",         "暴击率",     true,  -1000.0f, 1000.0f, 0.5f},
    {"bonus_dodge",        "闪避率",     true,  -1000.0f, 1000.0f, 0.5f},
    {"bonus_hit",          "物理命中",   true,  -1000.0f, 1000.0f, 0.5f},
    {"bonus_spell_hit",    "法术命中",   true,  -1000.0f, 1000.0f, 0.5f},
    {"bonus_spell_haste",  "法术急速",   true,  0.0f,     100.0f,  0.5f},
    {"bonus_melee_haste",  "近战急速",   true,  0.0f,     100.0f,  0.5f},
    {"bonus_ranged_haste", "远程急速",   true,  0.0f,     100.0f,  0.5f},
    {"bonus_haste",        "全急速",     true,  0.0f,     100.0f,  0.5f},
    {"bonus_crit_damage",  "暴击伤害",   true,  -1000.0f, 1000.0f, 1.0f},
};

void DrawRuneCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string desc = ResolveDescText(db, rec.id);
    const std::string icon = ResolveStr(db, rec.id, "icon", "");
    const std::string rType = ResolveStr(db, rec.id, "rune_type", "offense");
    const int tier = static_cast<int>(ResolveInt(db, rec.id, "tier", 1));
    const std::string cls = ResolveStr(db, rec.id, "class_restriction", "");
    const std::string hitBuff = ResolveStr(db, rec.id, "on_hit_buff", "");
    const std::string procBuff = ResolveStr(db, rec.id, "proc_self_buff", "");
    const double procChance = ResolveFloat(db, rec.id, "proc_chance", 0.0);
    const double procCd = ResolveFloat(db, rec.id, "proc_cooldown_sec", 0.0);
    const int runeWs = static_cast<int>(ResolveInt(db, rec.id, "bonus_weapon_skill", 0));
    const double lifesteal = ResolveFloat(db, rec.id, "on_hit_lifesteal", 0.0);
    const auto& rts = FindRuneTypeStyle(rType);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.052f, 0.056f, 0.082f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_Border, rts.col);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 2.0f);
    ImGui::BeginChild("RuneCardPreview", ImVec2(0, 0), true);

    uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
    if (tex) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)), ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    } else {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 c(p0.x + 24.0f, p0.y + 24.0f);
        ImVec2 pts[4] = {{c.x, p0.y + 3}, {p0.x + 45, c.y}, {c.x, p0.y + 45}, {p0.x + 3, c.y}};
        dl->AddConvexPolyFilled(pts, 4, ImGui::ColorConvertFloat4ToU32(ImVec4(rts.col.x, rts.col.y, rts.col.z, 0.35f)));
        dl->AddPolyline(pts, 4, rts.col32, ImDrawFlags_Closed, 2.0f);
        std::string tStr = std::format("T{}", tier);
        dl->AddText(ImVec2(c.x - 8, c.y - 7), rts.col32, tStr.c_str());
        ImGui::Dummy(ImVec2(48, 48));
        ImGui::SameLine(0.0f, 10.0f);
    }
    ImGui::BeginGroup();
    ImGui::TextColored(rts.col, "%s", disp.c_str());
    ImGui::TextColored(rts.col, "%s符文 · T%d", rts.zh, tier);
    const auto& ci = FindClassInfo(cls);
    ImGui::TextColored(ci.col, "职业: %s", ci.zh);
    ImGui::EndGroup();
    ImGui::Separator();

    if (!desc.empty()) {
        ImGui::TextWrapped("%s", desc.c_str());
        ImGui::Spacing();
    }

    int statCount = 0;
    for (const auto& sp : kRuneStatSpecs) {
        double v = ResolveFloat(db, rec.id, sp.key, 0.0);
        if (std::abs(v) <= 0.0001) continue;
        ++statCount;
        if (sp.isPct) ImGui::TextColored(ImVec4(0.32f, 0.94f, 0.46f, 1.0f), "镶嵌：%s %+.1f%%", sp.label, v * 100.0);
        else ImGui::TextColored(ImVec4(0.32f, 0.94f, 0.46f, 1.0f), "镶嵌：%s %+.0f", sp.label, v);
    }
    if (runeWs != 0) {
        ++statCount;
        ImGui::TextColored(ImVec4(0.32f, 0.94f, 0.46f, 1.0f), "镶嵌：全武器技能 %+d", runeWs);
    }
    if (statCount == 0 && hitBuff.empty() && procBuff.empty() && lifesteal <= 0.001) {
        ImGui::TextDisabled("暂无属性加成");
    }
    if (!hitBuff.empty()) {
        ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.32f, 1.0f), "命中触发：附加状态 [%s]", ResolveDisplayName(db, hitBuff).c_str());
    }
    if (!procBuff.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.34f, 1.0f), "Proc 触发：%.0f%% 获得 [%s] (CD %.0fs)",
                           (procChance > 0.001 ? procChance * 100.0 : 100.0),
                           ResolveDisplayName(db, procBuff).c_str(), procCd);
    }
    if (lifesteal > 0.001) {
        ImGui::TextColored(ImVec4(0.98f, 0.42f, 0.48f, 1.0f), "命中触发：恢复 %.0f 点生命值", lifesteal);
    }

    // Reverse references: items carrying this rune
    ImGui::Spacing();
    ImGui::Separator();
    auto refs = db.findReferencesTo(rec.id);
    ImGui::TextColored(ImVec4(0.55f, 0.90f, 1.0f, 1.0f), "关联符文石/引用 (%zu)", refs.size());
    if (refs.empty()) {
        ImGui::TextDisabled("暂无物品绑定此符文（可在物品页签设置 socket_rune）");
    } else {
        for (const auto& h : refs) {
            ImGui::PushID(h.sourceObjectId.c_str());
            if (ImGui::SmallButton(ResolveDisplayName(db, h.sourceObjectId).c_str())) {
                if (const auto* sr = db.find(h.sourceObjectId); sr && sr->kind == "item") {
                    st.visSelectedItemId = sr->id;
                    st.requestedVisualSystemTab = 1;
                } else {
                    JumpToObjectDb(st, "item", h.sourceObjectId);
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", h.fieldKey.c_str());
            ImGui::PopID();
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "rune", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawRuneVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allRunes = db.listByKind("rune");
    auto allBuffs = db.listByKind("buff");

    // Top Filter Bar
    ImGui::SetNextItemWidth(170.0f);
    ImGui::InputTextWithHint("##VisRuneSearch", "搜索符文名/ID...", st.visRuneSearchBuf, sizeof(st.visRuneSearchBuf));
    ImGui::SameLine();
    if (ImGui::SmallButton(st.visRuneTypeFilter == 0 ? "[全部]" : "全部")) st.visRuneTypeFilter = 0;
    for (int i = 0; i < kRuneTypeCount; ++i) {
        ImGui::SameLine(0.0f, 3.0f);
        bool act = (st.visRuneTypeFilter == i + 1);
        ImGui::PushStyleColor(ImGuiCol_Text, kRuneTypeStyles[i].col);
        if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.28f, 0.38f, 1.0f));
        if (ImGui::SmallButton(kRuneTypeStyles[i].zh)) st.visRuneTypeFilter = act ? 0 : (i + 1);
        if (act) ImGui::PopStyleColor();
        ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, 8.0f);
    static const char* kTierOpts[] = {"全阶", "T1", "T2", "T3", "T4", "T5"};
    ImGui::SetNextItemWidth(68.0f);
    ImGui::Combo("##VisRuneTierF", &st.visRuneTierFilter, kTierOpts, 6);
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建符文") && !allRunes.empty()) {
        std::string baseId = (!st.visSelectedRuneId.empty() && db.find(st.visSelectedRuneId))
                           ? st.visSelectedRuneId : allRunes.front()->id;
        std::string nid = DeriveCustomObject(st, baseId, "rune.custom.gem", "新自定义符文");
        if (!nid.empty()) st.visSelectedRuneId = nid;
    }
    ImGui::Separator();

    std::vector<const ObjectRecord*> filtered;
    for (const auto* rec : allRunes) {
        std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visRuneSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visRuneSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visRuneSearchBuf)) continue;
        if (st.visRuneTypeFilter > 0 &&
            ResolveStr(db, rec->id, "rune_type", "offense") != kRuneTypeStyles[st.visRuneTypeFilter - 1].key) continue;
        if (st.visRuneTierFilter > 0 &&
            static_cast<int>(ResolveInt(db, rec->id, "tier", 1)) != st.visRuneTierFilter) continue;
        filtered.push_back(rec);
    }
    if (st.visSelectedRuneId.empty() || !db.find(st.visSelectedRuneId) || db.find(st.visSelectedRuneId)->kind != "rune") {
        if (!filtered.empty()) st.visSelectedRuneId = filtered.front()->id;
        else if (!allRunes.empty()) st.visSelectedRuneId = allRunes.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.30f, 210.0f, 300.0f);
    const float cardW = std::clamp(availW * 0.30f, 240.0f, 330.0f);

    // Left: Rune List
    ImGui::BeginChild("RuneListPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 个符文", filtered.size(), allRunes.size());
    ImGui::Separator();
    for (const auto* rec : filtered) {
        const std::string disp = ResolveDisplayName(db, rec->id);
        const std::string rType = ResolveStr(db, rec->id, "rune_type", "offense");
        const int tier = static_cast<int>(ResolveInt(db, rec->id, "tier", 1));
        const std::string icon = ResolveStr(db, rec->id, "icon", "");
        const auto& rts = FindRuneTypeStyle(rType);
        const bool sel = (rec->id == st.visSelectedRuneId);

        ImGui::PushID(rec->id.c_str());
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable("##rrow", sel, 0, ImVec2(rw, 42.0f))) st.visSelectedRuneId = rec->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        } else {
            ImVec2 c(p0.x + 21.0f, p0.y + 21.0f);
            ImVec2 pts[4] = {{c.x, p0.y + 5}, {p0.x + 37, c.y}, {c.x, p0.y + 37}, {p0.x + 5, c.y}};
            dl->AddConvexPolyFilled(pts, 4, ImGui::ColorConvertFloat4ToU32(ImVec4(rts.col.x, rts.col.y, rts.col.z, 0.32f)));
            dl->AddPolyline(pts, 4, rts.col32, ImDrawFlags_Closed, 1.8f);
            dl->AddText(ImVec2(c.x - 7, c.y - 7), rts.col32, std::format("T{}", tier).c_str());
        }
        dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), rts.col32, 4.0f, 0, sel ? 2.0f : 1.2f);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 4), rts.col32, disp.c_str());
        std::string sub = std::format("{} · T{} · {}", rts.zh, tier, rec->readOnly ? "原型" : "自定义");
        dl->AddText(ImVec2(p0.x + 46, p0.y + 22), IM_COL32(165, 178, 196, 215), sub.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Card Preview
    ImGui::BeginChild("RunePreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedRuneId); rec && rec->kind == "rune") {
        DrawRuneCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Properties
    ImGui::BeginChild("RunePropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedRuneId); rec && rec->kind == "rune") {
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义符文", ImVec2(-1, 0))) {
                std::string nid = DeriveCustomObject(st, rec->id, "rune.custom.gem");
                if (!nid.empty()) st.visSelectedRuneId = nid;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        ImGui::BeginDisabled(rec->readOnly);

        if (ImGui::CollapsingHeader("基础信息与图标", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string disp = ResolveDisplayName(db, rec->id);
            if (VisInputStdString("符文名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
            }
            std::string desc = ResolveDescText(db, rec->id);
            if (VisInputStdString("描述文本", desc, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitDescText(st, rec->id, desc);
            }
            ImGui::TextDisabled("符文图标:");
            DrawIconVisualPicker(st, rec->id, "rune_icon");
        }

        if (ImGui::CollapsingHeader("槽位类型与阶位", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string curType = ResolveStr(db, rec->id, "rune_type", "offense");
            for (int i = 0; i < kRuneTypeCount; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 4.0f);
                bool act = (curType == kRuneTypeStyles[i].key);
                ImGui::PushStyleColor(ImGuiCol_Text, kRuneTypeStyles[i].col);
                if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.30f, 0.42f, 1.0f));
                if (ImGui::SmallButton((std::string(kRuneTypeStyles[i].zh) + "##rt").c_str())) {
                    CommitField(st, rec->id, "rune_type", std::string(kRuneTypeStyles[i].key), "修改符文类型");
                }
                if (act) ImGui::PopStyleColor();
                ImGui::PopStyleColor();
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "tier");
                const bool had = db.isFieldOverridden(rec->id, "tier");
                int tier = static_cast<int>(ResolveInt(db, rec->id, "tier", 1));
                if (ImGui::SliderInt("符文阶位 (Tier)", &tier, 1, 5, "T%d")) {
                    db.setField(rec->id, "tier", static_cast<int64_t>(tier));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "tier", bef, had, "修改符文阶位");
            }
            std::string cls = ResolveStr(db, rec->id, "class_restriction", "");
            if (ImGui::BeginCombo("职业限定", FindClassInfo(cls).zh)) {
                for (int i = 0; i < kClassCount; ++i) {
                    ImGui::PushStyleColor(ImGuiCol_Text, kClassList[i].col);
                    if (ImGui::Selectable(kClassList[i].zh, cls == kClassList[i].key)) {
                        CommitField(st, rec->id, "class_restriction", std::string(kClassList[i].key));
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("属性加成词条", ImGuiTreeNodeFlags_DefaultOpen)) {
            int cnt = 0;
            for (const auto& sp : kRuneStatSpecs) {
                double val = ResolveFloat(db, rec->id, sp.key, 0.0);
                if (std::abs(val) <= 0.0001) continue;
                ++cnt;
                ImGui::PushID(sp.key);
                const FieldValue bef = db.resolveField(rec->id, sp.key);
                const bool had = db.isFieldOverridden(rec->id, sp.key);
                float uiV = static_cast<float>(sp.isPct ? val * 100.0 : val);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 32.0f);
                if (ImGui::DragFloat(sp.label, &uiV, sp.step, sp.minVal, sp.maxVal, sp.isPct ? "%+.1f%%" : "%+.0f")) {
                    db.setField(rec->id, sp.key, sp.isPct ? static_cast<double>(uiV) * 0.01 : static_cast<double>(uiV));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, sp.key, bef, had, std::string("修改符文 ") + sp.label);
                ImGui::SameLine();
                if (ImGui::SmallButton("×")) CommitField(st, rec->id, sp.key, 0.0);
                ImGui::PopID();
            }
            if (cnt == 0) ImGui::TextDisabled("暂无属性加成词条");
            if (ImGui::BeginCombo("+ 添加属性词条##rstat", "选择属性词条...")) {
                for (const auto& sp : kRuneStatSpecs) {
                    if (std::abs(ResolveFloat(db, rec->id, sp.key, 0.0)) > 0.0001) continue;
                    if (ImGui::Selectable(sp.label)) {
                        double initV = sp.isPct ? 0.03 : static_cast<double>(sp.step * 5.0f);
                        CommitField(st, rec->id, sp.key, initV);
                    }
                }
                ImGui::EndCombo();
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "bonus_weapon_skill");
                const bool had = db.isFieldOverridden(rec->id, "bonus_weapon_skill");
                int rws = static_cast<int>(ResolveInt(db, rec->id, "bonus_weapon_skill", 0));
                if (ImGui::SliderInt("全武器技能加值", &rws, 0, 30, "+%d")) {
                    db.setField(rec->id, "bonus_weapon_skill", static_cast<int64_t>(rws));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "bonus_weapon_skill", bef, had, "修改符文武器技能");
            }
        }

        if (ImGui::CollapsingHeader("命中触发与 Proc 效果", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string hitBuff = ResolveStr(db, rec->id, "on_hit_buff", "");
            std::string buffLbl = hitBuff.empty() ? "<无>" : ResolveDisplayName(db, hitBuff);
            if (!hitBuff.empty() && db.find(hitBuff)) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("命中附加状态", buffLbl.c_str())) {
                if (ImGui::Selectable("<无>", hitBuff.empty())) CommitField(st, rec->id, "on_hit_buff", std::string(""));
                for (const auto* b : allBuffs) {
                    if (ImGui::Selectable((ResolveDisplayName(db, b->id) + " (" + b->id + ")##" + b->id).c_str(), hitBuff == b->id)) {
                        CommitField(st, rec->id, "on_hit_buff", b->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!hitBuff.empty() && db.find(hitBuff)) {
                if (rec->readOnly) ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑状态##rb_hit")) {
                    st.visSelectedBuffId = hitBuff;
                    st.requestedVisualSystemTab = 9;
                }
                if (rec->readOnly) ImGui::BeginDisabled(true);
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "on_hit_lifesteal");
                const bool had = db.isFieldOverridden(rec->id, "on_hit_lifesteal");
                float ls = static_cast<float>(ResolveFloat(db, rec->id, "on_hit_lifesteal", 0.0));
                if (ImGui::SliderFloat("命中回复生命 (点)", &ls, 0.0f, 500.0f, "%.0f HP")) {
                    db.setField(rec->id, "on_hit_lifesteal", static_cast<double>(ls));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "on_hit_lifesteal", bef, had, "修改符文命中吸血");
            }
            std::string procBuff = ResolveStr(db, rec->id, "proc_self_buff", "");
            std::string procLbl = procBuff.empty() ? "<无>" : ResolveDisplayName(db, procBuff);
            if (!procBuff.empty() && db.find(procBuff)) ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 72.0f));
            if (ImGui::BeginCombo("Proc 自身增益", procLbl.c_str())) {
                if (ImGui::Selectable("<无>", procBuff.empty())) CommitField(st, rec->id, "proc_self_buff", std::string(""));
                for (const auto* b : allBuffs) {
                    if (ImGui::Selectable((ResolveDisplayName(db, b->id) + " (" + b->id + ")##rp_" + b->id).c_str(), procBuff == b->id)) {
                        CommitField(st, rec->id, "proc_self_buff", b->id);
                    }
                }
                ImGui::EndCombo();
            }
            if (!procBuff.empty() && db.find(procBuff)) {
                if (rec->readOnly) ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::SmallButton("编辑状态##rb_proc")) {
                    st.visSelectedBuffId = procBuff;
                    st.requestedVisualSystemTab = 9;
                }
                if (rec->readOnly) ImGui::BeginDisabled(true);
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "proc_chance");
                const bool had = db.isFieldOverridden(rec->id, "proc_chance");
                float pc = static_cast<float>(ResolveFloat(db, rec->id, "proc_chance", 0.0) * 100.0);
                if (ImGui::SliderFloat("Proc 概率 (0=必定)", &pc, 0.0f, 100.0f, "%.1f%%")) {
                    db.setField(rec->id, "proc_chance", static_cast<double>(pc) * 0.01);
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "proc_chance", bef, had, "修改符文Proc概率");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "proc_cooldown_sec");
                const bool had = db.isFieldOverridden(rec->id, "proc_cooldown_sec");
                float pcd = static_cast<float>(ResolveFloat(db, rec->id, "proc_cooldown_sec", 0.0));
                if (ImGui::DragFloat("Proc 内置CD (秒)", &pcd, 0.5f, 0.0f, 600.0f, "%.1f 秒")) {
                    db.setField(rec->id, "proc_cooldown_sec", static_cast<double>(pcd));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "proc_cooldown_sec", bef, had, "修改符文Proc内置CD");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "proc_glow_sec");
                const bool had = db.isFieldOverridden(rec->id, "proc_glow_sec");
                float pgl = static_cast<float>(ResolveFloat(db, rec->id, "proc_glow_sec", 0.0));
                if (ImGui::DragFloat("Proc 流光持续 (秒)", &pgl, 0.5f, 0.0f, 120.0f, "%.1f 秒")) {
                    db.setField(rec->id, "proc_glow_sec", static_cast<double>(pgl));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "proc_glow_sec", bef, had, "修改符文Proc流光时长");
            }
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// ===========================================================================
// 9. BUFF / STATUS VISUAL EDITOR
// ===========================================================================

struct BuffHasteSpec { const char* key; const char* label; const char* tip; };
constexpr BuffHasteSpec kBuffHasteSpecs[] = {
    {"haste_pct",        "全急速",   "同时影响法术读条/GCD、近战普攻与远程攻速（负值=减急速，范围 -50% ~ +200%）"},
    {"spell_haste_pct",  "法术急速", "缩短法术施法时间与公共冷却 GCD（负值=延长施法，范围 -50% ~ +200%）"},
    {"melee_haste_pct",  "近战急速", "加快近战武器平砍频率（负值=降低近战攻速，范围 -50% ~ +200%）"},
    {"ranged_haste_pct", "远程急速", "加快弓/弩/枪远程射击频率（负值=降低远程攻速，范围 -50% ~ +200%）"},
};

struct BuffControlSpec { const char* key; const char* label; ImVec4 col; };
constexpr BuffControlSpec kBuffControlSpecs[] = {
    {"is_stunned",      "晕眩",       ImVec4(1.00f, 0.78f, 0.28f, 1.0f)},
    {"is_rooted",       "定身",       ImVec4(0.45f, 0.88f, 0.42f, 1.0f)},
    {"is_silenced",     "沉默",       ImVec4(0.76f, 0.56f, 1.00f, 1.0f)},
    {"is_disarmed",     "缴械",       ImVec4(0.96f, 0.56f, 0.34f, 1.0f)},
    {"is_polymorph",    "变形",       ImVec4(0.96f, 0.68f, 0.86f, 1.0f)},
    {"break_on_damage", "受击解除",   ImVec4(0.94f, 0.82f, 0.56f, 1.0f)},
    {"is_taunted",      "嘲讽",       ImVec4(0.98f, 0.36f, 0.34f, 1.0f)},
    {"is_invulnerable", "无敌",       ImVec4(1.00f, 0.92f, 0.45f, 1.0f)},
    {"is_stealth",      "潜行",       ImVec4(0.55f, 0.78f, 0.98f, 1.0f)},
};

constexpr SlotInfo kDispelTypesZh[] = {
    {"none",    "不可驱散 (none)"},
    {"magic",   "魔法 (magic)"},
    {"curse",   "诅咒 (curse)"},
    {"disease", "疾病 (disease)"},
    {"poison",  "中毒 (poison)"},
};

constexpr SlotInfo kStackRulesZh[] = {
    {"refresh",     "刷新时长 (refresh)"},
    {"stack",       "叠加层数 (stack)"},
    {"independent", "独立实例 (independent)"},
};

constexpr SlotInfo kDotSchoolsZh[] = {
    {"physical", "物理 (physical)"},
    {"fire",     "火焰 (fire)"},
    {"frost",    "冰霜 (frost)"},
    {"arcane",   "奥术 (arcane)"},
    {"shadow",   "暗影 (shadow)"},
    {"nature",   "自然 (nature)"},
};

const char* LookupSlotInfoZh(const SlotInfo* arr, std::size_t n, std::string_view key, const char* fb) {
    for (std::size_t i = 0; i < n; ++i) {
        if (key == arr[i].key) return arr[i].zh;
    }
    return fb;
}

bool BuffHasAnyHaste(const ObjectDatabase& db, const std::string& id) {
    for (const auto& sp : kBuffHasteSpecs) {
        if (std::abs(ResolveFloat(db, id, sp.key, 0.0)) > 0.0001) return true;
    }
    return false;
}

bool BuffHasAnyControl(const ObjectDatabase& db, const std::string& id) {
    for (const auto& sp : kBuffControlSpecs) {
        if (ResolveBool(db, id, sp.key, false)) return true;
    }
    return false;
}

std::string SummarizeBuffTags(const ObjectDatabase& db, const std::string& id) {
    std::string out;
    auto add = [&](const std::string& s) {
        if (!out.empty()) out += " · ";
        out += s;
    };
    const double hAll = ResolveFloat(db, id, "haste_pct", 0.0);
    const double hSp  = ResolveFloat(db, id, "spell_haste_pct", 0.0);
    const double hMe  = ResolveFloat(db, id, "melee_haste_pct", 0.0);
    const double hRg  = ResolveFloat(db, id, "ranged_haste_pct", 0.0);
    if (std::abs(hAll) > 0.0001) add(std::format("全急速{:+.0f}%", hAll * 100.0));
    if (std::abs(hSp)  > 0.0001) add(std::format("法急{:+.0f}%", hSp * 100.0));
    if (std::abs(hMe)  > 0.0001) add(std::format("近急{:+.0f}%", hMe * 100.0));
    if (std::abs(hRg)  > 0.0001) add(std::format("远急{:+.0f}%", hRg * 100.0));
    const double dot = ResolveFloat(db, id, "dot_per_sec", 0.0);
    if (dot > 0.01) add(std::format("DoT {:.0f}/s", dot));
    const double shd = ResolveFloat(db, id, "shield_absorb", 0.0);
    if (shd > 0.01) add(std::format("护盾 {:.0f}", shd));
    for (const auto& cc : kBuffControlSpecs) {
        if (ResolveBool(db, id, cc.key, false)) {
            add(cc.label);
            break;
        }
    }
    if (out.empty()) {
        const double dmg = ResolveFloat(db, id, "damage_pct", 0.0);
        const double spd = ResolveFloat(db, id, "move_speed_pct", 0.0);
        const double aspd = ResolveFloat(db, id, "attack_speed_pct", 0.0);
        const double arm = ResolveFloat(db, id, "armor_flat", 0.0);
        if (std::abs(dmg) > 0.0001) add(std::format("伤害{:+.0f}%", dmg * 100.0));
        if (std::abs(aspd) > 0.0001) add(std::format("攻速{:+.0f}%", aspd * 100.0));
        if (std::abs(spd) > 0.0001) add(std::format("移速{:+.0f}%", spd * 100.0));
        if (std::abs(arm) > 0.01) add(std::format("护甲{:+.0f}", arm));
    }
    return out;
}

void DrawBuffCardPreview(EditorState& st, const ObjectRecord& rec) {
    const auto& db = st.project.objectDb;
    const std::string disp = ResolveDisplayName(db, rec.id);
    const std::string tip = ResolveTipText(db, rec.id);
    const std::string icon = ResolveStr(db, rec.id, "art_icon", "");
    const double dur = ResolveFloat(db, rec.id, "duration", 4.0);
    const bool harmful = ResolveBool(db, rec.id, "is_harmful", true);
    const std::string dispel = ResolveStr(db, rec.id, "dispel_type", "magic");
    const std::string stackRule = ResolveStr(db, rec.id, "stack_rule", "stack");
    const int maxStacks = static_cast<int>(ResolveInt(db, rec.id, "max_stacks", 1));
    const std::string formGrp = ResolveStr(db, rec.id, "form_group", "");
    const bool dispelableMagic = (dispel != "none");

    // Keep card accent as semantic red/green for editor readability, and mirror the exact in-game HUD icon below.
    const ImVec4 borderCol = harmful ? ImVec4(0.95f, 0.32f, 0.30f, 1.0f) : ImVec4(0.28f, 0.88f, 0.56f, 1.0f);
    const ImU32 borderCol32 = ImGui::ColorConvertFloat4ToU32(borderCol);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.050f, 0.055f, 0.080f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 2.0f);
    ImGui::BeginChild("BuffCardPreview", ImVec2(0, 0), true);

    // Header: Icon + Name + Type/Duration
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
    if (tex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                            ImVec2(p0.x + 2, p0.y + 2), ImVec2(p0.x + 46, p0.y + 46),
                            ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 5.0f);
    } else {
        dl->AddRectFilled(p0, ImVec2(p0.x + 48, p0.y + 48), IM_COL32(28, 32, 46, 240), 6.0f);
        dl->AddText(ImVec2(p0.x + 12, p0.y + 15), borderCol32, harmful ? "减益" : "增益");
    }
    dl->AddRect(p0, ImVec2(p0.x + 48, p0.y + 48), borderCol32, 6.0f, 0, 2.0f);
    ImGui::Dummy(ImVec2(48, 48));
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::BeginGroup();
    ImGui::TextColored(borderCol, "%s", disp.c_str());
    ImGui::TextColored(harmful ? ImVec4(1.0f, 0.56f, 0.52f, 1.0f) : ImVec4(0.46f, 0.96f, 0.68f, 1.0f),
                       dur <= 0.0001 ? "%s · 永久持续" : "%s · 持续 %.1f 秒",
                       harmful ? "减益状态 (Debuff)" : "增益状态 (Buff)", dur);
    ImGui::TextDisabled("%s · %s%s",
                        LookupSlotInfoZh(kDispelTypesZh, std::size(kDispelTypesZh), dispel, dispel.c_str()),
                        LookupSlotInfoZh(kStackRulesZh, std::size(kStackRulesZh), stackRule, stackRule.c_str()),
                        maxStacks > 1 ? std::format(" (上限{}层)", maxStacks).c_str() : "");
    ImGui::EndGroup();

    // Live in-game HUD icon preview using the exact shared GameClient renderer
    {
        ActiveBuffView sample;
        sample.buffId = rec.id;
        sample.name = disp;
        sample.icon = icon;
        sample.tip = tip;
        sample.instanceId = 1;
        sample.permanent = (dur <= 0.0001);
        sample.totalSec = sample.permanent ? 0.0f : static_cast<float>(std::max(0.1, dur));
        sample.remainingSec = sample.permanent ? 0.0f : sample.totalSec * 0.65f;
        sample.stacks = maxStacks > 1 ? std::min(maxStacks, 3) : 1;
        sample.maxStacks = maxStacks;
        sample.isHarmful = harmful;
        sample.canCancel = !harmful && formGrp.empty();
        sample.dispelType = dispel == "none" ? 0 : dispel == "curse" ? 2 : dispel == "disease" ? 3 : dispel == "poison" ? 4 : 1;

        ImGui::Spacing();
        ImGui::TextDisabled("游戏内实机图标预览 (与 GameClient 一致)：");
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        ImVec2 ip = ImGui::GetCursorScreenPos();
        WowBuffStripOptions iOpts;
        iOpts.iconSize = 36.0f;
        DrawWowBuffIcon(pdl, sample, ip, st.renderer, iOpts, false, false);
        ImGui::Dummy(ImVec2(38, 38));
        ImGui::SameLine(0.0f, 10.0f);
        std::string frameNote;
        if (harmful) {
            frameNote = (dispel == "none") ? "框色: 银灰 (不可驱散/物理减益)" : std::format("框色: 驱散色框 ({})", dispel);
        } else {
            frameNote = dispelableMagic ? "框色: 金色 (魔法增益)" : "框色: 无金框 (非驱散类/形态光环)";
        }
        if (!formGrp.empty()) frameNote += " · 右键不可取消(姿态/光环)";
        else if (!harmful) frameNote += " · 可右键取消";
        ImGui::TextDisabled("%s", frameNote.c_str());
    }
    ImGui::Separator();

    if (!tip.empty()) {
        ImGui::TextWrapped("%s", tip.c_str());
        ImGui::Spacing();
    }

    int effectCount = 0;

    // 4 Haste Modifiers (highlighted in cyan/gold)
    for (const auto& hs : kBuffHasteSpecs) {
        double v = ResolveFloat(db, rec.id, hs.key, 0.0);
        if (std::abs(v) <= 0.0001) continue;
        ++effectCount;
        ImVec4 col = (v > 0.0) ? ImVec4(0.36f, 0.92f, 1.0f, 1.0f) : ImVec4(1.0f, 0.54f, 0.44f, 1.0f);
        ImGui::TextColored(col, "⚡ %s %+.1f%%", hs.label, v * 100.0);
    }

    // Standard stat modifiers
    auto showPctMod = [&](const char* key, const char* lbl) {
        double v = ResolveFloat(db, rec.id, key, 0.0);
        if (std::abs(v) <= 0.0001) return;
        ++effectCount;
        ImVec4 col = (v > 0.0) ? ImVec4(0.34f, 0.95f, 0.48f, 1.0f) : ImVec4(1.0f, 0.52f, 0.46f, 1.0f);
        ImGui::TextColored(col, "• %s %+.1f%%", lbl, v * 100.0);
    };
    showPctMod("move_speed_pct",   "移动速度");
    showPctMod("attack_speed_pct", "攻击速度");
    showPctMod("damage_pct",       "伤害输出");
    showPctMod("threat_pct",       "仇恨倍率");

    double armFlat = ResolveFloat(db, rec.id, "armor_flat", 0.0);
    if (std::abs(armFlat) > 0.01) {
        ++effectCount;
        ImGui::TextColored(armFlat > 0 ? ImVec4(0.34f, 0.95f, 0.48f, 1.0f) : ImVec4(1.0f, 0.52f, 0.46f, 1.0f),
                           "• 护甲值 %+.0f", armFlat);
    }
    double shdAbsorb = ResolveFloat(db, rec.id, "shield_absorb", 0.0);
    if (shdAbsorb > 0.01) {
        ++effectCount;
        ImGui::TextColored(ImVec4(0.98f, 0.88f, 0.42f, 1.0f), "🛡 吸收伤害护盾 %.0f 点", shdAbsorb);
    }
    double dotDps = ResolveFloat(db, rec.id, "dot_per_sec", 0.0);
    if (dotDps > 0.01) {
        ++effectCount;
        std::string sch = ResolveStr(db, rec.id, "dot_school", "fire");
        ImGui::TextColored(ImVec4(1.0f, 0.52f, 0.26f, 1.0f), "🔥 持续伤害 %.1f/秒 (%s)",
                           dotDps, LookupSlotInfoZh(kDotSchoolsZh, std::size(kDotSchoolsZh), sch, sch.c_str()));
    }

    // Control & special flags
    bool anyCc = false;
    for (const auto& cc : kBuffControlSpecs) {
        if (!ResolveBool(db, rec.id, cc.key, false)) continue;
        ++effectCount;
        if (!anyCc) {
            ImGui::Spacing();
            ImGui::TextDisabled("控制/特殊状态:");
            anyCc = true;
        }
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextColored(cc.col, "[%s]", cc.label);
    }

    if (!formGrp.empty()) {
        ++effectCount;
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.74f, 0.80f, 1.0f, 1.0f), "互斥形态组: %s", formGrp.c_str());
    }

    if (effectCount == 0) {
        ImGui::TextDisabled("暂无数值修正或控制状态");
    }

    // Reverse References: Abilities, Items, Enchants, Runes referencing this Buff
    ImGui::Spacing();
    ImGui::Separator();
    auto refs = db.findReferencesTo(rec.id);
    ImGui::TextColored(ImVec4(0.62f, 0.86f, 1.0f, 1.0f), "关联技能/装备/附魔/符文 (%zu)", refs.size());
    if (refs.empty()) {
        ImGui::TextDisabled("暂无对象直接引用此状态");
    } else {
        for (const auto& h : refs) {
            const auto* sr = db.find(h.sourceObjectId);
            ImGui::PushID((h.sourceObjectId + "_" + h.fieldKey).c_str());
            if (ImGui::SmallButton(ResolveDisplayName(db, h.sourceObjectId).c_str())) {
                if (sr && sr->kind == "item") {
                    st.visSelectedItemId = sr->id;
                    st.requestedVisualSystemTab = 1;
                } else if (sr && sr->kind == "enchant") {
                    st.visSelectedEnchantId = sr->id;
                    st.requestedVisualSystemTab = 2;
                } else if (sr && sr->kind == "rune") {
                    st.visSelectedRuneId = sr->id;
                    st.requestedVisualSystemTab = 7;
                } else if (sr) {
                    JumpToObjectDb(st, sr->kind, sr->id);
                }
            }
            ImGui::SameLine();
            ImGui::TextDisabled("[%s · %s]", sr ? sr->kind.c_str() : "?", h.fieldKey.c_str());
            ImGui::PopID();
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("在物编原始表格中打开", ImVec2(-1, 0))) {
        JumpToObjectDb(st, "buff", rec.id);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void DrawBuffVisualTab(EditorState& st) {
    auto& db = st.project.objectDb;
    auto allBuffs = db.listByKind("buff");

    // Top Filter Bar
    ImGui::SetNextItemWidth(175.0f);
    ImGui::InputTextWithHint("##VisBuffSearch", "搜索状态名/ID...", st.visBuffSearchBuf, sizeof(st.visBuffSearchBuf));
    ImGui::SameLine();
    static const char* kHarmOpts[] = {"全部", "增益 (Buff)", "减益 (Debuff)"};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 3.0f);
        bool act = (st.visBuffHarmfulFilter == i);
        ImVec4 col = (i == 1) ? ImVec4(0.36f, 0.94f, 0.58f, 1.0f)
                   : (i == 2) ? ImVec4(0.98f, 0.42f, 0.38f, 1.0f)
                              : ImVec4(0.90f, 0.92f, 0.96f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, col);
        if (act) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.30f, 0.42f, 1.0f));
        if (ImGui::SmallButton((std::string(kHarmOpts[i]) + "##bfh").c_str())) st.visBuffHarmfulFilter = i;
        if (act) ImGui::PopStyleColor();
        ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, 8.0f);
    static const char* kFeatOpts[] = {"全部特性", "含急速", "含控制", "含DoT/护盾"};
    ImGui::SetNextItemWidth(104.0f);
    ImGui::Combo("##VisBuffFeatF", &st.visBuffFeatureFilter, kFeatOpts, 4);
    ImGui::SameLine();
    if (ImGui::SmallButton("+ 新建状态") && !allBuffs.empty()) {
        std::string baseId = (!st.visSelectedBuffId.empty() && db.find(st.visSelectedBuffId))
                           ? st.visSelectedBuffId : allBuffs.front()->id;
        std::string nid = DeriveCustomObject(st, baseId, "buff.custom.aura", "新自定义状态");
        if (!nid.empty()) st.visSelectedBuffId = nid;
    }
    ImGui::Separator();

    // Filter Buffs
    std::vector<const ObjectRecord*> filtered;
    filtered.reserve(allBuffs.size());
    for (const auto* rec : allBuffs) {
        std::string disp = ResolveDisplayName(db, rec->id);
        if (st.visBuffSearchBuf[0] != '\0' &&
            !ContainsCaseInsensitive(disp, st.visBuffSearchBuf) &&
            !ContainsCaseInsensitive(rec->id, st.visBuffSearchBuf)) continue;
        bool harmful = ResolveBool(db, rec->id, "is_harmful", true);
        if (st.visBuffHarmfulFilter == 1 && harmful) continue;
        if (st.visBuffHarmfulFilter == 2 && !harmful) continue;
        if (st.visBuffFeatureFilter == 1 && !BuffHasAnyHaste(db, rec->id)) continue;
        if (st.visBuffFeatureFilter == 2 && !BuffHasAnyControl(db, rec->id)) continue;
        if (st.visBuffFeatureFilter == 3 &&
            ResolveFloat(db, rec->id, "dot_per_sec", 0.0) <= 0.01 &&
            ResolveFloat(db, rec->id, "shield_absorb", 0.0) <= 0.01) continue;
        filtered.push_back(rec);
    }

    if (st.visSelectedBuffId.empty() || !db.find(st.visSelectedBuffId) || db.find(st.visSelectedBuffId)->kind != "buff") {
        if (!filtered.empty()) st.visSelectedBuffId = filtered.front()->id;
        else if (!allBuffs.empty()) st.visSelectedBuffId = allBuffs.front()->id;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float listW = std::clamp(availW * 0.30f, 220.0f, 320.0f);
    const float cardW = std::clamp(availW * 0.30f, 250.0f, 340.0f);

    // Left: Buff Gallery List
    ImGui::BeginChild("BuffListPane", ImVec2(listW, 0), true);
    ImGui::TextDisabled("共 %zu / %zu 个状态", filtered.size(), allBuffs.size());
    ImGui::Separator();
    for (const auto* rec : filtered) {
        const std::string disp = ResolveDisplayName(db, rec->id);
        const std::string icon = ResolveStr(db, rec->id, "art_icon", "");
        const bool harmful = ResolveBool(db, rec->id, "is_harmful", true);
        const double dur = ResolveFloat(db, rec->id, "duration", 4.0);
        const bool sel = (rec->id == st.visSelectedBuffId);
        const ImU32 bCol = harmful ? IM_COL32(242, 86, 80, 255) : IM_COL32(72, 226, 144, 255);

        ImGui::PushID(rec->id.c_str());
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float rw = ImGui::GetContentRegionAvail().x;
        if (ImGui::Selectable("##brow", sel, 0, ImVec2(rw, 42.0f))) st.visSelectedBuffId = rec->id;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        uint64_t tex = icon.empty() ? 0 : st.renderer.getHdUiTexture(icon);
        if (tex) {
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<uintptr_t>(tex)),
                                ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39),
                                ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 4.0f);
        } else {
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), IM_COL32(28, 34, 48, 235), 4.0f);
            dl->AddText(ImVec2(p0.x + 12, p0.y + 13), bCol, harmful ? "减" : "增");
        }
        dl->AddRect(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 39, p0.y + 39), bCol, 4.0f, 0, sel ? 2.2f : 1.3f);
        dl->AddText(ImVec2(p0.x + 46, p0.y + 4), bCol, disp.c_str());
        std::string tags = SummarizeBuffTags(db, rec->id);
        std::string sub = std::format("{} · {}{}", dur <= 0.0001 ? std::string("永久") : std::format("{:.1f}s", dur),
                                      rec->readOnly ? "原型" : "自定义",
                                      tags.empty() ? "" : (" · " + tags));
        dl->AddText(ImVec2(p0.x + 46, p0.y + 22), IM_COL32(165, 178, 196, 215), sub.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Middle: Live Buff Card Preview
    ImGui::BeginChild("BuffPreviewCol", ImVec2(cardW, 0), false);
    if (const auto* rec = db.find(st.visSelectedBuffId); rec && rec->kind == "buff") {
        DrawBuffCardPreview(st, *rec);
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right: Properties Inspector
    ImGui::BeginChild("BuffPropsCol", ImVec2(0, 0), true);
    if (const auto* rec = db.find(st.visSelectedBuffId); rec && rec->kind == "buff") {
        if (rec->readOnly) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
            if (ImGui::Button("⚡ 派生为可编辑自定义状态", ImVec2(-1, 0))) {
                std::string nid = DeriveCustomObject(st, rec->id, "buff.custom.aura");
                if (!nid.empty()) st.visSelectedBuffId = nid;
            }
            ImGui::PopStyleColor();
            ImGui::Separator();
        }
        ImGui::BeginDisabled(rec->readOnly);

        if (ImGui::CollapsingHeader("基础信息与图标", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::string disp = ResolveDisplayName(db, rec->id);
            if (VisInputStdString("状态名称", disp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                if (!disp.empty()) CommitDisplayName(st, rec->id, disp);
            }
            std::string tip = ResolveTipText(db, rec->id);
            if (VisInputStdString("效果提示 (tip_key)", tip, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitTipText(st, rec->id, tip);
            }
            ImGui::TextDisabled("状态图标 (art_icon):");
            DrawIconVisualPicker(st, rec->id, "buff_icon", "art_icon");
        }

        if (ImGui::CollapsingHeader("急速加成 (4 类百分比滑块)", ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const auto& hs : kBuffHasteSpecs) {
                ImGui::PushID(hs.key);
                const FieldValue bef = db.resolveField(rec->id, hs.key);
                const bool had = db.isFieldOverridden(rec->id, hs.key);
                float pct = static_cast<float>(ResolveFloat(db, rec->id, hs.key, 0.0) * 100.0);
                ImGui::SetNextItemWidth(std::max(110.0f, ImGui::GetContentRegionAvail().x - 108.0f));
                if (ImGui::SliderFloat(hs.label, &pct, -50.0f, 200.0f, "%+.1f%%")) {
                    db.setField(rec->id, hs.key, static_cast<double>(pct) * 0.01);
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, hs.key, bef, had, std::string("修改状态 ") + hs.label);
                HelpTooltip(hs.tip);
                if (std::abs(pct) > 0.01f) {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("归零")) CommitField(st, rec->id, hs.key, 0.0, std::string("归零 ") + hs.label);
                }
                ImGui::PopID();
            }
        }

        if (ImGui::CollapsingHeader("时长、驱散、叠加与互斥形态", ImGuiTreeNodeFlags_DefaultOpen)) {
            {
                const FieldValue bef = db.resolveField(rec->id, "duration");
                const bool had = db.isFieldOverridden(rec->id, "duration");
                float dur = static_cast<float>(ResolveFloat(db, rec->id, "duration", 4.0));
                if (ImGui::DragFloat("持续时长 (秒)", &dur, 0.5f, 0.0f, 300.0f, "%.1f 秒")) {
                    db.setField(rec->id, "duration", static_cast<double>(std::clamp(dur, 0.0f, 300.0f)));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "duration", bef, had, "修改状态持续时长");
                ImGui::SameLine(0.0f, 4.0f);
                if (ImGui::SmallButton(dur <= 0.0001f ? "永久✓" : "设为永久")) {
                    const float nv = dur <= 0.0001f ? 30.0f : 0.0f;
                    db.setField(rec->id, "duration", static_cast<double>(nv));
                    TrackObjectFieldEdit(st, rec->id, "duration", bef, had, "切换永久持续时间");
                    st.projectDirty = true;
                }
            }
            bool harmful = ResolveBool(db, rec->id, "is_harmful", true);
            if (!harmful) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.50f, 0.30f, 1.0f));
            if (ImGui::SmallButton("增益 Buff")) CommitField(st, rec->id, "is_harmful", false, "设为增益状态");
            if (!harmful) ImGui::PopStyleColor();
            ImGui::SameLine();
            if (harmful) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.60f, 0.18f, 0.18f, 1.0f));
            if (ImGui::SmallButton("减益 Debuff")) CommitField(st, rec->id, "is_harmful", true, "设为减益状态");
            if (harmful) ImGui::PopStyleColor();

            std::string dispel = ResolveStr(db, rec->id, "dispel_type", "magic");
            if (ImGui::BeginCombo("驱散类型", LookupSlotInfoZh(kDispelTypesZh, std::size(kDispelTypesZh), dispel, dispel.c_str()))) {
                for (const auto& d : kDispelTypesZh) {
                    if (ImGui::Selectable(d.zh, dispel == d.key)) CommitField(st, rec->id, "dispel_type", std::string(d.key));
                }
                ImGui::EndCombo();
            }
            std::string stackRule = ResolveStr(db, rec->id, "stack_rule", "stack");
            if (ImGui::BeginCombo("叠加规则", LookupSlotInfoZh(kStackRulesZh, std::size(kStackRulesZh), stackRule, stackRule.c_str()))) {
                for (const auto& sr : kStackRulesZh) {
                    if (ImGui::Selectable(sr.zh, stackRule == sr.key)) CommitField(st, rec->id, "stack_rule", std::string(sr.key));
                }
                ImGui::EndCombo();
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "max_stacks");
                const bool had = db.isFieldOverridden(rec->id, "max_stacks");
                int ms = static_cast<int>(ResolveInt(db, rec->id, "max_stacks", 1));
                if (ImGui::SliderInt("最大叠加层数", &ms, 1, 20, "%d 层")) {
                    db.setField(rec->id, "max_stacks", static_cast<int64_t>(ms));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "max_stacks", bef, had, "修改状态最大层数");
            }
            std::string formGrp = ResolveStr(db, rec->id, "form_group", "");
            if (VisInputStdString("互斥形态组", formGrp, ImGuiInputTextFlags_EnterReturnsTrue)) {
                CommitField(st, rec->id, "form_group", formGrp, "修改互斥形态组");
            }
            HelpTooltip("同组内的姿态/光环/圣印/变形互斥，激活新状态会自动顶掉旧状态");
            static const char* kFormPresets[] = {"", "warrior_stance", "druid_form", "hunter_aspect", "paladin_aura", "paladin_seal"};
            static const char* kFormLabels[]  = {"清空", "姿态", "变形", "守护", "光环", "圣印"};
            for (int i = 0; i < 6; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 3.0f);
                if (ImGui::SmallButton((std::string(kFormLabels[i]) + "##fg").c_str())) {
                    CommitField(st, rec->id, "form_group", std::string(kFormPresets[i]), "设置互斥形态组");
                }
            }
        }

        if (ImGui::CollapsingHeader("属性修正、护盾与持续伤害", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto pctSlider = [&](const char* lbl, const char* fk, float minP, float maxP) {
                const FieldValue bef = db.resolveField(rec->id, fk);
                const bool had = db.isFieldOverridden(rec->id, fk);
                float pct = static_cast<float>(ResolveFloat(db, rec->id, fk, 0.0) * 100.0);
                if (ImGui::SliderFloat(lbl, &pct, minP, maxP, "%+.1f%%")) {
                    db.setField(rec->id, fk, static_cast<double>(pct) * 0.01);
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, fk, bef, had, std::string("修改状态 ") + lbl);
            };
            pctSlider("移动速度", "move_speed_pct", -95.0f, 300.0f);
            pctSlider("攻击速度", "attack_speed_pct", -80.0f, 300.0f);
            pctSlider("伤害输出", "damage_pct", -90.0f, 500.0f);
            pctSlider("仇恨倍率", "threat_pct", -100.0f, 500.0f);
            {
                const FieldValue bef = db.resolveField(rec->id, "armor_flat");
                const bool had = db.isFieldOverridden(rec->id, "armor_flat");
                float arm = static_cast<float>(ResolveFloat(db, rec->id, "armor_flat", 0.0));
                if (ImGui::DragFloat("护甲修正", &arm, 1.0f, -50.0f, 100.0f, "%+.1f")) {
                    db.setField(rec->id, "armor_flat", static_cast<double>(std::clamp(arm, -50.0f, 100.0f)));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "armor_flat", bef, had, "修改状态护甲修正");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "shield_absorb");
                const bool had = db.isFieldOverridden(rec->id, "shield_absorb");
                float shd = static_cast<float>(ResolveFloat(db, rec->id, "shield_absorb", 0.0));
                if (ImGui::DragFloat("护盾吸收量", &shd, 20.0f, 0.0f, 50000.0f, "%.0f")) {
                    db.setField(rec->id, "shield_absorb", static_cast<double>(std::clamp(shd, 0.0f, 50000.0f)));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "shield_absorb", bef, had, "修改护盾吸收量");
            }
            {
                const FieldValue bef = db.resolveField(rec->id, "dot_per_sec");
                const bool had = db.isFieldOverridden(rec->id, "dot_per_sec");
                float dps = static_cast<float>(ResolveFloat(db, rec->id, "dot_per_sec", 0.0));
                if (ImGui::DragFloat("持续伤害 (DoT/秒)", &dps, 2.0f, 0.0f, 5000.0f, "%.1f")) {
                    db.setField(rec->id, "dot_per_sec", static_cast<double>(std::clamp(dps, 0.0f, 5000.0f)));
                    st.projectDirty = true;
                }
                TrackObjectFieldEdit(st, rec->id, "dot_per_sec", bef, had, "修改持续伤害");
            }
            std::string sch = ResolveStr(db, rec->id, "dot_school", "fire");
            if (ImGui::BeginCombo("DoT 伤害学派", LookupSlotInfoZh(kDotSchoolsZh, std::size(kDotSchoolsZh), sch, sch.c_str()))) {
                for (const auto& ds : kDotSchoolsZh) {
                    if (ImGui::Selectable(ds.zh, sch == ds.key)) CommitField(st, rec->id, "dot_school", std::string(ds.key));
                }
                ImGui::EndCombo();
            }
        }

        if (ImGui::CollapsingHeader("控制与特殊状态标记", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("BuffControlGrid", 3)) {
                for (std::size_t i = 0; i < std::size(kBuffControlSpecs); ++i) {
                    if (i % 3 == 0) ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(static_cast<int>(i % 3));
                    const auto& cc = kBuffControlSpecs[i];
                    bool val = ResolveBool(db, rec->id, cc.key, false);
                    ImGui::PushStyleColor(ImGuiCol_Text, val ? cc.col : ImVec4(0.74f, 0.78f, 0.84f, 1.0f));
                    if (ImGui::Checkbox(cc.label, &val)) {
                        CommitField(st, rec->id, cc.key, val, std::string("切换 ") + cc.label);
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }
        }

        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

} // namespace

// ===========================================================================
// Main Entry: Visual Systems Editor Window
// ===========================================================================

void DrawVisualSystemsEditorWindow(EditorState& st) {
    if (!st.showVisualSystemsWindow) return;

    ImGui::SetNextWindowSize(ImVec2(1060, 680), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kWinVisualSystems, &st.showVisualSystemsWindow)) {
        ImGui::End();
        return;
    }

    auto tabFlags = [&](int idx) -> ImGuiTabItemFlags {
        if (st.requestedVisualSystemTab == idx) {
            st.requestedVisualSystemTab = -1;
            return ImGuiTabItemFlags_SetSelected;
        }
        return ImGuiTabItemFlags_None;
    };

    if (ImGui::BeginTabBar("VisualSystemsTabs")) {
        if (ImGui::BeginTabItem("🌳 天赋树可视化", nullptr, tabFlags(0))) {
            DrawTalentTreeVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("⚔️ 物品与装备", nullptr, tabFlags(1))) {
            DrawItemVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🛡️ 套装与附魔", nullptr, tabFlags(2))) {
            DrawSetAndEnchantVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🎁 掉落表", nullptr, tabFlags(3))) {
            DrawLootTableVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🐎 坐骑", nullptr, tabFlags(4))) {
            DrawMountVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🚩 声望阵营", nullptr, tabFlags(5))) {
            DrawFactionVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("📜 雕文", nullptr, tabFlags(6))) {
            DrawGlyphVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("💎 符文", nullptr, tabFlags(7))) {
            DrawRuneVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🌀 状态/Buff", nullptr, tabFlags(9))) {
            DrawBuffVisualTab(st);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("🤖 AI 行为", nullptr, tabFlags(8))) {
            DrawAiBehaviorVisualTab(st);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    if (!st.visStatusMsg.empty()) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(0.68f, 0.88f, 1.0f, 1.0f), "提示: %s", st.visStatusMsg.c_str());
    }

    ImGui::End();
}

} // namespace wce::editor
