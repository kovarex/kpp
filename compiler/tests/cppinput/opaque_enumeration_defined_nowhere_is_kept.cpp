// cppinput: an opaque enumeration that no file of the program defines, `enum class ERayTracingPayloadType : uint32;`, is
// kept, once in the program: in C++ and in kpp it is a complete type of its underlying type (Unreal's Shader.h, whose
// definition is in a module LyraServer's program leaves out). Until 2026-12-20 the conversion removed it as a forward
// declaration, and each use of it was "not declared". One that a file defines still goes, as a class's does.
#include <cstdio>
#include "shader.h"

enum class EMode : unsigned short;
enum class EDefinedLater : unsigned char;

struct Pass
{
	EMode mode;
	EDefinedLater later;
};

enum class EDefinedLater : unsigned char
{
	First,
	Second,
	Third
};

int other();

int main()
{
	Pass p{static_cast<EMode>(7), EDefinedLater::Third};
	rt::Shader s{rt::Shader::pick(5)};
	unsigned r = unsigned(s.payload) + unsigned(p.mode) + unsigned(p.later) + other();
	printf("%u %d %d\n", r, int(sizeof(rt::ERayTracingPayloadType)), int(sizeof(EMode)));
	return r == 24 && sizeof(rt::ERayTracingPayloadType) == 4 && sizeof(EMode) == 2 ? 0 : 1;
}
