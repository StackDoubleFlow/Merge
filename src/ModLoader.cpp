#include "ModLoader.h"
#include "Logger.h"
#include "MetadataBuilder.h"
#include "ModReader.h"
#include "TypeLayout.h"
#include "merge-api.h"
#include <set>
#include "XRefHelper.h"
#include "JsonTypes.h"
#include "beatsaber-hook/api.hpp"
#define IL2CPP_FUNC_VISIBILITY public
#include "beatsaber-hook/hooking.hpp"

MAKE_HOOK(MetadataCache_Register, (nullptr), void,
          Il2CppCodeRegistration *codeRegistration,
          Il2CppMetadataRegistration *metadataRegistration,
          Il2CppCodeGenOptions *codeGenOptions) {
    MLogger.debug("MetadataCache_Register({}, {}, {})",
                  fmt::ptr(codeRegistration), fmt::ptr(metadataRegistration),
                  fmt::ptr(codeGenOptions));
    ModLoader::FixupCodeRegistration(codeRegistration, metadataRegistration,
                                     codeGenOptions);
    MetadataCache_Register(codeRegistration, metadataRegistration,
                           codeGenOptions);
}

MAKE_HOOK(MetadataLoader_LoadMetadataFile, (nullptr), void *,
          const char *fileName) {
    MLogger.debug("MetadataLoader_LoadMetadataFile(\"{}\")", fileName);
    return ModLoader::CreateNewMetadata();
}

bool ModLoader::initialized;

MetadataBuilder ModLoader::metadataBuilder;
std::vector<Il2CppType *> ModLoader::addedTypes;
std::vector<InvokerMethod> ModLoader::addedInvokers;
std::vector<Il2CppGenericClass *> ModLoader::addedGenericClasses;
std::vector<Il2CppGenericInst *> ModLoader::addedGenericInsts;
std::unordered_map<ImageIndex, CodeGenModuleBuilder>
    ModLoader::addedCodeGenModules;
std::unordered_map<ImageIndex, TokenGenerator> ModLoader::tokenGenerators;

const Il2CppMetadataRegistration *ModLoader::g_MetadataRegistration;
const Il2CppCodeRegistration *ModLoader::g_CodeRegistration;
const Il2CppCodeGenOptions *ModLoader::s_Il2CppCodeGenOptions;

std::unordered_map<TypeDefinitionIndex, int32_t> ModLoader::sizeOffsets;
size_t ModLoader::baseTypeDefinitionsCount;

void ModLoader::Initialize() {
    if (initialized)
        return;
    auto &logger = MLogger;
    logger.info("Initializing ModLoader");

    XRefHelper xref;

    xref.Init(reinterpret_cast<const void *>(i2c::functions::init));
    // Runtime::Init
    const uint32_t *Runtime_Init = xref.bl<2>();
    // MetadataCache::Initialize
    xref.bl<9, 1>();
    // MetadataLoader::LoadMetadataFile
    xref.bl<1>();
    INSTALL_HOOK(logger, MetadataLoader_LoadMetadataFile,
                        xref.hookable());

    xref.Init(Runtime_Init);
    // RegisterRuntimeInitializeAndCleanup::ExecuteInitializations
    xref.bl<8, 1>();
    // static std::set<void (*)()>* il2cpp::utils::_registrationCallbacks
    auto *registrationCallbacks = *xref.pcRelData<std::set<void (*)()> *>();
    // registrationCallbacks should have one item in it:
    // void s_Il2CppCodegenRegistration()
    void *s_Il2CppCodegenRegistration =
        reinterpret_cast<void *>(*registrationCallbacks->begin());

    xref.Init(s_Il2CppCodegenRegistration);
    // il2cpp_codegen_register
    xref.b();
    // MetadataCache::Register
    xref.b();
    INSTALL_HOOK(logger, MetadataCache_Register, xref.hookable());

    xref.Init(s_Il2CppCodegenRegistration);
    g_MetadataRegistration = *xref.pcRelData<Il2CppMetadataRegistration *, 1>();
    g_CodeRegistration = xref.pcRelData<Il2CppCodeRegistration, 2>();
    s_Il2CppCodeGenOptions = xref.pcRelData<Il2CppCodeGenOptions, 3>();

    void *baseMetadata = ModReader::ReadBaseMetadata();
    MLogger.debug("ModLoader::Initialize with baseMetadata at {}",
                  baseMetadata);
    metadataBuilder.Initialize(baseMetadata, g_MetadataRegistration->typesCount);
    baseTypeDefinitionsCount = metadataBuilder.typeDefinitions.size();

    Merge::Json::LoadAll();

    initialized = true;
}

void *ModLoader::CreateNewMetadata() {
    Merge::API::InheritFinalizers();
    return metadataBuilder.Finish(GetTypesCount());
}

int ModLoader::GetTypesCount() {
    return g_MetadataRegistration->typesCount + addedTypes.size();
}

int ModLoader::GetInvokersCount() {
    return g_CodeRegistration->invokerPointersCount + addedInvokers.size();
}

const Il2CppType *ModLoader::GetType(TypeIndex idx) {
    if (idx < g_MetadataRegistration->typesCount) {
        return g_MetadataRegistration->types[idx];
    } else if (idx - g_MetadataRegistration->typesCount < addedTypes.size()) {
        return addedTypes[idx - g_MetadataRegistration->typesCount];
    } else {
        return nullptr;
    }
}

TypeDefinitionIndex ModLoader::GetTypeDefinitionIndex(TypeIndex idx) {
    const Il2CppType *type = GetType(idx);
    if (type->type == IL2CPP_TYPE_GENERICINST) {
        type = type->data.generic_class->type;
    }
    return type->data.__klassIndex;
}

#define VECTORIFY(type, vecName, arr)                                          \
    std::vector<type> vecName(arr, arr + arr##Count);

void ModLoader::FixupCodeRegistration(
    Il2CppCodeRegistration *&codeRegistration,
    Il2CppMetadataRegistration *&metadataRegistration,
    Il2CppCodeGenOptions *&codeGenOptions) {
    // Change copies: the originals are the base that GetType and the counts
    // refer to, and may be in read-only memory.
    codeRegistration = new Il2CppCodeRegistration(*codeRegistration);
    metadataRegistration =
        new Il2CppMetadataRegistration(*metadataRegistration);

    // codeRegistration->codeGenModules
    VECTORIFY(const Il2CppCodeGenModule *, codeGenModules,
              codeRegistration->codeGenModules);
    for (auto &[image, builder] : addedCodeGenModules) {
        codeGenModules.push_back(builder.Finish());
    }

    // codeRegistration->invokerPointers
    VECTORIFY(InvokerMethod, invokerMethods, codeRegistration->invokerPointers);
    invokerMethods.insert(invokerMethods.end(), addedInvokers.begin(),
                          addedInvokers.end());

    // metadataRegistration->types
    VECTORIFY(const Il2CppType *, types, metadataRegistration->types);
    types.insert(types.end(), addedTypes.begin(), addedTypes.end());

    // metadataRegistration->genericClasses
    VECTORIFY(Il2CppGenericClass *, genericClasses,
              metadataRegistration->genericClasses);
    genericClasses.insert(genericClasses.end(), addedGenericClasses.begin(),
                          addedGenericClasses.end());

    // metadataRegistration->genericInsts
    VECTORIFY(const Il2CppGenericInst *, genericInsts,
              metadataRegistration->genericInsts);
    genericInsts.insert(genericInsts.end(), addedGenericInsts.begin(),
                        addedGenericInsts.end());

    MLogger.debug("Final modules:");
    for (const Il2CppCodeGenModule *module : codeGenModules) {
        MLogger.debug(" {}: {}", fmt::ptr(module), module->moduleName);
    }
    const Il2CppCodeGenModule **newCodegenModules =
        new const Il2CppCodeGenModule *[codeGenModules.size()];
    std::copy(codeGenModules.begin(), codeGenModules.end(), newCodegenModules);
    codeRegistration->codeGenModulesCount = codeGenModules.size();
    codeRegistration->codeGenModules = newCodegenModules;

    InvokerMethod *newInvokerMethods = new InvokerMethod[invokerMethods.size()];
    std::copy(invokerMethods.begin(), invokerMethods.end(), newInvokerMethods);
    codeRegistration->invokerPointers = newInvokerMethods;
    codeRegistration->invokerPointersCount = invokerMethods.size();

    const Il2CppType **newTypes = new const Il2CppType *[types.size()];
    std::copy(types.begin(), types.end(), newTypes);
    metadataRegistration->types = newTypes;
    metadataRegistration->typesCount = types.size();

    Il2CppGenericClass **newGenericClasses =
        new Il2CppGenericClass *[genericClasses.size()];
    std::copy(genericClasses.begin(), genericClasses.end(), newGenericClasses);
    metadataRegistration->genericClasses = newGenericClasses;
    metadataRegistration->genericClassesCount = genericClasses.size();

    const Il2CppGenericInst **newGenericInsts =
        new const Il2CppGenericInst *[genericInsts.size()];
    std::copy(genericInsts.begin(), genericInsts.end(), newGenericInsts);
    metadataRegistration->genericInsts = newGenericInsts;
    metadataRegistration->genericInstsCount = genericInsts.size();

    // il2cpp keeps the registration: never freed
    auto &layout =
        *new TypeLayoutTables(TypeLayoutTables::Build(*metadataRegistration));
    metadataRegistration->typeDefinitionsSizes = layout.sizes.data();
    metadataRegistration->typeDefinitionsSizesCount = layout.sizes.size();
    metadataRegistration->fieldOffsets = layout.fieldOffsets.data();
    metadataRegistration->fieldOffsetsCount = layout.fieldOffsets.size();
}
