#include "TypeUtils.h"

#include <algorithm>

namespace Merge {

bool SameInst(const Il2CppGenericInst &a, const Il2CppGenericInst &b) {
    return std::equal(a.type_argv, a.type_argv + a.type_argc, b.type_argv,
                      b.type_argv + b.type_argc, SameType);
}

bool SameType(const Il2CppType *a, const Il2CppType *b) {
    if (a == b) {
        return true;
    }
    if (a->type != b->type || a->byref != b->byref) {
        return false;
    }
    switch (a->type) {
    case IL2CPP_TYPE_CLASS:
    case IL2CPP_TYPE_VALUETYPE:
        return a->data.__klassIndex == b->data.__klassIndex;
    case IL2CPP_TYPE_VAR:
    case IL2CPP_TYPE_MVAR:
        return a->data.__genericParameterIndex ==
               b->data.__genericParameterIndex;
    case IL2CPP_TYPE_PTR:
    case IL2CPP_TYPE_SZARRAY:
        return SameType(a->data.type, b->data.type);
    case IL2CPP_TYPE_ARRAY:
        return a->data.array->rank == b->data.array->rank &&
               SameType(a->data.array->etype, b->data.array->etype);
    case IL2CPP_TYPE_GENERICINST:
        return SameType(a->data.generic_class->type,
                        b->data.generic_class->type) &&
               SameInst(*a->data.generic_class->context.class_inst,
                        *b->data.generic_class->context.class_inst);
    default:
        return true;
    }
}

} // namespace Merge
