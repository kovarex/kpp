#pragma once
#define LIB_TRY try
#define LIB_CATCH(X) catch (X)
#define LIB_THROW throw
#define LIB_THROW_X(X) throw X
#define LIB_IF_FAST if constexpr
#define LIB_BEGIN namespace lib {
#define LIB_END }
