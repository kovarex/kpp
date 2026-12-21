// Unreal's DECLARE_SHADER_TYPE and IMPLEMENT_SHADER_TYPE, each written out on one line
#pragma once

class Shader
{
	public: static int& getStatic(); private: static int registration; public: static Shader* construct() { return new Shader(); } static int id(int p) { return p + 1; }; private: static int destroy(int object); public: static int layout(); const int& typeLayout() const; static constexpr int base = 11833350; private: static Shader*& other();
	public: Shader() = default;
	int value = 3;
};

class Mixer
{
	public: static int level; int once() const { return level; } int twice() const;
};
