# Merge

Merge was initially intended to be a mod loader designed to load mods created in C# in the worst way possible, but now it's useful for other purposes.

## Usage

This library is released to [QPM](https://github.com/sc2ad/QuestPackageManager).
Simply add and restore the dependency like so:

```bash
qpm2 dependency add merge
qpm2 restore
```

## Building

```bash
qpm2 restore
qpm2 s build
```

## Platform Support

Merge supports il2cpp metadata v39 (Unity 6) on AArch64.

## Example

```c++
#include "merge-api.h"

using namespace Merge::API;

void CreateExampleClass() {
    TypeDefinitionIndex objectIdx = FindTypeDefinitionIndex("System", "Object");
    CRASH_UNLESS(objectIdx >= 0);

    AssemblyIndex assembly = CreateAssembly("NewAssembly");
    ImageIndex image = CreateImage(assembly, "NewAssembly.dll");

    MergeTypeDefinition newTypeDef;
    newTypeDef.name = "NewClass";
    newTypeDef.namespaze = "ExampleNamespace";
    newTypeDef.parent = GetTypeDefinition(objectIdx)->byvalTypeIndex;
    newTypeDef.attrs = 0;
    newTypeDef.typeEnum = IL2CPP_TYPE_CLASS;
    newTypeDef.valueType = false;
    newTypeDef.interfaces = {};
    std::vector<MergeTypeDefinition> types = {newTypeDef};
    TypeDefinitionIndex newTypeIdx = CreateTypes(image, std::span(types));
}
```

## Types from JSON

A mod can also describe its types in a JSON manifest, which Merge loads from
the mods directory (or a directory in it) before il2cpp starts. Every `*.json`
with a `schemaVersion` is a manifest, whatever its name.
[merge-rs](https://github.com/QuestPackageManager/merge-rs) generates them from
Rust.

```json
{
  "schemaVersion": 1,
  "assemblyName": "MyMod",
  "codeFile": "libmymod.so",
  "types": [
    {
      "namespace": "MyMod",
      "name": "Counter",
      "parent": "UnityEngine.MonoBehaviour",
      "interfaces": ["System.IDisposable"],
      "fields": [
        {
          "name": "amount",
          "type": "int32",
          "attributes": 6,
          "customAttributes": [
            { "type": "UnityEngine.RangeAttribute", "arguments": [0, 1] }
          ]
        }
      ],
      "methods": [
        { "name": "get_Amount", "returnType": "int32", "flags": 134, "symbol": "Counter_get_Amount" },
        { "name": "Dispose", "flags": 486, "symbol": "Counter_Dispose", "overrides": "System.IDisposable::Dispose" }
      ],
      "properties": [{ "name": "Amount", "get": "get_Amount" }]
    }
  ]
}
```

The [schema](shared/merge-types.schema.json) documents every key. Types are
written as:

| Syntax | Meaning |
| --- | --- |
| `"Ns.Name"` | an existing type, or one declared earlier in the manifest |
| `"int32"`, `"bool"`, `"float"`, `"string"`, `"void"`, ... | a primitive |
| `"T[]"`, `"T*"`, `"T&"` | an array, a pointer, a reference (`ref`, `out`, `in`) |
| ``"Ns.Name`2<A, B>"`` | a generic type with type arguments |

- `symbol` is an exported function of `codeFile`. It gets the instance (unless
  the method is static), the arguments and a `const MethodInfo *`. Without a
  symbol, the method has no body.
- A virtual method without `overrides` gets a vtable slot of its own, which
  types declared after it can override.
- `sizeOffsetSymbol` is an exported `int32` of `codeFile`: how many bytes the
  mod needs for fields that il2cpp does not know about.
- The values of `customAttributes` get the C# type of their parameter. Where
  that is not enough, for a `System.Type` or an enum passed as `object`, write
  `{ "type": "System.Type", "value": "UnityEngine.Rigidbody" }`. Enums are
  written as integers, and optional arguments cannot be left out.

## License

Merge is licensed under the [MIT License](./LICENSE).

<sub><sub><sub>Work In Progress : )</sub></sub></sub>
