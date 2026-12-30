#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {

struct TransparentStringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    std::size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
    std::size_t operator()(const char* s) const noexcept { return std::hash<std::string_view>{}(s); }
};

struct ArchiveEntry {
    std::string virtualPath;
    std::vector<uint8_t> data;
    std::string sha256Hex;
};

// Single-file .wmap binary archive with per-file SHA-256 verification
class WmapArchive {
public:
    using EntryMap = std::unordered_map<std::string, ArchiveEntry, TransparentStringHash, std::equal_to<>>;
    static constexpr uint32_t kMagic = 0x50414D57u; // "WMAP"
    // v2 adds optional per-entry RLE compression; v1 archives remain readable.
    static constexpr uint32_t kFormatVersion = 2;
    static constexpr uint32_t kLegacyFormatVersion = 1;

    void addFile(std::string virtualPath, std::vector<uint8_t> bytes);
    void addTextFile(std::string virtualPath, std::string_view text);

    bool saveToFile(const std::filesystem::path& path, std::string* outError = nullptr) const;
    bool loadFromFile(const std::filesystem::path& path, bool verifyChecksums = true, std::string* outError = nullptr);

    std::optional<std::span<const uint8_t>> getFile(std::string_view virtualPath) const;
    std::optional<std::string> getTextFile(std::string_view virtualPath) const;
    std::vector<std::string> listFiles() const;
    void eraseByPrefix(std::string_view prefix);
    const EntryMap& entries() const noexcept { return entries_; }

private:
    EntryMap entries_;
};

// Virtual File System unifying host directories and mounted .wmap packages
class Vfs {
public:
    void mountDirectory(std::string virtualPrefix, const std::filesystem::path& hostDir);
    bool mountArchive(const std::filesystem::path& wmapPath, std::string* outError = nullptr);
    void clear();

    std::optional<std::vector<uint8_t>> readBinary(std::string_view virtualPath) const;
    std::optional<std::string> readText(std::string_view virtualPath) const;
    bool exists(std::string_view virtualPath) const;

private:
    struct DirMount {
        std::string prefix;
        std::filesystem::path hostDir;
        std::filesystem::path canonicalDir;
        std::string canonicalStr;
        bool hasCanonical = false;
    };
    std::vector<DirMount> dirMounts_;
    std::vector<WmapArchive> archives_;
};

} // namespace wce
