#pragma once
#define NOT_A_MACRO
#define UNLIKELY_IMPL(x) ((x) != 0)
#define UNLIKELY(x) UNLIKELY_IMPL(x)
