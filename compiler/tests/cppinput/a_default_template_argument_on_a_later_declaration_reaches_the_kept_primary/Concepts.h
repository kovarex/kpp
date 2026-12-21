#pragma once

// Unreal's Concepts/DynamicDelegate.h: the class template declared without its defaults, before the header that gives them.
template <typename FuncType, typename ThreadSafetyMode>
class TDynamicDelegate;

template <typename A, typename B, typename C>
class TTriple;

template <typename T, typename Tag>
class THandle;

template <typename FuncType, typename ThreadSafetyMode>
bool isDynamic(const TDynamicDelegate<FuncType, ThreadSafetyMode>*) { return true; }
