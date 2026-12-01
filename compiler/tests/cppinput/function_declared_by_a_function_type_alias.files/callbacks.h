// The callback function_declared_by_a_function_type_alias.cpp defines, declared through its type's alias.
#pragma once

typedef void Callback(int result, int tile);

extern int _built;

Callback CcBuild;
