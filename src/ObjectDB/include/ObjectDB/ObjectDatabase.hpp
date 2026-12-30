#pragma once

#include "ObjectDB/ObjectTypes.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {

// Runtime Flyweight Baked Object Table (binary-serializable, O(1) index lookup)
class BakedObjectDB {
public:
    static constexpr uint32_t kMagic = 0x42444F57u; // "WODB"
    static constexpr uint32_t kVersion = 51;

    uint32_t findUnitIndex(ProtoId id) const noexcept;
    uint32_t findUnitIndex(std::string_view idStr) const noexcept { return findUnitIndex(ProtoId(idStr)); }
    const BakedUnitProto* getUnit(uint32_t idx) const noexcept;
    const BakedUnitProto* getUnitById(ProtoId id) const noexcept;

    const BakedAbilityProto* getAbilityById(ProtoId id) const noexcept;
    const BakedBuffProto* getBuffById(ProtoId id) const noexcept;
    const BakedItemProto* getItemById(ProtoId id) const noexcept;
    const BakedSetProto* getSetById(ProtoId id) const noexcept;
    const BakedEnchantProto* getEnchantById(ProtoId id) const noexcept;
    const BakedTalentProto* getTalentById(ProtoId id) const noexcept;
    const BakedLootTableProto* getLootTableById(ProtoId id) const noexcept;
    const BakedUpgradeProto* getUpgradeById(ProtoId id) const noexcept;
    const BakedDoodadProto* getDoodadById(ProtoId id) const noexcept;
    const BakedDestructibleProto* getDestructibleById(ProtoId id) const noexcept;
    const BakedProjectileProto* getProjectileById(ProtoId id) const noexcept;
    const BakedSoundProto* getSoundById(ProtoId id) const noexcept;
    const BakedMountProto* getMountById(ProtoId id) const noexcept;
    const BakedFactionProto* getFactionById(ProtoId id) const noexcept;
    const BakedGlyphProto* getGlyphById(ProtoId id) const noexcept;
    const BakedRuneProto* getRuneById(ProtoId id) const noexcept;

    const std::vector<BakedUnitProto>& units() const noexcept { return units_; }
    const std::vector<BakedAbilityProto>& abilities() const noexcept { return abilities_; }
    const std::vector<BakedBuffProto>& buffs() const noexcept { return buffs_; }
    const std::vector<BakedItemProto>& items() const noexcept { return items_; }
    const std::vector<BakedSetProto>& sets() const noexcept { return sets_; }
    const std::vector<BakedEnchantProto>& enchants() const noexcept { return enchants_; }
    const std::vector<BakedTalentProto>& talents() const noexcept { return talents_; }
    const std::vector<BakedLootTableProto>& lootTables() const noexcept { return lootTables_; }
    const std::vector<BakedUpgradeProto>& upgrades() const noexcept { return upgrades_; }
    const std::vector<BakedDoodadProto>& doodads() const noexcept { return doodads_; }
    const std::vector<BakedDestructibleProto>& destructibles() const noexcept { return destructibles_; }
    const std::vector<BakedProjectileProto>& projectiles() const noexcept { return projectiles_; }
    const std::vector<BakedSoundProto>& sounds() const noexcept { return sounds_; }
    const std::vector<BakedMountProto>& mounts() const noexcept { return mounts_; }
    const std::vector<BakedFactionProto>& factions() const noexcept { return factions_; }
    const std::vector<BakedGlyphProto>& glyphs() const noexcept { return glyphs_; }
    const std::vector<BakedRuneProto>& runes() const noexcept { return runes_; }
    const StringTable& stringTable() const noexcept { return strings_; }
    StringTable& stringTable() noexcept { return strings_; }

    std::vector<uint8_t> serializeBinary() const;
    bool deserializeBinary(std::span<const uint8_t> bytes);

    void rebuildIndices();

    // Populated by ObjectDatabase::bake()
    std::vector<BakedUnitProto> units_;
    std::vector<BakedAbilityProto> abilities_;
    std::vector<BakedBuffProto> buffs_;
    std::vector<BakedItemProto> items_;
    std::vector<BakedSetProto> sets_;
    std::vector<BakedEnchantProto> enchants_;
    std::vector<BakedTalentProto> talents_;
    std::vector<BakedLootTableProto> lootTables_;
    std::vector<BakedUpgradeProto> upgrades_;
    std::vector<BakedDoodadProto> doodads_;
    std::vector<BakedDestructibleProto> destructibles_;
    std::vector<BakedProjectileProto> projectiles_;
    std::vector<BakedSoundProto> sounds_;
    std::vector<BakedMountProto> mounts_;
    std::vector<BakedFactionProto> factions_;
    std::vector<BakedGlyphProto> glyphs_;
    std::vector<BakedRuneProto> runes_;
    StringTable strings_;

private:
    bool deserializeBinaryImpl(std::span<const uint8_t> bytes);

    std::unordered_map<ProtoId, uint32_t> unitMap_;
    std::unordered_map<ProtoId, uint32_t> abilityMap_;
    std::unordered_map<ProtoId, uint32_t> buffMap_;
    std::unordered_map<ProtoId, uint32_t> itemMap_;
    std::unordered_map<ProtoId, uint32_t> setMap_;
    std::unordered_map<ProtoId, uint32_t> enchantMap_;
    std::unordered_map<ProtoId, uint32_t> talentMap_;
    std::unordered_map<ProtoId, uint32_t> lootMap_;
    std::unordered_map<ProtoId, uint32_t> upgradeMap_;
    std::unordered_map<ProtoId, uint32_t> doodadMap_;
    std::unordered_map<ProtoId, uint32_t> destructibleMap_;
    std::unordered_map<ProtoId, uint32_t> projectileMap_;
    std::unordered_map<ProtoId, uint32_t> soundMap_;
    std::unordered_map<ProtoId, uint32_t> mountMap_;
    std::unordered_map<ProtoId, uint32_t> factionMap_;
    std::unordered_map<ProtoId, uint32_t> glyphMap_;
    std::unordered_map<ProtoId, uint32_t> runeMap_;
};

// Authoring-time Object Database with Schema + Base->Delta inheritance + Ref checking
class ObjectDatabase {
public:
    ObjectDatabase() = default;
    ObjectDatabase(const ObjectDatabase& other)
        : schemas_(other.schemas_),
          schemaFieldIdx_(other.schemaFieldIdx_),
          objects_(other.objects_),
          strings_(other.strings_),
          revision_(other.revision_),
          listByKindCacheRev_(0) {}
    ObjectDatabase& operator=(const ObjectDatabase& other) {
        if (this != &other) {
            schemas_ = other.schemas_;
            schemaFieldIdx_ = other.schemaFieldIdx_;
            objects_ = other.objects_;
            strings_ = other.strings_;
            revision_ = other.revision_;
            listByKindCacheRev_ = 0;
            listByKindCache_.clear();
        }
        return *this;
    }
    ObjectDatabase(ObjectDatabase&& other) noexcept
        : schemas_(std::move(other.schemas_)),
          schemaFieldIdx_(std::move(other.schemaFieldIdx_)),
          objects_(std::move(other.objects_)),
          strings_(std::move(other.strings_)),
          revision_(other.revision_),
          listByKindCacheRev_(0) {
        other.listByKindCacheRev_ = 0;
        other.listByKindCache_.clear();
    }
    ObjectDatabase& operator=(ObjectDatabase&& other) noexcept {
        if (this != &other) {
            schemas_ = std::move(other.schemas_);
            schemaFieldIdx_ = std::move(other.schemaFieldIdx_);
            objects_ = std::move(other.objects_);
            strings_ = std::move(other.strings_);
            revision_ = other.revision_;
            listByKindCacheRev_ = 0;
            listByKindCache_.clear();
            other.listByKindCacheRev_ = 0;
            other.listByKindCache_.clear();
        }
        return *this;
    }
    ~ObjectDatabase() = default;

    bool loadSchemaFromJson(std::string_view jsonText, std::string* outError = nullptr);
    bool loadSchemaFile(const std::filesystem::path& path, std::string* outError = nullptr);

    bool loadObjectsFromJson(std::string_view jsonText, bool markReadOnly = false, std::string* outError = nullptr);
    bool loadObjectsFile(const std::filesystem::path& path, bool markReadOnly = false, std::string* outError = nullptr);

    std::string exportCustomObjectsToJson() const;

    const std::vector<SchemaField>* schemaForKind(const std::string& kind) const;
    const SchemaField* findSchemaField(const std::string& kind, const std::string& key) const;

    // CRUD & Inheritance
    ObjectRecord* createDerived(const std::string& newId, const std::string& baseId, std::string* outError = nullptr);
    // Deep, fully independent copy: every resolved field is baked into the new record's deltas (baseId empty),
    // so later edits to the source or its ancestors do not affect the copy. Used by "精确复制对象".
    ObjectRecord* createCopy(const std::string& newId, const std::string& sourceId, std::string* outError = nullptr);
    bool deleteObject(const std::string& id, bool force = false, std::vector<ReferenceHit>* outBlockingRefs = nullptr);
    // Restore a previously deleted (or snapshotted) record in place. Fails if the ID is empty/already used
    // or if the record's baseId no longer resolves.
    bool restoreRecord(const ObjectRecord& rec, std::string* outError = nullptr);
    bool renameObject(const std::string& oldId, const std::string& newId, std::string* outError = nullptr);
    bool resetAllFields(const std::string& objectId);
    ObjectRecord* find(const std::string& id);
    const ObjectRecord* find(const std::string& id) const;
    std::vector<const ObjectRecord*> listByKind(const std::string& kind) const;
    std::vector<const ObjectRecord*> childrenOf(const std::string& parentId) const;

    // Field Resolution (Base -> Delta chain)
    const FieldValue* resolveFieldPtr(const ObjectRecord& rec, const std::string& fieldKey) const noexcept;
    FieldValue resolveField(const std::string& objectId, const std::string& fieldKey) const;
    bool isFieldOverridden(const std::string& objectId, const std::string& fieldKey) const;
    // Bake-time variant: true when the field is set anywhere along the base_id chain.
    bool isFieldOverriddenInChain(const std::string& objectId, const std::string& fieldKey) const;
    bool setField(const std::string& objectId, const std::string& fieldKey, const FieldValue& val, std::string* outError = nullptr);
    bool resetFieldToDefault(const std::string& objectId, const std::string& fieldKey);

    // Multi-level formula batch fill (Arithmetic: base + i*step; Geometric: base * ratio^i)
    static std::vector<double> FillArithmetic(double startVal, double step, int levels);
    static std::vector<double> FillGeometric(double startVal, double factor, int levels);

    // Cross-table reference integrity check (e.g. warn before deleting a Buff used by an Ability)
    std::vector<ReferenceHit> findReferencesTo(const std::string& targetObjectId) const;

    // Bake all Base+Delta chains into runtime Flyweight BakedObjectDB
    BakedObjectDB bake() const;

    StringTable& stringTable() noexcept { return strings_; }
    const StringTable& stringTable() const noexcept { return strings_; }
    uint64_t revision() const noexcept { return revision_; }
    void bumpRevision() noexcept { ++revision_; }

    static Color4 ParseHexColor(std::string_view hex);

private:
    std::unordered_map<std::string, std::vector<SchemaField>> schemas_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::size_t>> schemaFieldIdx_;
    std::unordered_map<std::string, ObjectRecord> objects_;
    StringTable strings_;
    uint64_t revision_ = 1;
    mutable uint64_t listByKindCacheRev_ = 0;
    mutable std::unordered_map<std::string, std::vector<const ObjectRecord*>> listByKindCache_;
};

} // namespace wce
