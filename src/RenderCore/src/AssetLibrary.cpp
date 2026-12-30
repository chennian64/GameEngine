#include "RenderCore/AssetLibrary.hpp"
#include "RenderCore/HdArtPack.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

namespace wce {

using json = nlohmann::json;

namespace {

// 16384 x 16384 RGBA = 1 GiB upper bound; rejects corrupt/overflowing dimension headers.
constexpr uint64_t kMaxTexPixels = 16384ull * 16384ull;

std::vector<uint8_t> DecodeBase64(std::string_view input) {
    static constexpr int8_t kTable[128] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int bits = -8;
    for (unsigned char c : input) {
        if (c >= 128 || kTable[c] < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(kTable[c]);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<uint8_t>((val >> bits) & 0xFFu));
            bits -= 8;
        }
    }
    return out;
}

std::string EncodeBase64(const uint8_t* data, std::size_t len) {
    static constexpr char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3) {
        uint32_t b = (static_cast<uint32_t>(data[i]) << 16);
        if (i + 1 < len) b |= (static_cast<uint32_t>(data[i + 1]) << 8);
        if (i + 2 < len) b |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kChars[(b >> 18) & 63]);
        out.push_back(kChars[(b >> 12) & 63]);
        out.push_back((i + 1 < len) ? kChars[(b >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? kChars[b & 63] : '=');
    }
    return out;
}

bool ReadFileBytes(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz < 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    return sz == 0 || static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

} // namespace

bool AssetLibrary::importGltfMesh(const std::filesystem::path& path, ImportedMesh& outMesh, std::string* outError) {
    std::vector<uint8_t> raw;
    if (!ReadFileBytes(path, raw) || raw.size() < 12) {
        if (outError) *outError = "无法读取 glTF/GLB 文件: " + path.string();
        return false;
    }

    json doc;
    std::vector<std::vector<uint8_t>> buffers;

    try {
        // Detect GLB binary magic ("glTF" = 0x46546C67)
        uint32_t magic = 0;
        std::memcpy(&magic, raw.data(), 4);
        if (magic == 0x46546C67u && raw.size() >= 20) {
            std::size_t off = 12;
            while (off + 8 <= raw.size()) {
                uint32_t chunkLen = 0, chunkType = 0;
                std::memcpy(&chunkLen, raw.data() + off, 4);
                std::memcpy(&chunkType, raw.data() + off + 4, 4);
                off += 8;
                if (off + chunkLen > raw.size()) break;
                if (chunkType == 0x4E4F534Au) { // JSON
                    doc = json::parse(raw.data() + off, raw.data() + off + chunkLen);
                } else if (chunkType == 0x004E4942u) { // BIN
                    buffers.emplace_back(raw.begin() + static_cast<std::ptrdiff_t>(off),
                                         raw.begin() + static_cast<std::ptrdiff_t>(off + chunkLen));
                }
                off += chunkLen;
            }
        } else {
            doc = json::parse(raw.begin(), raw.end());
            if (doc.contains("buffers")) {
                for (const auto& bj : doc["buffers"]) {
                    std::string uri = bj.value("uri", "");
                    if (uri.starts_with("data:")) {
                        auto comma = uri.find(',');
                        if (comma != std::string::npos) {
                            buffers.push_back(DecodeBase64(std::string_view(uri).substr(comma + 1)));
                        }
                    } else if (!uri.empty()) {
                        std::vector<uint8_t> bin;
                        if (ReadFileBytes(path.parent_path() / uri, bin)) buffers.push_back(std::move(bin));
                    }
                }
            }
        }

        if (!doc.contains("meshes") || doc["meshes"].empty() || !doc.contains("accessors") || !doc.contains("bufferViews")) {
            if (outError) *outError = "glTF 缺少 meshes / accessors / bufferViews";
            return false;
        }

        auto getAccessorSlice = [&](int accIdx, const uint8_t*& ptr, std::size_t& count,
                                    int& componentType, std::size_t& stride) -> bool {
            if (accIdx < 0 || accIdx >= static_cast<int>(doc["accessors"].size())) return false;
            const auto& acc = doc["accessors"][static_cast<std::size_t>(accIdx)];
            int bvIdx = acc.value("bufferView", -1);
            if (bvIdx < 0 || bvIdx >= static_cast<int>(doc["bufferViews"].size())) return false;
            const auto& bv = doc["bufferViews"][static_cast<std::size_t>(bvIdx)];
            int bufIdx = bv.value("buffer", 0);
            if (bufIdx < 0 || bufIdx >= static_cast<int>(buffers.size())) return false;
            std::size_t byteOff = bv.value("byteOffset", 0u) + acc.value("byteOffset", 0u);
            count = acc.value("count", 0u);
            componentType = acc.value("componentType", 5126);
            std::string typeStr = acc.value("type", "SCALAR");
            std::size_t comps = (typeStr == "VEC2") ? 2 : (typeStr == "VEC3") ? 3 : (typeStr == "VEC4") ? 4 : 1;
            std::size_t compBytes = (componentType == 5126 || componentType == 5125) ? 4
                                  : (componentType == 5123 || componentType == 5122) ? 2 : 1;
            stride = bv.value("byteStride", comps * compBytes);
            if (byteOff + (count > 0 ? (count - 1) * stride + comps * compBytes : 0) > buffers[static_cast<std::size_t>(bufIdx)].size()) {
                return false;
            }
            ptr = buffers[static_cast<std::size_t>(bufIdx)].data() + byteOff;
            return true;
        };

        outMesh = ImportedMesh{};
        outMesh.id = path.stem().string();
        outMesh.sourcePath = path.string();

        // Parse optional skinning joint names
        if (doc.contains("skins") && !doc["skins"].empty() && doc.contains("nodes")) {
            outMesh.hasSkinning = true;
            for (int jn : doc["skins"][0].value("joints", std::vector<int>{})) {
                if (jn >= 0 && jn < static_cast<int>(doc["nodes"].size())) {
                    outMesh.boneNames.push_back(doc["nodes"][static_cast<std::size_t>(jn)].value("name", "bone_" + std::to_string(jn)));
                }
            }
        }

        const auto& prim = doc["meshes"][0]["primitives"][0];
        const auto& attrs = prim.at("attributes");

        const uint8_t* posPtr = nullptr;
        std::size_t vCount = 0, posStride = 0;
        int posComp = 0;
        if (!attrs.contains("POSITION") || !getAccessorSlice(attrs["POSITION"].get<int>(), posPtr, vCount, posComp, posStride)) {
            if (outError) *outError = "glTF 缺少有效的 POSITION 顶点数据";
            return false;
        }

        const uint8_t* normPtr = nullptr; std::size_t normCount = 0, normStride = 0; int normComp = 0;
        bool hasNorm = attrs.contains("NORMAL") && getAccessorSlice(attrs["NORMAL"].get<int>(), normPtr, normCount, normComp, normStride);
        const uint8_t* uvPtr = nullptr; std::size_t uvCount = 0, uvStride = 0; int uvComp = 0;
        bool hasUv = attrs.contains("TEXCOORD_0") && getAccessorSlice(attrs["TEXCOORD_0"].get<int>(), uvPtr, uvCount, uvComp, uvStride);

        outMesh.vertices.resize(vCount);
        outMesh.boundsMin = {1e9f, 1e9f, 1e9f};
        outMesh.boundsMax = {-1e9f, -1e9f, -1e9f};
        for (std::size_t i = 0; i < vCount; ++i) {
            float p[3]{};
            std::memcpy(p, posPtr + i * posStride, 12);
            outMesh.vertices[i].pos = {p[0], p[1], p[2]};
            outMesh.boundsMin.x = std::min(outMesh.boundsMin.x, p[0]);
            outMesh.boundsMin.y = std::min(outMesh.boundsMin.y, p[1]);
            outMesh.boundsMin.z = std::min(outMesh.boundsMin.z, p[2]);
            outMesh.boundsMax.x = std::max(outMesh.boundsMax.x, p[0]);
            outMesh.boundsMax.y = std::max(outMesh.boundsMax.y, p[1]);
            outMesh.boundsMax.z = std::max(outMesh.boundsMax.z, p[2]);
            if (hasNorm && i < normCount) {
                float n[3]{};
                std::memcpy(n, normPtr + i * normStride, 12);
                outMesh.vertices[i].normal = Vec3{n[0], n[1], n[2]}.normalized();
            }
            if (hasUv && i < uvCount) {
                float uv[2]{};
                std::memcpy(uv, uvPtr + i * uvStride, 8);
                outMesh.vertices[i].uv = {uv[0], uv[1]};
            }
        }

        if (prim.contains("indices")) {
            const uint8_t* idxPtr = nullptr; std::size_t idxCount = 0, idxStride = 0; int idxComp = 0;
            if (getAccessorSlice(prim["indices"].get<int>(), idxPtr, idxCount, idxComp, idxStride)) {
                outMesh.indices.resize(idxCount);
                for (std::size_t i = 0; i < idxCount; ++i) {
                    if (idxComp == 5123) {
                        uint16_t v = 0; std::memcpy(&v, idxPtr + i * idxStride, 2);
                        outMesh.indices[i] = v;
                    } else if (idxComp == 5125) {
                        uint32_t v = 0; std::memcpy(&v, idxPtr + i * idxStride, 4);
                        outMesh.indices[i] = v;
                    } else {
                        outMesh.indices[i] = idxPtr[i * idxStride];
                    }
                }
                if (std::any_of(outMesh.indices.begin(), outMesh.indices.end(),
                                [vCount](uint32_t idx) { return idx >= vCount; })) {
                    if (outError) *outError = "glTF 索引越界: " + outMesh.id;
                    return false;
                }
            }
        } else {
            outMesh.indices.resize(vCount);
            for (std::size_t i = 0; i < vCount; ++i) outMesh.indices[i] = static_cast<uint32_t>(i);
        }

        meshes_[outMesh.id] = outMesh;
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool AssetLibrary::importTexture(const std::filesystem::path& path, ImportedTexture& outTex, std::string* outError) {
    std::vector<uint8_t> raw;
    if (!ReadFileBytes(path, raw) || raw.size() < 18) {
        if (outError) *outError = "无法读取纹理文件: " + path.string();
        return false;
    }

    outTex = ImportedTexture{};
    outTex.id = path.stem().string();
    outTex.sourcePath = path.string();

    // 0. PNG / JPEG / GIF / TIFF via Windows Imaging Component (WIC) decoder
    if (raw.size() >= 8 && raw[0] == 0x89 && raw[1] == 'P' && raw[2] == 'N' && raw[3] == 'G') {
        RgbaImage img;
        if (HdArtPack::DecodeImageFromMemory(raw, img) && img.valid()) {
            outTex.width = img.width;
            outTex.height = img.height;
            outTex.rgbaPixels = std::move(img.pixels);
            textures_[outTex.id] = outTex;
            return true;
        }
        if (outError) *outError = "PNG 解码失败: " + path.string();
        return false;
    }

    // 1. Uncompressed 24/32-bit BMP
    if (raw.size() >= 54 && raw[0] == 'B' && raw[1] == 'M') {
        uint32_t dataOff = 0; int32_t w = 0, h = 0; uint16_t bpp = 0;
        std::memcpy(&dataOff, raw.data() + 10, 4);
        std::memcpy(&w, raw.data() + 18, 4);
        std::memcpy(&h, raw.data() + 22, 4);
        std::memcpy(&bpp, raw.data() + 28, 2);
        bool topDown = (h < 0);
        h = std::abs(h);
        if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32)) {
            if (outError) *outError = "仅支持 24/32 位未压缩 BMP";
            return false;
        }
        const uint64_t pixels = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
        const std::size_t rowBytes = ((static_cast<std::size_t>(w) * (bpp / 8) + 3) / 4) * 4;
        if (pixels > kMaxTexPixels || static_cast<uint64_t>(dataOff) + rowBytes * static_cast<uint64_t>(h) > raw.size()) {
            if (outError) *outError = "BMP 尺寸非法或数据不足: " + path.string();
            return false;
        }
        outTex.width = w;
        outTex.height = h;
        outTex.rgbaPixels.resize(static_cast<std::size_t>(pixels * 4), 255);
        for (int32_t y = 0; y < h; ++y) {
            int32_t dstY = topDown ? y : (h - 1 - y);
            std::size_t srcRow = dataOff + static_cast<std::size_t>(y) * rowBytes;
            for (int32_t x = 0; x < w; ++x) {
                const uint8_t* p = raw.data() + srcRow + static_cast<std::size_t>(x) * (bpp / 8);
                uint8_t* d = &outTex.rgbaPixels[static_cast<std::size_t>((dstY * w + x) * 4)];
                d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = (bpp == 32) ? p[3] : 255;
            }
        }
        textures_[outTex.id] = outTex;
        return true;
    }

    // 2. Binary PPM (P6)
    if (raw.size() > 10 && raw[0] == 'P' && raw[1] == '6') {
        std::string header(reinterpret_cast<const char*>(raw.data()), std::min<std::size_t>(raw.size(), 64));
        std::istringstream iss(header);
        std::string magic; int w = 0, h = 0, maxv = 255;
        iss >> magic >> w >> h >> maxv;
        auto pos = static_cast<std::size_t>(iss.tellg()) + 1;
        const uint64_t pixels = (w > 0 && h > 0) ? static_cast<uint64_t>(w) * static_cast<uint64_t>(h) : 0;
        if (pixels > 0 && pixels <= kMaxTexPixels && pos + pixels * 3 <= raw.size()) {
            outTex.width = w; outTex.height = h;
            outTex.rgbaPixels.resize(static_cast<std::size_t>(pixels * 4), 255);
            for (std::size_t i = 0; i < static_cast<std::size_t>(pixels); ++i) {
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 0)] = raw[pos + static_cast<std::size_t>(i * 3 + 0)];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 1)] = raw[pos + static_cast<std::size_t>(i * 3 + 1)];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 2)] = raw[pos + static_cast<std::size_t>(i * 3 + 2)];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 3)] = 255;
            }
            textures_[outTex.id] = outTex;
            return true;
        }
    }

    // 3. Uncompressed 24/32-bit TGA
    if (raw[2] == 2 && (raw[16] == 24 || raw[16] == 32)) {
        int32_t w = raw[12] | (raw[13] << 8);
        int32_t h = raw[14] | (raw[15] << 8);
        int32_t bpp = raw[16] / 8;
        std::size_t off = 18 + raw[0];
        const uint64_t pixels = (w > 0 && h > 0) ? static_cast<uint64_t>(w) * static_cast<uint64_t>(h) : 0;
        if (pixels > 0 && pixels <= kMaxTexPixels && off + pixels * static_cast<uint64_t>(bpp) <= raw.size()) {
            outTex.width = w; outTex.height = h;
            outTex.rgbaPixels.resize(static_cast<std::size_t>(pixels * 4), 255);
            for (std::size_t i = 0; i < static_cast<std::size_t>(pixels); ++i) {
                const uint8_t* p = raw.data() + off + static_cast<std::size_t>(i * bpp);
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 0)] = p[2];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 1)] = p[1];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 2)] = p[0];
                outTex.rgbaPixels[static_cast<std::size_t>(i * 4 + 3)] = (bpp == 4) ? p[3] : 255;
            }
            textures_[outTex.id] = outTex;
            return true;
        }
    }

    if (outError) *outError = "不支持的纹理格式（支持 BMP / TGA / PPM）";
    return false;
}

bool AssetLibrary::ExportSampleGltfAsset(const std::filesystem::path& outGltfPath, std::string* outError) {
    // Build an Arcane Obelisk crystal mesh embedded in standard glTF 2.0 JSON + base64 buffer
    const float positions[15] = {
         0.0f, 2.2f,  0.0f, // apex
        -0.6f, 0.0f, -0.6f,
         0.6f, 0.0f, -0.6f,
         0.6f, 0.0f,  0.6f,
        -0.6f, 0.0f,  0.6f
    };
    const float normals[15] = {
         0.0f, 1.0f,  0.0f,
        -0.6f, 0.5f, -0.6f,
         0.6f, 0.5f, -0.6f,
         0.6f, 0.5f,  0.6f,
        -0.6f, 0.5f,  0.6f
    };
    const uint16_t indices[18] = {
        0,1,2,  0,2,3,  0,3,4,  0,4,1,
        1,3,2,  1,4,3
    };

    std::vector<uint8_t> bin;
    auto appendRaw = [&](const void* ptr, std::size_t sz) {
        const auto* b = static_cast<const uint8_t*>(ptr);
        bin.insert(bin.end(), b, b + sz);
    };
    appendRaw(positions, sizeof(positions)); // offset 0, 60 bytes
    appendRaw(normals, sizeof(normals));     // offset 60, 60 bytes
    appendRaw(indices, sizeof(indices));     // offset 120, 36 bytes

    json doc = {
        {"asset", {{"version", "2.0"}, {"generator", "CustomGameEngine WorldEditor"}}},
        {"buffers", {{{"uri", "data:application/octet-stream;base64," + EncodeBase64(bin.data(), bin.size())}, {"byteLength", bin.size()}}}},
        {"bufferViews", {
            {{"buffer", 0}, {"byteOffset", 0},   {"byteLength", 60}},
            {{"buffer", 0}, {"byteOffset", 60},  {"byteLength", 60}},
            {{"buffer", 0}, {"byteOffset", 120}, {"byteLength", 36}}
        }},
        {"accessors", {
            {{"bufferView", 0}, {"componentType", 5126}, {"count", 5},  {"type", "VEC3"}},
            {{"bufferView", 1}, {"componentType", 5126}, {"count", 5},  {"type", "VEC3"}},
            {{"bufferView", 2}, {"componentType", 5123}, {"count", 18}, {"type", "SCALAR"}}
        }},
        {"nodes", {{{"name", "ObeliskRoot"}}}},
        {"skins", {{{"joints", {0}}}}},
        {"meshes", {{{"name", "ArcaneObelisk"}, {"primitives", {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}}}, {"indices", 2}}}}}}}
    };

    try {
        std::filesystem::create_directories(outGltfPath.parent_path());
        std::ofstream ofs(outGltfPath);
        if (!ofs) {
            if (outError) *outError = "无法写入示例 glTF 文件";
            return false;
        }
        ofs << doc.dump(2);
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

void AssetLibrary::scanAssetDirectory(const std::filesystem::path& rootDir) {
    catalog_.clear();
    if (!std::filesystem::exists(rootDir)) return;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(rootDir)) {
        if (!entry.is_regular_file()) continue;
        auto ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::string kind;
        if (ext == ".gltf" || ext == ".glb") kind = "gltf";
        else if (ext == ".bmp" || ext == ".tga" || ext == ".ppm" || ext == ".png") kind = "texture";
        else if (ext == ".wav" || ext == ".ogg") kind = "audio";
        else if (ext == ".wmap" || ext == ".wrep") kind = "map";
        else continue;

        catalog_.push_back({
            entry.path().stem().string(),
            kind,
            std::filesystem::relative(entry.path(), rootDir).generic_string(),
            static_cast<uint64_t>(entry.file_size())
        });
    }
    std::sort(catalog_.begin(), catalog_.end(), [](const AssetEntryInfo& a, const AssetEntryInfo& b) {
        return a.relativePath < b.relativePath;
    });
}

const ImportedMesh* AssetLibrary::getMesh(const std::string& id) const {
    auto it = meshes_.find(id);
    return it == meshes_.end() ? nullptr : &it->second;
}

const ImportedTexture* AssetLibrary::getTexture(const std::string& id) const {
    auto it = textures_.find(id);
    return it == textures_.end() ? nullptr : &it->second;
}

} // namespace wce
