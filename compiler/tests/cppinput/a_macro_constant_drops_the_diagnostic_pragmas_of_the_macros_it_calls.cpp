// cppinput: an object-like macro made a constant drops the pragma operators of diagnostics that the function-like macros
// it calls write (nlohmann json's `#define JSON_HEDLEY_NULL JSON_HEDLEY_DIAGNOSTIC_DISABLE_CPP98_COMPAT_WRAP_(nullptr)`,
// whose macro wraps its argument in `_Pragma("clang diagnostic ignored \"-Wc++98-compat\"")` and two more, and which
// json.hpp undefines at its end), as a use the conversion writes out drops them. Until 2026-12-20 the constant kept them,
// `const auto LIB_NULL = _Pragma(...) _Pragma(...) nullptr;`, which kpp does not parse.
#define LIB_DIAGNOSTIC_PUSH _Pragma("clang diagnostic push")
#define LIB_DIAGNOSTIC_POP _Pragma("clang diagnostic pop")

#define LIB_CPP98_COMPAT_WRAP_(xpr) \
    LIB_DIAGNOSTIC_PUSH \
    _Pragma("clang diagnostic ignored \"-Wc++98-compat\"") \
    _Pragma("GCC diagnostic ignored \"-Wzero-as-null-pointer-constant\"") \
    xpr \
    LIB_DIAGNOSTIC_POP

#define LIB_NULL LIB_CPP98_COMPAT_WRAP_(nullptr)

int main()
{
	int* p = LIB_NULL;
	return p == LIB_NULL ? 0 : 1;
}

#undef LIB_CPP98_COMPAT_WRAP_
#undef LIB_NULL
