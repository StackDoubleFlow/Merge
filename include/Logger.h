#pragma once
#include "paper2_scotland2/logger.hpp"

constexpr auto MLogger = Paper::ConstLoggerContext("Merge");

struct Il2CppGlobalMetadataHeader;

namespace MDebugLog {

void LogMetadataHeader(const Il2CppGlobalMetadataHeader *header);

} // namespace MDebugLog
