#include "RenderCore/SceneRenderer.hpp"
#include "RenderCore/RenderUniforms.hpp"

#include <algorithm>
#include <cmath>

namespace wce {

using rhi::SkinnedShadowUniforms;
using rhi::SkinnedUniforms;
using rhi::Vec4f;

const SceneRenderer::GpuSkinnedModel* SceneRenderer::findWeaponGpuModel(std::string_view key) const {
    if (key.empty()) return nullptr;
    if (auto it = hdWeaponModels_.find(std::string(key)); it != hdWeaponModels_.end()) return &it->second;
    if (auto it = hdModels_.find(std::string(key)); it != hdModels_.end()) return &it->second;
    return nullptr;
}

bool SceneRenderer::ResolveWeaponAttachment(std::string_view itemId,
                                            WeaponType weaponType,
                                            WeaponHandedness handedness,
                                            bool isOffHand,
                                            WeaponAttachmentDescriptor& outDesc) noexcept {
    outDesc = WeaponAttachmentDescriptor{};

    // 1. Off-hand shields (held on left forearm in combat, strapped flat on center-back when sheathed)
    if (handedness == WeaponHandedness::OffHandShield) {
        outDesc.isShield = true;
        outDesc.heldInLeftHand = true;
        outDesc.sheathSlot = WeaponSheathSlot::BackShield;
        if (itemId == "item.weapon.totem_shield") {
            outDesc.modelKey = "wep_shaman_shield";
        } else if (itemId == "item.wow.dn_shield") {
            outDesc.modelKey = "dreadnaught_shield";
        } else if (itemId == "item.pvp.gladiator_shield" || itemId == "item.pvp.merciless_shield") {
            outDesc.modelKey = "dreadnaught_shield";
            outDesc.tint = (itemId.find("merciless") != std::string_view::npos)
                ? Color4{0.74f, 0.36f, 1.00f, 1.0f}
                : Color4{0.98f, 0.40f, 0.24f, 1.0f};
            outDesc.tintBlend = 0.38f;
        } else if (itemId == "item.pvp.gladiator_totem_shield" || itemId == "item.pvp.merciless_totem_shield") {
            outDesc.modelKey = "wep_shaman_shield";
            outDesc.tint = (itemId.find("merciless") != std::string_view::npos)
                ? Color4{0.74f, 0.36f, 1.00f, 1.0f}
                : Color4{0.98f, 0.40f, 0.24f, 1.0f};
            outDesc.tintBlend = 0.38f;
        } else {
            outDesc.modelKey = "wep_paladin_shield";
        }
        return true;
    }

    // 1b. Caster off-hand focus items (tomes / orbs, e.g. item.nonset.focus_t1..t7)
    if (isOffHand && handedness == WeaponHandedness::None && !itemId.empty()) {
        const bool isFocus = (itemId.find("focus") != std::string_view::npos) ||
                             (itemId.find("tome") != std::string_view::npos) ||
                             (itemId.find("grimoire") != std::string_view::npos) ||
                             (itemId.find("orb") != std::string_view::npos);
        if (isFocus) {
            outDesc.heldInLeftHand = true;
            outDesc.sheathSlot = WeaponSheathSlot::HipRight;
            const bool useOrb = (itemId.find("orb") != std::string_view::npos) ||
                                (itemId.ends_with("_t2") || itemId.ends_with("_t4") || itemId.ends_with("_t6"));
            outDesc.modelKey = useOrb ? "offhand_orb" : "offhand_tome";
            outDesc.normalizeLocal = Mat4::scale({0.84f, 0.84f, 0.84f});
            return true;
        }
        return false;
    }

    WeaponType wt = weaponType;
    if (wt == WeaponType::None && !itemId.empty() && handedness != WeaponHandedness::None) {
        wt = InferWeaponTypeFromItem(itemId, "", handedness, 0.0f);
    }
    if (wt == WeaponType::None || wt == WeaponType::Unarmed) return false;
    if (isOffHand && handedness == WeaponHandedness::None) return false;

    const auto standaloneYToZ = [](float yGrip, Vec3 sc) -> Mat4 {
        return Mat4::scale(sc) * Mat4::rotateX(+kPi * 0.5f) * Mat4::translate({0.0f, -yGrip, 0.0f});
    };

    const bool twoHandedSheath =
        (handedness == WeaponHandedness::TwoHand) ||
        (wt == WeaponType::Sword2H || wt == WeaponType::Axe2H || wt == WeaponType::Mace2H ||
         wt == WeaponType::Staff || wt == WeaponType::Polearm ||
         wt == WeaponType::Bow || wt == WeaponType::Crossbow || wt == WeaponType::Gun);

    outDesc.heldInLeftHand = isOffHand;
    if (wt == WeaponType::Bow || wt == WeaponType::Crossbow || wt == WeaponType::Gun) {
        outDesc.isBow = true;
        outDesc.heldInLeftHand = (wt == WeaponType::Bow);
        outDesc.sheathSlot = WeaponSheathSlot::BackBow;
    } else if (twoHandedSheath) {
        outDesc.sheathSlot = (wt == WeaponType::Sword2H || wt == WeaponType::Sword1H)
            ? WeaponSheathSlot::BackDiagonalBladeDown
            : WeaponSheathSlot::BackDiagonalHeadUp;
    } else {
        outDesc.sheathSlot = isOffHand ? WeaponSheathSlot::HipRight : WeaponSheathSlot::HipLeft;
    }

    // 2. Signature iconic item IDs -> exact bespoke PBR 3D weapon model
    if (itemId == "item.wow.thunderfury") {
        outDesc.modelKey = "thunderfury";
        outDesc.normalizeLocal = standaloneYToZ(-0.42f, {0.78f, 0.78f, 0.78f});
        return true;
    }
    if (itemId == "item.wow.frostmourne_mythic") {
        outDesc.modelKey = "frostmourne_weapon";
        outDesc.normalizeLocal = standaloneYToZ(-0.45f, {0.90f, 0.90f, 0.90f});
        return true;
    }
    if (itemId == "item.wow.corrupted_ashbringer") {
        outDesc.modelKey = "ashbringer";
        outDesc.normalizeLocal = standaloneYToZ(-0.42f, {0.88f, 0.88f, 0.88f});
        return true;
    }
    if (itemId == "item.classic.kt_flamestrike_blade") {
        outDesc.modelKey = "flamestrike_blade";
        outDesc.normalizeLocal = standaloneYToZ(-0.42f, {0.90f, 0.90f, 0.90f});
        return true;
    }
    if (itemId == "item.class.gorehowl") {
        outDesc.modelKey = "wep_warrior_axe";
        return true;
    }
    if (itemId == "item.wow.shadowmourne") {
        outDesc.modelKey = "shadowmourne_weapon";
        outDesc.normalizeLocal = standaloneYToZ(-0.24f, {0.96f, 0.96f, 0.96f});
        return true;
    }
    if (itemId == "item.equip.fel_greataxe") {
        outDesc.modelKey = "fel_greataxe";
        outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.94f, 0.94f, 0.94f});
        return true;
    }
    if (itemId == "item.weapon.doomhammer") {
        outDesc.modelKey = "wep_shaman_mace";
        return true;
    }
    if (itemId == "item.wow.sulfuras") {
        outDesc.modelKey = "sulfuras_weapon";
        outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.98f, 0.98f, 0.98f});
        return true;
    }
    if (itemId == "item.wow.valanyr") {
        outDesc.modelKey = "valanyr_mace";
        outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.84f, 0.84f, 0.84f});
        return true;
    }
    if (itemId == "item.weapon.warglaive_mh") {
        outDesc.modelKey = "wep_rogue_glaive_r";
        return true;
    }
    if (itemId == "item.weapon.warglaive_oh") {
        outDesc.modelKey = "wep_rogue_glaive_l";
        return true;
    }
    if (itemId == "item.equip.shadow_dagger") {
        outDesc.modelKey = "shadow_dagger";
        outDesc.normalizeLocal = standaloneYToZ(-0.16f, {0.88f, 0.88f, 0.88f});
        return true;
    }
    if (itemId == "item.classic.vashj_cobra_fang") {
        outDesc.modelKey = "cobra_fang_dagger";
        outDesc.normalizeLocal = standaloneYToZ(-0.16f, {0.88f, 0.88f, 0.88f});
        return true;
    }
    if (itemId == "item.wow.dragonwrath") {
        outDesc.modelKey = "dragonwrath_staff";
        outDesc.normalizeLocal = standaloneYToZ(-0.18f, {0.92f, 0.92f, 0.92f});
        return true;
    }
    if (itemId == "item.classic.cthun_eye_staff") {
        outDesc.modelKey = "cthun_eye_staff";
        outDesc.normalizeLocal = standaloneYToZ(-0.18f, {0.92f, 0.92f, 0.92f});
        return true;
    }
    if (itemId == "item.class.mage_staff" || itemId == "item.equip.sunwell_staff") {
        outDesc.modelKey = "wep_mage_staff";
        return true;
    }
    if (itemId == "item.class.priest_staff") {
        outDesc.modelKey = "wep_priest_staff";
        return true;
    }
    if (itemId == "item.class.guldan_staff") {
        outDesc.modelKey = "wep_warlock_staff";
        return true;
    }
    if (itemId == "item.class.druid_staff") {
        outDesc.modelKey = "wep_druid_staff";
        return true;
    }
    if (itemId == "item.class.rhokdelar") {
        outDesc.modelKey = "wep_hunter_bow";
        return true;
    }
    if (itemId == "item.equip.wildheart_bow" || itemId == "item.wow.thoridal") {
        outDesc.modelKey = "starfall_bow";
        outDesc.normalizeLocal = Mat4::scale({0.88f, 0.88f, 0.88f}) * Mat4::rotateZ(-kPi * 0.5f) * Mat4::rotateX(+kPi * 0.5f);
        return true;
    }
    if (itemId == "item.base.frost_blade") {
        outDesc.modelKey = "wep_paladin_sword";
        outDesc.tint = {0.62f, 0.88f, 1.0f, 1.0f};
        outDesc.tintBlend = 0.28f;
        return true;
    }
    // 2b. T4 (Gladiator: Crimson-Gold) & T5 (Merciless Gladiator: Obsidian-Violet) PvP Weapons
    if (itemId.rfind("item.pvp.gladiator_", 0) == 0 || itemId.rfind("item.pvp.merciless_", 0) == 0) {
        const bool isT5 = (itemId.rfind("item.pvp.merciless_", 0) == 0);
        outDesc.tint = isT5 ? Color4{0.76f, 0.38f, 1.00f, 1.0f} : Color4{0.98f, 0.42f, 0.26f, 1.0f};
        outDesc.tintBlend = isT5 ? 0.38f : 0.34f;
        if (itemId.find("greatsword") != std::string_view::npos) {
            outDesc.modelKey = isT5 ? "frostmourne_weapon" : "ashbringer";
            outDesc.normalizeLocal = standaloneYToZ(-0.42f, {0.92f, 0.92f, 0.92f});
            return true;
        }
        if (itemId.find("slicer") != std::string_view::npos) {
            outDesc.modelKey = "wep_paladin_sword";
            return true;
        }
        if (itemId.find("longbow") != std::string_view::npos) {
            outDesc.modelKey = "starfall_bow";
            outDesc.normalizeLocal = Mat4::scale({0.90f, 0.90f, 0.90f}) * Mat4::rotateZ(-kPi * 0.5f) * Mat4::rotateX(+kPi * 0.5f);
            return true;
        }
        if (itemId.find("cleaver") != std::string_view::npos) {
            outDesc.modelKey = "valanyr_mace";
            outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.84f, 0.84f, 0.84f});
            return true;
        }
        if (itemId.find("shanker") != std::string_view::npos ||
            itemId.find("shiv") != std::string_view::npos ||
            itemId.find("spellblade") != std::string_view::npos) {
            outDesc.modelKey = isT5 ? "cobra_fang_dagger" : "shadow_dagger";
            outDesc.normalizeLocal = standaloneYToZ(-0.16f, {0.88f, 0.88f, 0.88f});
            return true;
        }
        if (itemId.find("wildstaff") != std::string_view::npos) {
            outDesc.modelKey = "wep_druid_staff";
            return true;
        }
        if (itemId.find("warstaff") != std::string_view::npos) {
            outDesc.modelKey = "dragonwrath_staff";
            outDesc.normalizeLocal = standaloneYToZ(-0.18f, {0.92f, 0.92f, 0.92f});
            return true;
        }
    }

    // 3. Generic fallback by WeaponType so every sword / axe / mace / dagger / staff / polearm / bow / crossbow / wand is unmistakable
    switch (wt) {
        case WeaponType::Sword1H:
            outDesc.modelKey = "wep_paladin_sword";
            return true;
        case WeaponType::Sword2H:
            outDesc.modelKey = "ashbringer";
            outDesc.normalizeLocal = standaloneYToZ(-0.42f, {0.86f, 0.86f, 0.86f});
            return true;
        case WeaponType::Axe1H:
            outDesc.modelKey = "gorehowl_weapon";
            outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.64f, 0.64f, 0.62f});
            return true;
        case WeaponType::Axe2H:
            outDesc.modelKey = "gorehowl_weapon";
            outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.94f, 0.94f, 0.94f});
            return true;
        case WeaponType::Mace1H:
            outDesc.modelKey = "doomhammer_weapon";
            outDesc.normalizeLocal = standaloneYToZ(-0.18f, {0.62f, 0.62f, 0.60f});
            return true;
        case WeaponType::Mace2H:
            outDesc.modelKey = "sulfuras_weapon";
            outDesc.normalizeLocal = standaloneYToZ(-0.22f, {0.94f, 0.94f, 0.94f});
            return true;
        case WeaponType::Dagger:
            outDesc.modelKey = "shadow_dagger";
            outDesc.normalizeLocal = standaloneYToZ(-0.16f, {0.86f, 0.86f, 0.86f});
            return true;
        case WeaponType::Staff:
            outDesc.modelKey = "wep_mage_staff";
            outDesc.normalizeLocal = Mat4::scale({0.95f, 0.95f, 0.95f});
            return true;
        case WeaponType::Polearm:
            outDesc.modelKey = "halberd_polearm";
            outDesc.normalizeLocal = standaloneYToZ(-0.18f, {0.94f, 0.94f, 0.94f});
            return true;
        case WeaponType::Fist:
            outDesc.modelKey = isOffHand ? "wep_rogue_glaive_l" : "wep_rogue_glaive_r";
            outDesc.normalizeLocal = Mat4::scale({0.62f, 0.62f, 0.62f});
            return true;
        case WeaponType::Bow:
            outDesc.modelKey = "wep_hunter_bow";
            return true;
        case WeaponType::Crossbow:
        case WeaponType::Gun:
            outDesc.modelKey = "heavy_crossbow";
            outDesc.normalizeLocal = standaloneYToZ(-0.08f, {0.88f, 0.88f, 0.88f});
            return true;
        case WeaponType::Wand:
            outDesc.modelKey = "arcane_wand";
            outDesc.normalizeLocal = standaloneYToZ(-0.10f, {0.86f, 0.86f, 0.86f});
            return true;
        default:
            return false;
    }
}

Mat4 SceneRenderer::ComputeWeaponWorldMatrix(const Mat4& rootWorld,
                                             const SkeletonSocketCache& sockets,
                                             const WeaponAttachmentDescriptor& desc,
                                             bool unsheathed) noexcept {
    if (unsheathed) {
        if (desc.isShield) {
            return rootWorld * sockets.handL * desc.normalizeLocal;
        }
        const Mat4& handSock = desc.heldInLeftHand ? sockets.handL : sockets.handR;
        const float gripY = desc.isBow ? -0.055f : -0.060f;
        return rootWorld * handSock * Mat4::translate({0.0f, gripY, 0.0f}) * desc.normalizeLocal;
    }

    // Out-of-combat WoW-style sheathing:
    //   - 2H weapons & bows & shields -> Back (Chest socket, -Z)
    //   - 1H main-hand -> Left hip (Hips socket, -X); 1H off-hand -> Right hip (Hips socket, +X)
    switch (desc.sheathSlot) {
        case WeaponSheathSlot::BackDiagonalBladeDown: {
            const Mat4 sock = Mat4::translate({+0.12f, +0.20f, -0.23f}) *
                              Mat4::rotateZ(-0.52f) *
                              Mat4::rotateX(+kPi * 0.5f);
            return rootWorld * sockets.chest * sock * desc.normalizeLocal;
        }
        case WeaponSheathSlot::BackDiagonalHeadUp: {
            const Mat4 sock = Mat4::translate({-0.02f, -0.08f, -0.24f}) *
                              Mat4::rotateZ(-0.48f) *
                              Mat4::rotateX(-kPi * 0.5f);
            return rootWorld * sockets.chest * sock * desc.normalizeLocal;
        }
        case WeaponSheathSlot::BackBow: {
            const Mat4 sock = Mat4::translate({0.00f, +0.02f, -0.23f}) *
                              Mat4::rotateZ(-0.55f) *
                              Mat4::rotateX(+kPi * 0.5f);
            return rootWorld * sockets.chest * sock * desc.normalizeLocal;
        }
        case WeaponSheathSlot::BackShield: {
            const Mat4 sock = Mat4::translate({0.00f, +0.02f, -0.22f}) *
                              Mat4::rotateY(-kPi * 0.5f) *
                              Mat4::translate({+0.125f, -0.14f, 0.0f});
            return rootWorld * sockets.chest * sock * desc.normalizeLocal;
        }
        case WeaponSheathSlot::HipLeft: {
            const Mat4 sock = Mat4::translate({-0.27f, -0.02f, +0.04f}) *
                              Mat4::rotateY(+0.16f) *
                              Mat4::rotateX(-0.72f) *
                              Mat4::rotateY(kPi) *
                              Mat4::rotateZ(-kPi * 0.5f);
            return rootWorld * sockets.hips * sock * desc.normalizeLocal;
        }
        case WeaponSheathSlot::HipRight: {
            const Mat4 sock = Mat4::translate({+0.27f, -0.02f, +0.04f}) *
                              Mat4::rotateY(-0.16f) *
                              Mat4::rotateX(-0.72f) *
                              Mat4::rotateY(kPi) *
                              Mat4::rotateZ(-kPi * 0.5f);
            return rootWorld * sockets.hips * sock * desc.normalizeLocal;
        }
        default:
            return rootWorld * sockets.handR * Mat4::translate({0.0f, -0.06f, 0.0f}) * desc.normalizeLocal;
    }
}

void SceneRenderer::drawRigidSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model,
                                          Color4 teamTint, float teamBlend, float emissive,
                                          float hitFlash, float procStrength, Color4 procColor) {
    if (!gm.vbo || !gm.ebo) return;
    dev_->useProgram(skinnedProg_);
    if (auto* u = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
        u->model = model;
        const Mat4 ident = Mat4::identity();
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = ident;
        u->fogColor.w = std::clamp(hitFlash, 0.0f, 1.0f);
        u->teamTint = Vec4f{teamTint.r, teamTint.g, teamTint.b, teamTint.a};
        u->params.x = teamBlend;
        u->params.y = emissive;
        u->params.z = gm.baseColorTex ? 1.0f : 0.0f;
        u->params.w = gm.metalRoughTex ? 1.0f : 0.0f;
        u->procParams = Vec4f{std::clamp(procStrength, 0.0f, 1.0f), elapsedTimeSec_, 0.0f, 0.0f};
        u->procColor = Vec4f{procColor.r, procColor.g, procColor.b, 1.0f};
    }
    dev_->setTextureUnit(0, gm.baseColorTex);
    dev_->setTextureUnit(1, gm.metalRoughTex);
    dev_->draw(gm.vbo, gm.ebo, gm.indexCount);
    frameStats_.drawCalls++;
    frameStats_.skinnedDraws++;
    frameStats_.triangles += static_cast<uint32_t>(gm.indexCount / 3);
}

void SceneRenderer::drawRigidSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model) {
    if (!gm.vbo || !gm.ebo) return;
    dev_->useProgram(skinnedShadowProg_);
    if (auto* u = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) {
        u->model = model;
        const Mat4 ident = Mat4::identity();
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = ident;
    }
    dev_->draw(gm.vbo, gm.ebo, gm.indexCount);
}

void SceneRenderer::drawEquippedWeaponsHd(const Mat4& rootWorld, const SkeletonSocketCache& sockets, bool unsheathed,
                                          WeaponType mhType, WeaponHandedness mhHand, std::string_view mhItemId,
                                          bool hasMhEnchant, Color4 mhEnchantGlow,
                                          WeaponType ohType, WeaponHandedness ohHand, std::string_view ohItemId,
                                          bool hasShield, bool hasOhEnchant, Color4 ohEnchantGlow,
                                          float hitFlash, float procStrength, Color4 procColor, bool shadowOnly) {
    auto drawSlot = [&](std::string_view itemId, WeaponType wt, WeaponHandedness hand, bool isOffHand,
                        bool hasEnch, Color4 enchGlow) {
        WeaponAttachmentDescriptor desc;
        if (!ResolveWeaponAttachment(itemId, wt, hand, isOffHand, desc)) return;
        const GpuSkinnedModel* wgm = findWeaponGpuModel(desc.modelKey);
        if (!wgm) return;
        const Mat4 wm = ComputeWeaponWorldMatrix(rootWorld, sockets, desc, unsheathed);
        if (shadowOnly) {
            drawRigidSkinnedShadow(*wgm, wm);
        } else {
            Color4 tint = desc.tint;
            float blend = desc.tintBlend;
            float em = 0.04f;
            float pStr = procStrength;
            Color4 pCol = procColor;
            if (hasEnch && !desc.isShield) {
                tint = enchGlow;
                blend = std::max(blend, 0.24f);
                em = 0.42f;
                pStr = std::max(pStr, 0.55f);
                pCol = enchGlow;
            }
            drawRigidSkinnedModel(*wgm, wm, tint, blend, em, hitFlash, pStr, pCol);
        }
    };

    drawSlot(mhItemId, mhType, mhHand, false, hasMhEnchant, mhEnchantGlow);
    if (hasShield) {
        drawSlot(ohItemId, WeaponType::None, WeaponHandedness::OffHandShield, true, false, {});
    } else if (ohType != WeaponType::None || ohHand == WeaponHandedness::OneHand || !ohItemId.empty()) {
        drawSlot(ohItemId, ohType, ohHand, true, hasOhEnchant, ohEnchantGlow);
    }
}

namespace {

uint32_t HashArmorString(std::string_view s) noexcept {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

int ParseTierFromId(std::string_view id) noexcept {
    const std::size_t pos = id.rfind("_t");
    if (pos != std::string_view::npos && pos + 2 < id.size()) {
        char ch = id[pos + 2];
        if (ch >= '1' && ch <= '9') return ch - '0';
    }
    return 0;
}

ArmorClass InferArmorClassFromVis(const ArmorSlotVisual& vis) noexcept {
    if (vis.armorClass != ArmorClass::None) return vis.armorClass;
    const auto has = [&](std::string_view k) {
        return vis.itemId.find(k) != std::string::npos || vis.setId.find(k) != std::string::npos;
    };
    if (has("plate") || has("might") || has("crusader") || has("judgement") || has("dreadnaught") ||
        has("wrath") || has("warbringer") || has("destroyer") || has("redemption") || has("justicar") ||
        has("crystalforge") || has("frostwolf") || has("doomforge")) {
        return ArmorClass::Plate;
    }
    if (has("mail") || has("earthfury") || has("dragonstalker") || has("ten_storms") || has("earthshatterer") ||
        has("cyclone") || has("cataclysm") || has("cryptstalker") || has("beastlord") || has("riftstalker")) {
        return ArmorClass::Mail;
    }
    if (has("leather") || has("bloodfang") || has("cenarion") || has("bonescythe") || has("netherblade") ||
        has("deathmantle") || has("stormrage") || has("dreamwalker") || has("malorne") || has("nordrassil") ||
        has("wildheart")) {
        return ArmorClass::Leather;
    }
    if (has("cloth") || has("mage") || has("archmage") || has("priest") || has("oracle") || has("warlock") ||
        has("nemesis") || has("netherwind") || has("frostfire") || has("aldor") || has("tirisfal") ||
        has("sunwell") || has("transcendence") || has("faith") || has("incarnate") || has("avatar") ||
        has("plagueheart") || has("voidheart") || has("corruptor")) {
        return ArmorClass::Cloth;
    }
    return ArmorClass::Plate;
}

} // namespace

bool SceneRenderer::ResolveArmorAttachment(EquipSlot slot,
                                           const ArmorSlotVisual& vis,
                                           ArmorAttachmentDescriptor& outDesc) noexcept {
    outDesc = ArmorAttachmentDescriptor{};
    if (!vis.equipped) return false;
    if (slot != EquipSlot::Head && slot != EquipSlot::Shoulder && slot != EquipSlot::Chest &&
        slot != EquipSlot::Legs && slot != EquipSlot::Hands && slot != EquipSlot::Feet) {
        return false;
    }

    // Direct-mapped thread_local cache eliminates 30-40+ substring scans per armor piece every frame.
    struct ArmorResolveCacheEntry {
        bool valid = false;
        EquipSlot slot = EquipSlot::None;
        ArmorClass armorClass = ArmorClass::None;
        ItemRarity rarity = ItemRarity::Common;
        int32_t itemLevel = 0;
        std::string itemId;
        std::string setId;
        ArmorAttachmentDescriptor desc;
        bool result = false;
    };
    constexpr std::size_t kCacheSize = 64u;
    thread_local std::array<ArmorResolveCacheEntry, kCacheSize> sArmorCache{};
    uint32_t cacheHash = HashArmorString(vis.itemId) ^ (HashArmorString(vis.setId) * 16777619u);
    cacheHash ^= (static_cast<uint32_t>(slot) * 2654435761u) ^ (static_cast<uint32_t>(vis.armorClass) << 5) ^
                 (static_cast<uint32_t>(vis.rarity) << 10) ^ static_cast<uint32_t>(vis.itemLevel * 131u);
    auto& cSlot = sArmorCache[cacheHash & (kCacheSize - 1u)];
    if (cSlot.valid && cSlot.slot == slot && cSlot.armorClass == vis.armorClass &&
        cSlot.rarity == vis.rarity && cSlot.itemLevel == vis.itemLevel &&
        cSlot.itemId == vis.itemId && cSlot.setId == vis.setId) {
        outDesc = cSlot.desc;
        return cSlot.result;
    }

    const auto has = [&](std::string_view needle) {
        return vis.setId.find(needle) != std::string::npos || vis.itemId.find(needle) != std::string::npos;
    };
    const ArmorClass ac = InferArmorClassFromVis(vis);
    const int tier = ParseTierFromId(vis.itemId);
    const uint32_t h = HashArmorString(vis.setId.empty() ? std::string_view(vis.itemId) : std::string_view(vis.setId));

    // Determine armor silhouette archetype + signature WoW set color palette
    // Archetypes per armor class:
    //   Plate:   0=Might(horned/spiked/might/heavy), 1=Crusader(crusader/winged/crusader/crusader), 2=Crown/Skull(crown/skull/might/heavy)
    //   Mail:    0=Shaman(wolf/totem/shaman/kilt),   1=Hunter(dragon/dragon/hunter/kilt),           2=Viking(viking/totem/shaman/kilt)
    //   Leather: 0=Rogue(hood/blades/rogue/agile),   1=Druid(antler/nature/druid/agile),            2=Ranger(bandana/blades/rogue/agile)
    //   Cloth:   0=Mage(wizard/arcane/mage/robe),    1=Priest(halo/angel/mage/robe),                2=Warlock(demon/demon/warlock/warlock)
    int arch = 0;
    Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float blend = 0.0f;
    float emissive = 0.0f;

    if (ac == ArmorClass::Plate) {
        if (has("merciless")) {
            arch = 2; tint = {0.72f, 0.34f, 1.00f, 1.0f}; blend = 0.38f; emissive = 0.12f;
        } else if (has("gladiator")) {
            arch = 0; tint = {0.96f, 0.36f, 0.24f, 1.0f}; blend = 0.34f; emissive = 0.08f;
        } else if (has("judgement")) {
            arch = 1; tint = {0.98f, 0.70f, 0.22f, 1.0f}; blend = 0.34f; emissive = 0.08f;
        } else if (has("crusader") || has("redemption") || has("justicar")) {
            arch = 1; tint = {0.96f, 0.92f, 0.78f, 1.0f}; blend = has("crusader") ? 0.0f : 0.22f;
        } else if (has("crystalforge")) {
            arch = 1; tint = {0.78f, 0.48f, 0.98f, 1.0f}; blend = 0.36f; emissive = 0.08f;
        } else if (has("dreadnaught") || has("frostwolf")) {
            arch = 2; tint = {0.50f, 0.78f, 1.00f, 1.0f}; blend = 0.32f; emissive = 0.06f;
        } else if (has("doomforge") || has("destroyer")) {
            arch = 2; tint = {1.00f, 0.48f, 0.16f, 1.0f}; blend = 0.36f; emissive = 0.10f;
        } else if (has("might")) {
            arch = 0; blend = 0.0f;
        } else if (has("wrath") || has("warbringer")) {
            arch = 0; tint = has("wrath") ? Color4{0.82f, 0.86f, 0.96f, 1.0f} : Color4{0.72f, 0.24f, 0.24f, 1.0f}; blend = 0.28f;
        } else {
            arch = (tier > 0) ? ((tier - 1) % 3) : static_cast<int>(h % 3u);
        }
    } else if (ac == ArmorClass::Mail) {
        if (has("merciless")) {
            arch = 1; tint = {0.72f, 0.38f, 1.00f, 1.0f}; blend = 0.38f; emissive = 0.11f;
        } else if (has("gladiator")) {
            arch = 0; tint = {0.94f, 0.42f, 0.26f, 1.0f}; blend = 0.34f; emissive = 0.08f;
        } else if (has("dragonstalker")) {
            arch = 1; blend = 0.0f;
        } else if (has("cryptstalker")) {
            arch = 1; tint = {0.46f, 0.92f, 0.82f, 1.0f}; blend = 0.34f; emissive = 0.06f;
        } else if (has("riftstalker")) {
            arch = 1; tint = {0.60f, 0.46f, 0.98f, 1.0f}; blend = 0.34f; emissive = 0.06f;
        } else if (has("beastlord")) {
            arch = 1; tint = {0.86f, 0.62f, 0.36f, 1.0f}; blend = 0.28f;
        } else if (has("earthfury")) {
            arch = 0; blend = 0.0f;
        } else if (has("ten_storms") || has("cyclone")) {
            arch = 0; tint = {0.42f, 0.74f, 1.00f, 1.0f}; blend = 0.32f; emissive = 0.06f;
        } else if (has("earthshatterer")) {
            arch = 0; tint = {0.72f, 0.88f, 0.64f, 1.0f}; blend = 0.26f;
        } else if (has("cataclysm")) {
            arch = 2; tint = {1.00f, 0.54f, 0.20f, 1.0f}; blend = 0.36f; emissive = 0.10f;
        } else {
            arch = (tier > 0) ? ((tier - 1) % 3) : static_cast<int>(h % 3u);
        }
    } else if (ac == ArmorClass::Leather) {
        if (has("merciless")) {
            arch = 0; tint = {0.74f, 0.32f, 0.98f, 1.0f}; blend = 0.38f; emissive = 0.11f;
        } else if (has("gladiator")) {
            arch = 0; tint = {0.92f, 0.30f, 0.28f, 1.0f}; blend = 0.34f; emissive = 0.08f;
        } else if (has("bloodfang")) {
            arch = 0; blend = 0.0f;
        } else if (has("bonescythe")) {
            arch = 0; tint = {0.66f, 0.90f, 0.78f, 1.0f}; blend = 0.32f; emissive = 0.05f;
        } else if (has("netherblade")) {
            arch = 0; tint = {0.72f, 0.42f, 0.98f, 1.0f}; blend = 0.34f; emissive = 0.07f;
        } else if (has("deathmantle")) {
            arch = 0; tint = {0.88f, 0.26f, 0.38f, 1.0f}; blend = 0.32f; emissive = 0.06f;
        } else if (has("cenarion")) {
            arch = 1; blend = 0.0f;
        } else if (has("stormrage") || has("nordrassil")) {
            arch = 1; tint = {0.56f, 0.88f, 0.44f, 1.0f}; blend = 0.24f;
        } else if (has("dreamwalker")) {
            arch = 1; tint = {0.44f, 0.98f, 0.72f, 1.0f}; blend = 0.32f; emissive = 0.07f;
        } else if (has("malorne") || has("wildheart")) {
            arch = 1; tint = {0.90f, 0.78f, 0.36f, 1.0f}; blend = 0.28f;
        } else {
            arch = (tier > 0) ? ((tier - 1) % 3) : static_cast<int>(h % 3u);
        }
    } else { // Cloth
        if (has("merciless")) {
            arch = 2; tint = {0.76f, 0.36f, 1.00f, 1.0f}; blend = 0.38f; emissive = 0.12f;
        } else if (has("gladiator")) {
            arch = 0; tint = {0.96f, 0.34f, 0.32f, 1.0f}; blend = 0.34f; emissive = 0.08f;
        } else if (has("oracle") || has("transcendence") || has("faith") || has("incarnate") || has("avatar")) {
            arch = 1;
            tint = has("avatar") ? Color4{1.00f, 0.88f, 0.48f, 1.0f} : Color4{0.96f, 0.94f, 0.86f, 1.0f};
            blend = has("oracle") ? 0.28f : 0.36f;
            if (has("avatar") || has("faith")) emissive = 0.08f;
        } else if (has("nemesis")) {
            arch = 2; blend = 0.0f;
        } else if (has("plagueheart")) {
            arch = 2; tint = {0.44f, 0.98f, 0.40f, 1.0f}; blend = 0.36f; emissive = 0.08f;
        } else if (has("voidheart") || has("corruptor")) {
            arch = 2; tint = has("corruptor") ? Color4{0.96f, 0.34f, 0.58f, 1.0f} : Color4{0.58f, 0.30f, 0.98f, 1.0f};
            blend = 0.36f; emissive = 0.08f;
        } else if (has("sunwell")) {
            arch = 0; tint = {0.98f, 0.36f, 0.24f, 1.0f}; blend = 0.36f; emissive = 0.08f;
        } else if (has("frostfire")) {
            arch = 0; tint = {0.48f, 0.86f, 1.00f, 1.0f}; blend = 0.32f; emissive = 0.06f;
        } else if (has("netherwind") || has("tirisfal") || has("aldor")) {
            arch = 0; tint = {0.68f, 0.48f, 0.98f, 1.0f}; blend = 0.30f; emissive = 0.05f;
        } else if (has("archmage")) {
            arch = 0; blend = 0.0f;
        } else {
            arch = (tier > 0) ? ((tier - 1) % 3) : static_cast<int>(h % 3u);
        }
    }

    // Tier-graded palette for generic non-set dungeon/shop armor (T1..T7)
    if (blend < 0.01f && tier > 0) {
        static constexpr Color4 kTierTints[7] = {
            {0.76f, 0.68f, 0.58f, 1.0f}, // T1 bronze/iron
            {0.54f, 0.80f, 0.62f, 1.0f}, // T2 forest steel
            {0.48f, 0.72f, 0.98f, 1.0f}, // T3 cobalt silver
            {0.92f, 0.44f, 0.36f, 1.0f}, // T4 crimson gold
            {0.74f, 0.48f, 0.96f, 1.0f}, // T5 amethyst obsidian
            {0.46f, 0.94f, 0.76f, 1.0f}, // T6 emerald mythril
            {1.00f, 0.86f, 0.44f, 1.0f}, // T7 astral gold
        };
        tint = kTierTints[std::clamp(tier - 1, 0, 6)];
        blend = 0.26f;
    }
    if (vis.rarity >= ItemRarity::Legendary) {
        emissive = std::max(emissive, (vis.rarity == ItemRarity::Mythic) ? 0.11f : 0.07f);
    }

    // Resolve concrete modular GLB key for (slot, armorClass, arch)
    switch (slot) {
        case EquipSlot::Head:
            if (ac == ArmorClass::Plate) {
                outDesc.modelKey = (arch == 1) ? "armor_head_plate_crusader" : ((arch == 2) ? "armor_head_plate_crown" : "armor_head_plate_horned");
            } else if (ac == ArmorClass::Mail) {
                outDesc.modelKey = (arch == 1) ? "armor_head_mail_dragon" : ((arch == 2) ? "armor_head_mail_viking" : "armor_head_mail_wolf");
            } else if (ac == ArmorClass::Leather) {
                outDesc.modelKey = (arch == 1) ? "armor_head_leather_antler" : ((arch == 2) ? "armor_head_leather_bandana" : "armor_head_leather_hood");
            } else {
                outDesc.modelKey = (arch == 1) ? "armor_head_cloth_halo" : ((arch == 2) ? "armor_head_cloth_demon" : "armor_head_cloth_wizard");
            }
            break;
        case EquipSlot::Shoulder:
            if (ac == ArmorClass::Plate) {
                outDesc.modelKey = (arch == 1) ? "armor_shoulder_plate_winged" : ((arch == 2) ? "armor_shoulder_plate_skull" : "armor_shoulder_plate_spiked");
            } else if (ac == ArmorClass::Mail) {
                outDesc.modelKey = (arch == 1) ? "armor_shoulder_mail_dragon" : "armor_shoulder_mail_totem";
            } else if (ac == ArmorClass::Leather) {
                outDesc.modelKey = (arch == 1) ? "armor_shoulder_leather_nature" : "armor_shoulder_leather_blades";
            } else {
                outDesc.modelKey = (arch == 1) ? "armor_shoulder_cloth_angel" : ((arch == 2) ? "armor_shoulder_cloth_demon" : "armor_shoulder_cloth_arcane");
            }
            break;
        case EquipSlot::Chest:
            if (ac == ArmorClass::Plate) {
                outDesc.modelKey = (arch == 1) ? "armor_chest_plate_crusader" : "armor_chest_plate_might";
            } else if (ac == ArmorClass::Mail) {
                outDesc.modelKey = (arch == 1) ? "armor_chest_mail_hunter" : "armor_chest_mail_shaman";
            } else if (ac == ArmorClass::Leather) {
                outDesc.modelKey = (arch == 1) ? "armor_chest_leather_druid" : "armor_chest_leather_rogue";
            } else {
                outDesc.modelKey = (arch == 2) ? "armor_chest_cloth_warlock" : "armor_chest_cloth_mage";
            }
            break;
        case EquipSlot::Legs:
            if (ac == ArmorClass::Plate) {
                outDesc.modelKey = (arch == 1) ? "armor_legs_plate_crusader" : "armor_legs_plate_heavy";
            } else if (ac == ArmorClass::Mail) {
                outDesc.modelKey = "armor_legs_mail_kilt";
            } else if (ac == ArmorClass::Leather) {
                outDesc.modelKey = "armor_legs_leather_agile";
            } else {
                outDesc.modelKey = (arch == 2) ? "armor_legs_cloth_warlock" : "armor_legs_cloth_robe";
            }
            break;
        case EquipSlot::Hands:
            if (ac == ArmorClass::Plate) outDesc.modelKey = "armor_hands_plate";
            else if (ac == ArmorClass::Mail) outDesc.modelKey = "armor_hands_mail";
            else if (ac == ArmorClass::Leather) outDesc.modelKey = "armor_hands_leather";
            else outDesc.modelKey = "armor_hands_cloth";
            break;
        case EquipSlot::Feet:
            if (ac == ArmorClass::Plate) outDesc.modelKey = "armor_feet_plate";
            else if (ac == ArmorClass::Mail) outDesc.modelKey = "armor_feet_mail";
            else if (ac == ArmorClass::Leather) outDesc.modelKey = "armor_feet_leather";
            else outDesc.modelKey = "armor_feet_cloth";
            break;
        default:
            return false;
    }

    outDesc.tint = tint;
    outDesc.tintBlend = blend;
    outDesc.emissive = emissive;
    const bool ok = !outDesc.modelKey.empty();
    try {
        cSlot.valid = true;
        cSlot.slot = slot;
        cSlot.armorClass = vis.armorClass;
        cSlot.rarity = vis.rarity;
        cSlot.itemLevel = vis.itemLevel;
        cSlot.itemId = vis.itemId;
        cSlot.setId = vis.setId;
        cSlot.desc = outDesc;
        cSlot.result = ok;
    } catch (...) {
        cSlot.valid = false;
    }
    return ok;
}

void SceneRenderer::evaluateSkinnedSockets(const GpuSkinnedModel& gm, AnimState anim, float animPhaseSec,
                                           AnimState fromAnim, float fromPhaseSec, float blendAlpha,
                                           const UpperLayerParams* upper, SkeletonSocketCache& outSockets,
                                           const MountPoseParams* mountPose) const {
    outSockets = SkeletonSocketCache{};
    if (!gm.cpu) return;
    Mat4 scratch[SkinnedGlbData::kMaxJoints];
    if (upper && upper->enabled && upper->weight > 0.001f) {
        gm.cpu->evaluateSkinMatricesSplit(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, *upper, scratch, &outSockets, mountPose);
    } else if (blendAlpha < 0.999f && fromAnim != anim) {
        gm.cpu->evaluateSkinMatricesBlended(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, scratch, &outSockets, mountPose);
    } else {
        gm.cpu->evaluateSkinMatrices(anim, animPhaseSec, scratch, &outSockets, mountPose);
    }
}

void SceneRenderer::drawRetargetedSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model,
                                               const SkeletonSocketCache& heroPose,
                                               Color4 teamTint, float teamBlend, float emissive,
                                               float hitFlash, float procStrength, Color4 procColor) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    Mat4 joints[SkinnedGlbData::kMaxJoints];
    gm.cpu->computeRetargetedSkinMatrices(heroPose, joints);
    dev_->useProgram(skinnedProg_);
    if (auto* u = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
        u->model = model;
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = joints[i];
        u->fogColor.w = std::clamp(hitFlash, 0.0f, 1.0f);
        u->teamTint = Vec4f{teamTint.r, teamTint.g, teamTint.b, teamTint.a};
        u->params.x = teamBlend;
        u->params.y = emissive;
        u->params.z = gm.baseColorTex ? 1.0f : 0.0f;
        u->params.w = gm.metalRoughTex ? 1.0f : 0.0f;
        u->procParams = Vec4f{std::clamp(procStrength, 0.0f, 1.0f), elapsedTimeSec_, 0.0f, 0.0f};
        u->procColor = Vec4f{procColor.r, procColor.g, procColor.b, 1.0f};
    }
    dev_->setTextureUnit(0, gm.baseColorTex);
    dev_->setTextureUnit(1, gm.metalRoughTex);
    dev_->draw(gm.vbo, gm.ebo, gm.indexCount);
    frameStats_.drawCalls++;
    frameStats_.skinnedDraws++;
    frameStats_.triangles += static_cast<uint32_t>(gm.indexCount / 3);
}

void SceneRenderer::drawRetargetedSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model,
                                                const SkeletonSocketCache& heroPose) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    Mat4 joints[SkinnedGlbData::kMaxJoints];
    gm.cpu->computeRetargetedSkinMatrices(heroPose, joints);
    dev_->useProgram(skinnedShadowProg_);
    if (auto* u = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) {
        u->model = model;
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = joints[i];
    }
    dev_->draw(gm.vbo, gm.ebo, gm.indexCount);
}

void SceneRenderer::drawModularHeroArmorHd(const Mat4& rootWorld, const SkeletonSocketCache& heroPose,
                                           const HeroArmorVisuals& armor, Color4 baseTint, bool hideHelm,
                                           float hitFlash, float procStrength, Color4 procColor, bool shadowOnly) {
    // 1. Base humanoid body (always drawn underneath so unequipped slots show clean face/tunic/trousers/hands/feet)
    if (auto itBase = hdArmorModels_.find("base_humanoid"); itBase != hdArmorModels_.end()) {
        if (shadowOnly) {
            drawRetargetedSkinnedShadow(itBase->second, rootWorld, heroPose);
        } else {
            drawRetargetedSkinnedModel(itBase->second, rootWorld, heroPose, baseTint, 0.04f, 0.0f,
                                       hitFlash, procStrength, procColor);
        }
    }

    // 2. Draw each equipped modular 3D armor piece synchronized to the hero's exact live 24-bone pose
    auto drawSlot = [&](EquipSlot slot, const ArmorSlotVisual& vis) {
        if (slot == EquipSlot::Head && hideHelm) return;
        ArmorAttachmentDescriptor desc;
        if (!ResolveArmorAttachment(slot, vis, desc)) return;
        auto it = hdArmorModels_.find(desc.modelKey);
        if (it == hdArmorModels_.end()) return;
        if (shadowOnly) {
            drawRetargetedSkinnedShadow(it->second, rootWorld, heroPose);
        } else {
            drawRetargetedSkinnedModel(it->second, rootWorld, heroPose, desc.tint, desc.tintBlend, desc.emissive,
                                       hitFlash, procStrength, procColor);
        }
    };

    drawSlot(EquipSlot::Chest,    armor.chest);
    drawSlot(EquipSlot::Legs,     armor.legs);
    drawSlot(EquipSlot::Feet,     armor.feet);
    drawSlot(EquipSlot::Hands,    armor.hands);
    drawSlot(EquipSlot::Shoulder, armor.shoulder);
    drawSlot(EquipSlot::Head,     armor.head);
}

void SceneRenderer::drawFallbackWeapons(const Mat4& weaponJointWorld, const Mat4& forearmLWorld,
                                        const Mat4& spineWorld, const Mat4& pelvisWorld,
                                        bool isHero, bool hasEquipmentSlots, uint8_t weaponVisualKind,
                                        WeaponType mhType, WeaponHandedness mhHand, bool hasMhEnchant, Color4 mhEnchantGlow,
                                        WeaponType ohType, bool hasShield, bool hasOhEnchant, Color4 ohEnchantGlow,
                                        bool unsheathed, float hitFlash) {
    auto applyFlash = [&](Color4 c, float baseEm, float& outEm) -> Color4 {
        if (hitFlash <= 0.001f) { outEm = baseEm; return c; }
        const float f = std::clamp(hitFlash * 0.78f, 0.0f, 0.85f);
        outEm = std::max(baseEm, std::clamp(hitFlash * 0.85f, 0.0f, 0.95f));
        return {c.r * (1.0f - f) + f, c.g * (1.0f - f) + 0.96f * f, c.b * (1.0f - f) + 0.86f * f, c.a};
    };

    const bool hasMh = !hasEquipmentSlots || (mhType != WeaponType::None && mhType != WeaponType::Unarmed);
    const bool drawUnsheathed = !hasEquipmentSlots || unsheathed;
    if (hasMh) {
        const bool is2H = (weaponVisualKind == 2) || (mhHand == WeaponHandedness::TwoHand) ||
                          (mhType == WeaponType::Staff) || (mhType == WeaponType::Polearm) ||
                          (mhType == WeaponType::Bow) || (mhType == WeaponType::Crossbow);
        const bool isAxe = (mhType == WeaponType::Axe1H || mhType == WeaponType::Axe2H);
        const bool isMace = (mhType == WeaponType::Mace1H || mhType == WeaponType::Mace2H);
        const Vec3 wScale = is2H
            ? (isAxe ? Vec3{0.26f, 0.24f, 1.50f} : Vec3{0.18f, 0.22f, 1.55f})
            : (isAxe ? Vec3{0.20f, 0.16f, 0.92f} : (isMace ? Vec3{0.16f, 0.16f, 0.88f} : Vec3{0.10f, 0.12f, 0.95f}));
        Mat4 segM;
        if (drawUnsheathed) {
            segM = weaponJointWorld * Mat4::translate({0.0f, 0.04f, wScale.z * 0.45f}) * Mat4::scale(wScale);
        } else if (is2H) {
            segM = spineWorld * Mat4::translate({0.0f, 0.26f, -0.24f}) *
                   Mat4::rotateZ(-0.50f) * Mat4::rotateX(kPi * 0.5f) * Mat4::scale(wScale);
        } else {
            segM = pelvisWorld * Mat4::translate({-0.27f, -0.02f, -0.18f}) *
                   Mat4::rotateX(-0.68f) * Mat4::scale(wScale);
        }
        Color4 col;
        float em = 0.35f;
        if (hasMhEnchant) { col = mhEnchantGlow; em = 0.92f; }
        else if (isAxe) { col = {0.82f, 0.52f, 0.42f, 1.0f}; em = 0.30f; }
        else if (isMace) { col = {0.88f, 0.78f, 0.44f, 1.0f}; em = 0.30f; }
        else { col = isHero ? Color4{0.75f, 0.92f, 1.0f, 1.0f} : Color4{0.82f, 0.85f, 0.90f, 1.0f}; }
        float outEm = em;
        drawMesh(boneCubeMesh_, segM, applyFlash(col, em, outEm), outEm);
    }

    if (hasShield) {
        const Mat4 shM = drawUnsheathed
            ? (forearmLWorld * Mat4::translate({-0.16f, -0.14f, 0.14f}) * Mat4::scale({0.10f, 0.56f, 0.44f}))
            : (spineWorld * Mat4::translate({0.0f, 0.24f, -0.24f}) * Mat4::scale({0.44f, 0.56f, 0.10f}));
        drawMesh(boneCubeMesh_, shM, {0.88f, 0.76f, 0.32f, 1.0f}, 0.25f);
    } else if (weaponVisualKind == 3 || (ohType != WeaponType::None && ohType != WeaponType::Unarmed)) {
        const Mat4 ohW = drawUnsheathed
            ? (forearmLWorld * Mat4::translate({0.0f, -0.24f, 0.38f}) * Mat4::scale({0.08f, 0.11f, 0.85f}))
            : (pelvisWorld * Mat4::translate({+0.27f, -0.02f, -0.18f}) * Mat4::rotateX(-0.68f) * Mat4::scale({0.08f, 0.11f, 0.85f}));
        drawMesh(boneCubeMesh_, ohW, hasOhEnchant ? ohEnchantGlow : Color4{0.75f, 0.92f, 1.0f, 1.0f},
                 hasOhEnchant ? 0.85f : 0.45f);
    }
}

} // namespace wce
