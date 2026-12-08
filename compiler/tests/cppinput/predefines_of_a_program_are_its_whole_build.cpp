// cppinput: a program converted with its own predefines (--convert-predefines' file: the compiler's predefined macros
// and its build's -D flags, as Blender's and OpenTTD's conversions give them;
// predefines_of_a_program_are_its_whole_build.predefines here) is preprocessed with that file's names alone, and
// C++17's __has_include, which each of its compilers defines: none of the game's own defines, its FastDebug
// configuration's DEBUG and _DEBUG, its Linux build's LINUX and NULL, NOMINMAX, SPACE_AGE (the game's conversions ask
// for them, --convert-game-defines). Blender's Mantaflow and Bullet took their debug code and Mantaflow its LINUX code
// where their build has neither.
#ifdef DEBUG
int debugChecks() { return 1; }
#else
int debugChecks() { return 0; }
#endif

#if defined(_DEBUG) || defined(LINUX) || defined(NULL) || defined(NOMINMAX) || defined(SPACE_AGE) || defined(USE_COMMON_HPP)
int gameNames() { return 1; }
#else
int gameNames() { return 0; }
#endif

#ifdef WITH_FEATURE
int feature() { return 2; }
#else
int feature() { return 0; }
#endif

#if defined(__has_include)
int hasInclude() { return 3; }
#else
int hasInclude() { return 0; }
#endif

int main()
{
  return debugChecks() == 0 && gameNames() == 0 && feature() == 2 && hasInclude() == 3 ? 0 : 1;
}
