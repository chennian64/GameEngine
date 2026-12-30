#include "CoreBase/BinaryStream.hpp"
#include "CoreBase/Logger.hpp"
#include "CoreBase/Sha256.hpp"
#include "CoreBase/StringId.hpp"
#include "CoreBase/Vfs.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <unordered_map>

namespace wce {

// ---- StringId Registry ----
namespace {
struct StringRegistry {
    std::mutex mtx;
    std::unordered_map<uint64_t, std::string> table;
};
StringRegistry& GetStringRegistry() {
    static StringRegistry reg;
    return reg;
}
} // namespace

StringId StringId::Intern(std::string_view sv) {
    StringId id(sv);
    if (id.empty()) return id;
    auto& reg = GetStringRegistry();
    std::scoped_lock lk(reg.mtx);
    if (reg.table.find(id.value) == reg.table.end()) {
        reg.table.emplace(id.value, std::string(sv));
    }
    return id;
}

std::string_view StringId::Resolve(StringId id) {
    if (id.empty()) return {};
    auto& reg = GetStringRegistry();
    std::scoped_lock lk(reg.mtx);
    auto it = reg.table.find(id.value);
    if (it != reg.table.end()) return it->second;
    return {};
}

// ---- SHA-256 ----
namespace {
constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

inline uint32_t rotr32(uint32_t x, uint32_t n) noexcept { return (x >> n) | (x << (32 - n)); }
} // namespace

std::array<uint8_t, 32> Sha256::Digest(std::span<const uint8_t> data) {
    std::array<uint32_t, 8> h = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };

    uint64_t bitLen = static_cast<uint64_t>(data.size()) * 8ULL;
    const std::size_t fullBytes = data.size() / 64 * 64;
    const std::size_t rem = data.size() - fullBytes;
    uint8_t tail[128]{};
    for (std::size_t i = 0; i < rem; ++i) tail[i] = data[fullBytes + i];
    tail[rem] = 0x80;
    const std::size_t tailSize = (rem < 56) ? 64 : 128;
    for (int i = 0; i < 8; ++i) {
        tail[tailSize - 1 - static_cast<std::size_t>(i)] = static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFF);
    }

    auto compress = [&h](const uint8_t* block) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            std::size_t o = static_cast<std::size_t>(i) * 4;
            w[i] = (static_cast<uint32_t>(block[o]) << 24) |
                   (static_cast<uint32_t>(block[o + 1]) << 16) |
                   (static_cast<uint32_t>(block[o + 2]) << 8) |
                   static_cast<uint32_t>(block[o + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + kSha256K[i] + w[i];
            uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    for (std::size_t chunk = 0; chunk < fullBytes; chunk += 64) {
        compress(data.data() + chunk);
    }
    compress(tail);
    if (tailSize == 128) compress(tail + 64);

    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFF);
    }
    return out;
}

std::string Sha256::HexDigest(std::span<const uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    auto digest = Digest(data);
    std::string out;
    out.reserve(64);
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    return out;
}

// ---- WmapArchive ----
namespace {

// Same cap the archive loader applies to the whole file; a single entry can never exceed it.
constexpr std::size_t kMaxEntryBytes = 2u * 1024u * 1024u * 1024u;

// Byte-oriented RLE: control < 128 -> literal run of (ctrl+1) bytes;
// control >= 128 -> next byte repeated (ctrl-126) times (3..129).
std::vector<uint8_t> RleCompress(std::span<const uint8_t> in) {
    std::vector<uint8_t> out;
    out.reserve(in.size());
    std::size_t i = 0;
    while (i < in.size()) {
        std::size_t run = 1;
        while (i + run < in.size() && in[i + run] == in[i] && run < 129) ++run;
        if (run >= 3) {
            out.push_back(static_cast<uint8_t>(126 + run));
            out.push_back(in[i]);
            i += run;
            continue;
        }
        const std::size_t start = i;
        std::size_t lit = 0;
        while (i < in.size() && lit < 128) {
            if (i + 2 < in.size() && in[i] == in[i + 1] && in[i] == in[i + 2]) break;
            ++i;
            ++lit;
        }
        out.push_back(static_cast<uint8_t>(lit - 1));
        out.insert(out.end(), in.begin() + start, in.begin() + start + lit);
    }
    return out;
}

bool RleDecompress(std::span<const uint8_t> in, std::size_t rawSize, std::vector<uint8_t>& out) {
    out.clear();
    // RLE expands at most 129 bytes per 2 input bytes; anything above that is a corrupt header.
    if (rawSize > in.size() * 65 + 128 || rawSize > kMaxEntryBytes) return false;
    out.reserve(rawSize);
    std::size_t pos = 0;
    while (pos < in.size()) {
        const uint8_t ctrl = in[pos++];
        if (ctrl < 128) {
            const std::size_t len = static_cast<std::size_t>(ctrl) + 1;
            if (pos + len > in.size() || out.size() + len > rawSize) return false;
            out.insert(out.end(), in.begin() + pos, in.begin() + pos + len);
            pos += len;
        } else {
            const std::size_t len = static_cast<std::size_t>(ctrl) - 126;
            if (pos >= in.size() || out.size() + len > rawSize) return false;
            out.insert(out.end(), len, in[pos++]);
        }
    }
    return out.size() == rawSize;
}

} // namespace

void WmapArchive::addFile(std::string virtualPath, std::vector<uint8_t> bytes) {
    std::replace(virtualPath.begin(), virtualPath.end(), '\\', '/');
    ArchiveEntry e;
    e.virtualPath = virtualPath;
    e.sha256Hex = Sha256::HexDigest(bytes);
    e.data = std::move(bytes);
    entries_[virtualPath] = std::move(e);
}

void WmapArchive::addTextFile(std::string virtualPath, std::string_view text) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    addFile(std::move(virtualPath), std::move(bytes));
}

void WmapArchive::eraseByPrefix(std::string_view prefix) {
    for (auto it = entries_.begin(); it != entries_.end(); ) {
        if (it->first.starts_with(prefix)) it = entries_.erase(it);
        else ++it;
    }
}

bool WmapArchive::saveToFile(const std::filesystem::path& path, std::string* outError) const {
    BinaryWriter w;
    w.write<uint32_t>(kMagic);
    w.write<uint32_t>(kFormatVersion);

    // Deterministic sorted key order
    std::vector<std::string> keys;
    keys.reserve(entries_.size());
    for (const auto& [k, _] : entries_) keys.push_back(k);
    std::sort(keys.begin(), keys.end());

    w.write<uint32_t>(static_cast<uint32_t>(keys.size()));
    for (const auto& k : keys) {
        const auto& e = entries_.at(k);
        w.writeString(e.virtualPath);
        w.writeString(e.sha256Hex);
        // v2 entry: method(0=stored,1=RLE), rawSize, payloadSize, payload
        std::vector<uint8_t> packed = RleCompress(e.data);
        const bool useRle = !e.data.empty() && packed.size() + 1 < e.data.size();
        w.write<uint8_t>(useRle ? 1 : 0);
        w.write<uint32_t>(static_cast<uint32_t>(e.data.size()));
        w.write<uint32_t>(static_cast<uint32_t>(useRle ? packed.size() : e.data.size()));
        if (useRle) w.writeBytes(packed);
        else w.writeBytes(e.data);
    }

    // Trailing whole-archive SHA-256
    std::string archiveHash = Sha256::HexDigest(w.buffer());
    w.writeString(archiveHash);

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        if (outError) *outError = "Failed to open output archive: " + path.string();
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(w.buffer().data()), static_cast<std::streamsize>(w.buffer().size()));
    return ofs.good();
}

bool WmapArchive::loadFromFile(const std::filesystem::path& path, bool verifyChecksums, std::string* outError) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        if (outError) *outError = "Failed to open archive: " + path.string();
        return false;
    }
    auto size = ifs.tellg();
    if (size < 16) {
        if (outError) *outError = "Archive file too small";
        return false;
    }
    // A truncated/garbage footer can claim an absurd size; cap it instead of trusting tellg().
    constexpr std::streamsize kMaxArchiveBytes = 2LL * 1024 * 1024 * 1024;
    if (size > kMaxArchiveBytes) {
        if (outError) *outError = "Archive file unreasonably large";
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(static_cast<std::size_t>(size));
    if (size > 0 && !ifs.read(reinterpret_cast<char*>(raw.data()), size)) {
        if (outError) *outError = "Failed to read archive payload";
        return false;
    }

    BinaryReader r(raw);
    uint32_t magic = 0, version = 0, count = 0;
    if (!r.read(magic) || magic != kMagic) {
        if (outError) *outError = "Invalid .wmap magic header";
        return false;
    }
    if (!r.read(version) || (version != kLegacyFormatVersion && version != kFormatVersion)) {
        if (outError) *outError = "Unsupported .wmap version";
        return false;
    }
    const bool hasCompression = (version >= 2);
    if (!r.read(count)) {
        if (outError) *outError = "Truncated .wmap entry count";
        return false;
    }
    // Each entry header needs at least two string length prefixes plus a method/size block.
    if (count > r.remaining() / 8) {
        if (outError) *outError = "Corrupt .wmap entry count";
        return false;
    }

    EntryMap loaded;
    loaded.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        ArchiveEntry e;
        if (!r.readString(e.virtualPath) || !r.readString(e.sha256Hex)) {
            if (outError) *outError = "Corrupt .wmap entry header";
            return false;
        }
        if (hasCompression) {
            uint8_t method = 0;
            uint32_t rawSize = 0, payloadSize = 0;
            if (!r.read(method) || !r.read(rawSize) || !r.read(payloadSize)) {
                if (outError) *outError = "Corrupt .wmap entry header";
                return false;
            }
            std::vector<uint8_t> payload(payloadSize);
            if (payloadSize > r.remaining()) {
                if (outError) *outError = "Corrupt .wmap entry payload size";
                return false;
            }
            if (payloadSize > 0 && !r.readBytes(payload.data(), payloadSize)) {
                if (outError) *outError = "Truncated .wmap entry payload";
                return false;
            }
            if (method == 0) {
                if (payloadSize != rawSize) {
                    if (outError) *outError = "Corrupt .wmap entry size for: " + e.virtualPath;
                    return false;
                }
                e.data = std::move(payload);
            } else if (method == 1) {
                if (!RleDecompress(payload, rawSize, e.data)) {
                    if (outError) *outError = "Corrupt RLE payload for: " + e.virtualPath;
                    return false;
                }
            } else {
                if (outError) *outError = "Unsupported .wmap compression method for: " + e.virtualPath;
                return false;
            }
        } else {
            uint32_t dataLen = 0;
            if (!r.read(dataLen)) {
                if (outError) *outError = "Corrupt .wmap entry header";
                return false;
            }
            if (dataLen > r.remaining()) {
                if (outError) *outError = "Corrupt .wmap entry payload size";
                return false;
            }
            e.data.resize(dataLen);
            if (!r.readBytes(e.data.data(), dataLen)) {
                if (outError) *outError = "Truncated .wmap entry payload";
                return false;
            }
        }
        if (verifyChecksums) {
            std::string actual = Sha256::HexDigest(e.data);
            if (actual != e.sha256Hex) {
                if (outError) *outError = "SHA-256 mismatch for entry: " + e.virtualPath;
                return false;
            }
        }
        loaded[e.virtualPath] = std::move(e);
    }

    std::size_t payloadEnd = r.offset();
    std::string storedArchiveHash;
    if (!r.readString(storedArchiveHash)) {
        if (outError) *outError = "Missing archive-level SHA-256 footer";
        return false;
    }
    if (verifyChecksums) {
        std::string actualArchiveHash = Sha256::HexDigest(std::span<const uint8_t>(raw.data(), payloadEnd));
        if (actualArchiveHash != storedArchiveHash) {
            if (outError) *outError = "Archive-level SHA-256 integrity verification failed";
            return false;
        }
    }

    entries_ = std::move(loaded);
    return true;
}

std::optional<std::span<const uint8_t>> WmapArchive::getFile(std::string_view virtualPath) const {
    // Fast zero-allocation lookup when path already uses canonical '/' separators.
    if (virtualPath.find('\\') == std::string_view::npos) {
        auto it = entries_.find(virtualPath);
        if (it == entries_.end()) return std::nullopt;
        return std::span<const uint8_t>(it->second.data);
    }
    std::string key(virtualPath);
    std::replace(key.begin(), key.end(), '\\', '/');
    auto it = entries_.find(key);
    if (it == entries_.end()) return std::nullopt;
    return std::span<const uint8_t>(it->second.data);
}

std::optional<std::string> WmapArchive::getTextFile(std::string_view virtualPath) const {
    auto bin = getFile(virtualPath);
    if (!bin) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(bin->data()), bin->size());
}

std::vector<std::string> WmapArchive::listFiles() const {
    std::vector<std::string> out;
    out.reserve(entries_.size());
    for (const auto& [k, _] : entries_) out.push_back(k);
    std::sort(out.begin(), out.end());
    return out;
}

// ---- Vfs ----
void Vfs::mountDirectory(std::string virtualPrefix, const std::filesystem::path& hostDir) {
    if (!virtualPrefix.empty() && virtualPrefix.back() != '/') virtualPrefix.push_back('/');
    DirMount m;
    m.prefix = std::move(virtualPrefix);
    m.hostDir = hostDir;
    std::error_code ec;
    m.canonicalDir = std::filesystem::weakly_canonical(hostDir, ec);
    if (!ec) {
        m.canonicalStr = m.canonicalDir.string();
        m.hasCanonical = true;
    }
    dirMounts_.push_back(std::move(m));
}

bool Vfs::mountArchive(const std::filesystem::path& wmapPath, std::string* outError) {
    WmapArchive arc;
    if (!arc.loadFromFile(wmapPath, true, outError)) return false;
    archives_.push_back(std::move(arc));
    return true;
}

void Vfs::clear() {
    dirMounts_.clear();
    archives_.clear();
}

namespace {
// Resolve a virtual relative path under a mounted host directory, rejecting traversal and
// absolute paths so a crafted virtual path cannot read files outside the mount root.
bool ResolveHostFile(const std::filesystem::path& hostDir,
                     const std::string* precomputedBaseStr,
                     std::string_view rel,
                     std::filesystem::path& outPath) {
    namespace fs = std::filesystem;
    if (rel.empty()) return false;
    for (char c : rel) {
        if (c == '\0' || c == ':') return false; // NUL / drive letters / ADS
    }
    const fs::path p{std::string(rel)};
    if (p.is_absolute() || p.has_root_name() || p.has_root_directory()) return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    std::error_code ec;
    std::string fallbackBase;
    const std::string* baseStrPtr = precomputedBaseStr;
    if (!baseStrPtr) {
        const fs::path base = fs::weakly_canonical(hostDir, ec);
        if (ec) return false;
        fallbackBase = base.string();
        baseStrPtr = &fallbackBase;
    }
    const fs::path full = fs::weakly_canonical(hostDir / p, ec);
    if (ec) return false;
    const std::string& baseStr = *baseStrPtr;
    const std::string fullStr = full.string();
    if (fullStr.size() < baseStr.size()) return false;
    if (fullStr.compare(0, baseStr.size(), baseStr) != 0) return false;
    if (fullStr.size() > baseStr.size()) {
        const char sep = fullStr[baseStr.size()];
        if (sep != '/' && sep != '\\') return false;
    }
    if (!fs::is_regular_file(full, ec) || ec) return false;
    outPath = full;
    return true;
}
} // namespace

std::optional<std::vector<uint8_t>> Vfs::readBinary(std::string_view virtualPath) const {
    // Check mounted archives in reverse mount order (overlay semantics)
    for (auto it = archives_.rbegin(); it != archives_.rend(); ++it) {
        if (auto span = it->getFile(virtualPath)) {
            return std::vector<uint8_t>(span->begin(), span->end());
        }
    }
    for (auto it = dirMounts_.rbegin(); it != dirMounts_.rend(); ++it) {
        std::string_view rel = virtualPath;
        if (!it->prefix.empty()) {
            if (!rel.starts_with(it->prefix)) continue;
            rel.remove_prefix(it->prefix.size());
        }
        std::filesystem::path full;
        if (!ResolveHostFile(it->hostDir, it->hasCanonical ? &it->canonicalStr : nullptr, rel, full)) continue;
        std::ifstream ifs(full, std::ios::binary | std::ios::ate);
        if (!ifs) continue;
        auto sz = ifs.tellg();
        if (sz < 0) continue;
        ifs.seekg(0, std::ios::beg);
        std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
        if (sz > 0 && !ifs.read(reinterpret_cast<char*>(buf.data()), sz)) continue;
        return buf;
    }
    return std::nullopt;
}

std::optional<std::string> Vfs::readText(std::string_view virtualPath) const {
    auto bin = readBinary(virtualPath);
    if (!bin) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(bin->data()), bin->size());
}

bool Vfs::exists(std::string_view virtualPath) const {
    for (auto it = archives_.rbegin(); it != archives_.rend(); ++it) {
        if (it->getFile(virtualPath).has_value()) return true;
    }
    for (auto it = dirMounts_.rbegin(); it != dirMounts_.rend(); ++it) {
        std::string_view rel = virtualPath;
        if (!it->prefix.empty()) {
            if (!rel.starts_with(it->prefix)) continue;
            rel.remove_prefix(it->prefix.size());
        }
        std::filesystem::path full;
        if (!ResolveHostFile(it->hostDir, it->hasCanonical ? &it->canonicalStr : nullptr, rel, full)) continue;
        return true;
    }
    return false;
}

// ---- Logger ----
Logger& Logger::Instance() {
    static Logger inst;
    return inst;
}

void Logger::log(LogLevel level, std::string_view category, std::string message) {
    static const bool envEcho = std::getenv("WCE_LOG_STDOUT") != nullptr;
    if (echoToStdout_.load(std::memory_order_relaxed) || envEcho) {
        static constexpr const char* kTag[] = {"DBG", "INF", "WRN", "ERR"};
        std::fprintf(stderr, "[%s][%.*s] %s\n", kTag[static_cast<int>(level)],
                     static_cast<int>(category.size()), category.data(), message.c_str());
    }
    {
        std::scoped_lock lk(mtx_);
        if (entries_.size() > 2000) {
            entries_.erase(entries_.begin(), entries_.begin() + 500);
        }
        entries_.push_back({level, std::string(category), std::move(message)});
    }
    revision_.fetch_add(1, std::memory_order_release);
}

std::vector<LogEntry> Logger::snapshot() const {
    std::scoped_lock lk(mtx_);
    return entries_;
}

void Logger::clear() {
    {
        std::scoped_lock lk(mtx_);
        entries_.clear();
    }
    revision_.fetch_add(1, std::memory_order_release);
}

void Logger::setEchoToStdout(bool enabled) {
    echoToStdout_.store(enabled, std::memory_order_relaxed);
}

} // namespace wce
