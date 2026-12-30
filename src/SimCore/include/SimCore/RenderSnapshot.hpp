#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "CoreBase/StringId.hpp"
#include "ObjectDB/ObjectTypes.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace wce {

enum class AnimState : uint8_t {
    Idle = 0,
    Move,
    Attack,
    Cast,
    Dead,
    AttackCrit, // 暴击/致命一击：更长的蓄力 + 更重的收招（无专属 clip 时回退到 Attack）
    Jump,       // 起跳一次性剪辑
    Fall,       // 滞空循环剪辑
    Land,       // 落地缓冲一次性剪辑
    Strafe_L,   // 左平移（A 键 / 相对朝向左侧）
    Strafe_R,   // 右平移（D 键 / 相对朝向右侧）
    Backpedal   // 后退（S 键）
};

enum class VisualEventKind : uint8_t {
    FloatingText = 0,
    EffectBurst,
    AttackSwing,
    UnitDied,
    SoundCue
};

struct NameplateBuffIcon {
    std::string icon;
    int32_t dispelType = 0; // 0=none, 1=magic, 2=curse, 3=disease, 4=poison
    int32_t stacks = 1;
    bool isHarmful = false;
    bool permanent = false;
    float remainingSec = 0.0f;
};

struct ArmorSlotVisual {
    bool equipped = false;
    std::string itemId;
    std::string setId;
    ArmorClass armorClass = ArmorClass::None;
    ItemRarity rarity = ItemRarity::Common;
    int32_t itemLevel = 0;
};

struct HeroArmorVisuals {
    ArmorSlotVisual head;
    ArmorSlotVisual shoulder;
    ArmorSlotVisual chest;
    ArmorSlotVisual legs;
    ArmorSlotVisual hands;
    ArmorSlotVisual feet;
};

struct UnitSnapshot {
    EntityHandle handle;
    uint32_t protoIndex = 0;
    std::string protoId;
    std::string modelKind;
    int32_t owner = 1;
    Vec2 pos;
    float height = 0.0f;
    float jumpZ = 0.0f;
    float facing = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float hp = 100.0f;
    float maxHp = 100.0f;
    float mana = 0.0f;
    float maxMana = 0.0f;
    ResourceType resourceType = ResourceType::Mana;
    int32_t comboPoints = 0;
    int32_t maxComboPoints = 5;
    int32_t soulShards = 0;
    int32_t maxSoulShards = 5;
    int32_t heroLevel = 1;
    int32_t unitLevel = 1;
    UnitRank unitRank = UnitRank::Normal;
    bool inCombat = false;
    float scale = 1.0f;
    float radius = 0.45f;
    Color4 tint{0.3f, 0.6f, 1.0f, 1.0f};
    AnimState anim = AnimState::Idle;
    float animPhase = 0.0f; // Idle/Move/Cast: 连续相位；Attack/AttackCrit: 归一化进度 [0..1]
    // Layered locomotion + upper-body state (independent of legacy `anim` which stays Attack/Cast for combat UI/tests).
    AnimState locomotion = AnimState::Idle; // Idle / Move / Jump / Fall / Land / Strafe_L / Strafe_R / Backpedal
    float locomotionPhase = 0.0f;           // seconds for locomotion clips (Land clamped to clip duration)
    float jumpVelZ = 0.0f;
    bool splitUpperBody = false;            // true: legs play `locomotion`, Spine subtree plays Attack/Cast overlay
    float procGlowStrength = 0.0f;          // [0..1] proc-triggered flowing body sheen intensity
    Color4 procGlowColor{1.0f, 0.85f, 0.3f, 1.0f};
    bool isStructure = false;
    bool isHero = false;
    bool isCompanion = false;
    // Equipment visual appearance driven one-way to RenderCore skeleton!
    uint8_t weaponVisualKind = 0; // 0:default, 1:1H sword, 2:2H greatsword, 3:dual-wield
    bool hasEquipmentSlots = false; // true for entities with EquipmentComp (dynamic 3D weapon attachment)
    WeaponType mainHandWeaponType = WeaponType::None;
    WeaponHandedness mainHandHandedness = WeaponHandedness::None;
    std::string mainHandItemId;
    WeaponType offHandWeaponType = WeaponType::None;
    WeaponHandedness offHandHandedness = WeaponHandedness::None;
    std::string offHandItemId;
    bool weaponsUnsheathed = false; // true when attacking/in combat/casting -> held in hand; else sheathed (2H back, 1H hips)
    bool hasShield = false;
    bool hasWeaponEnchant = false;
    Color4 weaponEnchantGlow{0.75f, 0.92f, 1.0f, 1.0f};
    bool hasOffHandEnchant = false;
    Color4 offHandEnchantGlow{0.75f, 0.92f, 1.0f, 1.0f};
    HeroArmorVisuals armorVisuals;
    bool isPolymorphed = false;
    bool isRooted = false;
    bool isStunned = false;
    bool isInvulnerable = false;
    bool isStealth = false;
    bool hiddenFromLocalViewer = false; // projection-only: enemy stealthed unit outside local viewer detection radius
    std::vector<NameplateBuffIcon> nameplateBuffs; // top debuffs + dispellable buffs for nameplate display
    float shieldAmount = 0.0f;
    float hitFlash = 0.0f;      // [0..1] brief warm-white hit-flash highlight on direct damage / crit
    float castProgress = 0.0f;  // 0 = not channeling, (0..1] = casting bar
    std::string castAbilityName;
    bool castInterruptible = true;
    uint8_t questMarker = 0;    // 0 = none, 1 = '!' available quest, 2 = '?' turn-in ready
    uint8_t marker = 0;         // raid target marker: 0 = none, 1 = skull, 2 = cross, 3 = moon, 4 = square
    // v37: Mount visuals (heroes riding a mount on the ground)
    bool isMounted = false;
    std::string mountId;
    std::string mountModelKind;
    float mountRiderHeight = 0.55f;
    float mountScale = 1.0f;
};

struct InteractableSnapshot {
    std::string id;
    std::string name;
    uint8_t kind = 0;
    Vec2 pos;
    float height = 0.0f;
    float radius = 1.5f;
    float hp = 100.0f;
    float maxHp = 100.0f;
    bool destroyed = false;
    bool active = true;
    std::string destructibleProtoId;
    std::string modelKind;
    Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float scale = 1.0f;
    float yaw = 0.0f;
};

struct GroundItemSnapshot {
    uint64_t id = 0;
    std::string itemId;
    ItemRarity rarity = ItemRarity::Common;
    Vec2 pos;
    float height = 0.0f;
};

struct ProjectileSnapshot {
    uint64_t id = 0;
    Vec2 pos;
    Vec2 startPos;
    Vec2 dir{1.0f, 0.0f};
    float height = 1.0f;
    Color4 color{1.0f, 0.85f, 0.2f, 1.0f};
    std::string protoId;
    std::string modelKind;
    float radius = 0.26f;
    DamageSchool school = DamageSchool::Physical;
};

struct VisualEvent {
    VisualEventKind kind = VisualEventKind::EffectBurst;
    Vec2 pos;
    float height = 1.0f;
    std::string textOrFx;
    Color4 color{1.0f, 1.0f, 0.4f, 1.0f};
    DamageSchool school = DamageSchool::Physical;
    float radius = 3.0f;
    float volume = 0.85f;
    float pitch = 1.0f;
    float maxDistance = 45.0f;
    bool is3D = true;
    float yaw = 0.0f;
    EntityHandle sourceUnit = kInvalidEntity;
    EntityHandle targetUnit = kInvalidEntity;
    bool isCrit = false;
    bool isHeavy = false;
};

struct DebugPathSnapshot {
    EntityHandle unit;
    int32_t owner = 1;
    uint8_t aiState = 0;
    std::vector<Vec2> waypoints;
};

// Hostile / Boss ground AoE telegraph snapshot driven by active ChannelingComp casts.
struct CastTelegraphSnapshot {
    EntityHandle caster;
    int32_t owner = 2;
    Vec2 pos;
    float height = 0.0f;
    float radius = 3.0f;
    float progress = 0.0f; // [0..1] fill ratio
    DamageSchool school = DamageSchool::Fire;
    bool interruptible = true;
    bool isBoss = false;
    std::string abilityName;
};

// P1-3: 战斗日志条目（仅记录与玩家势力相关的事件，供战斗日志/DPS 面板使用）
struct CombatLogEntry {
    uint64_t tick = 0;
    int32_t sourceOwner = 0;
    int32_t targetOwner = 0;
    std::string sourceName;
    std::string targetName;
    std::string ability; // ability display name that produced this event ("" = auto attack / unknown)
    float amount = 0.0f;
    uint8_t kind = 0; // 0 = damage, 1 = heal
    bool crit = false;
    bool isDot = false;
};

// Zero-copy read-only shared view of the fog-of-war grid published by SimCore.
struct SharedFogGrid {
    std::shared_ptr<const std::vector<uint8_t>> buf;
    uint64_t revision = 0;

    bool empty() const noexcept { return !buf || buf->empty(); }
    std::size_t size() const noexcept { return buf ? buf->size() : 0u; }
    const uint8_t* data() const noexcept { return buf ? buf->data() : nullptr; }
    uint8_t operator[](std::size_t i) const noexcept { return (*buf)[i]; }
    uint8_t front() const noexcept { return buf->front(); }
    uint8_t back() const noexcept { return buf->back(); }
};

struct RenderSnapshot {
    uint64_t tick = 0;
    int32_t mapWidth = 32;
    int32_t mapHeight = 32;
    std::vector<UnitSnapshot> units;
    std::vector<GroundItemSnapshot> groundItems;
    std::vector<ProjectileSnapshot> projectiles;
    std::vector<InteractableSnapshot> interactables;
    std::vector<CastTelegraphSnapshot> castTelegraphs;
    std::vector<DebugPathSnapshot> debugPaths;
    std::vector<VisualEvent> events;
    SharedFogGrid fogOfWar; // 0 = unexplored, 128 = explored, 255 = visible
    std::array<int32_t, 8> playerScores{};
    uint32_t lastTickCollisions = 0;
    float timeOfDay = 10.0f;
    bool isNight = false;
    uint8_t weather = 0; // 0=Clear, 1=Rain, 2=Snow, 3=Fog
    std::string activeBgmTrack;
    std::string activeAmbientTrack; // region ambience clip, empty = none
    int32_t activeRegionReverb = 0; // 0=off, 1=cave, 2=forest, 3=hall
    float activeRegionReverbWet = -1.0f;
    float activeRegionReverbDecay = -1.0f;
    bool campaignAdvanceRequested = false;

    void resetForReuse() noexcept {
        tick = 0;
        mapWidth = 32;
        mapHeight = 32;
        units.clear();
        groundItems.clear();
        projectiles.clear();
        interactables.clear();
        castTelegraphs.clear();
        debugPaths.clear();
        events.clear();
        fogOfWar = {};
        playerScores.fill(0);
        lastTickCollisions = 0;
        timeOfDay = 10.0f;
        isNight = false;
        weather = 0;
        activeBgmTrack.clear();
        activeAmbientTrack.clear();
        activeRegionReverb = 0;
        activeRegionReverbWet = -1.0f;
        activeRegionReverbDecay = -1.0f;
        campaignAdvanceRequested = false;
    }
};

// Thread-safe double-buffered snapshot bridge (SimCore writes -> RenderCore reads & interpolates)
class SnapshotDoubleBuffer {
public:
    SnapshotDoubleBuffer()
        : prev_(std::make_shared<RenderSnapshot>()),
          curr_(std::make_shared<RenderSnapshot>()) {}

    // Acquire a writable snapshot reusing retired vector capacities when no reader holds it.
    std::shared_ptr<RenderSnapshot> acquireWriteSlot() {
        std::shared_ptr<RenderSnapshot> slot;
        {
            std::scoped_lock lk(mtx_);
            if (recycle_ && recycle_.use_count() == 1) {
                slot = std::move(recycle_);
            }
        }
        if (!slot) slot = std::make_shared<RenderSnapshot>();
        slot->resetForReuse();
        return slot;
    }

    void publish(std::shared_ptr<RenderSnapshot> next) {
        if (!next) return;
        std::scoped_lock lk(mtx_);
        recycle_ = std::move(prev_);
        prev_ = std::move(curr_);
        curr_ = std::move(next);
        version_.fetch_add(1, std::memory_order_release);
    }

    void publish(RenderSnapshot snap) {
        auto slot = acquireWriteSlot();
        *slot = std::move(snap);
        publish(std::move(slot));
    }

    // Zero-copy shared snapshot read (O(1) refcount copy under lock).
    uint64_t readLatestShared(std::shared_ptr<const RenderSnapshot>& outPrev,
                              std::shared_ptr<const RenderSnapshot>& outCurr) const {
        std::scoped_lock lk(mtx_);
        outPrev = prev_;
        outCurr = curr_;
        return version_.load(std::memory_order_acquire);
    }

    void readLatest(RenderSnapshot& outPrev, RenderSnapshot& outCurr) const {
        std::shared_ptr<const RenderSnapshot> p, c;
        {
            std::scoped_lock lk(mtx_);
            p = prev_;
            c = curr_;
        }
        if (p) outPrev = *p;
        if (c) outCurr = *c;
    }

    uint64_t version() const noexcept {
        return version_.load(std::memory_order_acquire);
    }

private:
    mutable std::mutex mtx_;
    std::shared_ptr<RenderSnapshot> prev_;
    std::shared_ptr<RenderSnapshot> curr_;
    std::shared_ptr<RenderSnapshot> recycle_;
    std::atomic<uint64_t> version_{0};
};

} // namespace wce
