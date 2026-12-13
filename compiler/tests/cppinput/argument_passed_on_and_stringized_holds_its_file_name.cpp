// cppinput: a macro's argument passed on to another macro is put in with the macros in it expanded (C11 6.10.3.1),
// __FILE__ and __LINE__ among them, so a macro that then stringizes it has their values in its text (Blender's
// BLI_assert of an expression that holds another BLI_assert, through BM_ELEM_CD_GET_VOID_P); __func__ is no macro and
// stays. The conversion expanded __LINE__ there alone, and the stringized text kept the word __FILE__.
static const char *printed = "";

static void print_pos(const char *file, int line, const char *function, const char *text)
{
	(void)file;
	(void)line;
	(void)function;
	printed = text;
}

#define PRINT_POS(a) \
	print_pos( \
		__FILE__, __LINE__, __func__, #a)
#define CHECK(a) (void)((!(a)) ? ((PRINT_POS(a)), 0) : 0)
#define GET(p, off) (CHECK((off) != -1), (p) + (off))
#define TWICE(x) ((x) * 2)

static int differ(const char *a, const char *b)
{
	int n = 0;
	while (a[n] != 0 && a[n] == b[n])
		++n;
	return a[n] != b[n];
}

int main()
{
	int base = 1;
	int offset = 2;
	CHECK(GET(base, offset) == 4);
	int failures = differ(printed, "((void)((!((offset) != -1)) ? ((print_pos( \"" __FILE__ "\", 34, __func__, \"(offset) != -1\")), 0) : 0), (base) + (offset)) == 4");
	CHECK(TWICE(base) == 3);
	failures += differ(printed, "((base) * 2) == 3");
	return failures;
}
