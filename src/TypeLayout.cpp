#include "TypeLayout.h"
#include "Logger.h"
#include "ModLoader.h"
#include "TypeUtils.h"
#include "beatsaber-hook/utils.hpp"
#include "il2cpp-object-internals.h"
#include "il2cpp-tabledefs.h"
#include <algorithm>

namespace {

struct SizeAlign {
    uint32_t size;
    uint32_t align;
};

uint32_t AlignUp(uint32_t value, uint32_t align) {
    return (value + align - 1) / align * align;
}

const Il2CppType *FieldType(const Il2CppTypeDefinition &type, uint16_t field) {
    auto &def = ModLoader::metadataBuilder.fields[type.fieldStart + field];
    const Il2CppType *fieldType = ModLoader::GetType(def.typeIndex);
    CRASH_UNLESS(fieldType);
    return fieldType;
}

/// `[StructLayout(Pack = n)]`, or 0 (bits 7 to 10 of the bitfield)
uint32_t Packing(const Il2CppTypeDefinition &type) {
    uint32_t packing = (type.bitfield >> 6) & 0xF;
    return packing == 0 ? 0 : 1 << (packing - 1);
}

/// The type arguments in scope for the fields of a generic struct. They may
/// themselves refer to those of the struct it is a field of.
struct TypeArguments {
    const Il2CppGenericInst *inst;
    const TypeArguments *outer;
};

SizeAlign StorageOf(const Il2CppType *type, const TypeLayoutTables &tables,
                    const TypeArguments *arguments = nullptr);

/// Generic structs are not in the size tables: il2cpp lays each instance out
/// at runtime, by the same rules as here.
SizeAlign StorageOfGenericStruct(const Il2CppGenericClass &generic,
                                 const TypeLayoutTables &tables,
                                 const TypeArguments *outer) {
    auto &def = ModLoader::metadataBuilder
                    .typeDefinitions[generic.type->data.__klassIndex];
    TypeArguments arguments{generic.context.class_inst, outer};
    uint32_t size = 0;
    uint32_t align = 1;
    for (uint16_t i = 0; i < def.field_count; i++) {
        const Il2CppType *field = FieldType(def, i);
        if (field->attrs & FIELD_ATTRIBUTE_STATIC) {
            continue;
        }
        SizeAlign storage = StorageOf(field, tables, &arguments);
        size = AlignUp(size, storage.align) + storage.size;
        align = std::max(align, storage.align);
    }
    if (size == 0) {
        size = IL2CPP_SIZEOF_STRUCT_WITH_NO_INSTANCE_FIELDS;
    }
    return {AlignUp(size, align), align};
}

SizeAlign StorageOf(const Il2CppType *type, const TypeLayoutTables &tables,
                    const TypeArguments *arguments) {
    if (type->byref) {
        return {8, 8};
    }
    if (uint32_t size = Merge::PrimitiveSize(type->type)) {
        return {size, size};
    }
    switch (type->type) {
    case IL2CPP_TYPE_VALUETYPE: {
        TypeDefinitionIndex idx = type->data.__klassIndex;
        auto &def = ModLoader::metadataBuilder.typeDefinitions[idx];
        CRASH_UNLESS(tables.sizes[idx]);
        uint32_t align = 1;
        for (uint16_t i = 0; i < def.field_count; i++) {
            const Il2CppType *field = FieldType(def, i);
            if (!(field->attrs & FIELD_ATTRIBUTE_STATIC)) {
                align = std::max(align, StorageOf(field, tables).align);
            }
        }
        if (uint32_t packing = Packing(def)) {
            align = std::min(align, packing);
        }
        // Sizes of value types include the header of the boxed object
        return {tables.sizes[idx]->instance_size -
                    static_cast<uint32_t>(sizeof(Il2CppObject)),
                align};
    }
    case IL2CPP_TYPE_GENERICINST: {
        const Il2CppGenericClass &generic = *type->data.generic_class;
        if (generic.type->type != IL2CPP_TYPE_VALUETYPE) {
            return {8, 8};
        }
        return StorageOfGenericStruct(generic, tables, arguments);
    }
    case IL2CPP_TYPE_VAR: {
        CRASH_UNLESS(arguments);
        auto &parameter =
            ModLoader::metadataBuilder
                .genericParameters[type->data.__genericParameterIndex];
        CRASH_UNLESS(parameter.num < arguments->inst->type_argc);
        return StorageOf(arguments->inst->type_argv[parameter.num], tables,
                         arguments->outer);
    }
    default:
        // Pointers and references
        return {8, 8};
    }
}

/// Lay out one added type. The fields follow the parent's whole instance, tail
/// padding included, in declaration order with C alignment. That is what C++
/// and Rust compilers give a struct whose first member is the parent.
void LayOut(TypeDefinitionIndex idx, TypeLayoutTables &tables) {
    auto &type = ModLoader::metadataBuilder.typeDefinitions[idx];
    auto *sizes = new Il2CppTypeDefinitionSizes{};
    auto *offsets = new int32_t[type.field_count]{};

    uint32_t end = sizeof(Il2CppObject);
    if (type.parentIndex != -1) {
        TypeDefinitionIndex parent = ModLoader::GetTypeDefinitionIndex(type.parentIndex);
        // A generic parent has no size of its own: its instantiations do
        if (!tables.sizes[parent] || tables.sizes[parent]->instance_size == 0) {
            SAFE_ABORT("The size of the parent of {} is not known",
                       &ModLoader::metadataBuilder.string[type.nameIndex]);
        }
        end = tables.sizes[parent]->instance_size;
    }
    const bool valueType = type.bitfield & 1;
    uint32_t align = valueType ? 1 : alignof(Il2CppObject);
    uint32_t staticEnd = 0;
    bool hasInstanceFields = false;

    for (uint16_t i = 0; i < type.field_count; i++) {
        const Il2CppType *field = FieldType(type, i);
        if (field->attrs & FIELD_ATTRIBUTE_LITERAL) {
            continue;
        }
        const bool isStatic = field->attrs & FIELD_ATTRIBUTE_STATIC;
        SizeAlign storage = StorageOf(field, tables);
        uint32_t &position = isStatic ? staticEnd : end;
        position = AlignUp(position, storage.align);
        offsets[i] = static_cast<int32_t>(position);
        position += storage.size;
        if (!isStatic) {
            align = std::max(align, storage.align);
            hasInstanceFields = true;
        }
    }
    if (valueType && !hasInstanceFields) {
        end += IL2CPP_SIZEOF_STRUCT_WITH_NO_INSTANCE_FIELDS;
    }

    sizes->instance_size = AlignUp(end, align);
    sizes->static_fields_size = staticEnd;
    tables.sizes[idx] = sizes;
    tables.fieldOffsets[idx] = offsets;
}

} // namespace

TypeLayoutTables TypeLayoutTables::Build(const Il2CppMetadataRegistration &base) {
    TypeLayoutTables tables;
    tables.sizes.assign(base.typeDefinitionsSizes,
                        base.typeDefinitionsSizes +
                            base.typeDefinitionsSizesCount);
    tables.fieldOffsets.assign(base.fieldOffsets,
                               base.fieldOffsets + base.fieldOffsetsCount);

    // Both tables are indexed by type definition
    auto added = static_cast<TypeDefinitionIndex>(ModLoader::baseTypeDefinitionsCount);
    auto count = static_cast<TypeDefinitionIndex>(
        ModLoader::metadataBuilder.typeDefinitions.size());
    tables.sizes.resize(count);
    tables.fieldOffsets.resize(count);

    // Existing types first, then the added ones in creation order: a parent
    // is final, OffsetSize included, before its children are laid out.
    for (TypeDefinitionIndex idx = 0; idx < count; idx++) {
        if (idx >= added) {
            LayOut(idx, tables);
        }
        auto offset = ModLoader::sizeOffsets.find(idx);
        if (offset != ModLoader::sizeOffsets.end()) {
            auto *sizes = new Il2CppTypeDefinitionSizes(*tables.sizes[idx]);
            // Keep children and the GC on pointer alignment
            sizes->instance_size = AlignUp(
                sizes->instance_size + offset->second, alignof(Il2CppObject));
            tables.sizes[idx] = sizes;
        }
    }
    return tables;
}
