#include "JsonTypes.h"
#include "Logger.h"
#include "ModLoader.h"
#include "ModReader.h"
#include "beatsaber-hook/utils.hpp"
#include "il2cpp-tabledefs.h"
#include "merge-api.h"

#include <rfl/json.hpp>

#include <algorithm>
#include <dlfcn.h>
#include <fstream>
#include <map>
#include <span>
#include <sstream>
#include <unordered_map>
#include <vector>

// The format is documented in shared/merge-types.schema.json. merge-rs
// (https://github.com/QuestPackageManager/merge-rs) generates manifests from
// Rust, but anything may write one.

namespace Merge::Json {

using namespace Merge::API;

namespace {

// The manifest, as reflect-cpp parses it. A key without a default is required.

template <typename T> using Default = rfl::DefaultVal<T>;

struct CustomAttributeDef {
    std::string type;
    Default<std::vector<rfl::Generic>> arguments;
    Default<std::map<std::string, rfl::Generic>> named;
};
using CustomAttributeDefs = Default<std::vector<CustomAttributeDef>>;

struct ParameterDef {
    Default<std::string> name = "PARAM";
    std::string type;
    Default<uint32_t> attributes;
    CustomAttributeDefs customAttributes;
};

struct FieldDef {
    std::string name;
    std::string type;
    Default<uint32_t> attributes = FIELD_ATTRIBUTE_PRIVATE;
    CustomAttributeDefs customAttributes;
};

struct MethodDef {
    std::string name;
    Default<std::string> returnType = "void";
    Default<std::vector<ParameterDef>> parameters;
    Default<uint32_t> flags;
    Default<uint32_t> iflags;
    std::optional<std::string> symbol;
    std::optional<std::string> overrides;
    CustomAttributeDefs customAttributes;
};

struct PropertyDef {
    std::string name;
    std::optional<std::string> get;
    std::optional<std::string> set;
    Default<uint32_t> attributes;
    CustomAttributeDefs customAttributes;
};

struct TypeDef {
    rfl::Rename<"namespace", Default<std::string>> namespaze;
    std::string name;
    std::optional<std::string> parent;
    Default<std::vector<std::string>> interfaces;
    Default<uint32_t> attributes;
    Default<std::string> typeEnum = "class";
    std::optional<bool> valueType;
    Default<int32_t> sizeOffset;
    std::optional<std::string> sizeOffsetSymbol;
    Default<std::vector<FieldDef>> fields;
    Default<std::vector<MethodDef>> methods;
    Default<std::vector<PropertyDef>> properties;
    CustomAttributeDefs customAttributes;
};

struct Manifest {
    Default<int> schemaVersion = 1;
    Default<std::string> assemblyName = "MergeTypes";
    std::optional<std::string> codeFile;
    std::vector<TypeDef> types;
};

/// The namespace and name of a type that is no array, pointer and so on.
std::pair<std::string, std::string> SplitTypeName(std::string_view ref) {
    static const std::unordered_map<std::string_view, const char *> primitives{
        {"void", "Void"},     {"object", "Object"},  {"string", "String"},
        {"bool", "Boolean"},  {"char", "Char"},      {"sbyte", "SByte"},
        {"byte", "Byte"},     {"int16", "Int16"},    {"uint16", "UInt16"},
        {"int32", "Int32"},   {"uint32", "UInt32"},  {"int64", "Int64"},
        {"uint64", "UInt64"}, {"float", "Single"},   {"double", "Double"},
        {"intptr", "IntPtr"}, {"uintptr", "UIntPtr"}};
    if (auto it = primitives.find(ref); it != primitives.end()) {
        return {"System", it->second};
    }
    auto dot = ref.rfind('.');
    if (dot == std::string_view::npos) {
        return {"", std::string(ref)};
    }
    return {std::string(ref.substr(0, dot)), std::string(ref.substr(dot + 1))};
}

bool EqualIgnoringCase(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, {}, [](unsigned char c) { return tolower(c); },
                              [](unsigned char c) { return tolower(c); });
}

TypeIndex FindType(const std::string &namespaze, const std::string &name) {
    TypeDefinitionIndex exact = FindTypeDefinitionIndex(namespaze, name);
    if (exact != -1) {
        return GetTypeDefinition(exact)->byvalTypeIndex;
    }
    // Rust bindings change the case of names, which cannot be undone:
    // `Monobehaviour` for `MonoBehaviour`
    auto &builder = ModLoader::metadataBuilder;
    for (auto &def : builder.typeDefinitions) {
        const char *foundName = &builder.string[def.nameIndex];
        const char *foundNamespace = &builder.string[def.namespaceIndex];
        if (EqualIgnoringCase(foundName, name) &&
            EqualIgnoringCase(foundNamespace, namespaze)) {
            MLogger.info("Manifest: using {}.{} for {}.{}", foundNamespace,
                         foundName, namespaze, name);
            return def.byvalTypeIndex;
        }
    }
    SAFE_ABORT("Manifest: type {}.{} not found", namespaze, name);
}

/// The virtual method that "Ns.Base::Method" refers to, or -1.
MethodIndex FindOverridden(std::string_view ref, size_t parameterCount) {
    MethodIndex method = -1;
    if (auto end = ref.find("::"); end != std::string_view::npos) {
        // Methods belong to the definition of a generic type
        std::string_view base = ref.substr(0, end);
        if (auto arity = base.find('`'); arity != std::string_view::npos) {
            base = base.substr(0, base.find('<', arity));
        }
        auto [namespaze, name] = SplitTypeName(base);
        TypeDefinitionIndex type = FindTypeDefinitionIndex(namespaze, name);
        if (type != -1) {
            method = FindMethodDefinitionIndex(type, ref.substr(end + 2),
                                               parameterCount);
        }
    }
    if (method == -1) {
        MLogger.error("Manifest: no method {} with {} parameters to override",
                      ref, parameterCount);
    }
    return method;
}

template <typename... F> struct Overloaded : F... {
    using F::operator()...;
};

class ManifestLoader {
public:
    void Load(const Manifest &manifest, const std::filesystem::path &directory) {
        if (*manifest.schemaVersion != 1) {
            SAFE_ABORT("Manifest: unsupported schemaVersion {}",
                       *manifest.schemaVersion);
        }
        if (manifest.codeFile) {
            code = dlopen((directory / *manifest.codeFile).c_str(), RTLD_LAZY);
            if (!code) {
                MLogger.warn("Manifest: {}", dlerror());
            }
        }
        const std::string &name = *manifest.assemblyName;
        AssemblyIndex assembly = FindAssemblyIndex(name);
        if (assembly == -1) {
            assembly = CreateAssembly(name);
        }
        image = CreateImage(assembly, name + ".dll");

        for (const TypeDef &type : manifest.types) {
            CreateType(type);
        }
        SetAttributes();
    }

private:
    ImageIndex image;
    void *code = nullptr;
    /// The types of this manifest so far, by full name
    std::unordered_map<std::string, TypeIndex> ownTypes;

    struct AttributeOwner {
        AttributeTarget kind;
        uint32_t index;
        const std::vector<CustomAttributeDef> &attributes;
    };
    /// Set at the end: attributes may refer to any type, and il2cpp takes all
    /// those of an image together.
    std::vector<AttributeOwner> attributeOwners;

    TypeIndex ResolveType(std::string_view ref) {
        while (ref.starts_with(' ')) {
            ref.remove_prefix(1);
        }
        while (ref.ends_with(' ')) {
            ref.remove_suffix(1);
        }
        if (ref.ends_with("[]")) {
            return CreateSZArrayType(ResolveType(ref.substr(0, ref.size() - 2)));
        }
        if (ref.ends_with('*')) {
            return CreatePointerType(ResolveType(ref.substr(0, ref.size() - 1)));
        }
        if (ref.ends_with('&')) {
            return CreateByRefType(ResolveType(ref.substr(0, ref.size() - 1)));
        }
        // The arity comes first: compiler generated names have <> as well
        if (auto arity = ref.find('`');
            arity != std::string_view::npos && ref.ends_with('>')) {
            auto open = ref.find('<', arity);
            return ResolveGeneric(ref.substr(0, open),
                                  ref.substr(open + 1, ref.size() - open - 2));
        }
        auto [namespaze, name] = SplitTypeName(ref);
        auto own = ownTypes.find(namespaze + "." + name);
        return own != ownTypes.end() ? own->second : FindType(namespaze, name);
    }

    TypeIndex ResolveGeneric(std::string_view definition,
                             std::string_view arguments) {
        std::vector<TypeIndex> types;
        int depth = 0;
        size_t start = 0;
        for (size_t i = 0; i < arguments.size(); i++) {
            depth += (arguments[i] == '<') - (arguments[i] == '>');
            if (arguments[i] == ',' && depth == 0) {
                types.push_back(
                    ResolveType(arguments.substr(start, i - start)));
                start = i + 1;
            }
        }
        types.push_back(ResolveType(arguments.substr(start)));

        TypeDefinitionIndex generic =
            ModLoader::GetTypeDefinitionIndex(ResolveType(definition));
        auto container = GetTypeDefinition(generic)->genericContainerIndex;
        if (container == -1 ||
            ModLoader::metadataBuilder.genericContainers[container].type_argc !=
                static_cast<int32_t>(types.size())) {
            SAFE_ABORT("Manifest: {} does not take {} type arguments",
                       definition, types.size());
        }
        return CreateGenericInst(generic, types);
    }

    void *FindSymbol(const std::string &symbol) {
        return code ? dlsym(code, symbol.c_str()) : nullptr;
    }

    void CreateType(const TypeDef &def) {
        const std::string &namespaze = *def.namespaze.value();
        const bool isInterface = *def.typeEnum == "interface";
        const bool isStruct = *def.typeEnum == "valuetype";

        MergeTypeDefinition type{};
        type.namespaze = namespaze;
        type.name = def.name;
        type.attrs = *def.attributes;
        if (isInterface) {
            type.attrs |= TYPE_ATTRIBUTE_INTERFACE | TYPE_ATTRIBUTE_ABSTRACT;
        }
        type.typeEnum = isStruct ? IL2CPP_TYPE_VALUETYPE : IL2CPP_TYPE_CLASS;
        type.valueType = def.valueType.value_or(isStruct);
        if (def.parent) {
            type.parent = ResolveType(*def.parent);
        } else if (isInterface) {
            type.parent = -1;
        } else {
            type.parent =
                ResolveType(isStruct ? "System.ValueType" : "System.Object");
        }
        std::vector<TypeIndex> interfaces;
        for (const std::string &interface : *def.interfaces) {
            interfaces.push_back(ResolveType(interface));
        }
        type.interfaces = interfaces;

        // CreateTypes starts the types of an image, AppendTypes adds to them
        std::span span(&type, 1);
        TypeDefinitionIndex index =
            ownTypes.empty() ? CreateTypes(image, span) : AppendTypes(span);
        ownTypes[namespaze + "." + def.name] =
            GetTypeDefinition(index)->byvalTypeIndex;
        AddAttributes(AttributeTarget::Type, index, def.customAttributes);

        int32_t extraSize = *def.sizeOffset;
        if (def.sizeOffsetSymbol) {
            // Allocating less than the mod writes would corrupt the heap
            auto *size =
                static_cast<const int32_t *>(FindSymbol(*def.sizeOffsetSymbol));
            if (!size) {
                SAFE_ABORT("Manifest: {}.{} needs size symbol {}, which the "
                           "codeFile does not export",
                           namespaze, def.name, *def.sizeOffsetSymbol);
            }
            extraSize += *size;
        }
        if (extraSize != 0) {
            OffsetSize(index, extraSize);
        }

        CreateFields(index, *def.fields);
        for (const MethodDef &method : *def.methods) {
            CreateMethod(index, method);
        }
        CreateProperties(index, *def.properties);
    }

    void CreateFields(TypeDefinitionIndex type,
                      const std::vector<FieldDef> &defs) {
        std::vector<MergeFieldDefinition> fields;
        for (const FieldDef &def : defs) {
            fields.push_back({def.name, ResolveType(def.type),
                              static_cast<uint16_t>(*def.attributes)});
        }
        FieldIndex index = API::CreateFields(image, type, fields);
        for (const FieldDef &def : defs) {
            AddAttributes(AttributeTarget::Field, index++,
                          def.customAttributes);
        }
    }

    void CreateMethod(TypeDefinitionIndex type, const MethodDef &def) {
        std::vector<MergeParameterDefinition> parameters;
        for (const ParameterDef &parameter : *def.parameters) {
            parameters.push_back(
                {*parameter.name, ResolveType(parameter.type),
                 static_cast<uint16_t>(*parameter.attributes)});
        }
        MergeMethodDefinition method{};
        method.name = def.name;
        method.parameters = parameters;
        method.returnType = ResolveType(*def.returnType);
        method.flags = *def.flags;
        method.iflags = *def.iflags;
        if (def.symbol) {
            method.methodPointer =
                reinterpret_cast<Il2CppMethodPointer>(FindSymbol(*def.symbol));
            if (!method.methodPointer) {
                MLogger.warn("Manifest: symbol {} not found", *def.symbol);
            }
        }

        MethodIndex index = CreateMethods(image, type, std::span(&method, 1));
        AddAttributes(AttributeTarget::Method, index, def.customAttributes);
        ParameterIndex parameterIndex =
            GetMethodDefinition(index).parameterStart;
        for (const ParameterDef &parameter : *def.parameters) {
            AddAttributes(AttributeTarget::Parameter, parameterIndex++,
                          parameter.customAttributes);
        }

        MethodIndex overridden =
            def.overrides ? FindOverridden(*def.overrides, parameters.size())
                          : -1;
        if (overridden != -1) {
            SetMethodOverrides(type, {{index, overridden}});
        } else if (method.flags & METHOD_ATTRIBUTE_VIRTUAL) {
            CreateVirtualSlot(index);
        }
    }

    void CreateProperties(TypeDefinitionIndex type,
                          const std::vector<PropertyDef> &defs) {
        auto accessor = [&](const std::optional<std::string> &name) {
            auto &builder = ModLoader::metadataBuilder;
            auto &def = builder.typeDefinitions[type];
            for (uint16_t i = 0; name && i < def.method_count; i++) {
                MethodIndex method = def.methodStart + i;
                if (*name == &builder.string[builder.methods[method].nameIndex]) {
                    return method;
                }
            }
            if (name) {
                SAFE_ABORT("Manifest: a property needs method {}, which its "
                           "type does not declare",
                           *name);
            }
            return -1;
        };
        std::vector<MergePropertyDefinition> properties;
        for (const PropertyDef &def : defs) {
            properties.push_back({def.name, accessor(def.get),
                                  accessor(def.set), *def.attributes});
        }
        PropertyIndex index = API::CreateProperties(image, type, properties);
        for (const PropertyDef &def : defs) {
            AddAttributes(AttributeTarget::Property, index++,
                          def.customAttributes);
        }
    }

    void AddAttributes(AttributeTarget kind, uint32_t index,
                       const CustomAttributeDefs &attributes) {
        if (!attributes->empty()) {
            attributeOwners.push_back({kind, index, *attributes});
        }
    }

    void SetAttributes() {
        if (attributeOwners.empty()) {
            return;
        }
        std::vector<std::vector<uint8_t>> data;
        std::vector<MergeCustomAttributeTarget> targets;
        for (const AttributeOwner &owner : attributeOwners) {
            std::vector<MergeCustomAttribute> attributes;
            for (const CustomAttributeDef &def : owner.attributes) {
                auto &attribute = attributes.emplace_back();
                attribute.type = ResolveType(def.type);
                for (const rfl::Generic &argument : *def.arguments) {
                    attribute.arguments.push_back(AttributeValue(argument));
                }
                for (const auto &[name, value] : *def.named) {
                    attribute.named.emplace_back(name, AttributeValue(value));
                }
            }
            data.push_back(EncodeCustomAttributes(attributes));
            targets.push_back({owner.kind, owner.index, data.back()});
        }
        SetCustomAttributes(image, targets);
    }

    /// `type`: the type reference that was given for the value, if any.
    MergeAttributeValue AttributeValue(const rfl::Generic &json,
                                       std::string_view type = {}) {
        using Value = MergeAttributeValue;
        return std::visit(
            Overloaded{
                [](std::nullopt_t) { return Value{nullptr}; },
                [](auto primitive) { return Value{primitive}; },
                [&](const std::string &text) {
                    return type == "System.Type"
                               ? Value{MergeTypeOf{ResolveType(text)}}
                               : Value{text};
                },
                [&](const rfl::Generic::Array &array) {
                    if (type.ends_with("[]")) {
                        type.remove_suffix(2);
                    }
                    std::vector<Value> elements;
                    for (const rfl::Generic &element : array) {
                        elements.push_back(AttributeValue(element, type));
                    }
                    return Value{std::move(elements)};
                },
                [&](const rfl::Generic::Object &object) {
                    auto value = object.get("value");
                    auto typeRef = object.get("type").and_then(
                        [](const rfl::Generic &ref) { return ref.to_string(); });
                    if (!value || !typeRef) {
                        SAFE_ABORT("Manifest: an attribute argument that is an "
                                   "object needs type and value");
                    }
                    Value typed = AttributeValue(*value, *typeRef);
                    typed.type = ResolveType(*typeRef);
                    return typed;
                },
            },
            json.variant());
    }
};

} // namespace

bool LoadFile(const std::filesystem::path &path) {
    std::ifstream file(path);
    std::stringstream stream;
    stream << file.rdbuf();
    const std::string text = stream.str();
    // Other mods have JSON files too. Manifests called merge_types*.json are
    // older than the marker.
    if (!path.filename().string().starts_with("merge_types") &&
        text.find("\"schemaVersion\"") == std::string::npos) {
        return false;
    }
    auto manifest = rfl::json::read<Manifest>(text);
    if (!manifest) {
        MLogger.error("Could not read manifest {}: {}", path.string(),
                      manifest.error().what());
        return false;
    }
    MLogger.info("Loading types from {}", path.string());
    ManifestLoader().Load(*manifest, path.parent_path());
    return true;
}

void LoadAll() {
    namespace fs = std::filesystem;
    std::error_code error;
    // Files in the mods directory, and in the directories in it
    for (fs::recursive_directory_iterator
             it(ModReader::GetModsDirectory(),
                fs::directory_options::skip_permission_denied, error),
         end;
         !error && it != end; it.increment(error)) {
        if (it.depth() == 1) {
            it.disable_recursion_pending();
        }
        std::error_code ignored;
        if (it->path().extension() == ".json" &&
            it->is_regular_file(ignored)) {
            LoadFile(it->path());
        }
    }
}

} // namespace Merge::Json
