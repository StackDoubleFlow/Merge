#pragma once
#include "il2cpp-class-internals.h"

namespace Merge {

/// Whether two types are the same, attributes aside. Only valid before il2cpp
/// starts: it replaces the indices in `data` by handles.
bool SameType(const Il2CppType *a, const Il2CppType *b);
bool SameInst(const Il2CppGenericInst &a, const Il2CppGenericInst &b);

/// The size, and alignment, of a primitive value. 0 for all other types.
constexpr uint32_t PrimitiveSize(Il2CppTypeEnum type) {
    switch (type) {
    case IL2CPP_TYPE_BOOLEAN:
    case IL2CPP_TYPE_I1:
    case IL2CPP_TYPE_U1:
        return 1;
    case IL2CPP_TYPE_CHAR:
    case IL2CPP_TYPE_I2:
    case IL2CPP_TYPE_U2:
        return 2;
    case IL2CPP_TYPE_I4:
    case IL2CPP_TYPE_U4:
    case IL2CPP_TYPE_R4:
        return 4;
    case IL2CPP_TYPE_I8:
    case IL2CPP_TYPE_U8:
    case IL2CPP_TYPE_R8:
    case IL2CPP_TYPE_I:
    case IL2CPP_TYPE_U:
        return 8;
    default:
        return 0;
    }
}

} // namespace Merge
