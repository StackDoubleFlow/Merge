#pragma once

#include <filesystem>

namespace Merge::Json {

/// Create the types of every manifest in the mods directory (see
/// shared/merge-types.schema.json). ModLoader::Initialize calls this.
void LoadAll();

/// Create the types of one manifest. Returns whether the file is one.
bool LoadFile(const std::filesystem::path &path);

} // namespace Merge::Json
