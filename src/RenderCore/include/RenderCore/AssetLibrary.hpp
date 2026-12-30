#pragma once

#include "CoreBase/Math.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace wce {

struct ImportedVertex {
    Vec3 pos;
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv{0.0f, 0.0f};
    uint8_t joints[4]{0, 0, 0, 0};
    float weights[4]{1.0f, 0.0f, 0.0f, 0.0f};
};

struct ImportedMesh {
    std::string id;
    std::string sourcePath;
    std::vector<ImportedVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<std::string> boneNames;
    Vec3 boundsMin{0.0f, 0.0f, 0.0f};
    Vec3 boundsMax{0.0f, 0.0f, 0.0f};
    bool hasSkinning = false;
};

struct ImportedTexture {
    std::string id;
    std::string sourcePath;
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> rgbaPixels; // width * height * 4
};

struct AssetEntryInfo {
    std::string id;
    std::string kind; // "gltf", "texture", "audio", "map"
    std::string relativePath;
    uint64_t sizeBytes = 0;
};

// External Art Asset Importer & Asset Browser Library
// Supports glTF 2.0 (.gltf JSON & .glb binary with optional skinning joints/weights)
// and uncompressed BMP / TGA / PPM textures + WAV audio cataloguing.
class AssetLibrary {
public:
    bool importGltfMesh(const std::filesystem::path& path, ImportedMesh& outMesh, std::string* outError = nullptr);
    bool importTexture(const std::filesystem::path& path, ImportedTexture& outTex, std::string* outError = nullptr);

    // Exports a valid built-in glTF 2.0 sample asset so users can immediately test & inspect glTF import!
    static bool ExportSampleGltfAsset(const std::filesystem::path& outGltfPath, std::string* outError = nullptr);

    void scanAssetDirectory(const std::filesystem::path& rootDir);
    const std::vector<AssetEntryInfo>& catalog() const noexcept { return catalog_; }

    const ImportedMesh* getMesh(const std::string& id) const;
    const ImportedTexture* getTexture(const std::string& id) const;
    const std::unordered_map<std::string, ImportedMesh>& meshes() const noexcept { return meshes_; }
    const std::unordered_map<std::string, ImportedTexture>& textures() const noexcept { return textures_; }

private:
    std::vector<AssetEntryInfo> catalog_;
    std::unordered_map<std::string, ImportedMesh> meshes_;
    std::unordered_map<std::string, ImportedTexture> textures_;
};

} // namespace wce
