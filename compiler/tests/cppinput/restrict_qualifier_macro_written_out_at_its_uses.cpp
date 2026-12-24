// cppinput: an object-like macro of a pointer's restrict qualifier (Imath's ImathPlatform.h, `#define IMATH_RESTRICT
// __restrict` where the compiler has one, nothing elsewhere) is written out at its uses, where kpp reads it as C's after
// a `*`; the converter made it the constant `const auto IMATH_RESTRICT = __restrict;`, a parse error, and left its uses.
#if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)
#    define LIB_RESTRICT __restrict
#else
#    define LIB_RESTRICT
#endif

static void add(float* LIB_RESTRICT out, const float* LIB_RESTRICT in, int n)
{
	for (int i = 0; i < n; ++i)
		out[i] += in[i];
}

int main()
{
	float a[3] = {1, 2, 3};
	float b[3] = {4, 5, 6};
	add(a, b, 3);
	return a[0] == 5 && a[1] == 7 && a[2] == 9 ? 0 : 1;
}
