#pragma once
#define DECLARE_FOR(WHAT) int size##WHAT(int value);
namespace outer
{
namespace util
{
enum class Mode { One, Two };
Mode modeOf(int value);
int pick(int value);
DECLARE_FOR(Of)
}
}
