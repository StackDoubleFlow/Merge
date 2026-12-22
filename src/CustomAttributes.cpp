#include "ModLoader.h"
#include "TypeUtils.h"
#include "beatsaber-hook/utils.hpp"
#include "il2cpp-tabledefs.h"
#include "merge-api.h"

#include <cstring>
#include <limits>

// The format is described in il2cpp's CustomAttributeDataReader.cpp, and the
// one of the values is what BlobReader.cpp reads.

namespace Merge::API {

namespace {

using Bytes = std::vector<uint8_t>;
using Value = MergeAttributeValue;

template <typename T> void WriteRaw(Bytes &out, T value) {
    auto *bytes = reinterpret_cast<const uint8_t *>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

void WriteCompressed(Bytes &out, uint32_t value) {
    if (value < 0x80) {
        out.push_back(value);
    } else if (value < 0x4000) {
        out.push_back(0x80 | value >> 8);
        out.push_back(value);
    } else if (value < 0x20000000) {
        out.push_back(0xC0 | value >> 24);
        out.push_back(value >> 16);
        out.push_back(value >> 8);
        out.push_back(value);
    } else if (value >= 0xFFFFFFFE) {
        out.push_back(value);
    } else {
        out.push_back(0xF0);
        WriteRaw(out, value);
    }
}

/// The sign goes into the lowest bit.
void WriteCompressedSigned(Bytes &out, int32_t value) {
    WriteCompressed(out, value < 0
                             ? static_cast<uint32_t>(-(value + 1)) << 1 | 1
                             : static_cast<uint32_t>(value) << 1);
}

const Il2CppTypeDefinition &Definition(const Il2CppType *type) {
    return ModLoader::metadataBuilder.typeDefinitions[type->data.__klassIndex];
}

bool IsEnum(const Il2CppType *type) {
    return type->type == IL2CPP_TYPE_VALUETYPE &&
           (Definition(type).bitfield & 2);
}

/// The integer type that an enum is stored as: that of its only instance field.
const Il2CppType *Underlying(const Il2CppType *type) {
    if (!IsEnum(type)) {
        return type;
    }
    const Il2CppTypeDefinition &def = Definition(type);
    for (uint16_t i = 0; i < def.field_count; i++) {
        const Il2CppType *field = ModLoader::GetType(
            ModLoader::metadataBuilder.fields[def.fieldStart + i].typeIndex);
        if (!(field->attrs & FIELD_ATTRIBUTE_STATIC)) {
            return field;
        }
    }
    SAFE_ABORT("Enum without a value field");
}

bool IsSystemType(const Il2CppType *type) {
    static const TypeDefinitionIndex systemType =
        FindTypeDefinitionIndex("System", "Type");
    return type->type == IL2CPP_TYPE_CLASS &&
           type->data.__klassIndex == systemType;
}

/// The type of a value, as il2cpp reads it in front of the value.
void WriteTypeCode(Bytes &out, const Il2CppType *type) {
    if (IsEnum(type)) {
        out.push_back(IL2CPP_TYPE_ENUM);
        WriteCompressedSigned(out, Definition(type).byvalTypeIndex);
    } else if (IsSystemType(type)) {
        out.push_back(IL2CPP_TYPE_IL2CPP_TYPE_INDEX);
    } else {
        out.push_back(type->type);
    }
}

/// How far a value is from the type it is passed as. The constructor with the
/// lowest sum is called.
enum Distance : int { Same = 0, Converted = 1, IntegerToFloat = 2, Boxed = 4 };

std::optional<int> WriteTyped(Bytes &out, const Value &value,
                              const Il2CppType *type);

template <typename T> bool WriteInteger(Bytes &out, int64_t value) {
    // A 64 bit unsigned value may have been given by its bits
    if constexpr (sizeof(T) < 8) {
        if (value < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
            value > static_cast<int64_t>(std::numeric_limits<T>::max())) {
            return false;
        }
    }
    if constexpr (std::is_same_v<T, int32_t>) {
        WriteCompressedSigned(out, value);
    } else if constexpr (std::is_same_v<T, uint32_t>) {
        WriteCompressed(out, value);
    } else {
        WriteRaw(out, static_cast<T>(value));
    }
    return true;
}

bool WriteInteger(Bytes &out, int64_t value, Il2CppTypeEnum type) {
    switch (type) {
    case IL2CPP_TYPE_I1:
        return WriteInteger<int8_t>(out, value);
    case IL2CPP_TYPE_U1:
        return WriteInteger<uint8_t>(out, value);
    case IL2CPP_TYPE_I2:
        return WriteInteger<int16_t>(out, value);
    case IL2CPP_TYPE_U2:
    case IL2CPP_TYPE_CHAR:
        return WriteInteger<uint16_t>(out, value);
    case IL2CPP_TYPE_I4:
        return WriteInteger<int32_t>(out, value);
    case IL2CPP_TYPE_U4:
        return WriteInteger<uint32_t>(out, value);
    case IL2CPP_TYPE_I8:
        return WriteInteger<int64_t>(out, value);
    case IL2CPP_TYPE_U8:
        return WriteInteger<uint64_t>(out, value);
    default:
        return false;
    }
}

/// Write a value whose type code has been written. Returns its distance to
/// `type`, or nothing if it is no value of that type.
std::optional<int> WriteValue(Bytes &out, const Value &value,
                              const Il2CppType *type) {
    if (value.type && !SameType(ModLoader::GetType(*value.type), type)) {
        return std::nullopt;
    }
    // A type that was asked for explicitly is the right one
    auto distance = [&](int d) { return value.type ? Same : d; };
    const bool null = std::holds_alternative<std::nullptr_t>(value.value);

    if (IsSystemType(type)) {
        auto *typeOf = std::get_if<MergeTypeOf>(&value.value);
        if (!typeOf && !null) {
            return std::nullopt;
        }
        WriteCompressedSigned(out, typeOf ? typeOf->type : -1);
        return Same;
    }
    switch (type->type) {
    case IL2CPP_TYPE_STRING: {
        auto *text = std::get_if<std::string>(&value.value);
        if (!text && !null) {
            return std::nullopt;
        }
        WriteCompressedSigned(out, text ? text->size() : -1);
        if (text) {
            out.insert(out.end(), text->begin(), text->end());
        }
        return Same;
    }
    case IL2CPP_TYPE_SZARRAY: {
        if (null) {
            WriteCompressedSigned(out, -1);
            return Same;
        }
        auto *elements = std::get_if<std::vector<Value>>(&value.value);
        if (!elements) {
            return std::nullopt;
        }
        const Il2CppType *elementType = type->data.type;
        const bool mixed = elementType->type == IL2CPP_TYPE_OBJECT;
        WriteCompressedSigned(out, elements->size());
        WriteTypeCode(out, elementType);
        out.push_back(mixed); // whether each element has its own type code
        int total = Same;
        for (const Value &element : *elements) {
            auto one = mixed ? WriteTyped(out, element, elementType)
                             : WriteValue(out, element, elementType);
            if (!one) {
                return std::nullopt;
            }
            total += *one;
        }
        return distance(total);
    }
    case IL2CPP_TYPE_BOOLEAN:
        if (auto *boolean = std::get_if<bool>(&value.value)) {
            out.push_back(*boolean);
            return Same;
        }
        return std::nullopt;
    case IL2CPP_TYPE_R4:
    case IL2CPP_TYPE_R8: {
        auto *integer = std::get_if<int64_t>(&value.value);
        auto *real = std::get_if<double>(&value.value);
        if (!integer && !real) {
            return std::nullopt;
        }
        double number = real ? *real : static_cast<double>(*integer);
        if (type->type == IL2CPP_TYPE_R4) {
            WriteRaw(out, static_cast<float>(number));
        } else {
            WriteRaw(out, number);
        }
        return distance(integer                          ? IntegerToFloat
                        : type->type == IL2CPP_TYPE_R4 ? Converted
                                                         : Same);
    }
    default: {
        auto *integer = std::get_if<int64_t>(&value.value);
        if (!integer ||
            !WriteInteger(out, *integer, Underlying(type)->type)) {
            return std::nullopt;
        }
        return distance(type->type == IL2CPP_TYPE_I4 ? Same : Converted);
    }
    }
}

const Il2CppType *TypeByName(const char *name) {
    TypeDefinitionIndex idx = FindTypeDefinitionIndex("System", name);
    CRASH_UNLESS(idx != -1);
    return ModLoader::GetType(GetTypeDefinition(idx)->byvalTypeIndex);
}

/// The type a value has on its own, or null if it has none (`null`).
const Il2CppType *NaturalType(const Value &value) {
    if (value.type) {
        return ModLoader::GetType(*value.type);
    }
    if (std::holds_alternative<bool>(value.value)) {
        return TypeByName("Boolean");
    }
    if (auto *integer = std::get_if<int64_t>(&value.value)) {
        return TypeByName(*integer == static_cast<int32_t>(*integer) ? "Int32"
                                                                     : "Int64");
    }
    if (std::holds_alternative<double>(value.value)) {
        return TypeByName("Double");
    }
    if (std::holds_alternative<std::string>(value.value)) {
        return TypeByName("String");
    }
    if (std::holds_alternative<MergeTypeOf>(value.value)) {
        return TypeByName("Type");
    }
    if (std::holds_alternative<std::vector<Value>>(value.value)) {
        static const Il2CppType *objects = [] {
            auto *array = new Il2CppType{};
            array->type = IL2CPP_TYPE_SZARRAY;
            array->data.type = TypeByName("Object");
            return array;
        }();
        return objects;
    }
    return nullptr;
}

/// Write a type code and a value for something declared as `type`.
std::optional<int> WriteTyped(Bytes &out, const Value &value,
                              const Il2CppType *type) {
    if (type->type != IL2CPP_TYPE_OBJECT) {
        WriteTypeCode(out, type);
        return WriteValue(out, value, type);
    }
    const Il2CppType *natural = NaturalType(value);
    if (!natural || natural->type == IL2CPP_TYPE_OBJECT) {
        // Only null is a plain object, and it has no data
        if (!std::holds_alternative<std::nullptr_t>(value.value)) {
            return std::nullopt;
        }
        out.push_back(IL2CPP_TYPE_OBJECT);
        return Boxed;
    }
    WriteTypeCode(out, natural);
    auto distance = WriteValue(out, value, natural);
    return distance ? std::optional(*distance + Boxed) : std::nullopt;
}

std::string NameOf(TypeDefinitionIndex type) {
    auto &builder = ModLoader::metadataBuilder;
    auto &def = builder.typeDefinitions[type];
    return std::string(&builder.string[def.namespaceIndex]) + "." +
           &builder.string[def.nameIndex];
}

/// Find the constructor for the arguments, and write those to `out`.
MethodIndex WriteConstructorArguments(Bytes &out, TypeDefinitionIndex type,
                                      const MergeCustomAttribute &attribute) {
    auto &builder = ModLoader::metadataBuilder;
    const Il2CppTypeDefinition &def = builder.typeDefinitions[type];
    MethodIndex best = -1;
    int bestDistance = std::numeric_limits<int>::max();
    bool ambiguous = false;
    Bytes bestArguments;

    for (uint16_t i = 0; i < def.method_count; i++) {
        const Il2CppMethodDefinition &method =
            builder.methods[def.methodStart + i];
        if (strcmp(&builder.string[method.nameIndex], ".ctor") != 0 ||
            method.parameterCount != attribute.arguments.size()) {
            continue;
        }
        Bytes arguments;
        std::optional<int> distance = 0;
        for (uint16_t p = 0; p < method.parameterCount && distance; p++) {
            auto one = WriteTyped(
                arguments, attribute.arguments[p],
                ModLoader::GetType(
                    builder.parameters[method.parameterStart + p].typeIndex));
            distance = one ? std::optional(*distance + *one) : std::nullopt;
        }
        if (!distance || *distance > bestDistance) {
            continue;
        }
        ambiguous = *distance == bestDistance;
        best = def.methodStart + i;
        bestDistance = *distance;
        bestArguments = std::move(arguments);
    }
    if (best == -1) {
        SAFE_ABORT("Attribute {} has no constructor for the {} given arguments",
                   NameOf(type), attribute.arguments.size());
    }
    if (ambiguous) {
        SAFE_ABORT("Attribute {} has several constructors for the given "
                   "arguments: give the types of the values",
                   NameOf(type));
    }
    out.insert(out.end(), bestArguments.begin(), bestArguments.end());
    return best;
}

/// Write the value of a field or property, and which one it is. Returns whether
/// it is a property.
bool WriteNamed(Bytes &out, TypeDefinitionIndex attribute,
                const std::string &name, const Value &value) {
    auto &builder = ModLoader::metadataBuilder;
    auto write = [&](const Il2CppType *type, TypeDefinitionIndex declaring,
                     int32_t position) {
        if (!WriteTyped(out, value, type)) {
            SAFE_ABORT("The value of {} does not fit in attribute {}", name,
                       NameOf(attribute));
        }
        if (declaring == attribute) {
            WriteCompressedSigned(out, position);
        } else {
            WriteCompressedSigned(out, -(position + 1));
            WriteCompressed(out, declaring);
        }
    };
    for (TypeDefinitionIndex idx = attribute;;) {
        const Il2CppTypeDefinition &def = builder.typeDefinitions[idx];
        for (uint16_t i = 0; i < def.property_count; i++) {
            auto &property = builder.properties[def.propertyStart + i];
            if (name == &builder.string[property.nameIndex] &&
                property.set != -1) {
                auto &setter = builder.methods[def.methodStart + property.set];
                auto &parameter = builder.parameters[setter.parameterStart];
                write(ModLoader::GetType(parameter.typeIndex), idx, i);
                return true;
            }
        }
        for (uint16_t i = 0; i < def.field_count; i++) {
            auto &field = builder.fields[def.fieldStart + i];
            const Il2CppType *type = ModLoader::GetType(field.typeIndex);
            if (name == &builder.string[field.nameIndex] &&
                !(type->attrs & FIELD_ATTRIBUTE_STATIC)) {
                write(type, idx, i);
                return false;
            }
        }
        if (def.parentIndex == -1) {
            SAFE_ABORT("Attribute {} has no field or settable property {}",
                       NameOf(attribute), name);
        }
        idx = ModLoader::GetTypeDefinitionIndex(def.parentIndex);
    }
}

} // namespace

std::vector<uint8_t>
EncodeCustomAttributes(std::span<const MergeCustomAttribute> attributes) {
    Bytes out;
    Bytes data;
    WriteCompressed(out, attributes.size());
    for (const MergeCustomAttribute &attribute : attributes) {
        TypeDefinitionIndex type =
            ModLoader::GetTypeDefinitionIndex(attribute.type);
        Bytes arguments, fields, properties;
        uint32_t propertyCount = 0;
        WriteRaw<uint32_t>(
            out, WriteConstructorArguments(arguments, type, attribute));
        for (auto &[name, value] : attribute.named) {
            Bytes member;
            bool isProperty = WriteNamed(member, type, name, value);
            propertyCount += isProperty;
            Bytes &members = isProperty ? properties : fields;
            members.insert(members.end(), member.begin(), member.end());
        }
        WriteCompressed(data, attribute.arguments.size());
        WriteCompressed(data, attribute.named.size() - propertyCount);
        WriteCompressed(data, propertyCount);
        for (const Bytes *part : {&arguments, &fields, &properties}) {
            data.insert(data.end(), part->begin(), part->end());
        }
    }
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

} // namespace Merge::API
