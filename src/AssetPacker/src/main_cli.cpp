#include "AssetPacker/MapPacker.hpp"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cout << "Usage: AssetPackerCli <project_dir|--demo|--hd-demo> <schema_dir> <output.wmap>"
                     " [--project-out <dir>]\n";
        return 1;
    }
    std::string src = argv[1];
    std::filesystem::path schemaDir = argv[2];
    std::filesystem::path outWmap = argv[3];
    std::filesystem::path outProjectDir;
    for (int i = 4; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--project-out") outProjectDir = argv[i + 1];
    }

    wce::MapProject proj;
    if (src == "--demo") {
        proj = wce::MapProject::CreateDemoTowerDefenseMap(schemaDir);
    } else if (src == "--hd-demo") {
        proj = wce::MapProject::CreateHdShowcaseDemoMap(schemaDir);
    } else {
        std::string err;
        if (!proj.loadFromDirectory(src, schemaDir, &err)) {
            std::cerr << "Failed to load project: " << err << "\n";
            return 2;
        }
    }

    auto rep = wce::MapPacker::PackToWmap(proj, outWmap);
    if (!rep.ok) {
        for (const auto& e : rep.errors) std::cerr << "Pack error: " << e << "\n";
        for (const auto& w : rep.warnings) std::cerr << "Pack warning: " << w << "\n";
        return 3;
    }
    for (const auto& w : rep.warnings) std::cout << "Pack warning: " << w << "\n";
    std::cout << "Packed .wmap successfully: " << rep.outputPath << " (" << rep.archiveBytes << " bytes)\n";

    // Optional headless mirror of "save project directory" so the loose JSON project stays in sync
    if (!outProjectDir.empty()) {
        std::string saveErr;
        if (!proj.saveToDirectory(outProjectDir, &saveErr)) {
            std::cerr << "Failed to save project directory: " << saveErr << "\n";
            return 4;
        }
        std::cout << "Saved loose project: " << outProjectDir.string() << "\n";
    }
    return 0;
}
