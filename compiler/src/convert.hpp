#pragma once
// The C++ to kpp converter: rewrites parsed and resolved C++ files into kpp sources.
// See readme.md, "Existing code". It does the mechanical part (preprocessor lines, forward
// declarations, `this->`, `implicit`, `fallthrough`, `std::` names) and reports what it could not
// do, so that the compiler's errors on the output are the worklist.
#include "Ast/Ast.hpp"
#include "lexer.hpp"
#include "resolver.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct ConvertInput
{
  std::filesystem::path path;
  std::string_view text;
  const std::vector<Token>* tokens;
  ParsedFile* parsed;
  // C, not C++ (kpp --c-sources: a C library): written as kpp by C's rules, where C and C++
  // differ (programs/factorio/tests/convert_c/rules.c), with every conversion C makes implicitly
  // made explicit.
  bool c = false;
};

// C's names that are C++'s keywords (`class`, `new`, `this`, `template`...): in a C file's tokens
// they are identifiers, which the converter renames (`class_`). A use of one of keywordMacros (a
// macro whose body is one keyword) is that keyword, which the converter writes in its place.
void cKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols,
                      const std::map<std::string, std::string>* keywordMacros = nullptr);
// C++'s names that are kpp's keywords, `when` (design.md 19): identifiers in a C++ file's tokens, which the converter
// renames (`when_`).
void cppKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols);
// C has no literal suffixes: a string's or a character's literal right before a name, `"member='"NAME"'"`, is the
// literal and then the name, a macro whose string the literal concatenates (SDL3's SDL_system_theme.c builds its D-Bus
// match rule so). kpp's lexer reads C++'s ud-suffix there, one token, so the conversion wrote the name as it stood, which
// kpp read as a suffix: `member=''`, silently, until 2026-12-03. Each such token is the literal and the name.
void cLiteralSuffixesAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols);
// The C import's (C headers' declarations, `extern "C" import`): such a name is a name with a `_` after it, the
// converter's spelling of a C file's, so that Xlib's `int class;` in Visual is `visual->class_` in kpp, converted or
// written.
void cImportKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols);

// A use of one of statementMacros (a C macro whose body is statements) where a statement stands, in a function's body,
// without a `;` after it: a `;` of no length after it, for the parse, which reads the use as a statement of its own (SDL_gpu.c's
// `if (debug) { CHECK_COMMAND_BUFFER }`, SDL_triangle.c's `TRIANGLE_BEGIN_LOOP { ... } TRIANGLE_END_LOOP`); the
// conversion writes the macro out, and nothing for the `;`. So does a use of one of functionStatementMacros (a function-like
// macro whose body is statements or declarations) at file scope, its name in capitals, before the next declaration without a
// `;`, which the parse would read as a macro before that declaration's type, the declaration starting at the use (a list of
// SDL_render_vulkan.c's `static PFN_##name name = NULL;` uses, VULKAN_FUNCTIONS(), before `typedef enum { ... }`).
void cStatementMacroEnds(std::vector<Token>& tokens, std::string_view text, const std::set<std::string>& statementMacros,
                         const std::set<std::string>& functionStatementMacros);

// Before the resolver indexes the inputs: marks what each source file declares for its translation unit alone as the file's
// private names (Decl::filePrivate), so that its code finds its own, as in C++, and no other file's code finds them
// (Converter/TranslationUnitNames.inl).
void markOwnNames(const std::vector<ConvertInput>& inputs, const SymbolTable& symbols);

// Writes one .kpp file per input (a header and its source of the same stem merged into one)
// under outDir, mirroring the paths below `roots`. A file of the same relative path under
// Where a text defines a macro: the text, by its index, and the ranges of it from each #define line of the name to the #undef
// line after it, to SIZE_MAX without one (cppSpecifierMacroNames' definers).
struct MacroDefinitions
{
  size_t text;
  std::vector<std::pair<size_t, size_t>> ranges;

  bool holdsAt(size_t offset) const
  {
    return std::any_of(ranges.begin(), ranges.end(), [&](const auto& range) { return range.first <= offset && offset < range.second; });
  }
};

// The preprocessor configuration of a conversion: which #if branches of each C++ file stay, as
// the game's FastDebug build selects them (convert.cpp, "the preprocessor configuration"), with the
// object-like macros a file defines and those the configured headers it includes leave defined.
// Built once from all the C++ inputs; the front end lexes the configured texts and the converter
// writes out the same branches.
class SourceConfiguration
{
public:
  // cSources: the inputs are C (kpp --c-sources), preprocessed as factorio-in-kpp builds a C
  // library (with overridesDir's defines.txt), and the parse sees through C's macros that are
  // nothing, one keyword or their argument (cKeywordMacros).
  // braceMacros (C++): the macros whose uses it writes out where they open or close braces at namespace scope, as C has
  // them there (cppBraceMacroNames, editedText), and with them those of its system headers' function-like macros of a
  // declared name (glibc's ElfW); codeBraceMacros, those of them it writes out in code alone (cppBraceMacroNames'
  // inCodeOnly).
  SourceConfiguration(const std::vector<std::filesystem::path>& paths, const std::vector<std::string_view>& texts,
                      const std::vector<std::filesystem::path>& roots, bool cSources = false,
                      const std::filesystem::path& overridesDir = {}, const std::set<std::string>* braceMacros = nullptr,
                      const std::set<std::string>* codeBraceMacros = nullptr);
  ~SourceConfiguration();
  // C++: writes out the uses of the program's macros in the statements that the front end's parse cannot read with them, as
  // C++ has them there, where it reads the statement so: `EIGEN_NOT_A_MACRO (x)` of a macro of nothing,
  // `static_cast<float *> POINTER_OFFSET(p, stride)`, a file's list of `ProcDef(voronoi);`. The conversion then converts the
  // code they make, as C++ compiles it. errorsIn gives the offsets of the parse's errors in a configured text; parallel
  // calls a body for each index below a count, on the driver's threads. Returns the files with such uses (editedText).
  std::vector<size_t> writeOutMacrosNotRead(const std::function<std::vector<uint32_t>(size_t file, const std::string&)>& errorsIn,
                                            const std::function<void(size_t, const std::function<void(size_t)>&)>& parallel);
  // C++: by file, the names of macros' that its configured text has where they are no macros, with the places where the file
  // defines them as such, none for a macro of other files alone. A file's own definitions hold from their #define lines to
  // the #undef; another file's (macros' second, of the files by their indexes) in the headers that its #include lines read
  // there, and one that it leaves defined in each file that C++ reads after it. `debug` is a function of OpenImageIO's
  // strutil.h, and a macro of nothing in OpenEXR's IexMathFpu.cpp; blenlib's templates have a parameter T, which Blender's
  // mball_tessellate.cc defines as 3 after its #include lines.
  std::vector<ParsedFile::MacroPlaces> macroPlaces(const std::map<std::string, std::vector<MacroDefinitions>, std::less<>>& macros,
                                                   const std::function<void(size_t, const std::function<void(size_t)>&)>& parallel) const;
  // File i's text with the uses of either kind written out, which the configuration preprocessed instead of texts[i]; null
  // where it wrote none out.
  const std::string* editedText(size_t i) const;
  // With cSources: the object-like macros whose body is one keyword (zutil.h's `#define local
  // static`), by name: their uses lex as that keyword (cKeywordsAsNames).
  const std::map<std::string, std::string>& cKeywordMacros() const;
  // With cSources: the object-like macros whose body is statements, by name (CMacros::statement, cStatementMacroEnds).
  const std::set<std::string>& cStatementMacros() const;
  // With cSources: the function-like macros whose body is statements or declarations, by name (CMacros::functionStatement).
  const std::set<std::string>& cFunctionStatementMacros() const;
  // File i's text with the #if branches the configuration drops, and every conditional directive
  // line, blanked (newlines and offsets kept), so that the front end parses the branches that are
  // written out.
  const std::string& configuredText(size_t i) const;

  struct Impl;
  std::unique_ptr<Impl> impl;
};

// overridesDir replaces the generated one: the hand-written conversion of what the tool cannot
// do. `configuration` is the one the front end lexed the inputs with. Returns the conversion report.
// libraryDir is the standard library's directory: a source file's static function named as one of
// its free functions gets another name (kpp's top-level names are the program's and the library's).
std::string convertToKpp(const std::vector<ConvertInput>& inputs, GlobalScope& global, SymbolTable& symbols,
                         const std::vector<std::filesystem::path>& roots, const std::filesystem::path& outDir,
                         const std::filesystem::path& overridesDir = {}, const SourceConfiguration* configuration = nullptr,
                         const std::filesystem::path& libraryDir = {}, const std::filesystem::path& baseDir = {});
// kpp --convert-library NAME DIR (design.md 16): the program uses the scoped library NAME, converted
// into DIR. Its names (the top-level declarations of DIR's .kpp files that are not private) are
// written qualified in the converted program, zstd::ZSTD_compress, and an include of its headers
// (zstd/zstd.h) imports nothing.
void setConvertLibraries(std::vector<std::pair<std::string, std::filesystem::path>> libraries);
// overridesDir's source-edits.txt (Converter/SourceEdits.inl): hand edits of the C++ inputs' texts
// (paths[i]'s text is *texts[i]), made before anything reads them. Returns the errors, empty if none.
std::string applyConvertSourceEdits(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                    const std::vector<std::string*>& texts);
// overridesDir's in-place-includes.txt (Converter/SourceEdits.inl): the headers a C++ input includes as its own
// code, written in place of its #include of them (found among the inputs, else below convertBase), after the
// source edits. Returns the errors, empty if none.
std::string applyConvertInPlaceIncludes(const std::filesystem::path& overridesDir, const std::filesystem::path& convertBase,
                                        const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts);
// The literals and names of an input's directives that go over line ends each on one line, with the text that C (c) or C++
// reads there (Converter/SourceEdits.inl), before anything reads the directives.
void joinDirectiveLiterals(std::string& text, bool c);
// The `#`s that start a line and the `/*`s of a C++ input's raw string literals marked as their text
// (Converter/SourceEdits.inl), before anything reads them as directives and comments; the files are written without the marks.
void markRawStrings(std::string& text);
// C11's _Static_assert in a C input's text spelled static_assert (Converter/SourceEdits.inl), before anything reads it.
// Returns how many it spelled so.
int spellCStaticAsserts(std::string& text);
// Clang's nullability qualifiers (_Nonnull, _Nullable, ...) in a C++ input's text erased (Converter/SourceEdits.inl),
// before anything reads it. Returns how many it erased.
int eraseNullabilityQualifiers(std::string& text);
// The macros a C library's recipe names (overridesDir's written-out-macros.txt: OpenSSL's STACK_OF), written out at each
// use in its inputs' texts before anything reads them, as C expands them (Converter/SourceEdits.inl). Returns the errors,
// empty if none; written counts the uses it wrote out.
std::string writeOutCListedMacros(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                  const std::vector<std::string*>& texts, int& written);
// A C library's function-like macros whose expansion defines functions, written out where it uses them (SDL_egl_c.h's
// SDL_EGL_CreateContext_impl(KMSDRM)), in its inputs' texts before anything reads them (Converter/SourceEdits.inl).
// Returns how many uses it wrote out.
int writeOutCFunctionMacros(const std::vector<std::string*>& texts);
// And its function-like macros used as statements, written out where it uses them (SDL_gpu_vulkan.c's TRACK_RESOURCE)
// where the definition C reads there is known. Returns how many uses it wrote out.
int writeOutCStatementMacros(const std::vector<std::string*>& texts);
// C++: the uses of the object-like macros that open or close namespaces (audaspace's `#define AUD_NAMESPACE_BEGIN
// namespace aud {`, Cycles' -D flag CCL_NAMESPACE_BEGIN) written out in the texts before anything reads them, so that the
// conversion's parse reads the namespace (Converter/SourceEdits.inl). Returns how many uses it wrote out.
int writeOutNamespaceMacros(const std::vector<std::string*>& texts);
// And the uses of the object-like macros that are a namespace's name (glog's and gflags' MUTEX_NAMESPACE, gflags'
// `#define GFLAGS_NAMESPACE google`), after `namespace` and before `::`, as the definition each text reads there gives them,
// by the #include lines of the texts (paths, each text's) (Converter/SourceEdits.inl). Returns how many it wrote out.
int writeOutNamespaceNameMacros(const std::vector<std::string*>& texts, const std::vector<std::filesystem::path>& paths);
// C++: the object-like macros whose text, in one of the texts' definitions at least, opens or closes braces it does not
// close or open (Blender's MaterialX node macros), or names such a macro: those SourceConfiguration writes out at their
// uses as C has them there (Converter/SourceEdits.inl).
// inCodeOnly: those of them whose uses it writes out in code alone, macros of statements, of initializer items that carry
// their own comma and of an `if`'s head (Bullet's DBVT_CHECKTYPE, Blender's V3D_S3D_CAMERA_LEFT, Cycles'
// IF_KERNEL_NODES_FEATURE), and those that name them.
std::set<std::string> cppBraceMacroNames(const std::vector<std::string*>& texts, std::set<std::string>* inCodeOnly = nullptr);
// And the uses of the object-like macros that are a statement's heads (Blender's `#define LOOP_POINTS for (p = 0, ...)`,
// used as `LOOP_POINTS { ... }`), written out in the texts before anything reads them. Returns how many it wrote out.
int writeOutStatementHeadMacros(const std::vector<std::string*>& texts);
// And the headers that every #include line of them reads inside one namespace (glog's log_severity.h, which logging.h
// and raw_logging.h include inside `namespace google {`), written inside it in their texts (paths[i]'s text is
// *texts[i]), so that the conversion declares their names there, as C++ does; and those that every one reads inside
// `extern "C" {` (a C library's curve_fit_nd.h) inside that. Returns how many headers it wrote so.
int writeHeadersInTheirIncludersBlocks(const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts);
// The macros of the headers overridesDir's expand-macros.txt names `written-out HEADER` (the conversion's own: Blender's
// fork's Python macros, `PyObject_HEAD`, `Py_RETURN_NONE`), written out in the texts (paths[i]'s text is *texts[i])
// wherever they use them, as the preprocessor writes them, before anything reads them, so that the conversion's parse
// reads the code they make (Converter/SourceEdits.inl). Returns the errors, empty if none.
std::string writeOutHeaderMacros(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                 const std::vector<std::string*>& texts);
// The build's predefined macros, its -D flags among them, as #define lines (Converter/SourceEdits.inl): a text for
// cppSpecifierMacroNames beside the configured ones, which leave out a header's definition of a macro the build predefines.
std::string convertPredefinedMacroText();
// C++: the object-like macros whose every definition in the texts is specifier words (Cycles' `#define ccl_device static
// inline`), nothing, or such macros, for the parse to take as macros whatever their case (Converter/SourceEdits.inl);
// the texts are those the parse reads, as the configuration leaves them, whose dropped branches define nothing;
// with specializations, those of them whose every definition begins with `template<>`, for the parse to read as that header;
// with nothingFunctions, the function-like macros whose every definition is nothing, for the parse to pass over with their
// arguments where it passes over a macro of specifier words; with values, the object-like macros whose every definition
// begins as no type does, which begin no parameter; with definers, where the texts define each.
std::set<std::string, std::less<>> cppSpecifierMacroNames(const std::vector<std::string*>& texts,
                                                          std::set<std::string, std::less<>>* specializations = nullptr,
                                                          std::set<std::string, std::less<>>* nothingFunctions = nullptr,
                                                          std::set<std::string, std::less<>>* values = nullptr,
                                                          std::map<std::string, std::vector<MacroDefinitions>, std::less<>>* definers = nullptr);
// And the declarations its function-like macros make at file scope where its texts as the configuration preprocesses
// them use them (SDL_x11dyn.h's SDL_X11_SYM, `typedef rc(*SDL_DYNX11FN_##fn) params; extern SDL_DYNX11FN_##fn
// X11_##fn;`): for each text, the expansion of each such use that is a typedef or an extern declaration, for
// convertToKpp to parse (Converter/SourceEdits.inl). wordsOf has each text's system headers' macros of type words and
// their words (X11's Bool), emptyMacros the library's macros that are nothing (SDL's SDLCALL).
std::vector<std::vector<std::string>> cFileScopeMacroDeclarations(const std::vector<const std::string*>& texts,
                                                                  const std::vector<std::map<std::string, std::string>>& wordsOf,
                                                                  const std::set<std::string>& emptyMacros);
// C++: the declarations a text's function-like macros make where the text uses them at a namespace's scope (Eigen's
// `EIGEN_MAKE_TYPEDEFS_ALL_SIZES(double, d)` in namespace Eigen, declaring Matrix2d, Matrix3d...), which the parse reads
// as no declaration: each use's namespace, as its ScopeNames key (empty: the global namespace), and its expansion, for
// convertToKpp to parse (Converter/SourceEdits.inl).
std::vector<std::pair<std::string, std::string>> cppNamespaceMacroDeclarations(const std::string& text);
// The configuration a conversion preprocesses the game as (kpp --convert-release): Release's
// defines (NDEBUG) instead of FastDebug's; and whether it marks each #if group (--convert-marks), for
// convertMerge. Set before the configuration is built.
void setConvertRelease();
// kpp --convert-final: FinalRelease's (Release's with FINAL_RELEASE, PACKAGED_BUILD and ALL_IN_ONE).
void setConvertFinal();
void setConvertMarks();
// kpp --convert-native-tests: the game's UnitTest++ tests as kpp's suites, tests and checks (design.md 8.7).
void setConvertNativeTests();
// kpp --convert-platform windows|linux|freebsd|mac: the platform the game is preprocessed for (Windows' defines
// and MSVC's predefines, or Linux's and those --convert-predefines FILE gives, clang's `-dM -E`
// output; with windows the file's are another compiler's for MSVC's). FreeBSD and macOS (mac) take
// Linux's defines with their own C headers' macros. False for another name.
bool setConvertPlatform(const std::string& platform);
// kpp --convert-predefines FILE: a program's build, the file's predefines alone (clang's `-dM -E` output and the
// build's -D flags), with none of the game's defines, unless --convert-game-defines (setConvertGameDefines) asks for
// them: the game's own conversions, whose file is clang's alone. False for an unreadable file.
bool setConvertPredefines(const std::filesystem::path& file);
// Whether the predefines (setConvertPredefines) define __CHAR_UNSIGNED__: a build with -funsigned-char, whose plain char
// is unsigned where kpp's is signed, so that the conversion warns where that changes a result (--char-sign-warnings).
bool convertCharUnsigned();
void setConvertGameDefines();
// kpp --convert-fmt-version MAJOR: the major version of the program's {fmt}, 11 or later, which a converted text field's
// precision follows: {fmt} 11 cuts a text to that many code points, 12 to that many display columns. Without it such a
// field is not written (its call stays as it is, an error). False for another value.
bool setConvertFmtVersion(const std::string& version);
// kpp --convert-define NAME / --convert-undefine NAME: the build preprocessed with NAME defined (empty) or
// not, a variant of the game's build (STEAM, DEMO, HEADLESS, DISABLE_UPDATER; SPACE_AGE undefined for the
// vanilla build), for --convert-merge-flag. UNICODE makes the build a wide one, as Unreal Engine's: Windows' functions
// with an A and a W form are written W (useTheBuildsWindowsNames), where the game's narrow build has A. False for a
// name that is no identifier.
bool setConvertDefine(const std::string& name, bool defined);
// kpp --convert-merge-platform WINDOWS LINUX OUT: one configuration's marked Windows and Linux
// conversions made one, each #if group whose two texts differ chosen by config::platform, its marks
// kept for convertMerge, which makes the configurations one after; a file of one platform alone
// starts `requires config::platform == Platform::X;`. Returns 1 when they differ outside a group.
int convertMergePlatform(const std::filesystem::path& windowsDir, const std::filesystem::path& linuxDir, const std::filesystem::path& outDir,
                         const std::string& firstPlatforms = "Windows", const std::string& secondPlatforms = "Linux");
// kpp --convert-merge-flag OFF ON OUT CONDITION: two conversions of the game's builds that differ by a
// variant (--convert-define STEAM; the first's builds with the config constant CONDITION false, the
// second's with it true, `config::steam`) made one as convertMergePlatform makes two platforms: each
// #if group whose texts differ chosen by CONDITION, the marks kept (design.md 12).
int convertMergeFlag(const std::filesystem::path& offDir, const std::filesystem::path& onDir, const std::filesystem::path& outDir, const std::string& condition);
// kpp --convert-this-reference DIR...: `this` as a reference (design.md 23d) in the .kpp files below each directory.
int convertThisReference(const std::vector<std::filesystem::path>& directories);
// kpp --convert-style PATH...: the code style a conversion's .kpp files are written in (its long lines split, its
// one-liners and empty lines, StyleEmptyLines.inl) on each .kpp file given and those below each directory given.
int convertStyle(const std::vector<std::filesystem::path>& paths);
// kpp --convert-merge DEBUG RELEASE OUT: the two configurations' marked conversions made one into
// OUT, each #if group whose texts differ written as `if constexpr (config::debug)` (design.md 12).
// Returns 1 when they differ where no group can say so (reported, with the debug text written).
// choicesFile lists the groups no `if constexpr` can choose between, each taken from one
// configuration: `FILE GROUP debug|release  why` (programs/factorio/overrides/configuration-choices.txt).
// finalDir, when given, is the FinalRelease conversion (--convert-final): a group whose final text
// alone differs is written with config::finalRelease, and one whose three texts all differ is a
// problem.
int convertMerge(const std::filesystem::path& debugDir, const std::filesystem::path& releaseDir, const std::filesystem::path& outDir,
                 const std::filesystem::path& choicesFile = {}, const std::filesystem::path& finalDir = {});

// The errors the last convertToKpp found that leave its output wrong, which it printed: C, an #if
// name that nothing defines and the library's c-libraries\NAME\undefined.txt does not list. kpp
// exits 1.
int convertErrorCount();
