#include "Logger.h"
#include "vm/GlobalMetadataFileInternals.h"

void MDebugLog::LogMetadataHeader(const Il2CppGlobalMetadataHeader *header) {
    auto &logger = MLogger;
    logger.debug("sanity: {}", header->sanity);
    logger.debug("version: {}", header->version);
#define LOG_SECTION(name)                                                      \
    logger.debug(#name ": offset {}, size {}, count {}", header->name.offset,  \
                 header->name.size, header->name.count)
    LOG_SECTION(stringLiterals);
    LOG_SECTION(stringLiteralData);
    LOG_SECTION(strings);
    LOG_SECTION(events);
    LOG_SECTION(properties);
    LOG_SECTION(methods);
    LOG_SECTION(parameterDefaultValues);
    LOG_SECTION(fieldDefaultValues);
    LOG_SECTION(fieldAndParameterDefaultValueData);
    LOG_SECTION(fieldMarshaledSizes);
    LOG_SECTION(parameters);
    LOG_SECTION(fields);
    LOG_SECTION(genericParameters);
    LOG_SECTION(genericParameterConstraints);
    LOG_SECTION(genericContainers);
    LOG_SECTION(nestedTypes);
    LOG_SECTION(interfaces);
    LOG_SECTION(vtableMethods);
    LOG_SECTION(interfaceOffsets);
    LOG_SECTION(typeDefinitions);
    LOG_SECTION(images);
    LOG_SECTION(assemblies);
    LOG_SECTION(fieldRefs);
    LOG_SECTION(referencedAssemblies);
    LOG_SECTION(attributeData);
    LOG_SECTION(attributeDataRanges);
    LOG_SECTION(unresolvedIndirectCallParameterTypes);
    LOG_SECTION(unresolvedIndirectCallParameterRanges);
    LOG_SECTION(windowsRuntimeTypeNames);
    LOG_SECTION(windowsRuntimeStrings);
    LOG_SECTION(exportedTypeDefinitions);
#undef LOG_SECTION
}
