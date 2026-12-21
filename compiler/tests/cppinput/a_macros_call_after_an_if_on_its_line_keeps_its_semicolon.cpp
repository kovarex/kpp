// cppinput: a `;` alone on its line that ends the call after an if on the if's own line stays: a macro of several lines
// written out leaves its empty lines between the call and the `;` (Unreal's UE_VLOG and UE_MVVM_LOG). Only where the line
// above is an if's head whole is the `;` the if's body, written `{}` (a likely slip of kpp's). Until 2026-12-21 the call's
// was too, and kpp read `call(...) {}`: "expected ';' after expression (at '{')", 114 of Lyra's.
static bool enabled() { return true; }
static int calls = 0;
static void write(int a, int b) { calls += a * b; }

#define WRITE_IF_ENABLED(a, b) if (enabled()) \
	write(a, b)

int run(int n)
{
	if (enabled()) write(n, 2)


;
	if (n > 100)
		;
	else if (enabled()) write(n, 3)

;
	if (n > 100)
	{
	}
	else if (n > (50 + 50))
		;
	else
		;
	WRITE_IF_ENABLED(n, 4);
	return calls;
}

int main()
{
	return run(1) == 9 ? 0 : 1;
}
