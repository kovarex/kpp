// cppinput: a function type with a reference parameter among a template's arguments in an expression, `case
// FunctionVariant::IndexOfType<Fn<void(ImmediateList&)>>():`, is a type, as in C++: Unreal's RenderingThread.cpp
// ExecuteCommand_NoMarker's
// `case FRenderCommandFunctionVariant::IndexOfType<TUniqueFunction<void(FRHICommandListImmediate&)>>():`.
// The function type is also read as a call (`Frac<gcd(N, M)>`), which `void(ImmediateList&)` is not; until 2026-12-20 the
// conversion's parse kept that reading's error, which made the list around it a comparison, "expected expression (at ')')".
#include <cstdio>
#include <type_traits>

struct CommandList
{
	int value = 3;
};

struct ImmediateList : CommandList
{
};

template <typename T> struct Fn;

template <typename R, typename... A> struct Fn<R(A...)>
{
	R (*f)(A...);
	R operator()(A... a) const { return f(a...); }
};

template <typename... T> struct Variant
{
	template <typename U> static constexpr int IndexOfType()
	{
		int i = 0, found = -1;
		((found = found < 0 && std::is_same_v<U, T> ? i : found, ++i), ...);
		return found;
	}
	int index;
	void* held;
	int GetIndex() const { return index; }
	template <typename U> U& Get() const { return *(U*)held; }
};

using FunctionVariant = Variant<Fn<void(ImmediateList&)>, Fn<void(CommandList&)>>;

int seen = 0;

void onList(CommandList& list) { seen = list.value * 10; }

static void Execute(CommandList* list, const FunctionVariant& function)
{
	switch (function.GetIndex())
	{
	case FunctionVariant::IndexOfType<Fn<void(ImmediateList&)>>():
		function.Get<Fn<void(ImmediateList&)>>()(*(ImmediateList*)list);
		break;
	case FunctionVariant::IndexOfType<Fn<void(CommandList&)>>():
		function.Get<Fn<void(CommandList&)>>()(*list);
		break;
	}
}

int main()
{
	Fn<void(CommandList&)> f{onList};
	FunctionVariant v{1, &f};
	ImmediateList list;
	Execute(&list, v);
	printf("%d\n", seen);
	return seen == 30 ? 0 : 1;
}
