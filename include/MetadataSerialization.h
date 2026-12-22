#pragma once
#include "vm/GlobalMetadataFileInternals.h"
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

// Since v39, some indices in global-metadata.dat take 1, 2 or 4 bytes,
// depending on how many elements the table they point into has. The structs in
// GlobalMetadataFileInternals.h are the deserialized form, so records have to
// be converted one by one. Each Visit below lists a record's fields in file
// order (il2cpp's vm/MetadataDeserialization.cpp) for reading and writing both.
namespace MetadataSerialization {

struct IndexSizes {
    int type;
    int typeDefinition;
    int genericContainer;
    int parameter;

    // Same thresholds as il2cpp's GetIndexSize
    static int For(int32_t count) {
        return count <= UINT8_MAX ? 1 : count <= UINT16_MAX ? 2 : 4;
    }
};

struct Reader {
    const IndexSizes &sizes;
    const uint8_t *ptr;

    template <typename... T> void Raw(T &...values) {
        ((memcpy(&values, ptr, sizeof(T)), ptr += sizeof(T)), ...);
    }
    void Index(int32_t &value, int size) {
        uint32_t raw = 0;
        memcpy(&raw, ptr, size);
        ptr += size;
        uint32_t invalid = UINT32_MAX >> (32 - size * 8);
        value = raw == invalid ? -1 : static_cast<int32_t>(raw);
    }
};

struct Writer {
    const IndexSizes &sizes;
    std::vector<uint8_t> &out;

    template <typename... T> void Raw(T &...values) {
        (Append(&values, sizeof(T)), ...);
    }
    // Truncating -1 gives the all-ones value the reader expects
    void Index(int32_t &value, int size) { Append(&value, size); }

private:
    void Append(const void *data, size_t size) {
        auto *bytes = static_cast<const uint8_t *>(data);
        out.insert(out.end(), bytes, bytes + size);
    }
};

// Marks a section that is a plain array of TypeIndex
struct TypeIndexRecord {
    TypeIndex index;
};

// Records without variable size indices are stored as they are
template <typename A, typename T> void Visit(A &a, T &r) {
    static_assert(std::is_trivially_copyable_v<T>);
    a.Raw(r);
}

template <typename A> void Visit(A &a, TypeIndexRecord &r) {
    a.Index(r.index, a.sizes.type);
}

template <typename A> void Visit(A &a, Il2CppEventDefinition &r) {
    a.Raw(r.nameIndex);
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.add, r.remove, r.raise, r.token);
}

template <typename A> void Visit(A &a, Il2CppMethodDefinition &r) {
    a.Raw(r.nameIndex);
    a.Index(r.declaringType, a.sizes.typeDefinition);
    a.Index(r.returnType, a.sizes.type);
    a.Raw(r.returnParameterToken);
    a.Index(r.parameterStart, a.sizes.parameter);
    a.Index(r.genericContainerIndex, a.sizes.genericContainer);
    a.Raw(r.token, r.flags, r.iflags, r.slot, r.parameterCount);
}

template <typename A> void Visit(A &a, Il2CppParameterDefaultValue &r) {
    a.Index(r.parameterIndex, a.sizes.parameter);
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.dataIndex);
}

template <typename A> void Visit(A &a, Il2CppFieldDefaultValue &r) {
    a.Raw(r.fieldIndex);
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.dataIndex);
}

template <typename A> void Visit(A &a, Il2CppFieldMarshaledSize &r) {
    a.Raw(r.fieldIndex);
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.size);
}

template <typename A> void Visit(A &a, Il2CppParameterDefinition &r) {
    a.Raw(r.nameIndex, r.token);
    a.Index(r.typeIndex, a.sizes.type);
}

template <typename A> void Visit(A &a, Il2CppFieldDefinition &r) {
    a.Raw(r.nameIndex);
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.token);
}

template <typename A> void Visit(A &a, Il2CppInterfaceOffsetPair &r) {
    a.Index(r.interfaceTypeIndex, a.sizes.type);
    a.Raw(r.offset);
}

template <typename A> void Visit(A &a, Il2CppTypeDefinition &r) {
    a.Raw(r.nameIndex, r.namespaceIndex);
    a.Index(r.byvalTypeIndex, a.sizes.type);
    a.Index(r.declaringTypeIndex, a.sizes.type);
    a.Index(r.parentIndex, a.sizes.type);
    a.Index(r.genericContainerIndex, a.sizes.genericContainer);
    a.Raw(r.flags, r.fieldStart, r.methodStart, r.eventStart, r.propertyStart,
          r.nestedTypesStart, r.interfacesStart, r.vtableStart,
          r.interfaceOffsetsStart, r.method_count, r.property_count,
          r.field_count, r.event_count, r.nested_type_count, r.vtable_count,
          r.interfaces_count, r.interface_offsets_count, r.bitfield, r.token);
}

template <typename A> void Visit(A &a, Il2CppFieldRef &r) {
    a.Index(r.typeIndex, a.sizes.type);
    a.Raw(r.fieldIndex);
}

template <typename A> void Visit(A &a, Il2CppImageDefinition &r) {
    a.Raw(r.nameIndex, r.assemblyIndex);
    a.Index(r.typeStart, a.sizes.typeDefinition);
    a.Raw(r.typeCount);
    a.Index(r.exportedTypeStart, a.sizes.typeDefinition);
    a.Raw(r.exportedTypeCount, r.entryPointIndex, r.token,
          r.customAttributeStart, r.customAttributeCount);
}

template <typename A> void Visit(A &a, Il2CppGenericParameter &r) {
    a.Index(r.ownerIndex, a.sizes.genericContainer);
    a.Raw(r.nameIndex, r.constraintsStart, r.constraintsCount, r.num, r.flags);
}

template <typename A> void Visit(A &a, Il2CppWindowsRuntimeTypeNamePair &r) {
    a.Raw(r.nameIndex);
    a.Index(r.typeIndex, a.sizes.type);
}

/// Append every record of a section to `records`. Returns whether the section
/// had exactly the size its count and the index sizes imply.
template <typename Record, typename T>
bool ReadSection(const void *metadata, const Il2CppSectionMetadata &section,
                 const IndexSizes &sizes, std::vector<T> &records) {
    static_assert(sizeof(Record) == sizeof(T));
    auto *start = static_cast<const uint8_t *>(metadata) + section.offset;
    Reader reader{sizes, start};
    records.reserve(records.size() + section.count);
    for (int32_t i = 0; i < section.count; i++) {
        Record record;
        Visit(reader, record);
        T value;
        memcpy(&value, &record, sizeof(T));
        records.push_back(value);
    }
    return reader.ptr - start == section.size;
}

/// Append `records` to `out` as a section, 4-byte aligned: il2cpp reads some
/// of them through plain pointers.
template <typename Record, typename T>
Il2CppSectionMetadata WriteSection(std::vector<uint8_t> &out,
                                   const IndexSizes &sizes,
                                   const std::vector<T> &records) {
    static_assert(sizeof(Record) == sizeof(T));
    out.resize((out.size() + 3) & ~size_t{3});
    auto offset = static_cast<int32_t>(out.size());
    Writer writer{sizes, out};
    for (const T &value : records) {
        Record record;
        memcpy(&record, &value, sizeof(T));
        Visit(writer, record);
    }
    return {offset, static_cast<int32_t>(out.size()) - offset,
            static_cast<int32_t>(records.size())};
}

} // namespace MetadataSerialization
