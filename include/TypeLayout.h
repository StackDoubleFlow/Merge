#pragma once
#include "vm/GlobalMetadataFileInternals.h"
#include "il2cpp-class-internals.h"
#include <vector>

/// The size and field offset tables of Il2CppMetadataRegistration, extended to
/// the types Merge added. il2cpp takes both from there: normally the C++
/// compiler computes them, and the runtime never lays out a non-generic type.
struct TypeLayoutTables {
    std::vector<const Il2CppTypeDefinitionSizes *> sizes;
    std::vector<const int32_t *> fieldOffsets;

    static TypeLayoutTables Build(const Il2CppMetadataRegistration &base);
};
