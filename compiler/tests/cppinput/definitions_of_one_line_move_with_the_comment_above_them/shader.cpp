// cppinput: several member functions defined on one line, as a macro writes them (Unreal's IMPLEMENT_SHADER_TYPE), move
// into their class, declared on one line too: the comment above the line goes with the first of them, above the
// declarations' line. Until 2026-12-21 each took it, and its place was counted wrongly once an earlier declaration of the
// line had its body: the comment split a word (`publ`, the comment, `ic:`), 54 errors in Lyra's NFORDenoise.
#include "shader.h"

//--------------------------------------------------------------------------------------------------------------------
// Feature range adjustment
int Shader::layout() { return destroy(7); }; const int& Shader::typeLayout() const { return value; }; int& Shader::getStatic() { static int s = 5; return s; } int Shader::registration = 4;

// Gives it back
int Shader::destroy(int object)
{
	return object;
}

// The level, whose comment stays with it
int Mixer::level = 3; int Mixer::twice() const { return 2 * level; }

int main()
{
	Shader shader;
	return Shader::getStatic() + Shader::id(2) + Shader::layout() + shader.typeLayout() + Mixer().twice() == 24 ? 0 : 1;
}
