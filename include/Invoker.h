#pragma once
#include "il2cpp-class-internals.h"

namespace Merge {

/// An il2cpp invoker for a method of any signature: it reads the signature
/// from `method` and passes the arguments as the C ABI of AArch64 asks.
///
/// il2cpp calls a method through its invoker whenever it does not know the
/// signature at compile time: reflection, Unity messages, finalizers, Zenject.
/// Game code gets one generated per signature, which a method that is only
/// described by metadata cannot have.
void InvokeAny(Il2CppMethodPointer pointer, const MethodInfo *method, void *obj,
               void **args, void *returnValue);

/// `target` for virtual calls, for an instance method of a value type. Those
/// pass the boxed object, while the method expects a pointer to the value.
Il2CppMethodPointer MakeUnboxingThunk(Il2CppMethodPointer target);

} // namespace Merge
