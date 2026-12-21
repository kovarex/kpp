#pragma once
#include "Concepts.h"

struct FNotThreadSafeDelegateMode { static int mode() { return 1; } };
struct FThreadSafeDelegateMode { static int mode() { return 2; } };

template <typename Mode>
class TScriptDelegate
{
public:
  int mode() const { return Mode::mode(); }
};

// Unreal's DelegateSignatureImpl.inl: the default on a later declaration, the primary defined through its partial
// specialization alone.
template <typename FuncType, typename ThreadSafetyMode = FNotThreadSafeDelegateMode>
class TDynamicDelegate;

template <typename RetValType, typename... ParamTypes, typename ThreadSafetyMode>
class TDynamicDelegate<RetValType(ParamTypes...), ThreadSafetyMode> : public TScriptDelegate<ThreadSafetyMode>
{
public:
  int arity() const { return int(sizeof...(ParamTypes)); }
};

// Two declarations default two parameters, which C++ merges.
template <typename A, typename B, typename C = short>
class TTriple;
template <typename A, typename B = long, typename C>
class TTriple;

template <typename A, typename B, typename C>
class TTriple<A*, B, C>
{
public:
  int sizes() const { return int(sizeof(B) * 10 + sizeof(C)); }
};

// A class defined nowhere, named through pointers alone, its default on a later declaration.
struct FDefaultTag;
template <typename T, typename Tag = FDefaultTag>
class THandle;
