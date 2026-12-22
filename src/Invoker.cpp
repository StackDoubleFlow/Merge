#include "Invoker.h"
#include "TypeUtils.h"
#include "beatsaber-hook/api.hpp"
#include "il2cpp-object-internals.h"
#include "il2cpp-tabledefs.h"

#include <algorithm>
#include <alloca.h>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>

#ifndef __aarch64__
#error "The invoker implements the AArch64 procedure call standard"
#endif

namespace {

struct Registers {
    uint64_t x[8];
    /// x8: where to write a result that does not fit in registers
    uint64_t indirectResult;
    uint64_t padding;
    struct alignas(16) {
        uint8_t bytes[16];
    } v[8];
};
static_assert(offsetof(Registers, indirectResult) == 64);
static_assert(offsetof(Registers, v) == 80);

} // namespace

/// Load the registers, push `stackWords` (even) words, call, and store the
/// result registers back. Has unwind information: il2cpp exceptions pass
/// through it.
extern "C" __attribute__((visibility("hidden"))) void
merge_call_with_registers(Registers *registers, const uint64_t *stack,
                          size_t stackWords, Il2CppMethodPointer function);

asm(R"(
    .text
    .p2align 2
    .hidden merge_call_with_registers
    .globl merge_call_with_registers
    .type merge_call_with_registers, %function
merge_call_with_registers:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset x29, -32
    .cfi_offset x30, -24
    str x19, [sp, #16]
    .cfi_offset x19, -16
    mov x29, sp
    .cfi_def_cfa x29, 32
    mov x19, x0
    mov x16, x3
    sub sp, sp, x2, lsl #3
    mov x9, sp
1:  cbz x2, 2f
    ldp x10, x11, [x1], #16
    stp x10, x11, [x9], #16
    sub x2, x2, #2
    b 1b
2:  ldp q0, q1, [x19, #80]
    ldp q2, q3, [x19, #112]
    ldp q4, q5, [x19, #144]
    ldp q6, q7, [x19, #176]
    ldp x0, x1, [x19]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
    ldr x8, [x19, #64]
    blr x16
    stp x0, x1, [x19]
    stp q0, q1, [x19, #80]
    stp q2, q3, [x19, #112]
    mov sp, x29
    .cfi_def_cfa sp, 32
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    .cfi_def_cfa_offset 0
    .cfi_restore x19
    .cfi_restore x29
    .cfi_restore x30
    ret
    .cfi_endproc
    .size merge_call_with_registers, .-merge_call_with_registers
)");

namespace {

namespace il2cpp = i2c::functions;

/// How a value travels: `floats` members of `floatSize` bytes in as many SIMD
/// registers, or else as `size` plain bytes.
struct Passing {
    uint32_t size;
    uint32_t floats;
    uint32_t floatSize;

    uint32_t Words() const { return (size + 7) / 8; }
    /// Too big for registers: passed as a pointer to a copy
    bool Indirect() const { return floats == 0 && size > 16; }
};

/// Finds out whether a struct is made of one to four floats, or doubles, and
/// nothing else (the "homogeneous floating-point aggregate" of the ABI).
struct FloatAggregate {
    uint32_t floatSize = 0;
    /// One bit per member that has been seen
    uint32_t members = 0;

    bool Add(uint32_t size, size_t offset) {
        size_t member = offset / size;
        if ((floatSize != 0 && floatSize != size) || offset % size != 0 ||
            member >= 4) {
            return false;
        }
        floatSize = size;
        members |= 1u << member;
        return true;
    }

    bool AddFields(Il2CppClass *klass, size_t base) {
        // il2cpp pads members of explicit layouts with chars
        const bool explicitLayout =
            (il2cpp::class_get_flags(klass) & TYPE_ATTRIBUTE_LAYOUT_MASK) ==
            TYPE_ATTRIBUTE_EXPLICIT_LAYOUT;
        bool any = false;
        void *iter = nullptr;
        while (FieldInfo *field = il2cpp::class_get_fields(klass, &iter)) {
            if (il2cpp::field_get_flags(field) & FIELD_ATTRIBUTE_STATIC) {
                continue;
            }
            // Offsets are those in the boxed object
            size_t offset =
                il2cpp::field_get_offset(field) - sizeof(Il2CppObject);
            if ((explicitLayout && offset != 0) ||
                !AddType(il2cpp::field_get_type(field), base + offset)) {
                return false;
            }
            any = true;
        }
        return any;
    }

    bool AddType(const Il2CppType *type, size_t offset);
};

/// Whether a value of this type is passed to an invoker by address. For
/// everything else, the argument is the value: a reference or a pointer.
bool IsValue(const Il2CppType *type) {
    if (type->byref) {
        return false;
    }
    switch (type->type) {
    case IL2CPP_TYPE_VALUETYPE:
    case IL2CPP_TYPE_TYPEDBYREF:
        return true;
    case IL2CPP_TYPE_GENERICINST:
        return type->data.generic_class->type->type == IL2CPP_TYPE_VALUETYPE;
    default:
        return Merge::PrimitiveSize(type->type) != 0;
    }
}

bool FloatAggregate::AddType(const Il2CppType *type, size_t offset) {
    if (!IsValue(type)) {
        return false;
    }
    switch (type->type) {
    case IL2CPP_TYPE_R4:
        return Add(4, offset);
    case IL2CPP_TYPE_R8:
        return Add(8, offset);
    case IL2CPP_TYPE_VALUETYPE:
    case IL2CPP_TYPE_GENERICINST: {
        Il2CppClass *klass = il2cpp::class_from_il2cpp_type(type);
        il2cpp::class_value_size(klass, nullptr); // initializes it
        return AddFields(klass, offset);
    }
    default:
        return false;
    }
}

Passing PassingOf(const Il2CppType *type) {
    if (!IsValue(type)) {
        return {8, 0, 0};
    }
    if (uint32_t size = Merge::PrimitiveSize(type->type)) {
        const bool isFloat =
            type->type == IL2CPP_TYPE_R4 || type->type == IL2CPP_TYPE_R8;
        return {size, isFloat, size};
    }
    Il2CppClass *klass = il2cpp::class_from_il2cpp_type(type);
    // Initializes the class, so the fields have offsets after it
    auto size = static_cast<uint32_t>(il2cpp::class_value_size(klass, nullptr));
    FloatAggregate aggregate;
    if (aggregate.AddFields(klass, 0)) {
        uint32_t count = size / aggregate.floatSize;
        if (count <= 4 && size % aggregate.floatSize == 0 &&
            aggregate.members == (1u << count) - 1) {
            return {size, count, aggregate.floatSize};
        }
    }
    return {size, 0, 0};
}

/// Places arguments in registers, and on the stack once those run out.
struct Arguments {
    Registers &registers;
    uint64_t *stack;
    size_t stackWords = 0;
    uint32_t nextInteger = 0;
    uint32_t nextFloat = 0;

    void Add(const void *value, const Passing &passing) {
        if (passing.floats != 0) {
            if (nextFloat + passing.floats <= 8) {
                for (uint32_t i = 0; i < passing.floats; i++) {
                    memcpy(registers.v[nextFloat++].bytes,
                           static_cast<const uint8_t *>(value) +
                               i * passing.floatSize,
                           passing.floatSize);
                }
                return;
            }
            nextFloat = 8;
        } else {
            if (nextInteger + passing.Words() <= 8) {
                memcpy(&registers.x[nextInteger], value, passing.size);
                nextInteger += passing.Words();
                return;
            }
            // An argument is never split, nor do later ones fill the gap
            nextInteger = 8;
        }
        memcpy(&stack[stackWords], value, passing.size);
        stackWords += passing.Words();
    }

    void AddPointer(const void *pointer) { Add(&pointer, {8, 0, 0}); }
};

} // namespace

void Merge::InvokeAny(Il2CppMethodPointer pointer, const MethodInfo *method,
                      void *obj, void **args, void *returnValue) {
    // An argument takes four words at most: larger ones are passed indirectly
    const size_t maxStackWords = (method->parameters_count + 2) * 4;
    auto *stack =
        static_cast<uint64_t *>(alloca(maxStackWords * sizeof(uint64_t)));
    memset(stack, 0, maxStackWords * sizeof(uint64_t));
    Registers registers{};
    Arguments arguments{registers, stack};

    if (!(method->flags & METHOD_ATTRIBUTE_STATIC)) {
        arguments.AddPointer(obj);
    }
    for (uint8_t i = 0; i < method->parameters_count; i++) {
        const Il2CppType *type = method->parameters[i];
        if (!IsValue(type)) {
            arguments.AddPointer(args[i]);
            continue;
        }
        Passing passing = PassingOf(type);
        if (passing.Indirect()) {
            // The method owns its copy; `args` may point into a boxed object
            void *copy = alloca(passing.size);
            memcpy(copy, args[i], passing.size);
            arguments.AddPointer(copy);
        } else {
            arguments.Add(args[i], passing);
        }
    }
    arguments.AddPointer(method);

    // Only read by methods whose result does not fit in registers
    registers.indirectResult = reinterpret_cast<uint64_t>(returnValue);
    merge_call_with_registers(&registers, stack,
                              (arguments.stackWords + 1) & ~size_t{1}, pointer);

    if (method->return_type->type == IL2CPP_TYPE_VOID &&
        !method->return_type->byref) {
        return;
    }
    Passing result = PassingOf(method->return_type);
    if (result.Indirect()) {
        return;
    }
    if (result.floats == 0) {
        memcpy(returnValue, registers.x, result.size);
        return;
    }
    for (uint32_t i = 0; i < result.floats; i++) {
        memcpy(static_cast<uint8_t *>(returnValue) + i * result.floatSize,
               registers.v[i].bytes, result.floatSize);
    }
}

Il2CppMethodPointer Merge::MakeUnboxingThunk(Il2CppMethodPointer target) {
    struct Thunk {
        uint32_t code[4];
        Il2CppMethodPointer target;
    };
    static_assert(sizeof(Thunk) == 24);

    static std::mutex mutex;
    static Thunk *next = nullptr;
    static size_t left = 0;
    static size_t pageSize = 0;
    std::lock_guard lock(mutex);

    if (left == 0) {
        pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        void *page = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (page == MAP_FAILED) {
            SAFE_ABORT("Could not allocate memory for unboxing thunks");
        }
        next = static_cast<Thunk *>(page);
        left = pageSize / sizeof(Thunk);
    }
    void *page = reinterpret_cast<void *>(reinterpret_cast<uintptr_t>(next) &
                                          ~(pageSize - 1));
    // Types are only added before il2cpp starts, so no thunk is running
    CRASH_UNLESS(mprotect(page, pageSize, PROT_READ | PROT_WRITE) == 0);
    static_assert(sizeof(Il2CppObject) == 16);
    *next = {{
                 0x91004000, // add x0, x0, #16
                 0x58000070, // ldr x16, #12
                 0xd61f0200, // br x16
                 0xd503201f, // nop
             },
             target};
    CRASH_UNLESS(mprotect(page, pageSize, PROT_READ | PROT_EXEC) == 0);
    __builtin___clear_cache(reinterpret_cast<char *>(next),
                            reinterpret_cast<char *>(next + 1));
    left--;
    return reinterpret_cast<Il2CppMethodPointer>(next++);
}
