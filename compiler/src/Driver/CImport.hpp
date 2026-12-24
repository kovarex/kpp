// The driver: the C import: `extern "C" import` headers preprocessed by clang, their macros'
// constants, the library's functions left out; the declarations, in namespace driver (Driver.hpp
// includes this), the definitions in CImport.cpp (main.cpp split, stage 2, 2026-11-05, moved
// without a change).
  std::string readWholeFile(const std::filesystem::path& path);


  // The files a make-style dependency list (clang's -MD) names after its target: words split at
  // unescaped blanks, `\` before a newline continuing the line, `\ ` a blank in a path.
  std::vector<std::string> makeDependencies(const std::string& text);


  // "size time path" of a file, what a cached import remembers of each header it read.
  std::string fileStamp(const std::string& path);


  // Writes the stamps of the headers a dependency list names, one per line; false when there is no
  // list or a header cannot be stamped (no stamps: the import is never taken for a hit).
  bool writeHeaderStamps(const std::string& makeDeps, const std::filesystem::path& source, const std::filesystem::path& out);


  // Whether every header a cached import's stamps name still has its size and time.
  bool headersUnchanged(const std::filesystem::path& stampsPath);


  // The bodies of the object-like macros that call function-like ones (SDL3's
  // `SDL_WINDOW_FULLSCREEN SDL_UINT64_C(0x0000000000000001)`, windows.h's `E_FAIL
  // _HRESULT_TYPEDEF_(0x80004005L)`), expanded by clang: each such name on a line of its own after
  // the headers, behind a numbered marker. Name -> expansion.
  std::map<std::string, std::string> expandMacroCalls(const std::string& defines, const std::string& wrapper, const std::filesystem::path& source,
                                                      const std::string& clang, const std::string& includeArgs);


  // The names the preprocessed headers declare with typedef: in each `typedef ...;`, a name before a
  // ',', ';' or '[' outside parentheses and braces (`typedef unsigned long u_long;`, `} NAME, *PNAME;`),
  // or after a '*' and before a ')' in one level of parentheses (`typedef void (*NAME)(int);`).
  std::set<std::string> typedefNames(const std::string& text);


  // The names the preprocessed headers declare as functions or enumerators, which an object-like
  // macro may alias (`#define res_ninit __res_ninit`); the functions alone also in *functions, and the variables, which
  // a macro may name too (libepoxy's `#define glBindBuffer epoxy_glBindBuffer`), in *variables.
  std::set<std::string> valueNames(const std::string& text, std::set<std::string>* functions = nullptr,
                                   std::set<std::string>* variables = nullptr);


  // The names the headers declare and then make a macro of another declared name of the same kind,
  // a type's or a function's (tlhelp32.h under UNICODE: `#define PROCESSENTRY32 PROCESSENTRY32W`
  // after its ANSI PROCESSENTRY32), mean what C reads after the macro: each is renamed in the
  // preprocessed text, where it is the declaration before the macro, to NAME__before_its_macro (a
  // function keeping its symbol, symbolPrefix and NAME, the target's C symbol: macOS's `_`), and the
  // macro's meaning takes the name. Returns the typedefs that give each type's name its macro's type;
  // a function's name, in renamedFunctions, is macroConstants' constant of its macro's function.
  std::string renameNamesBeforeTheirMacros(std::string& text, const std::string& defines, const std::string& symbolPrefix,
                                           std::set<std::string>& renamedFunctions);


  // Turns `#define NAME body` lines (clang -dM output) into kpp constant declarations where the
  // body looks like a constant: numbers, string literals, operators, parentheses and names (other
  // macros', type words, and the typedefs of the headers: `(u_long)0x00000000`). A body that calls
  // function-like macros is taken as clang expanded it (expansions). A name of renamedFunctions is a
  // constant of its macro's function, an internal one (`__setusermatherr`) too. A macro of a variable's name (one that
  // valueNames finds) is a reference to the variable.
  std::string macroConstants(const std::string& defines, const std::map<std::string, std::string>& expansions, const std::set<std::string>& typedefs,
                             const std::set<std::string>& values, const std::set<std::string>& tags,
                             const std::set<std::string>& renamedFunctions, const std::set<std::string>& variables);
  // The tags of the structs and unions that the preprocessed headers define (`struct v4l2_buffer {`), whose size an
  // object-like macro may take (`sizeof(struct v4l2_buffer)`); a tag that they only declare (`struct v4l2_buffer;`) is none.
  std::set<std::string> tagNames(const std::string& text);
  // MinGW-w64's setjmp, a function-like macro (setjmp.h on x64: `#define setjmp(BUF) _setjmp((BUF), __builtin_frame_address
  // (0))`, its _setjmp the UCRT's __intrinsic_setjmpex; setjmpex.h's setjmp and setjmpex of _setjmpex alike), which the
  // import takes no other function-like macro as: declared as the function it calls, of one parameter, `int setjmp(jmp_buf)
  // __asm__("__intrinsic_setjmpex")` returning twice, whose call passes the caller's frame as MSVC's _setjmp's does (codegen's
  // takesCallersFrame), and so as the macro does. Any other form (a NULL frame, without SEH) leaves it undeclared. For a
  // Windows target; functions and typedefs are valueNames' and typedefNames' of the preprocessed headers.
  std::string windowsSetjmpMacros(const std::string& defines, const std::set<std::string>& functions, const std::set<std::string>& typedefs);


  // Lexes one large text on several threads: the C import, 10 MB of preprocessed headers (the
  // Factorio build's), took 0.3 to 0.6 s on one thread, most of the import. The pieces end at
  // line ends with no continuation (no token of the preprocessed text spans one) and each is
  // lexed from a copy with its own terminator; the tokens are those of one lex of the whole.
  LexResult lexInChunks(std::string_view text, SymbolTable& symbols, unsigned threads);


  // Collects `extern "C" import "header";` declarations, preprocesses the headers with clang
  // once (cached by content hash in the temp directory) and parses the result as one more file.
  // An imported C text for a target other than Windows: its va_list (clang's __builtin_va_list) is
  // the target's. SysV x86-64's is an array of one register save area (`__va_list_tag[1]`, 24 bytes),
  // which C passes on as a pointer to it; Linux's AAPCS64's a struct of 32 bytes (__stack, __gr_top,
  // __vr_top, __gr_offs, __vr_offs); Apple's arm64's a char*, as Windows' (the resolver's
  // __builtin_va_list), which is left as it is.
  std::string vaListForSysV(const std::string& text, bool aapcs64 = false);


  // The toolchain an import is made with, for its cache key: clang's version, the target triple and
  // _MSC_VER it gives, and the directories its `#include <...>` searches. clang picks the MSVC and
  // the Windows SDK from the environment (INCLUDE and the rest under VsDevCmd, else the newest Visual
  // Studio with MSVC: installing another one changes them), and _MSC_VER from that MSVC: under 14.44's
  // (1944) the UCRT's time.h defines time() and localtime() `static __inline`, under 14.51's not
  // (corecrt.h's _STATIC_INLINE_UCRT_FUNCTIONS), from the same header files.
  std::string clangToolchain(const std::string& clang, const std::string& includeArgs);


  // The target flags and include directories of an import's clang command line: the options' alone.
  std::string importIncludeArgs(const Options& options);


  // clangToolchain's answer asked for early. clang's own process takes 60 ms, which the import spent
  // after the sources were parsed, with nothing else running. Made once the sources are read, this asks
  // beside their lexing and parsing, on a thread of its own, when one of the sources has an import
  // (`extern "C" import`, looked for on that thread: a program without one starts no clang).
  // importCHeaders takes the answer. The sources stay as they are until take() or the destructor.
  struct ImportToolchain
  {
    ImportToolchain(const std::vector<SourceFile>& files, const Options& options);
    ~ImportToolchain();
    ImportToolchain(const ImportToolchain&) = delete;
    ImportToolchain& operator=(const ImportToolchain&) = delete;
    // Waits for the thread; whether clang was asked, and the three below are importCHeaders' own.
    bool take();

    std::string clang;       // platformClangPath()
    std::string includeArgs; // importIncludeArgs(options)
    std::string toolchain;   // clangToolchain(clang, includeArgs)

  private:
    std::thread thread;
    bool asked = false; // (the thread's, read after it is joined)
  };


  // A large program's C import, made beside the lexing and the parsing of its own files on a thread of its own: the one its last
  // build took, which a note in the import cache names, read from the cache, lexed and parsed. importCHeaders works out which import
  // this build's is, as ever, and takes this one if it is the same. Until 2026-12-29 all of it came after the parse, on one thread:
  // 0.14 s of a program of 4,600 files whose headers declare 93,000 names.
  struct EarlyImport
  {
    // (tag: importCHeaders')
    EarlyImport(const std::vector<SourceFile>& files, const Options& options, SymbolTable& symbols, uint32_t tag);
    ~EarlyImport();
    EarlyImport(const EarlyImport&) = delete;
    EarlyImport& operator=(const EarlyImport&) = delete;
    // Waits for the thread; whether it made the cache's import of this key, its headers unchanged, as the program's file number index.
    bool take(const std::string& key, size_t index);
    // The program's import is the key's: noted for its next build.
    void note(const std::string& key) const;

    SourceFile source;
    LexResult lexed;
    std::unique_ptr<ParsedFile> parsed; // null: the thread made none

  private:
    std::filesystem::path notedIn; // empty for a small program: its import is nothing to wait for, and its note one more file
    std::string noted;             // the key that the note names
    std::thread thread;
  };


  // Whether two types are written alike: the same builtin type, the same name (no template
  // arguments), or const, volatile and pointers to such (sameWrittenType's whole rule: any other form
  // is another type here).
  bool sameWrittenType(const Type* a, const Type* b);


  // The imported C functions that the standard library defines at global scope as functions of its
  // own, with the same name and parameter types, are left out of the import (C's decision,
  // 2026-11-05): the library's is the function a call finds. glibc's math.h declares the BSD functions
  // `int isinf(double)` and `int isnan(double)` that C99's macros replaced, beside the library's
  // `bool isinf(double)`, and every call of one was ambiguous, the library's own isfinite's included.
  // No rename and no fallback: a C function whose parameters differ, or are written another way (a
  // typedef the library does not write), stays, and an ambiguity left is the program's error. The
  // library's own `extern "C"` declarations of C functions (`extern "C" double sqrt(double)`) are the
  // same functions, no clash, and leave nothing out; nor does a library function that may not exist (a
  // `when`, or private to its file). One that the library defines in std, of std's names (getenv on
  // Windows, FilesWindows.kpp, which reads the wide environment into UTF-8), is no name of the code
  // outside std: the import declares it at global scope in place of C's, as `using std::getenv;` would,
  // and a C call of it, `getenv(name)` or `::getenv(name)`, is the library's too (OpenSSL's
  // crypto/getenv.c was "'getenv' is not declared" on Windows). The names left out, sorted, in names.
  size_t leaveOutLibraryFunctions(std::vector<std::unique_ptr<ParsedFile>>& parsed, ParsedFile& imported, const SymbolTable& symbols,
                                  std::vector<std::string>& names);


  // (early: the toolchain asked for beside the lexing and the parsing, or null; beside: the import made there, or null; tag: what names
  // the import's nameless declarations, ParsedFile::lambdaTag)
  void importCHeaders(std::vector<SourceFile>& files, std::vector<LexResult>& lexed, std::vector<std::unique_ptr<ParsedFile>>& parsed,
                      SymbolTable& symbols, const Options& options, ImportToolchain* early, EarlyImport* beside, uint32_t tag);
