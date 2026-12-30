#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/StringId.hpp"

#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

// C++20 concepts constraining script-bound scalar & handle types at compile time
template <typename T>
concept LuaBindableScalar = std::same_as<T, double> || std::same_as<T, float> ||
                            std::same_as<T, int32_t> || std::same_as<T, int64_t> ||
                            std::same_as<T, bool> || std::same_as<T, std::string> ||
                            std::same_as<T, std::string_view>;

template <typename T>
concept LuaBindableHandle = std::same_as<T, EntityHandle> || std::same_as<T, TimerHandle>;

// Immutable per-coroutine EventContext snapshot (eliminates WC3 global context clobbering!)
struct EventContext {
    std::string eventName;
    EntityHandle triggeringUnit = kInvalidEntity;
    EntityHandle attackingUnit = kInvalidEntity;
    EntityHandle targetUnit = kInvalidEntity;
    int32_t triggeringPlayer = 0;
    float damageAmount = 0.0f;
    std::string abilityId;
    std::string regionId;
    std::string eventText; // chat text, itemId, ui widgetId, dialogue choice tag, etc.
    float targetX = 0.0f;
    float targetY = 0.0f;
    std::string uiEventTag; // optional custom tag for UI button clicks (Engine.GetUiEventTag)
};

// Pure abstract bridge implemented by SimCore; keeps ScriptRuntime independent of SimCore
class ISimHost {
public:
    virtual ~ISimHost() = default;

    virtual uint64_t currentTick() const noexcept = 0;

    // Unit lifecycle & movement
    virtual EntityHandle createUnit(int32_t owner, std::string_view protoId, float x, float y) = 0;
    virtual bool isUnitAlive(EntityHandle h) const = 0;
    virtual void killUnit(EntityHandle h) = 0;
    virtual void removeUnit(EntityHandle h) = 0;
    virtual bool getUnitPos(EntityHandle h, float& outX, float& outY) const = 0;
    virtual float getUnitHP(EntityHandle h) const = 0;
    virtual float getUnitMaxHP(EntityHandle h) const = 0;
    virtual void setUnitHP(EntityHandle h, float hp) = 0;
    virtual int32_t getUnitOwner(EntityHandle h) const = 0;
    virtual std::string getUnitProtoId(EntityHandle h) const = 0;

    virtual void orderMoveTo(EntityHandle h, float x, float y) = 0;
    virtual void orderAttackMoveTo(EntityHandle h, float x, float y) = 0;

    // Combat & abilities (note: side-effect events are DEFERRED to frame event queue!)
    virtual void dealDamage(EntityHandle source, EntityHandle target, float amount) = 0;
    virtual void addBuff(EntityHandle target, std::string_view buffId, float durationOverride) = 0;
    virtual void removeBuff(EntityHandle target, std::string_view buffId) = 0;
    virtual void castAbilityAtPoint(EntityHandle caster, std::string_view abilityId, float x, float y, int32_t level) = 0;

    // RPG Attributes, Hero Level, Items, Abilities & Talents
    virtual float getUnitMana(EntityHandle h) const { (void)h; return 0.0f; }
    virtual float getUnitMaxMana(EntityHandle h) const { (void)h; return 0.0f; }
    virtual void setUnitMana(EntityHandle h, float mp) { (void)h; (void)mp; }
    virtual void addHeroExp(EntityHandle h, int32_t exp) { (void)h; (void)exp; }
    virtual int32_t getHeroLevel(EntityHandle h) const { (void)h; return 1; }
    virtual bool giveItem(EntityHandle h, std::string_view itemId) { (void)h; (void)itemId; return false; }
    virtual bool useItemSlot(EntityHandle h, int32_t slotIndex) { (void)h; (void)slotIndex; return false; }
    virtual bool dropItemSlot(EntityHandle h, int32_t slotIndex) { (void)h; (void)slotIndex; return false; }
    virtual bool hasItem(EntityHandle h, std::string_view itemId) const { (void)h; (void)itemId; return false; }
    virtual void spawnGroundItem(std::string_view itemId, float x, float y, bool rollLootAffixes = false) { (void)itemId; (void)x; (void)y; (void)rollLootAffixes; }
    virtual bool upgradeAbility(EntityHandle h, std::string_view abilityId) { (void)h; (void)abilityId; return false; }
    virtual bool castAbilitySlot(EntityHandle h, int32_t slotIndex, float x, float y) { (void)h; (void)slotIndex; (void)x; (void)y; return false; }
    virtual bool learnTalent(EntityHandle h, std::string_view talentId) { (void)h; (void)talentId; return false; }
    virtual int32_t getTalentRank(EntityHandle h, std::string_view talentId) const { (void)h; (void)talentId; return 0; }
    virtual uint32_t lastTickCollisionCount() const { return 0; }

    // Equipment Paper-Doll, Sets, Weapons/DPS, Enchants, Armor & Monster AI
    virtual bool equipFromInventory(EntityHandle h, int32_t invSlot) { (void)h; (void)invSlot; return false; }
    virtual bool equipItemDirect(EntityHandle h, std::string_view itemId) { (void)h; (void)itemId; return false; }
    virtual bool unequipSlot(EntityHandle h, int32_t equipSlotIdx) { (void)h; (void)equipSlotIdx; return false; }
    virtual bool enchantEquipSlot(EntityHandle h, int32_t equipSlotIdx, std::string_view enchantId) {
        (void)h; (void)equipSlotIdx; (void)enchantId; return false;
    }
    virtual float getUnitDps(EntityHandle h) const { (void)h; return 0.0f; }
    virtual int32_t getActiveSetPieces(EntityHandle h, std::string_view setId) const { (void)h; (void)setId; return 0; }
    virtual std::string getUnitAIState(EntityHandle h) const { (void)h; return "Idle"; }
    virtual void dealDamageTyped(EntityHandle source, EntityHandle target, float amount, int32_t dmgType) {
        (void)dmgType; dealDamage(source, target, amount);
    }
    // 6 Damage Schools, Polymorph, Blink, Item Rarity/Level & Spell VFX
    virtual void dealSchoolDamage(EntityHandle source, EntityHandle target, float amount, int32_t schoolIdx) {
        (void)schoolIdx; dealDamage(source, target, amount);
    }
    virtual bool blinkUnit(EntityHandle h, float x, float y) { (void)h; (void)x; (void)y; return false; }
    virtual bool polymorphUnit(EntityHandle target, float durationSec) { (void)target; (void)durationSec; return false; }
    virtual bool isUnitPolymorphed(EntityHandle h) const { (void)h; return false; }
    virtual bool isUnitRooted(EntityHandle h) const { (void)h; return false; }
    virtual int32_t getItemRarity(std::string_view itemId) const { (void)itemId; return 0; }
    virtual int32_t getItemLevel(std::string_view itemId) const { (void)itemId; return 1; }
    virtual void playSpellVfx(std::string_view vfxKind, float x, float y, int32_t schoolIdx, float radius) {
        (void)schoolIdx; (void)radius; playEffect(vfxKind, x, y);
    }
    // 8 Classic Warcraft Hero Classes
    virtual EntityHandle spawnHeroClass(int32_t owner, std::string_view classId, float x, float y) {
        (void)owner; (void)classId; (void)x; (void)y; return kInvalidEntity;
    }
    virtual std::string getHeroClass(EntityHandle h) const { (void)h; return ""; }
    virtual std::string getUnitResourceType(EntityHandle h) const { (void)h; return "mana"; }
    virtual int32_t getUnitComboPoints(EntityHandle h) const { (void)h; return 0; }
    virtual void addUnitResource(EntityHandle h, float delta) { (void)h; (void)delta; }

    // Warcraft Economy (Gold/Lumber), NPC Shop, LootTable & Altar Revival
    virtual int32_t getGold(int32_t player) const { (void)player; return 0; }
    virtual void addGold(int32_t player, int32_t delta) { (void)player; (void)delta; }
    virtual int32_t getLumber(int32_t player) const { (void)player; return 0; }
    virtual void addLumber(int32_t player, int32_t delta) { (void)player; (void)delta; }
    virtual bool buyFromShop(EntityHandle buyer, EntityHandle shopNpc, std::string_view itemId) {
        (void)buyer; (void)shopNpc; (void)itemId; return false;
    }
    virtual bool sellToShop(EntityHandle seller, EntityHandle shopNpc, int32_t invSlot) {
        (void)seller; (void)shopNpc; (void)invSlot; return false;
    }
    virtual int32_t rollLootTable(std::string_view lootTableId, float x, float y) {
        (void)lootTableId; (void)x; (void)y; return 0;
    }
    virtual EntityHandle reviveDeadHero(int32_t player, int32_t index, bool payBuyout) {
        (void)player; (void)index; (void)payBuyout; return kInvalidEntity;
    }

    // P2: RTS Economy/Food/Worker/Building/Training/TechTree + Quests/Cinematics/CustomUI
    virtual int32_t getFoodUsed(int32_t player) const { (void)player; return 0; }
    virtual int32_t getFoodCap(int32_t player) const { (void)player; return 0; }
    virtual bool orderHarvest(EntityHandle worker, EntityHandle targetOrMine, float fallbackX, float fallbackY) {
        (void)worker; (void)targetOrMine; (void)fallbackX; (void)fallbackY; return false;
    }
    virtual EntityHandle constructBuilding(EntityHandle worker, std::string_view buildingProtoId, float x, float y) {
        (void)worker; (void)buildingProtoId; (void)x; (void)y; return kInvalidEntity;
    }
    virtual bool trainUnit(EntityHandle building, std::string_view unitProtoId) {
        (void)building; (void)unitProtoId; return false;
    }
    virtual bool researchUpgrade(int32_t player, std::string_view upgradeId) {
        (void)player; (void)upgradeId; return false;
    }
    virtual int32_t getUpgradeLevel(int32_t player, std::string_view upgradeId) const {
        (void)player; (void)upgradeId; return 0;
    }
    virtual void createQuest(std::string_view questId, std::string_view title, std::string_view desc,
                             int32_t rewardGold, int32_t rewardExp = 150) {
        (void)questId; (void)title; (void)desc; (void)rewardGold; (void)rewardExp;
    }
    virtual void updateQuestObjective(std::string_view questId, int32_t objIdx, int32_t delta) {
        (void)questId; (void)objIdx; (void)delta;
    }
    virtual void completeQuest(std::string_view questId) { (void)questId; }
    virtual bool acceptQuest(std::string_view questId, EntityHandle hero = kInvalidEntity) {
        (void)questId; (void)hero; return false;
    }
    virtual void failQuest(std::string_view questId) { (void)questId; }
    virtual void addQuestObjective(std::string_view questId, std::string_view desc, int32_t target) {
        (void)questId; (void)desc; (void)target;
    }
    virtual bool playCinematic(std::string_view trackId) { (void)trackId; return false; }
    virtual void setUiWidgetText(std::string_view widgetId, std::string_view text) { (void)widgetId; (void)text; }
    virtual void setUiWidgetVisible(std::string_view widgetId, bool visible) { (void)widgetId; (void)visible; }
    virtual void setUiWidgetValue(std::string_view widgetId, float value) { (void)widgetId; (void)value; }
    virtual EntityHandle getUnitByTag(std::string_view tag) const { (void)tag; return kInvalidEntity; }
    virtual std::vector<EntityHandle> getUnitsByTag(std::string_view tag) const { (void)tag; return {}; }
    virtual bool setUnitTag(EntityHandle h, std::string_view tag) { (void)h; (void)tag; return false; }
    virtual std::string getUnitTag(EntityHandle h) const { (void)h; return {}; }
    virtual void setTechAvailability(int32_t player, std::string_view protoId, bool available) {
        (void)player; (void)protoId; (void)available;
    }
    virtual bool isTechAvailable(int32_t player, std::string_view protoId) const {
        (void)player; (void)protoId; return true;
    }

    // RPG World Systems: Diplomacy, Dialogue, Dispel, Day/Night, Weather, Chat & UI Clicks
    virtual void setAlliance(int32_t a, int32_t b, std::string_view rel) { (void)a; (void)b; (void)rel; }
    virtual bool areAllies(int32_t a, int32_t b) const { return a == b; }
    virtual int32_t dispelBuffs(EntityHandle target, bool harmfulOnly) { (void)target; (void)harmfulOnly; return 0; }
    virtual float getTimeOfDay() const { return 10.0f; }
    virtual void setTimeOfDay(float hour) { (void)hour; }
    virtual bool isNightTime() const { return false; }
    virtual void setWeather(std::string_view weather) { (void)weather; }
    virtual bool openDialogue(EntityHandle hero, std::string_view dialogueId, EntityHandle npc = kInvalidEntity) {
        (void)hero; (void)dialogueId; (void)npc; return false;
    }
    // Random Dungeon Generator & Dynamic Balance Scaling
    virtual bool enterRandomDungeon(int32_t themeIdx, int32_t level, int32_t difficultyIdx, uint32_t affixes, uint64_t seed) {
        (void)themeIdx; (void)level; (void)difficultyIdx; (void)affixes; (void)seed; return false;
    }
    virtual int32_t getDungeonLevel() const { return 0; }
    virtual int32_t getDungeonKilledCount() const { return 0; }
    virtual int32_t getDungeonTotalCount() const { return 0; }

    // Deterministic spatial queries (returned sorted by EntityHandle::index ascending!)
    virtual std::vector<EntityHandle> getUnitsInRange(float x, float y, float radius, int32_t ownerFilter) const = 0;
    virtual bool getRegionCenter(std::string_view regionId, float& outX, float& outY) const = 0;

    // Game state & visual cues
    virtual void addScore(int32_t player, int32_t delta) = 0;
    virtual int32_t getScore(int32_t player) const = 0;
    virtual float randomFloat(float lo, float hi) = 0;
    virtual void showFloatingText(std::string_view text, float x, float y) = 0;
    virtual void playEffect(std::string_view fxKind, float x, float y) = 0;

    // Prototype-driven Destructibles, Projectiles & Sound Cues (BakedObjectDB v11)
    virtual std::string spawnDestructibleFromProto(std::string_view destructibleProtoId, float x, float y,
                                                   std::string_view customId = "") {
        (void)destructibleProtoId; (void)x; (void)y; (void)customId; return {};
    }
    virtual bool damageInteractable(std::string_view interactableId, float dmg, EntityHandle attacker = kInvalidEntity) {
        (void)interactableId; (void)dmg; (void)attacker; return false;
    }
    virtual void orderAttackInteractable(EntityHandle h, std::string_view interactableId) {
        (void)h; (void)interactableId;
    }
    // RTS unit order details + scripted presentation / dynamic regions
    virtual bool orderStop(EntityHandle h) { (void)h; return false; }
    virtual bool setUnitFacing(EntityHandle h, float radians) { (void)h; (void)radians; return false; }
    virtual bool setUnitOwner(EntityHandle h, int32_t owner) { (void)h; (void)owner; return false; }
    virtual bool setUnitHold(EntityHandle h, bool hold) { (void)h; (void)hold; return false; }
    virtual void orderAttackUnit(EntityHandle h, EntityHandle target) { (void)h; (void)target; }
    virtual bool orderPatrol(EntityHandle h, float x1, float y1, float x2, float y2) {
        (void)h; (void)x1; (void)y1; (void)x2; (void)y2; return false;
    }
    virtual void closeDialogue() {}
    virtual void cameraFocus(float x, float y, float distance, float yawDeg, float pitchDeg, float durationSec) {
        (void)x; (void)y; (void)distance; (void)yawDeg; (void)pitchDeg; (void)durationSec;
    }
    virtual void cameraReset(float durationSec) { (void)durationSec; }
    virtual bool playCameraPreset(std::string_view presetId) { (void)presetId; return false; }
    // Campaign: request advancing to the next chapter (client-side process chain).
    virtual void campaignAdvance() {}
    // Map-authored victory condition "custom": scripts declare the outcome explicitly.
    virtual void declareVictory(std::string_view reason) { (void)reason; }
    virtual void declareDefeat(std::string_view reason) { (void)reason; }
    virtual void setCampaignVariable(std::string_view key, std::string_view value) { (void)key; (void)value; }
    virtual std::string campaignVariable(std::string_view key) const { (void)key; return {}; }
    virtual bool terrainBlightAt(float x, float y) const { (void)x; (void)y; return false; }
    virtual void showHudMessage(std::string_view text, float durationSec) { (void)text; (void)durationSec; }
    virtual void setLeaderboard(std::string_view title, std::string_view rowsCsv) { (void)title; (void)rowsCsv; }
    virtual void hideLeaderboard() {}
    virtual bool addRegion(std::string_view id, std::string_view name, float minX, float minY,
                           float maxX, float maxY) {
        (void)id; (void)name; (void)minX; (void)minY; (void)maxX; (void)maxY; return false;
    }
    virtual bool removeRegion(std::string_view id) { (void)id; return false; }
    virtual uint64_t spawnProjectileFromProto(std::string_view projProtoId,
                                              EntityHandle source,
                                              EntityHandle target,
                                              float targetX,
                                              float targetY,
                                              float damage,
                                              int32_t schoolIdx = 0) {
        (void)projProtoId; (void)source; (void)target; (void)targetX; (void)targetY; (void)damage; (void)schoolIdx;
        return 0;
    }
    virtual void playSoundProto(std::string_view soundIdOrClip, float x, float y, bool force2D = false) {
        (void)soundIdOrClip; (void)x; (void)y; (void)force2D;
    }

    // ---- AI scripting (Engine.RegisterAI + AI control API) ----
    // Strings: profile = player_controlled|static_turret|lane_attacker|guard_leash|boss_caster|skirmisher_flee
    //          AI state = Idle|Patrol|Chase|Combat|Flee|ReturnLeash
    //          order    = Idle|Move|AttackMove|AttackUnit|AttackInteractable|Patrol|DirectSteer
    // Ability slots are 0-based (same as castAbilitySlot).
    virtual std::string getUnitAIProfile(EntityHandle) const { return "lane_attacker"; }
    virtual bool setUnitAIProfile(EntityHandle, std::string_view) { return false; }
    virtual std::string getUnitAIScript(EntityHandle) const { return {}; }
    virtual bool setUnitAIScript(EntityHandle, std::string_view) { return false; }
    virtual bool setUnitAIState(EntityHandle, std::string_view) { return false; }
    virtual bool getAIHome(EntityHandle, float&, float&) const { return false; }
    virtual bool setAIHome(EntityHandle, float, float) { return false; }
    virtual float getAILeashRange(EntityHandle) const { return 0.0f; }
    virtual bool setAILeashRange(EntityHandle, float) { return false; }
    virtual bool setAIFleeHpRatio(EntityHandle, float) { return false; }
    virtual void addAIThreat(EntityHandle, EntityHandle, float) {}
    virtual void clearAIThreat(EntityHandle) {}
    virtual float getAIThreat(EntityHandle, EntityHandle) const { return 0.0f; }
    virtual EntityHandle getAIThreatTarget(EntityHandle) const { return kInvalidEntity; }
    // xyPairs = {x1, y1, x2, y2, ...}; an empty list clears the patrol route.
    virtual bool setAIPatrol(EntityHandle, const std::vector<float>&) { return false; }
    virtual bool setAIEnraged(EntityHandle, bool) { return false; }
    virtual bool isAIEnraged(EntityHandle) const { return false; }
    virtual EntityHandle getUnitTarget(EntityHandle) const { return kInvalidEntity; }
    virtual bool setUnitTarget(EntityHandle, EntityHandle) { return false; }
    virtual float getUnitAttackRange(EntityHandle) const { return 0.0f; }
    virtual float getUnitAcquireRange(EntityHandle) const { return 0.0f; }
    virtual EntityHandle findNearestEnemy(EntityHandle, float) const { return kInvalidEntity; }
    // Visible hostile units around `h`, sorted by (distance, handle index) ascending.
    virtual std::vector<EntityHandle> getEnemiesInRange(EntityHandle, float) const { return {}; }
    virtual bool isUnitStunned(EntityHandle) const { return false; }
    virtual bool isUnitSilenced(EntityHandle) const { return false; }
    virtual bool isUnitCasting(EntityHandle) const { return false; }
    virtual int32_t getUnitAbilityCount(EntityHandle) const { return 0; }
    virtual std::string getUnitAbilityId(EntityHandle, int32_t) const { return {}; }
    virtual float getUnitAbilityCooldown(EntityHandle, int32_t) const { return 0.0f; }
    virtual bool isAbilitySlotReady(EntityHandle, int32_t) const { return false; }
    virtual bool castAbilitySlotOnUnit(EntityHandle, int32_t, EntityHandle) { return false; }
    virtual std::string getUnitOrderKind(EntityHandle) const { return "Idle"; }
    // Run the engine's built-in smart ability selection against `target` (monster/boss/hero aware).
    virtual bool autoCastAbilities(EntityHandle, EntityHandle) { return false; }
    // Hero housekeeping done by the built-in auto-pilot: spend skill/talent points, equip upgrades, use items.
    virtual bool heroAutoManage(EntityHandle) { return false; }
    virtual void setHeroAutoAI(int32_t, bool) {}
    virtual bool isHeroAutoAIEnabled(int32_t) const noexcept { return false; }
    virtual int32_t getPlayerHandicap(int32_t player) const noexcept { (void)player; return 100; }
    virtual std::string getPlayerRace(int32_t player) const { (void)player; return "human"; }

    // ---- v37: Reputation / Mount / Glyph / Rune systems ----
    virtual int32_t getReputation(int32_t player, std::string_view factionId) const { (void)player; (void)factionId; return 0; }
    virtual bool addReputation(int32_t player, std::string_view factionId, int32_t delta) { (void)player; (void)factionId; (void)delta; return false; }
    virtual bool setReputation(int32_t player, std::string_view factionId, int32_t value) { (void)player; (void)factionId; (void)value; return false; }
    // 0 = hated .. 7 = exalted
    virtual int32_t getReputationStanding(int32_t player, std::string_view factionId) const { (void)player; (void)factionId; return 3; }
    virtual bool learnMount(int32_t player, std::string_view mountId) { (void)player; (void)mountId; return false; }
    virtual bool hasMount(int32_t player, std::string_view mountId) const { (void)player; (void)mountId; return false; }
    virtual bool toggleMount(EntityHandle hero, std::string_view mountId = {}) { (void)hero; (void)mountId; return false; }
    virtual bool dismountHero(EntityHandle hero, bool showMessage = true) { (void)hero; (void)showMessage; return false; }
    virtual bool isMounted(EntityHandle hero) const { (void)hero; return false; }
    virtual bool learnGlyph(EntityHandle hero, std::string_view glyphId) { (void)hero; (void)glyphId; return false; }
    virtual bool inscribeGlyph(EntityHandle hero, int32_t slotIndex, std::string_view glyphId) { (void)hero; (void)slotIndex; (void)glyphId; return false; }
    virtual bool clearGlyph(EntityHandle hero, int32_t slotIndex) { (void)hero; (void)slotIndex; return false; }
    virtual bool hasGlyph(EntityHandle hero, std::string_view glyphId) const { (void)hero; (void)glyphId; return false; }
    virtual bool socketRune(EntityHandle hero, int32_t equipSlotIdx, std::string_view runeId) { (void)hero; (void)equipSlotIdx; (void)runeId; return false; }
    virtual bool removeRune(EntityHandle hero, int32_t equipSlotIdx, int32_t socketIdx) { (void)hero; (void)equipSlotIdx; (void)socketIdx; return false; }
    virtual bool hasRune(EntityHandle hero, int32_t equipSlotIdx) const { (void)hero; (void)equipSlotIdx; return false; }
};

} // namespace wce
