#include "TestHarness.hpp"
#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "CoreBase/Sha256.hpp"
#include "CoreBase/StringId.hpp"
#include "CoreBase/Vfs.hpp"

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cstdint>
#include <vector>

int main() {
    using namespace wce;

    // 1. Compile-time StringId
    constexpr StringId compileId = "unit.hp"_id;
    StringId runtimeId = StringId::Intern("unit.hp");
    WCE_EXPECT_EQ(compileId.value, runtimeId.value);
    WCE_EXPECT_EQ(StringId::Resolve(compileId), std::string_view("unit.hp"));

    // 2. Generational EntityHandle pack/unpack & three-way comparison
    EntityHandle h1{42, 7};
    EntityHandle h2 = EntityHandle::unpack(h1.pack());
    WCE_EXPECT_TRUE(h1 == h2);
    WCE_EXPECT_TRUE(h1.valid());
    WCE_EXPECT_TRUE(!kInvalidEntity.valid());
    WCE_EXPECT_TRUE((EntityHandle{1, 1} < EntityHandle{2, 1}));

    // 3. Fixed32_16 & DeterministicRng
    Fixed32_16 fa(3.5f), fb(2.0f);
    WCE_EXPECT_NEAR((fa * fb).toFloat(), 7.0f, 1e-3);
    DeterministicRng r1(123456), r2(123456);
    for (int i = 0; i < 50; ++i) {
        WCE_EXPECT_EQ(r1.nextU64(), r2.nextU64());
    }

    // 4. SHA-256 known vector & WmapArchive integrity / tamper detection
    std::vector<uint8_t> empty;
    WCE_EXPECT_EQ(Sha256::HexDigest(empty),
                  std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

    auto tmpFile = std::filesystem::temp_directory_path() / "wce_test_corebase.wmap";
    WmapArchive arc;
    arc.addTextFile("manifest.json", "{\"name\":\"test\"}");
    arc.addTextFile("scripts/main.lua", "return 42");
    WCE_EXPECT_TRUE(arc.saveToFile(tmpFile));

    WmapArchive loaded;
    WCE_EXPECT_TRUE(loaded.loadFromFile(tmpFile, true));
    WCE_EXPECT_EQ(loaded.getTextFile("scripts/main.lua").value_or(""), std::string("return 42"));

    // Tamper with 1 byte inside archive payload -> SHA-256 must reject it!
    {
        std::fstream fs(tmpFile, std::ios::in | std::ios::out | std::ios::binary);
        fs.seekp(30, std::ios::beg);
        char b = 0;
        fs.read(&b, 1);
        b ^= 0x55;
        fs.seekp(30, std::ios::beg);
        fs.write(&b, 1);
    }
    WmapArchive tampered;
    std::string err;
    WCE_EXPECT_TRUE(!tampered.loadFromFile(tmpFile, true, &err));
    std::filesystem::remove(tmpFile);

    // 5. P2-5: .wmap v2 per-entry RLE compression round-trip (highly compressible + incompressible entries)
    {
        auto tmpRle = std::filesystem::temp_directory_path() / "wce_test_corebase_rle.wmap";
        WmapArchive arcRle;
        std::vector<uint8_t> compressible(8192, 0x5Au);
        std::vector<uint8_t> incompressible;
        incompressible.reserve(1024);
        for (int i = 0; i < 1024; ++i) incompressible.push_back(static_cast<uint8_t>((i * 37 + 11) & 0xFF));
        arcRle.addFile("textures/compressible.bin", compressible);
        arcRle.addFile("textures/incompressible.bin", incompressible);
        WCE_EXPECT_TRUE(arcRle.saveToFile(tmpRle));
        // Header version must now be 2 and the file must be far smaller than the raw payload
        {
            std::ifstream ifs(tmpRle, std::ios::binary);
            uint32_t magic = 0, ver = 0;
            ifs.read(reinterpret_cast<char*>(&magic), 4);
            ifs.read(reinterpret_cast<char*>(&ver), 4);
            WCE_EXPECT_EQ(magic, WmapArchive::kMagic);
            WCE_EXPECT_EQ(ver, WmapArchive::kFormatVersion);
        }
        WCE_EXPECT_TRUE(std::filesystem::file_size(tmpRle) < compressible.size());

        WmapArchive arcRleLoaded;
        WCE_EXPECT_TRUE(arcRleLoaded.loadFromFile(tmpRle, true, &err));
        auto gotC = arcRleLoaded.getFile("textures/compressible.bin");
        auto gotI = arcRleLoaded.getFile("textures/incompressible.bin");
        WCE_EXPECT_TRUE(gotC.has_value() && gotI.has_value());
        if (gotC.has_value()) WCE_EXPECT_TRUE(std::equal(gotC->begin(), gotC->end(), compressible.begin(), compressible.end()));
        if (gotI.has_value()) WCE_EXPECT_TRUE(std::equal(gotI->begin(), gotI->end(), incompressible.begin(), incompressible.end()));
        std::filesystem::remove(tmpRle);
    }

    std::cout << "test_corebase finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
