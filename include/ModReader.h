#pragma once

#include <filesystem>

class ModReader {
public:
    static void *ReadBaseMetadata();

    /// Where the modloader loads mods from, and Merge manifests (JsonTypes.h).
    static std::filesystem::path GetModsDirectory();

private:
    static void *ReadFile(std::filesystem::path path);
};
