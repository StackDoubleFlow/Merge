#include "MetadataBuilder.h"
#include "beatsaber-hook/utils.hpp"
#include "Logger.h"

template<typename T>
static T MetadataOffset(const void* metadata, size_t sectionOffset, size_t itemIndex) {
    return reinterpret_cast<T>(reinterpret_cast<const uint8_t*>(metadata) + sectionOffset) + itemIndex;
}

// v39 headers describe sections as {offset, size, count} structs instead of
// the old offset/size field pairs, and count is a record count, so no
// sizeof division is needed anymore.
#define APPEND_BASE(vec, section) \
    for (int32_t i = 0; i < header->section.count; i++) { \
        vec.push_back( \
            *MetadataOffset<const decltype(vec)::value_type*>(baseMetadata, header->section.offset, i)); \
    }

void MetadataBuilder::Initialize(const void *baseMetadata) {
    auto *header = static_cast<const Il2CppGlobalMetadataHeader *>(baseMetadata);
    CRASH_UNLESS(header->sanity == 0xFAB11BAF);
    CRASH_UNLESS(header->version == 39);

    APPEND_BASE(stringLiteral, stringLiterals)
    APPEND_BASE(stringLiteralData, stringLiteralData)
    APPEND_BASE(string, strings)
    APPEND_BASE(events, events)
    APPEND_BASE(properties, properties)
    APPEND_BASE(methods, methods)
    APPEND_BASE(parameterDefaultValues, parameterDefaultValues)
    APPEND_BASE(fieldDefaultValues, fieldDefaultValues)
    APPEND_BASE(fieldAndParameterDefaultValueData, fieldAndParameterDefaultValueData)
    APPEND_BASE(fieldMarshaledSizes, fieldMarshaledSizes)
    APPEND_BASE(parameters, parameters)
    APPEND_BASE(fields, fields)
    APPEND_BASE(genericParameters, genericParameters)
    APPEND_BASE(genericParameterConstraints, genericParameterConstraints)
    APPEND_BASE(genericContainers, genericContainers)
    APPEND_BASE(nestedTypes, nestedTypes)
    APPEND_BASE(interfaces, interfaces)
    APPEND_BASE(vtableMethods, vtableMethods)
    APPEND_BASE(interfaceOffsets, interfaceOffsets)
    APPEND_BASE(typeDefinitions, typeDefinitions)
    APPEND_BASE(images, images)
    APPEND_BASE(assemblies, assemblies)
    APPEND_BASE(fieldRefs, fieldRefs)
    APPEND_BASE(referencedAssemblies, referencedAssemblies)
    APPEND_BASE(attributeData, attributeData)
    APPEND_BASE(attributeDataRange, attributeDataRanges);
    APPEND_BASE(unresolvedIndirectCallParameterTypes, unresolvedIndirectCallParameterTypes)
    APPEND_BASE(unresolvedIndirectCallParameterRanges, unresolvedIndirectCallParameterRanges)
    APPEND_BASE(windowsRuntimeTypeNames, windowsRuntimeTypeNames);
    APPEND_BASE(windowsRuntimeStrings, windowsRuntimeStrings);
    APPEND_BASE(exportedTypeDefinitions, exportedTypeDefinitions)

    for (size_t i = 0; i < typeDefinitions.size(); i++) {
        Il2CppTypeDefinition &type = typeDefinitions[i];
        const char *name = MetadataOffset<const char *>(baseMetadata, header->strings.offset, type.nameIndex);
        const char *namespaze = MetadataOffset<const char *>(baseMetadata, header->strings.offset, type.namespaceIndex);
        typeNameMap[std::make_pair(namespaze, name)] = i;
    }
}

void MetadataBuilder::AppendMetadata(const void *metadata, std::string_view assemblyName, int typeOffset) {
    auto logger = Paper::ConstLoggerContext("Merge (MetadataBuilder::AppendMetadata)");
    logger.debug("Appending metadata to builder from {} with assembly {}", metadata, assemblyName.data());
    auto *header = static_cast<const Il2CppGlobalMetadataHeader *>(metadata);
    CRASH_UNLESS(header->sanity == 0xFAB11BAF);
    CRASH_UNLESS(header->version == 24);

    // TODO: maybe use these? idk if it's necessary 
    std::unordered_map<TypeIndex, TypeIndex> typeDefinitionRedirects;

    for (size_t i = 0; i < header->assemblies.size / sizeof(Il2CppAssemblyDefinition); i++) {
        Il2CppAssemblyDefinition assembly = *MetadataOffset<const Il2CppAssemblyDefinition *>(metadata, header->assemblies.offset, i);
        const char *aname = MetadataOffset<const char *>(metadata, header->strings.offset, assembly.aname.nameIndex);
        if (assemblyName != aname) continue;
        logger.debug("Merging metadata from assembly {}", aname);

        const char *publicKey = MetadataOffset<const char *>(metadata, header->strings.offset, assembly.aname.publicKeyIndex);
        const char *culture = MetadataOffset<const char *>(metadata, header->strings.offset, assembly.aname.cultureIndex);
        assembly.aname.nameIndex = AppendString(aname);
        assembly.aname.publicKeyIndex = AppendString(publicKey);
        assembly.aname.cultureIndex = AppendString(culture);
        ImageIndex imageIndex = assembly.imageIndex;
        assembly.imageIndex = images.size();
        AssemblyIndex assemblyIndex = assemblies.size();
        assemblies.push_back(assembly);

        Il2CppImageDefinition image = *MetadataOffset<const Il2CppImageDefinition *>(metadata, header->images.offset, imageIndex);
        const char *imageName = MetadataOffset<const char *>(metadata, header->strings.offset, image.nameIndex);
        logger.debug("Adding image {}", imageName);
        image.nameIndex = AppendString(imageName);
        image.assemblyIndex = assemblyIndex;
        TypeDefinitionIndex typeStart = typeDefinitions.size();

        for (size_t i = 0; i < image.typeCount; i++) {
            Il2CppTypeDefinition type = *MetadataOffset<const Il2CppTypeDefinition *>(metadata, header->typeDefinitions.offset, i + image.typeStart);
            const char *name = MetadataOffset<const char *>(metadata, header->strings.offset, type.nameIndex);
            const char *namespaze = MetadataOffset<const char *>(metadata, header->strings.offset, type.namespaceIndex);
            typeNameMap[std::make_pair(namespaze, name)] = typeDefinitions.size();
            logger.debug("Adding type {}.{}, interfaces count: {}, vtable size: {}", namespaze, name, type.interfaces_count, type.vtable_count);
            type.nameIndex = AppendString(name);
            type.namespaceIndex = AppendString(namespaze);

            MethodIndex methodStart = methods.size();
            for (size_t i = 0; i < type.method_count; i++) {
                Il2CppMethodDefinition method = *MetadataOffset<const Il2CppMethodDefinition *>(metadata, header->methods.offset, i + type.methodStart);
                const char *name = MetadataOffset<const char *>(metadata, header->strings.offset, method.nameIndex);
                logger.debug("Adding method {}, RID: {}, slot: {}", name, method.token & 0x00FFFFFF, method.slot);
                method.nameIndex = AppendString(name);
                method.declaringType += typeOffset;
                method.returnType += typeOffset;
                ParameterIndex parameterStart = parameters.size();
                for (size_t i = 0; i < method.parameterCount; i++) {
                    Il2CppParameterDefinition param = *MetadataOffset<const Il2CppParameterDefinition *>(metadata, header->parameters.offset, i + method.parameterStart);
                    const char *name = MetadataOffset<const char *>(metadata, header->strings.offset, param.nameIndex);
                    param.nameIndex = AppendString(name);
                    param.typeIndex += typeOffset;
                    parameters.push_back(param);
                }
                method.parameterStart = parameterStart;
                methods.push_back(method);
            }
            type.methodStart = methodStart;

            typeDefinitions.push_back(type);
        }
        image.typeStart = typeStart;

        images.push_back(image);
        return;
    }
}

TypeDefinitionIndex MetadataBuilder::RedirectTypeDefinition(std::unordered_map<TypeDefinitionIndex, TypeDefinitionIndex> &typeRedirects,
                                                            TypeDefinitionIndex modType, ImageIndex imageIndex, const void *metadata) {
    auto *header = static_cast<const Il2CppGlobalMetadataHeader *>(metadata);

    const Il2CppImageDefinition *image = MetadataOffset<const Il2CppImageDefinition *>(metadata, header->images.offset, imageIndex);
    if (modType >= image->typeStart && modType < image->typeStart + image->typeCount) {
        // TODO: return the new type index
        return modType;
    }
    
    auto itr = typeRedirects.find(modType);
    if (itr != typeRedirects.end()) {
        return itr->second;
    }

    // Look for the mod image the type is in
    for (ImageIndex imageIndex = 0; imageIndex < header->images.size / sizeof(Il2CppImageDefinition); imageIndex++) {
        const Il2CppImageDefinition *modImage = MetadataOffset<const Il2CppImageDefinition *>(metadata, header->images.offset, imageIndex);
        const char *modImageName = MetadataOffset<const char *>(metadata, header->strings.offset, modImage->nameIndex);
        MLogger.info("Looking for {} in range {}..{}", modType, modImage->typeStart, modImage->typeStart + modImage->typeCount);
        if (modType >= modImage->typeStart && modType < modImage->typeStart + modImage->typeCount) {
            // Find our equivalent image
            for (Il2CppImageDefinition &image : images) {
                const char *imageName = &string[image.nameIndex];
                if (strcmp(modImageName, imageName) == 0) {
                    // This will only work if the offset in the base image is the same as the mod image
                    int typeOffset = modType - modImage->typeStart;
                    TypeIndex baseType = image.typeStart + modType;
                    typeRedirects[modType] = baseType;
                    return baseType;
                }
            }
            MLogger.error("Could not find equavalent image for {}", modImageName);
            SAFE_ABORT();
        }
    }
    MLogger.error("Could not mod image containing mod type {}", modType);
    SAFE_ABORT();
}

StringIndex MetadataBuilder::AppendString(const char *str) {
    StringIndex idx = string.size();
    size_t len = strlen(str) + 1;
    for (size_t i = 0; i < len; i++) {
        string.push_back(str[i]);
    }
    return idx;
}

#define BUILD_METADATA(vec, section) \
    newHeader->section.offset = i; \
    newHeader->section.size = static_cast<int32_t>(vec.size() * sizeof(decltype(vec)::value_type)); \
    newHeader->section.count = static_cast<int32_t>(vec.size()); \
    for (auto &item : vec) { \
        *(reinterpret_cast<decltype(vec)::value_type *>(reinterpret_cast<uint8_t *>(metadata) + i)) = item; \
        i += sizeof(decltype(vec)::value_type); \
    }

void *MetadataBuilder::Finish() {
    // TODO: Calculate metadata size
    // but for right now I'll just do 20mb
    void *metadata = new char[20000000];
    Il2CppGlobalMetadataHeader *newHeader = static_cast<Il2CppGlobalMetadataHeader *>(metadata);
    newHeader->sanity = 0xFAB11BAF;
    newHeader->version = 39;

    int32_t i = sizeof(Il2CppGlobalMetadataHeader);
    BUILD_METADATA(stringLiteral, stringLiterals)
    BUILD_METADATA(stringLiteralData, stringLiteralData)
    BUILD_METADATA(string, strings)
    BUILD_METADATA(events, events)
    BUILD_METADATA(properties, properties)
    BUILD_METADATA(methods, methods)
    BUILD_METADATA(parameterDefaultValues, parameterDefaultValues)
    BUILD_METADATA(fieldDefaultValues, fieldDefaultValues)
    BUILD_METADATA(fieldAndParameterDefaultValueData, fieldAndParameterDefaultValueData)
    BUILD_METADATA(fieldMarshaledSizes, fieldMarshaledSizes)
    BUILD_METADATA(parameters, parameters)
    BUILD_METADATA(fields, fields)
    BUILD_METADATA(genericParameters, genericParameters)
    BUILD_METADATA(genericParameterConstraints, genericParameterConstraints)
    BUILD_METADATA(genericContainers, genericContainers)
    BUILD_METADATA(nestedTypes, nestedTypes)
    BUILD_METADATA(interfaces, interfaces)
    BUILD_METADATA(vtableMethods, vtableMethods)
    BUILD_METADATA(interfaceOffsets, interfaceOffsets)
    BUILD_METADATA(typeDefinitions, typeDefinitions)
    BUILD_METADATA(images, images)
    BUILD_METADATA(assemblies, assemblies)
    BUILD_METADATA(fieldRefs, fieldRefs)
    BUILD_METADATA(referencedAssemblies, referencedAssemblies)
    BUILD_METADATA(attributeData, attributeData)
    BUILD_METADATA(attributeDataRange, attributeDataRanges)
    BUILD_METADATA(unresolvedIndirectCallParameterTypes, unresolvedIndirectCallParameterTypes)
    BUILD_METADATA(unresolvedIndirectCallParameterRanges, unresolvedIndirectCallParameterRanges)
    BUILD_METADATA(windowsRuntimeTypeNames, windowsRuntimeTypeNames)
    BUILD_METADATA(windowsRuntimeStrings, windowsRuntimeStrings)
    BUILD_METADATA(exportedTypeDefinitions, exportedTypeDefinitions)
    
    MLogger.debug("Built new metadata at {} with size {}", metadata, i);

    return metadata;
}

std::optional<TypeDefinitionIndex> MetadataBuilder::FindTypeDefinition(const char *namespaze, const char *name) {
    auto itr = typeNameMap.find(std::make_pair(namespaze, name));
    if (itr != typeNameMap.end()) {
        return itr->second;
    }
    // for (auto &[pair, idx] : typeNameMap) {
    //     auto &[namespaze, name] = pair;
    //     MLogger.info("{}.{}", namespaze.c_str(), name.c_str());
    // }
    return std::nullopt;
}