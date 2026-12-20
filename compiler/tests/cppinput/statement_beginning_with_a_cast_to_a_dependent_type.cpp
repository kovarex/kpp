// cppinput: a statement that begins with a functional cast to a dependent type, `typename T::Domain(id).fill(out);`, is
// an expression: the cast's parentheses are followed by a member's access, which no declarator is (Unreal's Shader.h,
// SHADER_USE_PERMUTATION's `typename ShaderClass::FPermutationDomain(PermutationID).ToSpecializationConstantArray(
// SpecConsts);`, in every shader class with permutations). Until 2026-12-20 the conversion's parse took every statement
// that begins with `typename` for a declaration and lost at the `.`, "expected ';' after declaration", and so did kpp's.
// `typename T::Domain local(id);` still declares, as in C++.
#include <cstdio>

struct Domain
{
	int id;
	Domain(int i) : id(i) {}
	void fill(int& out) const { out = id * 2; }
	const Domain* self() const { return this; }
};

struct Shader
{
	using FPermutationDomain = Domain;
};

template <typename ShaderClass> int run(int permutation)
{
	int out = 0;
	typename ShaderClass::FPermutationDomain(permutation).fill(out);
	typename ShaderClass::FPermutationDomain{permutation + 1}.self()->fill(out);
	typename ShaderClass::FPermutationDomain local(permutation);
	return out + local.id;
}

int main()
{
	int result = run<Shader>(20);
	printf("%d\n", result);
	return result == 62 ? 0 : 1;
}
