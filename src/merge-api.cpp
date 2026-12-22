#include "merge-api.h"
#include "Invoker.h"
#include "Logger.h"
#include "ModLoader.h"
#include "TypeUtils.h"
#include "beatsaber-hook/utils.hpp"
#include "il2cpp-tabledefs.h"

#include <algorithm>

namespace Merge::API {

void Initialize() { ModLoader::Initialize(); }

namespace {

TypeIndex AddType(const Il2CppType &type) {
    TypeIndex typeIdx = ModLoader::GetTypesCount();
    ModLoader::addedTypes.push_back(new Il2CppType(type));
    return typeIdx;
}

/// Attributes of fields and parameters are part of their type.
TypeIndex WithAttributes(TypeIndex typeIdx, uint16_t attrs) {
    Il2CppType type = *ModLoader::GetType(typeIdx);
    if (type.attrs == attrs) {
        return typeIdx;
    }
    type.attrs = attrs;
    return AddType(type);
}

/// Find an element among those of the game and those that were added, or add
/// it.
template <typename T, typename Same>
T *FindOrAdd(T *const *base, int32_t baseCount,
             std::vector<std::remove_const_t<T> *> &added, const T &wanted,
             Same same) {
    auto matches = [&](const T *element) { return same(*element, wanted); };
    auto *found = std::find_if(base, base + baseCount, matches);
    if (found != base + baseCount) {
        return *found;
    }
    auto it = std::find_if(added.begin(), added.end(), matches);
    return it != added.end()
               ? *it
               : added.emplace_back(new std::remove_const_t<T>(wanted));
}

} // namespace

TypeIndex CreateSZArrayType(TypeIndex elementType) {
    Il2CppType type{};
    type.data.type = ModLoader::GetType(elementType);
    type.type = IL2CPP_TYPE_SZARRAY;
    return AddType(type);
}

TypeIndex CreatePointerType(TypeIndex pointee) {
    Il2CppType type{};
    type.data.type = ModLoader::GetType(pointee);
    type.type = IL2CPP_TYPE_PTR;
    return AddType(type);
}

TypeIndex CreateByRefType(TypeIndex target) {
    Il2CppType type = *ModLoader::GetType(target);
    type.attrs = 0;
    type.byref = true;
    // As in the types Unity writes: a reference to a value is not a value
    type.valuetype = false;
    return AddType(type);
}

TypeIndex CreateGenericInst(TypeDefinitionIndex genericTypeDefIdx,
                            std::span<TypeIndex> typeArgs) {
    Il2CppTypeDefinition *genericTypeDef = GetTypeDefinition(genericTypeDefIdx);
    const Il2CppType *genericType =
        ModLoader::GetType(genericTypeDef->byvalTypeIndex);

    // Check to see if the type def is actually generic
    CRASH_UNLESS(genericTypeDef->genericContainerIndex != -1);
    Il2CppGenericContainer *genericContainer =
        &ModLoader::metadataBuilder
             .genericContainers[genericTypeDef->genericContainerIndex];
    // Check to see if the number of generic args is correct
    CRASH_UNLESS(genericContainer->type_argc == typeArgs.size());

    auto *args = new const Il2CppType *[typeArgs.size()];
    std::ranges::transform(typeArgs, args, ModLoader::GetType);

    // il2cpp makes one class for each Il2CppGenericClass: a second one for
    // `List<int>` would be a different type than the game's
    auto &base = *ModLoader::g_MetadataRegistration;
    const auto *inst = FindOrAdd<const Il2CppGenericInst>(
        base.genericInsts, base.genericInstsCount, ModLoader::addedGenericInsts,
        {static_cast<uint32_t>(typeArgs.size()), args}, SameInst);
    Il2CppGenericClass wanted{};
    wanted.type = genericType;
    wanted.context.class_inst = inst;
    auto *genericClass = FindOrAdd<Il2CppGenericClass>(
        base.genericClasses, base.genericClassesCount,
        ModLoader::addedGenericClasses, wanted,
        [](const Il2CppGenericClass &a, const Il2CppGenericClass &b) {
            return a.type && a.context.class_inst && !a.context.method_inst &&
                   SameType(a.type, b.type) &&
                   SameInst(*a.context.class_inst, *b.context.class_inst);
        });

    Il2CppType type{};
    type.data.generic_class = genericClass;
    type.type = IL2CPP_TYPE_GENERICINST;
    type.valuetype = genericType->type == IL2CPP_TYPE_VALUETYPE;
    return AddType(type);
}

AssemblyIndex CreateAssembly(std::string_view name) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    Il2CppAssemblyDefinition assembly{};
    StringIndex nameIndex = builder.AppendString(name.data());
    assembly.aname.nameIndex = nameIndex;
    assembly.aname.cultureIndex = nameIndex;
    assembly.aname.publicKeyIndex = nameIndex;
    assembly.imageIndex = -1;
    assembly.referencedAssemblyStart = -1;
    assembly.referencedAssemblyCount = 0;
    // Is the assembly rid ever not 0?
    assembly.token = 0x20000000;

    AssemblyIndex idx = builder.assemblies.size();
    builder.assemblies.push_back(assembly);
    return idx;
}

AssemblyIndex FindAssemblyIndex(std::string_view name) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    for (AssemblyIndex i = 0; i < builder.assemblies.size(); i++) {
        Il2CppAssemblyDefinition &assembly = builder.assemblies[i];
        std::string_view assemblyName =
            &builder.string[assembly.aname.nameIndex];
        if (name == assemblyName) {
            return i;
        }
    }
    return -1;
}

Il2CppAssemblyDefinition *GetAssemblyDefinition(AssemblyIndex idx) {
    return &ModLoader::metadataBuilder.assemblies[idx];
}

ImageIndex CreateImage(AssemblyIndex assemblyIdx, std::string_view name) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    char *cname = new char[name.size() + 1];
    strcpy(cname, name.data());

    Il2CppImageDefinition image{};
    image.nameIndex = builder.AppendString(cname);
    image.assemblyIndex = assemblyIdx;
    image.typeStart = -1;
    image.typeCount = 0;
    image.exportedTypeStart = -1;
    image.exportedTypeCount = 0;
    image.entryPointIndex = -1;
    // Is this the correct image token?
    image.token = 0;
    image.customAttributeStart = -1;
    image.customAttributeCount = 0;

    ImageIndex idx = builder.images.size();
    builder.images.push_back(image);

    builder.assemblies[assemblyIdx].imageIndex = idx;

    ModLoader::addedCodeGenModules.emplace(idx, cname);

    return idx;
}

Il2CppImageDefinition *GetImageDefinition(ImageIndex idx) {
    return &ModLoader::metadataBuilder.images[idx];
}

namespace {

/// Bit of `Il2CppTypeDefinition::bitfield` that makes il2cpp finalize the
/// instances of a type.
constexpr uint32_t kHasFinalizer = 1 << 2;

/// A method as a vtable entry: the usage in the top 3 bits, then the index
/// shifted by one (il2cpp's `GetDecodedMethodIndex`), with the low bit set
/// as in the metadata Unity writes.
EncodedMethodIndex EncodeMethodDef(MethodIndex method) {
    return (static_cast<EncodedMethodIndex>(kIl2CppMetadataUsageMethodDef)
            << 29) |
           (static_cast<EncodedMethodIndex>(method) << 1) | 1;
}

/// Record that `added` members starting at `first` belong to a type. They have
/// to follow the ones it already has.
template <typename Index>
void ExtendRange(Index &start, uint16_t &count, Index first, size_t added) {
    if (added == 0) {
        return;
    }
    if (count == 0) {
        start = first;
    }
    CRASH_UNLESS(start + count == first);
    count += added;
}

Il2CppTypeDefinition CreateType(ImageIndex image,
                                const MergeTypeDefinition &type) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    TypeDefinitionIndex idx = builder.typeDefinitions.size();

    Il2CppTypeDefinition typeDef{};
    typeDef.nameIndex = builder.AppendString(type.name.data());
    typeDef.namespaceIndex = builder.AppendString(type.namespaze.data());
    Il2CppType byvalType{};
    byvalType.data.__klassIndex = idx;
    byvalType.type = type.typeEnum;
    byvalType.valuetype = type.valueType;
    typeDef.byvalTypeIndex = AddType(byvalType);
    typeDef.declaringTypeIndex = -1;
    typeDef.parentIndex = type.parent;
    // TODO: Generics
    typeDef.genericContainerIndex = -1;
    typeDef.flags = type.attrs;
    typeDef.fieldStart = -1;
    typeDef.methodStart = -1;
    typeDef.eventStart = -1;
    typeDef.propertyStart = -1;
    typeDef.nestedTypesStart = -1;
    typeDef.method_count = 0;
    typeDef.property_count = 0;
    typeDef.field_count = 0;
    typeDef.event_count = 0;
    typeDef.nested_type_count = 0;
    typeDef.bitfield = 0;
    typeDef.bitfield |= type.valueType & 1;
    if (type.typeEnum == IL2CPP_TYPE_ENUM)
        typeDef.bitfield |= 2;
    typeDef.token = ModLoader::tokenGenerators[image].GetNextTypeDefToken();

    // Interfaces have no parent. A copy: the vectors below may be reallocated
    const Il2CppTypeDefinition parentDef =
        type.parent == -1
            ? Il2CppTypeDefinition{}
            : builder.typeDefinitions[ModLoader::GetTypeDefinitionIndex(type.parent)];

    typeDef.interfacesStart = builder.interfaces.size();
    // Copy interfaces of parent
    MLogger.debug("Parent interfaces count: {}", parentDef.interfaces_count);
    builder.interfaces.insert(
        builder.interfaces.end(),
        builder.interfaces.begin() + parentDef.interfacesStart,
        builder.interfaces.begin() + parentDef.interfacesStart +
            parentDef.interfaces_count);
    // Add new interfaces
    builder.interfaces.insert(builder.interfaces.end(), type.interfaces.begin(),
                              type.interfaces.end());
    typeDef.interfaces_count =
        builder.interfaces.size() - typeDef.interfacesStart;

    typeDef.interfaceOffsetsStart = builder.interfaceOffsets.size();
    // Copy interface offsets of parent
    builder.interfaceOffsets.insert(
        builder.interfaceOffsets.end(),
        builder.interfaceOffsets.begin() + parentDef.interfaceOffsetsStart,
        builder.interfaceOffsets.begin() + parentDef.interfaceOffsetsStart +
            parentDef.interface_offsets_count);

    typeDef.vtableStart = builder.vtableMethods.size();
    // Copy vtable of parent
    builder.vtableMethods.insert(
        builder.vtableMethods.end(),
        builder.vtableMethods.begin() + parentDef.vtableStart,
        builder.vtableMethods.begin() + parentDef.vtableStart +
            parentDef.vtable_count);

    for (TypeIndex interfaceidx : type.interfaces) {
        // The parent may implement it already. il2cpp uses the first slots it
        // finds for an interface, so those are the ones to override.
        if (std::any_of(
                builder.interfaceOffsets.begin() +
                    typeDef.interfaceOffsetsStart,
                builder.interfaceOffsets.end(), [&](auto &implemented) {
                    return SameType(
                        ModLoader::GetType(implemented.interfaceTypeIndex),
                        ModLoader::GetType(interfaceidx));
                })) {
            continue;
        }
        uint16_t slot = builder.vtableMethods.size() - typeDef.vtableStart;
        Il2CppInterfaceOffsetPair offsetPair{interfaceidx, slot};
        builder.interfaceOffsets.push_back(offsetPair);

        const Il2CppTypeDefinition &interfaceDef =
            builder.typeDefinitions[ModLoader::GetTypeDefinitionIndex(interfaceidx)];
        for (uint16_t i = 0; i < interfaceDef.method_count; i++) {
            // vtable should be populated later with a call to
            // SetMethodOverrides. Until then, 0 stands for "no method": il2cpp
            // throws an EntryPointNotFoundException on a call.
            builder.vtableMethods.push_back(0);
        }
    }
    typeDef.interface_offsets_count =
        builder.interfaceOffsets.size() - typeDef.interfaceOffsetsStart;
    typeDef.vtable_count = builder.vtableMethods.size() - typeDef.vtableStart;

    return typeDef;
}

} // namespace

static ImageIndex lastCreateTypesImage = -1;

TypeDefinitionIndex CreateTypes(ImageIndex image,
                                std::span<MergeTypeDefinition> types) {
    lastCreateTypesImage = image;
    auto logger = Paper::ConstLoggerContext("Merge (Merge::API::CreateTypes)");
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    TypeDefinitionIndex startIdx = builder.typeDefinitions.size();
    for (auto &type : types) {
        Il2CppTypeDefinition typeDef = CreateType(image, type);
        logger.debug(
            "Creating type {}.{}, interfaces count: {}, vtable size: {}",
            type.namespaze.data(), type.name.data(), typeDef.interfaces_count,
            typeDef.vtable_count);
        builder.AddTypeDefinition(typeDef);
    }

    builder.images[image].typeStart = startIdx;
    builder.images[image].typeCount = types.size();

    return startIdx;
}

TypeDefinitionIndex AppendTypes(std::span<MergeTypeDefinition> types) {
    auto logger = Paper::ConstLoggerContext("Merge (Merge::API::AppendTypes)");
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    ImageIndex image = lastCreateTypesImage;
    if (image == -1) {
        logger.error("You must call CreateTypes before using AppendTypes");
        SAFE_ABORT();
    }

    TypeDefinitionIndex startIdx = builder.typeDefinitions.size();
    for (auto &type : types) {
        Il2CppTypeDefinition typeDef = CreateType(image, type);
        logger.debug(
            "Appending type {}.{}, interfaces count: {}, vtable size: {}",
            type.namespaze.data(), type.name.data(), typeDef.interfaces_count,
            typeDef.vtable_count);
        builder.AddTypeDefinition(typeDef);
    }
    builder.images[image].typeCount += types.size();

    return startIdx;
}

TypeDefinitionIndex FindTypeDefinitionIndex(std::string_view namespaze,
                                            std::string_view name) {
    auto td = ModLoader::metadataBuilder.FindTypeDefinition(namespaze.data(),
                                                            name.data());
    if (td) {
        return *td;
    } else {
        return -1;
    }
}

Il2CppTypeDefinition *GetTypeDefinition(TypeDefinitionIndex idx) {
    return &ModLoader::metadataBuilder.typeDefinitions[idx];
}

MethodIndex CreateMethods(ImageIndex image, TypeDefinitionIndex type,
                          std::span<MergeMethodDefinition> methods) {
    auto logger =
        Paper::ConstLoggerContext("Merge (Merge::API::CreateMethods)");
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    CodeGenModuleBuilder &moduleBuilder =
        ModLoader::addedCodeGenModules.at(image);

    MethodIndex startIdx = builder.methods.size();
    for (auto &method : methods) {
        Il2CppMethodDefinition methodDef{};
        methodDef.nameIndex = builder.AppendString(method.name.data());
        methodDef.declaringType = type;
        methodDef.returnType = method.returnType;
        methodDef.parameterStart = builder.parameters.size();
        for (auto &param : method.parameters) {
            Il2CppParameterDefinition paramDef{};
            paramDef.nameIndex = builder.AppendString(param.name.data());
            paramDef.typeIndex = WithAttributes(param.type, param.attrs);
            paramDef.token =
                ModLoader::tokenGenerators[image].GetNextParamToken();
            builder.parameters.push_back(paramDef);
        }
        // TODO: generics
        methodDef.genericContainerIndex = -1;
        int32_t rid = moduleBuilder.GetNextMethodRID();
        methodDef.token =
            ModLoader::tokenGenerators[image].GetNextMethodToken();
        // Check if the token matches the rid in the moduleBuilder. If it
        // doesn't, things are out of sync and will definitely go wrong.
        CRASH_UNLESS((methodDef.token & 0x00FFFFFF) == rid);
        methodDef.flags = method.flags;
        methodDef.iflags = method.iflags;
        methodDef.slot = -1;
        methodDef.parameterCount = method.parameters.size();
        builder.methods.push_back(methodDef);
        // A method without a body has none: il2cpp throws if it is invoked
        int32_t invokerIdx = -1;
        Il2CppMethodPointer unboxingThunk = nullptr;
        if (method.methodPointer) {
            invokerIdx = ModLoader::GetInvokersCount();
            ModLoader::addedInvokers.push_back(
                method.invoker ? method.invoker : Merge::InvokeAny);
            if ((method.flags & METHOD_ATTRIBUTE_VIRTUAL) &&
                (builder.typeDefinitions[type].bitfield & 1)) {
                unboxingThunk = Merge::MakeUnboxingThunk(method.methodPointer);
            }
        }
        logger.debug("Adding method {}, RID: {}", method.name.data(), rid);
        moduleBuilder.AppendMethod(method.methodPointer, invokerIdx,
                                   unboxingThunk);

        Il2CppTypeDefinition &typeDef = builder.typeDefinitions[type];
        if (method.name == "Finalize") {
            typeDef.bitfield |= kHasFinalizer;
        } else if (method.name == ".cctor") {
            typeDef.bitfield |= (1 << 3);
        }
    }
    Il2CppTypeDefinition &typeDef = builder.typeDefinitions[type];
    ExtendRange(typeDef.methodStart, typeDef.method_count, startIdx,
                methods.size());

    return startIdx;
}

MethodIndex FindMethodDefinitionIndex(TypeDefinitionIndex typeIdx,
                                      std::string_view name,
                                      uint16_t paramCount) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    Il2CppTypeDefinition &type = builder.typeDefinitions[typeIdx];
    for (size_t i = 0; i < type.method_count; i++) {
        Il2CppMethodDefinition &method = builder.methods[type.methodStart + i];
        if (name == &builder.string[method.nameIndex] &&
            method.parameterCount == paramCount) {
            return type.methodStart + i;
        }
    }

    return -1;
}

Il2CppMethodDefinition GetMethodDefinition(MethodIndex idx) {
    return ModLoader::metadataBuilder.methods[idx];
}

FieldIndex CreateFields(ImageIndex image, TypeDefinitionIndex type,
                        std::span<MergeFieldDefinition> fields) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    FieldIndex startIdx = builder.fields.size();
    for (auto &field : fields) {
        Il2CppFieldDefinition fieldDef;
        fieldDef.nameIndex = builder.AppendString(field.name.data());
        fieldDef.typeIndex = WithAttributes(field.type, field.attrs);
        fieldDef.token = ModLoader::tokenGenerators[image].GetNextFieldToken();
        builder.fields.push_back(fieldDef);
    }
    Il2CppTypeDefinition &typeDef = builder.typeDefinitions[type];
    ExtendRange(typeDef.fieldStart, typeDef.field_count, startIdx,
                fields.size());

    return startIdx;
}

PropertyIndex CreateProperties(ImageIndex image, TypeDefinitionIndex type,
                               std::span<MergePropertyDefinition> properties) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    // il2cpp wants the position of the accessor among the type's methods
    auto accessor = [&](MethodIndex method) -> MethodIndex {
        const Il2CppTypeDefinition &typeDef = builder.typeDefinitions[type];
        if (method == -1) {
            return -1;
        }
        MethodIndex position = method - typeDef.methodStart;
        CRASH_UNLESS(position >= 0 && position < typeDef.method_count);
        return position;
    };

    PropertyIndex startIdx = builder.properties.size();
    for (auto &prop : properties) {
        Il2CppPropertyDefinition propDef{};
        propDef.nameIndex = builder.AppendString(prop.name.data());
        propDef.get = accessor(prop.get);
        propDef.set = accessor(prop.set);
        propDef.attrs = prop.attrs;
        propDef.token = ModLoader::tokenGenerators[image].GetNextPropToken();
        builder.properties.push_back(propDef);
    }
    Il2CppTypeDefinition &typeDef = builder.typeDefinitions[type];
    ExtendRange(typeDef.propertyStart, typeDef.property_count, startIdx,
                properties.size());

    return startIdx;
}

void SetMethodDeclaringType(MethodIndex method, TypeIndex type) {
    ModLoader::metadataBuilder.methods[method].declaringType = type;
}

namespace {

/// Check if parent is a parent of type
bool RecursiveCheckParents(TypeDefinitionIndex typeIdx,
                           TypeDefinitionIndex parentIdx) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    if (typeIdx == -1) {
        return false;
    }
    if (typeIdx == parentIdx) {
        return true;
    } else {
        Il2CppTypeDefinition &type = builder.typeDefinitions[typeIdx];
        // `parentIndex` is a type index, not a type definition index
        if (type.parentIndex == -1) {
            return false;
        }
        return RecursiveCheckParents(ModLoader::GetTypeDefinitionIndex(type.parentIndex),
                                     parentIdx);
    }
}

} // namespace

void SetMethodOverrides(TypeDefinitionIndex typeIdx,
                        const OverridesMap &overrides) {
    auto logger =
        Paper::ConstLoggerContext("Merge (Merge::API::SetMethodOverrides)");
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    Il2CppTypeDefinition &type = builder.typeDefinitions[typeIdx];
    for (auto &[oMethodIdx, vMethodIdx] : overrides) {
        auto &oMethod = builder.methods[oMethodIdx];
        if (oMethod.declaringType != typeIdx) {
            logger.error("Overriding method {} does not belong to type {}",
                         oMethodIdx, typeIdx);
            SAFE_ABORT();
        }
        auto &vMethod = builder.methods[vMethodIdx];
        if (static_cast<int16_t>(vMethod.slot) == -1) {
            logger.error("Tried to override non-virtual method {}", vMethodIdx);
            SAFE_ABORT();
        }
        // Check if vMethod exists in vtable interfaces offsets
        int interfaceOffset = -1;
        for (uint16_t i = 0; i < type.interface_offsets_count; i++) {
            auto &offsetPair =
                builder.interfaceOffsets[type.interfaceOffsetsStart + i];
            TypeIndex iTypeIdx = offsetPair.interfaceTypeIndex;
            if (ModLoader::GetTypeDefinitionIndex(iTypeIdx) == vMethod.declaringType) {
                interfaceOffset = offsetPair.offset;
                break;
            }
        }
        uint16_t slot;
        if (interfaceOffset != -1) {
            slot = interfaceOffset + vMethod.slot;
        } else if (RecursiveCheckParents(typeIdx, vMethod.declaringType)) {
            // Method is in a parent type
            slot = vMethod.slot;
        } else {
            logger.error("Could not find vMethod {} in parents or interfaces",
                         vMethodIdx);
            SAFE_ABORT();
        }
        VTableIndex vtableIdx = type.vtableStart + slot;
        builder.vtableMethods[vtableIdx] = EncodeMethodDef(oMethodIdx);
        oMethod.slot = slot;
    }
}

void CreateVirtualSlot(MethodIndex methodIdx) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    Il2CppMethodDefinition &method = builder.methods[methodIdx];
    Il2CppTypeDefinition &type = builder.typeDefinitions[method.declaringType];
    if (type.flags & TYPE_ATTRIBUTE_INTERFACE) {
        // The slots of an interface are in the types that implement it
        method.slot = methodIdx - type.methodStart;
        return;
    }
    // Slots are contiguous, and a child starts with a copy of its parent's
    CRASH_UNLESS(type.vtableStart + type.vtable_count ==
                 builder.vtableMethods.size());
    method.slot = type.vtable_count++;
    builder.vtableMethods.push_back(EncodeMethodDef(methodIdx));
}

void InheritFinalizers() {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    TypeDefinitionIndex objectIdx = FindTypeDefinitionIndex("System", "Object");
    CRASH_UNLESS(objectIdx != -1);
    MethodIndex objectFinalize =
        FindMethodDefinitionIndex(objectIdx, "Finalize", 0);
    CRASH_UNLESS(objectFinalize != -1);
    uint16_t slot = builder.methods[objectFinalize].slot;

    // A parent is always created before its children, so one pass in creation
    // order reaches every generation.
    for (size_t i = ModLoader::baseTypeDefinitionsCount;
         i < builder.typeDefinitions.size(); i++) {
        Il2CppTypeDefinition &type = builder.typeDefinitions[i];
        if (type.parentIndex == -1) {
            continue;
        }
        const Il2CppTypeDefinition &parent =
            builder.typeDefinitions[ModLoader::GetTypeDefinitionIndex(type.parentIndex)];
        if (!(parent.bitfield & kHasFinalizer)) {
            continue;
        }
        type.bitfield |= kHasFinalizer;

        // The vtable was copied when the type was created, possibly before
        // the parent got its override.
        EncodedMethodIndex &entry =
            builder.vtableMethods[type.vtableStart + slot];
        bool overridden = false;
        for (uint16_t i = 0; i < type.method_count; i++) {
            overridden |= entry == EncodeMethodDef(type.methodStart + i);
        }
        if (!overridden) {
            entry = builder.vtableMethods[parent.vtableStart + slot];
        }
    }
}

namespace {

uint32_t TokenOf(const MergeCustomAttributeTarget &target) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;
    switch (target.targetType) {
    case AttributeTarget::Type:
        return builder.typeDefinitions[target.targetIdx].token;
    case AttributeTarget::Method:
        return builder.methods[target.targetIdx].token;
    case AttributeTarget::Property:
        return builder.properties[target.targetIdx].token;
    case AttributeTarget::Field:
        return builder.fields[target.targetIdx].token;
    case AttributeTarget::Parameter:
        return builder.parameters[target.targetIdx].token;
    case AttributeTarget::Assembly:
        return builder.assemblies[target.targetIdx].token;
    case AttributeTarget::Event:
        return builder.events[target.targetIdx].token;
    }
    SAFE_ABORT("Unknown custom attribute target");
}

} // namespace

void SetCustomAttributes(ImageIndex imageIdx,
                         std::span<MergeCustomAttributeTarget> targets) {
    MetadataBuilder &builder = ModLoader::metadataBuilder;

    // il2cpp searches the ranges by token, and a range ends where the next one
    // starts: the data has to be in the same order.
    std::vector<MergeCustomAttributeTarget> sorted(targets.begin(),
                                                   targets.end());
    std::sort(sorted.begin(), sorted.end(), [](auto &a, auto &b) {
        return TokenOf(a) < TokenOf(b);
    });

    Il2CppImageDefinition &image = builder.images[imageIdx];
    image.customAttributeStart = builder.attributeDataRange.size();
    image.customAttributeCount = sorted.size();

    auto startRange = [&](uint32_t token) {
        Il2CppCustomAttributeDataRange range{};
        range.token = token;
        range.startOffset = builder.attributeData.size();
        builder.attributeDataRange.push_back(range);
    };
    for (const MergeCustomAttributeTarget &target : sorted) {
        startRange(TokenOf(target));
        builder.attributeData.insert(builder.attributeData.end(),
                                     target.data.begin(), target.data.end());
    }
    // Ends the last one
    startRange(0);
}

void OffsetSize(TypeDefinitionIndex type, int32_t sizeOffset) {
    MLogger.debug("Adding size {} to type definition idx {}", sizeOffset, type);
    auto itr = ModLoader::sizeOffsets.find(type);
    if (itr != ModLoader::sizeOffsets.end()) {
        itr->second += sizeOffset;
    } else {
        ModLoader::sizeOffsets[type] = sizeOffset;
    }
}

} // end namespace Merge::API
