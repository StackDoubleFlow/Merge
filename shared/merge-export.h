#pragma once

/// Makes a function available to mods: Merge is built with -fvisibility=hidden.
#define MERGE_EXPORT __attribute__((visibility("default")))
