// cppinput: a global built from a new-expression or from an address, `Holder holder(new Impl());`, `Table natives(InPlace,
// &Session::undefined);`, is a variable, as in C++, where no parameter begins with `new` or `&`: Unreal's VVMSession.cpp
// `FSession::Session(new FSession());` (a static member's definition) and ScriptCore.cpp's `TStaticArray<FNativeFuncPtr,
// EX_Max> GNatives(InPlace, &UObject::execUndefined);`. Until 2026-12-20 the conversion's parse took the arguments for a
// function's parameters and lost at them, "expected parameter type (at 'new')", "(at '&')", and so did kpp's.
#include <cstdio>

struct Base
{
	virtual ~Base() {}
	virtual int get() const = 0;
};

struct Impl : Base
{
	int get() const override { return 7; }
};

struct Holder
{
	Base* p;
	Holder(Base* b) : p(b) {}
};

struct Session
{
	static Holder current;
	static int undefined(int x) { return x + 1; }
};

enum EInPlace { InPlace };

struct Table
{
	int (*fns[2])(int);
	Table(EInPlace, int (*f)(int)) { fns[0] = f; fns[1] = f; }
};

int seed = 4;

Holder holder(new Impl());
Holder Session::current(new Impl());
Table natives(InPlace, &Session::undefined);
static const int* seedAt(&seed);

int main()
{
	int r = holder.p->get() + Session::current.p->get() + natives.fns[1](1) + *seedAt;
	printf("%d\n", r);
	return r == 20 ? 0 : 1;
}
