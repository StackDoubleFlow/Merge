#pragma once

#include "il2cpp-class-internals.h"
#include "il2cpp-metadata.h"
#include "merge-export.h"
#include "vm/GlobalMetadataFileInternals.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Merge::API {

struct MergeParameterDefinition {
    std::string_view name;
    TypeIndex type;
    // See section "Flags for Params (22.1.12)" in il2cpp-tabledefs.h
    uint16_t attrs;
};

struct MergeFieldDefinition {
    std::string_view name;
    TypeIndex type;
    // See section "Field Attributes (21.1.5)" in il2cpp-tabledefs.h
    uint16_t attrs;
};

struct MergePropertyDefinition {
    std::string_view name;
    // Index of a method in the same type, or -1
    MethodIndex get;
    MethodIndex set;
    uint32_t attrs;
};

struct MergeMethodDefinition {
    std::string_view name;
    std::span<MergeParameterDefinition> parameters;
    TypeIndex returnType;
    Il2CppMethodPointer methodPointer;
    // What il2cpp calls the method through when it does not know the signature
    // (reflection, Unity messages). Null for one that handles any signature.
    InvokerMethod invoker;
    uint16_t flags;
    uint16_t iflags;
};

struct MergeTypeDefinition {
    std::string_view namespaze;
    std::string_view name;
    TypeIndex parent;
    uint16_t attrs;
    Il2CppTypeEnum typeEnum;
    bool valueType;
    std::span<TypeIndex> interfaces;
};

enum struct AttributeTarget {
    Type,
    Method,
    Property,
    Field,
    Parameter,
    Assembly,
    Event
};

struct MergeCustomAttributeTarget {
    AttributeTarget targetType;
    uint32_t targetIdx;
    // From EncodeCustomAttributes
    std::span<uint8_t> data;
};

/// A type as the value of an attribute argument: `typeof(T)`.
struct MergeTypeOf {
    TypeIndex type;
};

/// The value of an attribute argument.
struct MergeAttributeValue {
    std::variant<std::nullptr_t, bool, int64_t, double, std::string,
                 MergeTypeOf, std::vector<MergeAttributeValue>>
        value;
    /// The C# type of the value. Only needed where the parameter does not say
    /// it (`object`), or to choose between overloads.
    std::optional<TypeIndex> type;
};

/// `[Type(arguments, Name = value)]`
struct MergeCustomAttribute {
    TypeIndex type;
    std::vector<MergeAttributeValue> arguments;
    /// Fields and properties to set, by name
    std::vector<std::pair<std::string, MergeAttributeValue>> named;
};

/// Initialize Merge and its API. Call this before anything else.
MERGE_EXPORT void Initialize();

/**
 * Creates a zero indexed, single dimensional array type from a given element
 * type.
 *
 * @param elementType The index of the element type.
 * @return The index of the array type.
 */
MERGE_EXPORT TypeIndex CreateSZArrayType(TypeIndex elementType);

/**
 * Creates a pointer type of the given type.
 *
 * @param type The type to create a pointer type of.
 * @return The index of the pointer type.
 */
MERGE_EXPORT TypeIndex CreatePointerType(TypeIndex type);

/**
 * Creates a type for passing the given type by reference (`ref`, `out`, `in`).
 *
 * @param type The type that is referred to.
 * @return The index of the by reference type.
 */
MERGE_EXPORT TypeIndex CreateByRefType(TypeIndex type);

/**
 * Creates an instantiation of a generic type definition
 *
 * @param genericType The generic type definition to instantiate
 * @param typeArgs The types to assign to the generic parameters
 */
MERGE_EXPORT TypeIndex CreateGenericInst(TypeDefinitionIndex genericTypeDef,
                                         std::span<TypeIndex> typeArgs);

/**
 * Creates an assembly and adds it to the metadata.
 *
 * You must link an image to this assembly with `CreateImage`
 *
 * @param name The name if the assembly to create.
 * @return Index of the assembly created.
 */
MERGE_EXPORT AssemblyIndex CreateAssembly(std::string_view name);

/**
 * Finds an existing assembly in the metadata.
 *
 * @param name The name of the assembly.
 * @return The index of the assembly of it was found, otherwise -1
 */
MERGE_EXPORT AssemblyIndex FindAssemblyIndex(std::string_view name);

/**
 * Gets an existing assembly definition from the metadata at the specified
 * index.
 *
 * @param idx The index of the assembly definition.
 * @return A pointer to the assembly definition.
 */
MERGE_EXPORT Il2CppAssemblyDefinition *GetAssemblyDefinition(AssemblyIndex idx);

/**
 * Creates an image and links it to the assembly.
 *
 * @param assembly The assembly to link to.
 * @param name The name of the image to create.
 * @return Index of the image created.
 */
MERGE_EXPORT ImageIndex CreateImage(AssemblyIndex assembly,
                                    std::string_view name);

/**
 * Gets an existing image definition from the metadata at the specified index.
 *
 * @param idx The index of the image definition.
 * @return A pointer to the image definition.
 */
MERGE_EXPORT Il2CppImageDefinition *GetImageDefinition(ImageIndex idx);

/**
 * Creates type definitions in the image.
 *
 * @param image The image to create type defintions in.
 * @param types Descriptions of the types to create.
 * @return Index of first type definition created.
 */
MERGE_EXPORT TypeDefinitionIndex
CreateTypes(ImageIndex image, std::span<MergeTypeDefinition> types);

/**
 * Appends types to the last image you used CreateTypes with.
 *
 * @param types Descriptions of the types to create.
 * @return Index of first type definition appended to the image.
 */
MERGE_EXPORT TypeDefinitionIndex
AppendTypes(std::span<MergeTypeDefinition> types);

/**
 * Finds an existing type definition in the metadata.
 *
 * @param namespaze The namespace of the type.
 * @param name The name of the type.
 * @return The index of the type definition of it was found, otherwise -1
 */
MERGE_EXPORT TypeDefinitionIndex
FindTypeDefinitionIndex(std::string_view namespaze, std::string_view name);

/**
 * Gets an existing type definition from the metadata at the specified index.
 *
 * @param idx The index of the type definition.
 * @return A pointer to the type definition.
 */
MERGE_EXPORT Il2CppTypeDefinition *GetTypeDefinition(TypeDefinitionIndex idx);

/**
 * Creates methods in a type.
 *
 * @param image The image of the type.
 * @param type The type to create the methods in.
 * @param methods Descriptions of the methods to create.
 * @return Index of the first method created.
 */
MERGE_EXPORT MethodIndex
CreateMethods(ImageIndex image, TypeDefinitionIndex type,
              std::span<MergeMethodDefinition> methods);

/**
 * Finds an existing method definition in the metadata.
 *
 * @param type The type to look in.
 * @param name The name of the method.
 * @param paramCount The number of parameters the method has.
 * @return The index of the method definition of it was found, otherwise -1
 */
MERGE_EXPORT MethodIndex FindMethodDefinitionIndex(TypeDefinitionIndex typeIdx,
                                                   std::string_view name,
                                                   uint16_t paramCount);

/**
 * Gets an existing method definition from the metadata at the specified index.
 *
 * @param idx The index of the method definition.
 * @return A pointer to the method definition.
 */
MERGE_EXPORT Il2CppMethodDefinition GetMethodDefinition(MethodIndex idx);

/**
 * Creates fields in a type.
 *
 * @param type The type to create the fields in.
 * @param fields Descriptions of the fields to create.
 * @return Index of the first field created.
 */
MERGE_EXPORT FieldIndex CreateFields(ImageIndex image, TypeDefinitionIndex type,
                                     std::span<MergeFieldDefinition> fields);

/**
 * Creates properties in a type.
 *
 * @param type The type to create the properties in.
 * @param properties Descriptions of the properties to create.
 * @return Index of the first property created.
 */
MERGE_EXPORT PropertyIndex
CreateProperties(ImageIndex image, TypeDefinitionIndex type,
                 std::span<MergePropertyDefinition> properties);

/**
 * Sets the declaring type of a method.
 *
 * @param method The index of a method to set the declaring type of.
 * @param type The type to set the declaying type to.
 */
MERGE_EXPORT void SetMethodDeclaringType(MethodIndex method, TypeIndex type);

using OverridesMap = std::unordered_map<MethodIndex, MethodIndex>;

/**
 * Overrides virtual methods of the parent type and implementing interfaces.
 *
 * This will populate `type`'s vtable. Crashes if the overriding method is not a
 * member of `type`, the virtual method you are trying to override is not a
 * member of the parents or interfaces, or the method you are
 * trying to override does not have a slot in the vtable.
 *
 * This can be called multiple times for a type. Because of this, it does not
 * check if any slots in the vtable go unpopulated.
 *
 * @param type The type doing the overriding.
 * @param overrides Mapping of the methods in `type` to the methods you want to
 * override
 */
MERGE_EXPORT void SetMethodOverrides(TypeDefinitionIndex type,
                                     const OverridesMap &overrides);

/**
 * Gives a new virtual method, one that overrides nothing, its own vtable slot.
 * Types created after this can override it.
 *
 * This also applies to the methods of an interface. For other types, call it
 * before creating the next type.
 *
 * @param method The method to create a slot for.
 */
MERGE_EXPORT void CreateVirtualSlot(MethodIndex method);

/**
 * Make every added type whose parent has a finalizer run it too, unless the
 * type overrides `Finalize` itself.
 *
 * il2cpp does not look at the parent: each type is marked for finalization on
 * its own. Merge calls this when it builds the metadata; mods do not need to.
 */
MERGE_EXPORT void InheritFinalizers();

/**
 * Encodes the custom attributes of one target the way il2cpp stores them.
 *
 * Chooses the constructor that fits the arguments best, and crashes if there is
 * none, or if a named field or property does not exist.
 *
 * @param attributes All attributes of the target.
 * @return The data for a MergeCustomAttributeTarget.
 */
MERGE_EXPORT std::vector<uint8_t>
EncodeCustomAttributes(std::span<const MergeCustomAttribute> attributes);

/**
 * Set all the custom attributes in an image.
 *
 * This should only be called once per image.
 *
 * @param image The image containing the targets.
 * @param targets Each target to set the custom attributes of.
 */
MERGE_EXPORT void
SetCustomAttributes(ImageIndex image,
                    std::span<MergeCustomAttributeTarget> targets);

/**
 * Offsets the size of a type definition. This can be useful for custom c++
 * fields or anything extra that il2cpp cannot calculate itself.
 *
 * It can also subtract the size, but that sounds like it can go horribly
 * wrong, so I wouldn't recommend it.
 *
 * @param type The type defintion to modify.
 * @param sizeOffset The amount of bytes to offset the size by.
 */
MERGE_EXPORT void OffsetSize(TypeDefinitionIndex type, int32_t sizeOffset);

} // end namespace Merge::API
