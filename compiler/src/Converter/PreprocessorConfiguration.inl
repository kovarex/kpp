// PreprocessorConfiguration.inl: the C libraries' macro tables, text helpers and the build's defines.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // C's macros the parse of C sources sees through (SourceConfiguration with cSources): those whose
  // body is nothing (zconf.h's FAR and ZEXPORT, z_const without ZLIB_CONST), one keyword (zutil.h's
  // `#define local static`, ZEXTERN's extern) or their one argument (`#define OF(args) args`), as
  // the active #defines of every input have them (a name defined two ways is none of them).
  struct CMacros
  {
    std::set<std::string> empty;
    std::map<std::string, std::string> keyword;
    std::set<std::string> identity;
    std::set<std::string> emptyCall; // function-like with no body (zutil.h's Assert(cond,msg), Tracev(x))
    // function-like whose body is its other arguments in parentheses: trio's K&R-or-ANSI parameter
    // lists, `#define TRIO_ARGS2(list,a1,a2) (a1,a2)` used as `f TRIO_ARGS2((format, args), char
    // *format, va_list args)`, and the names that are another name for one (TRIO_VARGS2)
    std::set<std::string> dropFirst;
    // function-like whose body is one of its arguments, by index, also through an identity macro:
    // trio.h's `#define TRIO_PROTO_SCANF(x,a) TRIO_PROTO(x)` keeps argument 0
    std::map<std::string, size_t> keepArgument;
    // function-like whose body is one of its arguments in parentheses, after a cast to a type or not: libpng's C
    // definitions of its static_casts, `#define png_voidcast(type, value) (value)`, `#define png_aligncast(type, value)
    // ((void*)(value))`; the argument's index and the cast, `(void*)` (or nothing)
    std::map<std::string, std::pair<size_t, std::string>> keepParenthesizedArgument;
    // function-like whose expansion declares: storage words, then its arguments in their order, any of them in
    // parentheses, with its other arguments left out or attributes before them (libpng's `#define PNG_FUNCTION(type,
    // name, args, attributes) attributes type name args`, PNG_INTERNAL_FUNCTION's `extern` before it, PNG_EXPORT's
    // `extern type (name) args`, PNG_CALLBACK's `type (PNGCBAPI name) args`): the storage words, the arguments kept in
    // their order (each whether in parentheses) and those a use must give attributes or nothing for (attributeOnly), as
    // the preprocessor writes out the expansion with other macros (cDeclarationMacros)
    struct Declaration
    {
      std::string storage;
      std::vector<std::pair<size_t, bool>> kept;
      std::vector<size_t> attributes;
    };
    std::map<std::string, Declaration> declaration;
    // object-like each of whose definitions expands to GCC's or MSVC's attributes that lay nothing out (attributesOnly), or
    // to nothing (libpng's PNG_NORETURN, PNG_ALLOCATED, PNG_EMPTY, PNG_DEPRECATED)
    std::set<std::string> attributeOnly;
    // object-like each of whose definitions is attributes that lay nothing out, or nothing, and one of them GCC's or MSVC's
    // noreturn (libpng's PNG_NORETURN, `__attribute__((__noreturn__))` in pngconf.h, under an #ifndef before its fallback
    // of nothing; SDL's SDL_NORETURN): kpp's [[noreturn]], written at its uses and for a declaration macro's attributes
    // (CMacros::declaration). Dropped with the others until 2026-12-03, when png_error, [[noreturn]] in png.h's import,
    // reached its end through png_default_error, written without it: an error since a definition beside private names
    // takes its declaration's [[noreturn]].
    std::set<std::string> noreturn;
    // object-like whose body is a `*` among empty macros and calling conventions: glad.h's
    // `#define APIENTRYP APIENTRY *` in `typedef void (APIENTRYP PFNGLCLEARPROC)(GLbitfield mask);`
    std::set<std::string> pointer;
    // object-like whose body is storage words only, other macros of them and attributes resolved:
    // zstd's `#define MEM_STATIC static __inline`, `FORCE_INLINE_TEMPLATE static INLINE_KEYWORD
    // FORCE_INLINE_ATTR`; the words, normalized (`static inline`)
    std::map<std::string, std::string> storage;
    // object-like whose body is a multiplication by a parenthesized constant, used after a number:
    // zstd's `#define KB *(1 <<10)` in `16 KB`; the body
    std::map<std::string, std::string> postfix;
    // object-like whose body is a signed integer, which after a number is a subtraction or an addition: curl's parsedate.c,
    // `#define tDAYZONE -60` in `{"BST", 0 tDAYZONE}`; the body
    std::map<std::string, std::string> signedNumber;
    // function-like of one parameter whose body is `*`s and the parameter, used in a declarator: curl's curl_ntlm_core.c,
    // `#define DESKEYARG(x) *x` in `DES_key_schedule DESKEYARG(ks)`; the `*`s
    std::map<std::string, std::string> pointerTo;
    // object-like whose body is attributes, other macros of them resolved, one of which lays something out (GCC's
    // packed, aligned, mode and vector_size, MSVC's align): curl's smb.h, `#define PACK __attribute__((packed))` in
    // `struct smb_header { ... } PACK;`; those attributes, as one text without spaces, which the conversion writes at
    // its uses as kpp reads them as C does (an empty macro's dropped them: smb_header was C's size unpacked). A macro of
    // storage words and such attributes has them after its words (storage).
    std::map<std::string, std::string> layoutAttributes;
    // object-like whose body is statements, used as one without a `;` after it (cStatementMacroEnds): SDL_gpu.c's
    // `#define CHECK_COMMAND_BUFFER if (...) { ...; return; }` in `if (debug) { CHECK_COMMAND_BUFFER }`, SDL_stretch.c's
    // BILINEAR___START, whose declarations and statements open a function, SDL_triangle.c's TRIANGLE_BEGIN_LOOP and
    // TRIANGLE_END_LOOP, whose braces open and close the loops around a block; a body that ends in uses of function-like
    // macros whose bodies are statements too (yuv_rgb_sse_func.h's PACK_PIXEL). Each object-like definition of the name is
    // such a body or nothing (a function-like one, whose uses a `(` follows, may be beside them: yuv_rgb_std_func.h's
    // PACK_PIXEL(rgb_ptr)).
    std::set<std::string> statement;
    // function-like whose body ends a statement or declaration, a `;` or a block's `}` last, uses of such macros in it
    // too (each definition of the name such a body or nothing): SDL_render_vulkan.c's `#define VULKAN_GLOBAL_FUNCTION(name)
    // static PFN_##name name = NULL;`, where its other definitions load the function, and VULKAN_FUNCTIONS(), whose body
    // is uses of it; one used at file scope without a `;` ends before the next declaration for the parse
    // (cStatementMacroEnds)
    std::set<std::string> functionStatement;
  };

  // Default arguments of a function's parameters, by index, as source text: carried from a
  // header declaration to the definition that replaces it in the converted file.
  using CarriedDefaults = std::map<FunctionDecl*, std::vector<std::pair<size_t, std::string>>>;
  // A template's default argument carried from a declaration that goes to its definition: the parameter's index, its
  // text as the declaration's file writes it (std:: names mapped), and that file with the text's place in it, where the
  // definition's file is that one and the token pass's conversion of the text is taken instead (FileConverter's
  // sameFileTemplateDefaults). Its names that no `::` or `.` qualifies, each with its place in the text and in that file,
  // the input of the index `input`, for the scope C++ finds it in there (carryTemplateDefault).
  struct CarriedTemplateDefault
  {
    struct Name
    {
      std::string name;
      size_t at = 0;
      uint32_t offset = 0;
    };
    size_t index = 0;
    std::string text;
    const ParsedFile* file = nullptr;
    uint32_t begin = 0, end = 0;
    size_t input = 0;
    std::vector<Name> names;
  };
  // A template's definition -> the defaults its declarations give (`template<class K, class V, class Comp =
  // std::less<K>> class FlatMap;` in FlatMapForwards.hpp, a function template's declaration before its definition).
  using CarriedTemplateDefaults = std::map<Decl*, std::vector<CarriedTemplateDefault>>;
  // The names each namespace and class of the program declares directly (`NoiseExpressions::` ->
  // {"String", ...}; a class's own name included, as C++ injects it), by the scope's qualified name
  // and `::`: a library name written into such a scope has to be `::String`.
  using ScopeNames = std::map<std::string, std::set<std::string>>;
  // The namespaces each namespace's using-directives nominate, by ScopeNames keys (`UE::Geometry::` ->
  // {"UE::Math::"}, Unreal's GeometryCore): a name that a directive naming the first finds may be the second's
  // ([namespace.udir] 4: the directives of a directive's namespace come with it).
  using NamespaceDirectives = std::map<std::string, std::set<std::string>>;
  // The files that write each of them: the namespace that has it and the one that it names.
  using NamespaceDirectiveFiles = std::map<std::pair<std::string, std::string>, std::vector<uint32_t>>;
  // What a header's `using namespace std;` (all) or `using std::NAME;`s (names; `using ::int64_t;` too) outside functions and
  // classes bring into the namespace they are written in (key, a ScopeNames key; "" the global one), where C++ finds the
  // library's names bare in every file that includes the header (FileConverter::stdFoundBare), and qualified with that
  // namespace's name (FileConverter::stdFoundQualified); visible is the key without its inline namespaces, as a qualified
  // name outside them names the namespace (toml11's `toml::cxx::` for "toml::toml11_4_4_0::cxx::").
  struct StdNamesFound
  {
    std::string key;
    bool all = false;
    std::set<std::string> names;
    std::string visible;
  };

  // The index of the `,` or `)` that ends the parameter (or default argument) starting at token,
  // skipping nested brackets; UINT32_MAX when a `;` or the end comes first.
  uint32_t parameterEndIn(const std::vector<Token>& toks, uint32_t token)
  {
    int depth = 0;
    for (uint32_t i = token; i < toks.size(); ++i)
    {
      const Token& t = toks[i];
      if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace) || t.is(P::Less))
        ++depth;
      else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace) || t.is(P::Greater))
      {
        if (depth == 0)
          return t.is(P::RParen) ? i : UINT32_MAX;
        --depth;
      }
      else if (t.is(P::Shr))
        depth -= 2;
      else if (t.is(P::Comma) && depth == 0)
        return i;
      else if (t.is(P::Semi) || t.getKind() == TokenKind::End)
        return UINT32_MAX;
    }
    return UINT32_MAX;
  }

  // The `=` of the default argument that a parameter's own text gives (toks: the tokens of its file), and the `,` or `)`
  // that ends the parameter; UINT32_MAX for both when its text gives none. (ParamDecl::defaultValue is not that: the
  // front end gives a parameter the default of another declaration of its function, as a member function's declaration
  // in its class has the default that only its definition outside the class writes.)
  std::pair<uint32_t, uint32_t> writtenDefaultIn(const std::vector<Token>& toks, const Decl* param)
  {
    uint32_t end = parameterEndIn(toks, param->token);
    if (end == UINT32_MAX)
      return {UINT32_MAX, UINT32_MAX};
    int depth = 0;
    for (uint32_t k = param->token; k < end; ++k)
      if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
        ++depth;
      else if (toks[k].is(P::RParen) || toks[k].is(P::RBracket) || toks[k].is(P::RBrace))
        --depth;
      else if (toks[k].is(P::Assign) && depth == 0)
        return {k, end};
    return {UINT32_MAX, UINT32_MAX};
  }

  // Whether this declaration of the function writes a default argument for its parameter i.
  bool writesDefault(const FunctionDecl* f, size_t i)
  {
    return f->file && f->file->tokens && i < f->params.size() && writtenDefaultIn(*f->file->tokens, f->params[i]).first != UINT32_MAX;
  }

  // How many arguments a call of the function gives at least, with the default arguments that these declarations of it write
  // together, and at most.
  std::pair<size_t, size_t> argumentCounts(std::initializer_list<const FunctionDecl*> declarations)
  {
    const FunctionDecl* f = *declarations.begin();
    size_t least = 0;
    for (size_t i = 0; i < f->params.size(); ++i)
    {
      if (static_cast<const ParamDecl*>(f->params[i])->isPack)
        return {least, SIZE_MAX};
      bool given = false;
      for (const FunctionDecl* d : declarations)
        given = given || (d && writesDefault(d, i));
      if (!given)
        least = i + 1;
    }
    return {least, f->flags & DF_Variadic ? SIZE_MAX : f->params.size()};
  }

  bool isIdentChar(char c) { return isalnum((unsigned char)c) || c == '_'; }

  // Whether the `'` at i separates a number's digits (`0b1111'0000`, C++14) rather than starting a
  // character literal: the run of letters, digits, dots and quotes before it starts with a digit.
  bool isDigitSeparator(std::string_view text, size_t i)
  {
    size_t start = i;
    while (start > 0 && (isIdentChar(text[start - 1]) || text[start - 1] == '.' || text[start - 1] == '\''))
      --start;
    return start < i && isdigit((unsigned char)text[start]);
  }

  // Where the raw string literal whose `"` is at i ends (after its closing quote), or npos when the
  // `"` starts none: `R"(game.print(... "doesn't" ...))"` (the tests' TestAudioGeneral.cpp, inside a
  // CHECK_EQUAL) holds quotes and parentheses that end nothing.
  size_t rawStringEnd(std::string_view text, size_t i)
  {
    if (i == 0 || text[i] != '"' || text[i - 1] != 'R')
      return std::string_view::npos;
    size_t prefix = i - 1;
    while (prefix > 0 && (text[prefix - 1] == 'L' || text[prefix - 1] == 'u' || text[prefix - 1] == 'U' || text[prefix - 1] == '8'))
      --prefix;
    if (prefix > 0 && isIdentChar(text[prefix - 1]))
      return std::string_view::npos;
    size_t open = text.find('(', i + 1);
    if (open == std::string_view::npos || open - i - 1 > 16)
      return std::string_view::npos;
    std::string closing = ")" + std::string(text.substr(i + 1, open - i - 1)) + "\"";
    size_t end = text.find(closing, open + 1);
    return end == std::string_view::npos ? std::string_view::npos : end + closing.size();
  }

  // Where the string or character literal whose first quote is at i of a text of code ends, after its last quote: a raw
  // string's by its delimiter, another's at the quote that no backslash escapes. One that its line does not close (an
  // apostrophe in a line that is no code) ends with the line. npos where no literal starts at i.
  size_t quotedEnd(std::string_view text, size_t i)
  {
    const char quote = i < text.size() ? text[i] : '\0';
    if (quote != '"' && (quote != '\'' || isDigitSeparator(text, i)))
      return std::string_view::npos;
    if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
      return raw;
    for (size_t end = i + 1; end < text.size(); ++end)
      if (text[end] == '\\')
        end += text.compare(end + 1, 2, "\r\n") == 0 ? 2 : 1;
      else if (text[end] == quote)
        return end + 1;
      else if (text[end] == '\n')
        return end;
    return text.size();
  }

  // In the texts that a conversion reads, this stands in a raw string literal's text before a `#` that starts a line and
  // between the `/` and the `*` of a `/*`: no pass over a text's lines takes the one for a directive or the other for the
  // start of a comment (markRawStrings). And before the `)` that closes one of several lines, whose last line starts as its
  // text and goes on as code. The files are written without it (writeConvertedFile).
  const char rawStringMark = '\x19';

  // Where the comment that starts at i of a text of code ends: past a block comment's `*/` (the text's end where none
  // closes it), at the line end a line comment runs to (the text's end where none does); npos where no comment starts
  // there. Every scan of code text that steps over string and character literals by their quotes steps over comments
  // too, before it looks for a quote: an apostrophe or a quote in a comment (`/* don't */`) is no literal's, which would
  // take the code after it for text and a literal after it for code (abseil's any_invocable.h).
  size_t commentEnd(std::string_view text, size_t i)
  {
    if (i + 1 >= text.size() || text[i] != '/')
      return std::string_view::npos;
    if (text[i + 1] == '*')
    {
      size_t close = text.find("*/", i + 2);
      return close == std::string_view::npos ? text.size() : close + 2;
    }
    if (text[i + 1] == '/')
      return std::min(text.find('\n', i), text.size());
    return std::string_view::npos;
  }

  // The `)` that closes the `(` at open of a text of code, past comments and string and character literals (raw ones
  // whole); npos where none does.
  size_t closingParenthesis(std::string_view text, size_t open)
  {
    int depth = 0;
    for (size_t k = open; k < text.size(); ++k)
      if (size_t end = commentEnd(text, k); end != std::string_view::npos)
        k = end - 1;
      else if (size_t raw = rawStringEnd(text, k); raw != std::string_view::npos)
        k = raw - 1;
      else if (text[k] == '"' || (text[k] == '\'' && !isDigitSeparator(text, k)))
      {
        char quote = text[k];
        for (++k; k < text.size() && text[k] != quote; ++k)
          k += text[k] == '\\';
      }
      else if (text[k] == '(')
        ++depth;
      else if (text[k] == ')' && --depth == 0)
        return k;
    return std::string_view::npos;
  }

  // text with each comment outside its literals one space (a raw string literal whole): `"/*"` in a string is no comment's
  // start, which a search for `/*` took for one.
  std::string commentsAsSpaces(std::string_view text)
  {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();)
      if (size_t end = commentEnd(text, i); end != std::string_view::npos)
      {
        out += ' ';
        i = end;
      }
      else if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
      {
        out.append(text.substr(i, raw - i));
        i = raw;
      }
      else if (text[i] == '"' || (text[i] == '\'' && !isDigitSeparator(text, i)))
      {
        size_t e = i + 1;
        while (e < text.size() && text[e] != text[i])
          e += text[e] == '\\' ? 2 : 1;
        e = std::min(e + 1, text.size());
        out.append(text.substr(i, e - i));
        i = e;
      }
      else
        out += text[i++];
    return out;
  }

  // A macro's text with its line continuations (a backslash ending a line, or the text: Agui's
  // Transform.cpp continues `#define E(x, y)` onto an empty line) and its line ends as spaces.
  // Every other backslash stays: an escape in a literal (llex.c's `#define currIsNewline(ls)
  // (ls->current == '\n' || ls->current == '\r')`).
  std::string continuationsAsSpaces(std::string text)
  {
    for (size_t i = 0; i < text.size(); ++i)
      if (text[i] == '\\')
      {
        size_t e = i + 1;
        while (e < text.size() && (text[e] == ' ' || text[e] == '\t' || text[e] == '\r'))
          ++e;
        if (e == text.size() || text[e] == '\n')
          text[i] = ' ';
        else
          ++i; // an escape: the character it escapes stays too (`'\\'`)
      }
      else if (text[i] == '\r' || text[i] == '\n')
        text[i] = ' ';
    return text;
  }

  // A macro's body with each run of spaces and tabs one space, outside literals: the padding before
  // the continuations' backslashes (UnitTest++'s CHECK_INTERNAL aligns them in column 80) is no
  // text of the expansion.
  std::string collapsedSpaces(const std::string& body)
  {
    std::string out;
    for (size_t i = 0; i < body.size();)
    {
      // (a comment's runs of spaces one each too, but a quote in it opens no literal: `/* it's */ "a  b"` kept the
      // spaces of the code after the comment and made the string's one)
      if (size_t end = commentEnd(body, i); end != std::string_view::npos)
      {
        for (; i < end; ++i)
          if (body[i] != ' ' && body[i] != '\t')
            out += body[i];
          else if (body[i - 1] != ' ' && body[i - 1] != '\t')
            out += ' ';
        continue;
      }
      if (size_t raw = rawStringEnd(body, i); raw != std::string_view::npos)
      {
        out += body.substr(i, raw - i);
        i = raw;
      }
      else if (body[i] == '"' || (body[i] == '\'' && !isDigitSeparator(body, i)))
      {
        char quote = body[i];
        size_t e = i + 1;
        for (; e < body.size() && body[e] != quote; ++e)
          e += body[e] == '\\';
        e = std::min(e + 1, body.size());
        out += body.substr(i, e - i);
        i = e;
      }
      else if (body[i] == ' ' || body[i] == '\t')
      {
        out += ' ';
        while (i < body.size() && (body[i] == ' ' || body[i] == '\t'))
          ++i;
      }
      else
        out += body[i++];
    }
    return out;
  }

  // A function-like macro's GNU named variadic parameter (Blender's `#define RNA_warning(format, args...)
  // _RNA_warning("%s: " format "\n", __func__, ##args)`) as C's: the parameter `...`, and its name in the body
  // `__VA_ARGS__` outside literals and comments, so that a use's arguments from its place on are what the name stood for
  // and `, ##args` drops its comma where they are none, as GNU's `, ##__VA_ARGS__` does. Every reader of a macro's
  // parameter list that expands its uses calls it, which then knows `...` alone.
  void standardVariadicParameter(std::vector<std::string>& params, std::string& body)
  {
    if (params.empty())
      return;
    std::string& last = params.back();
    if (last.size() <= 3 || last.compare(last.size() - 3, 3, "...") != 0)
      return;
    size_t end = last.find_last_not_of(" \t.");
    std::string name = end == std::string::npos ? std::string() : last.substr(0, end + 1);
    if (name.empty() || isdigit((unsigned char)name[0]) || !std::all_of(name.begin(), name.end(), isIdentChar))
      return;
    last = "...";
    std::string out;
    for (size_t i = 0; i < body.size();)
    {
      if (size_t raw = rawStringEnd(body, i); raw != std::string_view::npos)
      {
        out += body.substr(i, raw - i);
        i = raw;
      }
      else if (body[i] == '"' || (body[i] == '\'' && !isDigitSeparator(body, i)))
      {
        char quote = body[i];
        size_t e = i + 1;
        for (; e < body.size() && body[e] != quote; ++e)
          e += body[e] == '\\';
        e = std::min(e + 1, body.size());
        out += body.substr(i, e - i);
        i = e;
      }
      else if (body.compare(i, 2, "/*") == 0)
      {
        size_t e = body.find("*/", i + 2);
        e = e == std::string::npos ? body.size() : e + 2;
        out += body.substr(i, e - i);
        i = e;
      }
      else if (body.compare(i, 2, "//") == 0)
      {
        out += body.substr(i);
        i = body.size();
      }
      else if (isIdentChar(body[i]))
      {
        size_t e = i;
        while (e < body.size() && isIdentChar(body[e]))
          ++e;
        out += body.compare(i, e - i, name) == 0 && e - i == name.size() ? std::string("__VA_ARGS__") : body.substr(i, e - i);
        i = e;
      }
      else
        out += body[i++];
    }
    body = out;
  }

  // Whether a block comment is open at the end of text, given whether one was at its start: a `/*`
  // without its `*/`, outside literals and line comments.
  bool blockCommentOpenAfter(std::string_view text, bool open)
  {
    size_t from = 0;
    // (a line that starts in a raw string literal and that the literal ends on: code is what follows the literal)
    if (size_t end = text.find(rawStringMark); !open && end != std::string_view::npos)
    {
      while (end != std::string_view::npos && text.substr(end + 1, 1) != ")")
        end = text.find(rawStringMark, end + 1);
      bool startsHere = false;
      for (size_t i = 0; end != std::string_view::npos && i < end && !startsHere; ++i)
        if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
          startsHere = raw > end;
      if (end != std::string_view::npos && !startsHere)
        from = std::min(text.find('"', end), text.size() - 1) + 1;
    }
    for (size_t i = from; i < text.size(); ++i)
    {
      if (open)
      {
        size_t close = text.find("*/", i);
        if (close == std::string_view::npos)
          return true;
        open = false;
        i = close + 1;
      }
      else if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
        i = raw - 1;
      else if (text[i] == '"' || (text[i] == '\'' && !isDigitSeparator(text, i)))
      {
        char quote = text[i];
        for (++i; i < text.size() && text[i] != quote && text[i] != '\n'; ++i)
          if (text[i] == '\\')
            ++i;
      }
      else if (text.compare(i, 2, "//") == 0)
        return false;
      else if (text.compare(i, 2, "/*") == 0)
      {
        open = true;
        ++i;
      }
    }
    return open;
  }

  // --- the preprocessor configuration ---

  // The build the converter preprocesses the game as: Factorio's FastDebug configuration for
  // Windows x64 with Visual Studio 2022, from fastbuild/fbuild.bff (the Windows `.defines`, the x64
  // `.architectureSpecificDefines`, vs2022's `.solutionSpecificDefines`, FastDebug's
  // `.buildTypeSpecificDefines` and the factorio project's `.librarySpecificDefines` with
  // `.sdlDefines`), then what MSVC itself predefines for x64 and C++, and the Windows SDK names the
  // game tests (sdkddkver.h's version numbers; ENABLE_VIRTUAL_TERMINAL_PROCESSING,
  // DISABLE_NEWLINE_AUTO_RETURN and GUID_DEFINED, which consoleapi.h and guiddef.h define). Name ->
  // body.
  const std::map<std::string, std::string> fastDebugDefines = {
    // .defines (Windows)
    {"WIN32_LEAN_AND_MEAN", ""}, {"CRT_NONSTDC_NO_DEPRECATE", ""}, {"_CRT_SECURE_NO_WARNINGS", ""}, {"_SCL_SECURE_NO_WARNINGS", ""},
    {"_WINDOWS", ""}, {"_USE_MATH_DEFINES", ""}, {"USE_THREADS", ""}, {"WIN32", ""}, {"_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS", ""},
    {"LUA_USE_LONGLONG", ""}, {"FACTORIO_USE_D3D", ""},
    // .architectureSpecificDefines (x64), .solutionSpecificDefines (vs2022)
    {"WIN64", ""}, {"_WIN32_WINNT", "0x0601"},
    // FastDebug's .buildTypeSpecificDefines
    {"_DEBUG", ""}, {"DEBUG", ""}, {"USE_COMMON_HPP", ""}, {"LUA_USE_APICHECK", ""}, {"DISABLE_EXPRESSION_ID", ""}, {"SPACE_AGE", ""},
    // the factorio project's .librarySpecificDefines and .sdlDefines
    {"NOMINMAX", ""}, {"BUILDING_WARNLESS_C", ""}, {"CURL_STATICLIB", ""}, {"SDL_MAIN_HANDLED", ""}, {"SDL_SENSOR_DISABLED", ""},
    // the lua project's .librarySpecificDefines (.luaConfig); only Lua's own files test it
    {"LUA_COMPAT_ALL", ""},
    // what each of Lua's core and library files defines before its includes (lapi.c's `#define
    // LUA_CORE`, lauxlib.c's `#define LUA_LIB`), together: luaconf.h's sections they open only
    // define (luai_numeq, luai_writestring); only Lua's own files test them
    {"LUA_CORE", ""}, {"LUA_LIB", ""},
    // and the names of the files that luaconf.h and llimits.h define a macro for (lobject.c's and
    // lvm.c's luai_nummod, ltable.c's luai_hashnum), only expanded there
    {"lobject_c", ""}, {"lvm_c", ""}, {"ltable_c", ""},
    // the C runtime's limits.h, which luaconf.h includes and tests (`#if INT_MAX-20 < 32760`: Lua's
    // LUAI_BITSINT, and with it LUAI_MAXSTACK and the types Lua counts its memory in)
    {"INT_MAX", "2147483647"},
    // MSVC for x64, C++ with the standard library (<optional> defines __cpp_lib_optional)
    {"_WIN32", "1"}, {"_WIN64", "1"}, {"_MSC_VER", "1944"}, {"_M_X64", "100"}, {"_M_AMD64", "100"}, {"__cplusplus", "199711L"},
    {"__cpp_lib_optional", "202110L"},
    // C++17's __has_include is a defined name too (`#if !defined (__has_include)`: TestCpp's
    // HasInclude tests); the #if evaluator answers __has_include(<...>) from availableHeaders.
    {"__has_include", ""},
    // the Windows SDK
    {"_WIN32_WINNT_NT4", "0x0400"}, {"_WIN32_WINNT_WIN2K", "0x0500"}, {"_WIN32_WINNT_WINXP", "0x0501"}, {"_WIN32_WINNT_WS03", "0x0502"},
    {"_WIN32_WINNT_VISTA", "0x0600"}, {"_WIN32_WINNT_LONGHORN", "0x0600"}, {"_WIN32_WINNT_WIN7", "0x0601"}, {"_WIN32_WINNT_WIN8", "0x0602"},
    {"_WIN32_WINNT_WINBLUE", "0x0603"}, {"_WIN32_WINNT_WINTHRESHOLD", "0x0A00"}, {"_WIN32_WINNT_WIN10", "0x0A00"},
    {"ENABLE_VIRTUAL_TERMINAL_PROCESSING", "0x0004"}, {"DISABLE_NEWLINE_AUTO_RETURN", "0x0008"}, {"GUID_DEFINED", ""},
    // (fileapi.h: StackWalker.cpp defines it `#ifndef INVALID_FILE_ATTRIBUTES`, for VC5/6)
    {"INVALID_FILE_ATTRIBUTES", "((DWORD)-1)"}};
  // The game is converted in two configurations and the two made one (design.md 12,
  // "DEBUG as config::debug"): FastDebug's defines above, and with kpp --convert-release Release's,
  // which have NDEBUG for _DEBUG and DEBUG and no DISABLE_EXPRESSION_ID (fbuild.bff's
  // .BuildVanillaRelease). With --convert-marks each #if group is marked where its first and last
  // directive stood (`/*kpp:if FILE:N*/`, `/*kpp:endif FILE:N*/`), and convertMerge writes a group
  // whose two texts differ as `if constexpr (config::debug)`.
  // With kpp --convert-final, the official builds' FinalRelease: Release's defines with FINAL_RELEASE
  // and PACKAGED_BUILD (fbuild.bff's .BuildVanillaFinalRelease) and ALL_IN_ONE=1, which the
  // factorio-all-in-one build that packages are made from adds.
  bool convertRelease = false;
  bool convertFinal = false;
  std::vector<std::string> convertDefined, convertUndefined; // --convert-define, --convert-undefine
  bool convertMarks = false;
  // With kpp --convert-native-tests, the game's UnitTest++ tests are written as kpp's own (design.md
  // 8.7): SUITE as `suite`, TEST and TEST_FIXTURE as `test`, every CHECK as `require`
  // (nativeTestMacroBodies in Preprocessor.inl).
  bool convertNativeTests = false;
  // With kpp --convert-platform linux (CONVERSION.md TODO 17), the game as fbuild.bff builds it for
  // Linux x86-64: its Linux `.defines` (LINUX, LUA_USE_POSIX, `NULL=0L`...) and `.architectureSpecificDefines`
  // (ARCH_X86_64) for the Windows ones, the configuration's and the libraries' defines as for Windows,
  // and clang's predefines for x86_64-linux-gnu with -std=c++20 -march=x86-64 -msse2 for MSVC's and the
  // Windows SDK's (--convert-predefines FILE, clang's `-dM -E` output: tools/ports/linux-predefines.txt).
  // With --convert-platform windows the file is another compiler's for MSVC's (platformDefines).
  // Each configuration is converted for each platform and the two made one by config::platform
  // (kpp --convert-merge-platform), before the configurations are by config::debug.
  std::string convertPlatform = "windows";
  std::map<std::string, std::string> convertPredefines;
  // The names of the macros that are a namespace's name whose uses the conversion wrote out before reading the texts
  // (writeOutNamespaceNameMacros: glog's and gflags' MUTEX_NAMESPACE): their #define lines are written out at their uses
  // too, never constants of a namespace's name (macroToKppText).
  std::set<std::string> namespaceNameMacroNames;
  // A program's own build, --convert-predefines FILE: the file's names are its predefines, all of them, the
  // compiler's and the build's -D flags (Blender's and OpenTTD's conversions write them so), with C++17's
  // __has_include, which each of its compilers defines and no -dM prints. None of the game's defines above, its
  // configuration's (DEBUG, _DEBUG), its platform's (LINUX, `NULL=0L`, WIN32_LEAN_AND_MEAN) and its libraries'
  // (NOMINMAX, LUA_USE_POSIX), which no other program's build has: Blender's Mantaflow and Bullet took their debug code,
  // and Mantaflow its LINUX code, where their build defines neither. The game's own conversions give clang's
  // predefines alone in the file and ask for the game's defines beside them (kpp --convert-game-defines:
  // programs/factorio/convert.cmd, tools/ports/convert.py, the cppinput cases converted as the game's C libraries).
  // Without --convert-predefines the build is the game's, for every platform.
  bool convertGameDefines = false;
  // The major version of the program's {fmt} (kpp --convert-fmt-version), which says how a converted field's precision
  // cuts a text: {fmt} 11 counts code points, 12 display columns (FileConverterFmt's fmtPiece); 0, unknown, writes no
  // text's precision.
  int convertFmtVersion = 0;
  const std::map<std::string, std::string> linuxDefines = {
    {"FT2_BUILD_LIBRARY", ""}, {"LINUX", ""}, {"LUA_COMPAT_ALL", ""}, {"LUA_USE_AFORMAT", ""}, {"LUA_USE_APICHECK", ""},
    {"LUA_USE_LONGLONG", ""}, {"LUA_USE_POSIX", ""}, {"LUA_USE_STRTODHEX", ""}, {"NULL", "0L"}, {"USE_MATH_DEFINES", ""},
    {"ARCH_X86_64", ""}};
  const std::map<std::string, std::string>& platformDefines()
  {
    static const std::map<std::string, std::string> program = []
    {
      std::map<std::string, std::string> d = convertPredefines;
      d.try_emplace("__has_include", "");
      return d;
    }();
    if (!convertPredefines.empty() && !convertGameDefines)
      return program;
    static const std::map<std::string, std::string> linux = []
    {
      std::map<std::string, std::string> d = fastDebugDefines;
      // (Windows' .defines, its x64 and vs2022 ones, MSVC's predefines and the Windows SDK's names)
      for (const char* name : {"WIN32_LEAN_AND_MEAN", "CRT_NONSTDC_NO_DEPRECATE", "_CRT_SECURE_NO_WARNINGS", "_SCL_SECURE_NO_WARNINGS",
                               "_WINDOWS", "_USE_MATH_DEFINES", "USE_THREADS", "WIN32", "_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS",
                               "FACTORIO_USE_D3D", "WIN64", "_WIN32_WINNT", "_WIN32", "_WIN64", "_MSC_VER", "_M_X64", "_M_AMD64",
                               "__cplusplus", "_WIN32_WINNT_NT4", "_WIN32_WINNT_WIN2K", "_WIN32_WINNT_WINXP", "_WIN32_WINNT_WS03",
                               "_WIN32_WINNT_VISTA", "_WIN32_WINNT_LONGHORN", "_WIN32_WINNT_WIN7", "_WIN32_WINNT_WIN8",
                               "_WIN32_WINNT_WINBLUE", "_WIN32_WINNT_WINTHRESHOLD", "_WIN32_WINNT_WIN10",
                               "ENABLE_VIRTUAL_TERMINAL_PROCESSING", "DISABLE_NEWLINE_AUTO_RETURN", "GUID_DEFINED", "INVALID_FILE_ATTRIBUTES"})
        d.erase(name);
      for (const auto& [name, body] : linuxDefines)
        d[name] = body;
      for (const auto& [name, body] : convertPredefines)
        d[name] = body;
      return d;
    }();
    // Windows with --convert-predefines FILE and --convert-game-defines: the game's Windows build by another compiler
    // (MinGW-w64's clang, which defines no _MSC_VER), the file's predefines for MSVC's, the game's Windows defines as
    // with MSVC. (A program's Windows build of another compiler, OpenTTD's, is the file's alone: `program` above.)
    static const std::map<std::string, std::string> windows = []
    {
      std::map<std::string, std::string> d = fastDebugDefines;
      for (const char* name : {"_MSC_VER", "_M_X64", "_M_AMD64", "__cplusplus", "__cpp_lib_optional"})
        d.erase(name);
      for (const auto& [name, body] : convertPredefines)
        d[name] = body;
      return d;
    }();
    if (convertPlatform == "windows")
      return convertPredefines.empty() ? fastDebugDefines : windows;
    return linux; // (FreeBSD: Linux's defines, the game's POSIX code, with clang's FreeBSD predefines)
  }
  const std::map<std::string, std::string>& buildDefines()
  {
    static const std::map<std::string, std::string> release = []
    {
      std::map<std::string, std::string> d = platformDefines();
      for (const char* name : {"_DEBUG", "DEBUG", "DISABLE_EXPRESSION_ID"})
        d.erase(name);
      d["NDEBUG"] = "";
      return d;
    }();
    static const std::map<std::string, std::string> final = []
    {
      std::map<std::string, std::string> d = release;
      d["FINAL_RELEASE"] = "";
      d["PACKAGED_BUILD"] = "";
      d["ALL_IN_ONE"] = "1";
      return d;
    }();
    const std::map<std::string, std::string>& configured = convertFinal ? final : convertRelease ? release : platformDefines();
    if (convertDefined.empty() && convertUndefined.empty())
      return configured;
    // A variant of the build (kpp --convert-define STEAM, --convert-undefine SPACE_AGE): the game's
    // Steam, demo, headless and vanilla builds (fbuild.bff's .BuildSteamRelease, .demoDefines,
    // .headlessBuildType, the Vanilla ones), each converted and merged in as a config constant
    // (--convert-merge-flag, design.md 12).
    static const std::map<std::string, std::string> variant = [&]
    {
      std::map<std::string, std::string> d = configured;
      for (const std::string& name : convertUndefined)
        d.erase(name);
      for (const std::string& name : convertDefined)
        d[name] = "";
      return d;
    }();
    return variant;
  }
  // The build a C library converted as C (kpp --c-sources) is preprocessed as: factorio-in-kpp's
  // build.kpp compiles the C libraries with clang-cl as C (/O2 /DNDEBUG, /Od after it in a debug build), with
  // Factorio's global defines (its fromSource); no C++ and no debug build's names. MSVC's x64 predefines, and
  // the C runtime's limits and the open flags the libraries test in #if (limits.h, fcntl.h:
  // gzlib.c's `#ifdef O_BINARY`), which the configuration does not read from the headers. A
  // library's own defines come from its c-libraries\NAME\defines.txt (zlib's verbose=-1).
  std::string functionMacroEntry(const std::string& parameters, const std::string& body); // (below)
  // What clang defines for a C library's build beyond its -dM predefines, on every platform: its own macros,
  // which no -dM prints and `#ifdef` finds: its feature tests, which IfEval answers for the queries clangFeatures
  // has (`__has_include` only with the library's system headers, cSystem, where its answers are), and the file,
  // line and time ones, whose values no #if computes (IfEval reads them unread).
  const std::map<std::string, std::string> clangCBuildDefines = {
    {"__has_attribute", ""},      {"__has_builtin", ""},           {"__has_feature", ""},           {"__has_extension", ""},
    {"__has_c_attribute", ""},    {"__has_declspec_attribute", ""}, {"__has_warning", ""},           {"__has_include_next", ""},
    {"__has_embed", ""},          {"__is_identifier", ""},         {"__is_target_arch", ""},        {"__is_target_vendor", ""},
    {"__is_target_os", ""},       {"__is_target_environment", ""}, {"__has_constexpr_builtin", ""}, {"__FILE__", ""},
    {"__LINE__", ""},             {"__FILE_NAME__", ""},           {"__COUNTER__", ""},             {"__INCLUDE_LEVEL__", ""},
    {"__BASE_FILE__", ""},        {"__DATE__", ""},                {"__TIME__", ""},                {"__TIMESTAMP__", ""}};
  // The predefines that the build's optimization changes: the C libraries are -O2 in release and final and -O0
  // in debug (CLibraryBuild.cpp's libraryFlags: "debug builds means everything debug"), where clang defines
  // __NO_INLINE__ for __OPTIMIZE__ (the predefines files are -O0's). A library's conversion is one for every
  // configuration, so its C mode defines neither, and an #if that tests one is an error unless the library's
  // undefined.txt lists it, where each configuration's answer makes the same code (opus's #pragma message). Its
  // system headers' macros that the optimization changes are left undefined so too (SystemHeaders' optimization).
  const std::set<std::string> cOptimizationMacros = {"__OPTIMIZE__", "__NO_INLINE__"};
  const std::set<std::string> clangValueMacros = {"__FILE__", "__LINE__", "__FILE_NAME__", "__COUNTER__", "__INCLUDE_LEVEL__",
                                                  "__BASE_FILE__", "__DATE__", "__TIME__", "__TIMESTAMP__"};
  std::map<std::string, std::string> cLibraryDefines()
  {
    if (convertPlatform != "windows")
    {
      // Linux (--convert-platform linux): the build's Linux defines and clang's x86_64-linux-gnu
      // predefines (platformDefines), as C, release; glibc's limits (LP64) and x87's long double, and
      // the open flags as glibc names them (no O_BINARY).
      std::map<std::string, std::string> d = platformDefines();
      for (const char* name : {"_DEBUG", "DEBUG", "DISABLE_EXPRESSION_ID", "__cplusplus", "__cpp_lib_optional", "NOMINMAX", "BUILDING_WARNLESS_C",
                               "CURL_STATICLIB", "SDL_MAIN_HANDLED", "SDL_SENSOR_DISABLED", "LUA_COMPAT_ALL", "LUA_CORE", "LUA_LIB", "lobject_c",
                               "lvm_c", "ltable_c", "__has_include", "__GXX_ABI_VERSION", "__GXX_RTTI", "__GXX_WEAK__", "__EXCEPTIONS",
                               "__DEPRECATED", "__GNUG__", "__STDCPP_DEFAULT_NEW_ALIGNMENT__", "_GNU_SOURCE"})
        d.erase(name);
      for (const auto& [name, body] : std::map<std::string, std::string>{
             {"NDEBUG", ""}, {"__STDC__", "1"}, {"__STDC_VERSION__", "201710L"}, {"__STDC_HOSTED__", "1"},
             {"CHAR_BIT", "8"}, {"SCHAR_MAX", "127"}, {"UCHAR_MAX", "255"}, {"SHRT_MAX", "32767"}, {"USHRT_MAX", "65535"},
             {"INT_MAX", "2147483647"}, {"UINT_MAX", "4294967295U"}, {"LONG_MAX", "9223372036854775807L"},
             {"ULONG_MAX", "18446744073709551615UL"}, {"LLONG_MAX", "9223372036854775807LL"}, {"ULLONG_MAX", "18446744073709551615ULL"},
             {"SIZE_MAX", "18446744073709551615UL"},
             {"O_EXCL", "0200"}, {"O_CREAT", "0100"}, {"O_TRUNC", "01000"}, {"O_APPEND", "02000"}, {"O_RDONLY", "00"}, {"O_WRONLY", "01"},
             {"O_RDWR", "02"},
             {"FLT_RADIX", "2"}, {"FLT_MANT_DIG", "24"}, {"DBL_MANT_DIG", "53"}, {"LDBL_MANT_DIG", "64"}, {"FLT_DIG", "6"},
             {"DBL_DIG", "15"}, {"LDBL_DIG", "18"}, {"FLT_MAX_EXP", "128"}, {"DBL_MAX_EXP", "1024"}, {"LDBL_MAX_EXP", "16384"},
             {"FLT_MIN_EXP", "(-125)"}, {"DBL_MIN_EXP", "(-1021)"}, {"LDBL_MIN_EXP", "(-16381)"}, {"FLT_MAX_10_EXP", "38"},
             {"DBL_MAX_10_EXP", "308"}, {"LDBL_MAX_10_EXP", "4932"},
             {"fpclassify", ""}, {"signbit", ""}, {"isnan", ""}, {"isinf", ""}, {"isfinite", ""}, {"isnormal", ""},
             {"INFINITY", ""}, {"NAN", ""}, {"HUGE_VAL", ""}, {"HUGE_VALF", ""}, {"HUGE_VALL", ""},
             // stddef.h's offsetof, for `#ifdef offsetof` (libpng's pngpriv.h, its alignment by offsetof after pngconf.h's
             // `#include <stddef.h>`); its body is no #if value
             {"offsetof", ""},
             // the C runtime's that a library's fallback tests (trio.c's `#if !defined(MB_LEN_MAX)` after its
             // `#include <limits.h>`, which decides its multibyte format scan, and `!defined(DECIMAL_DIG)` after
             // float.h's): glibc's limits.h and float.h (DECIMAL_DIG is clang's __DECIMAL_DIG__, x87's 21)
             {"MB_LEN_MAX", "16"}, {"DECIMAL_DIG", "21"},
             // and clang's own function-like tests (zstd's `#ifndef __has_attribute`, whose fallback is for
             // other compilers), which IfEval answers for the names the libraries ask about (clangFeatures)
             {"__has_attribute", ""}, {"__has_builtin", ""}})
        d[name] = body;
      for (const auto& [name, body] : clangCBuildDefines)
        d[name] = body;
      for (const std::string& name : cOptimizationMacros)
        d.erase(name);
      // (FreeBSD's sys/fcntl.h values, macOS's too, BSD's; their limits.h's 6, for UTF-8's 31 bits)
      if (convertPlatform == "freebsd" || convertPlatform == "mac")
        for (const auto& [name, body] : std::map<std::string, std::string>{
               {"O_EXCL", "0x0800"}, {"O_CREAT", "0x0200"}, {"O_TRUNC", "0x0400"}, {"O_APPEND", "0x0008"}, {"MB_LEN_MAX", "6"}})
          d[name] = body;
      // The predefines file is clang's for C++20, strict: a .c file is compiled as GNU C (gnu17, no -std),
      // whose clang has no __STRICT_ANSI__ (trio.c's `defined(TRIO_COMPILER_GCC) && !defined(__STRICT_ANSI__)`,
      // its long long), C's inline and GNU's unix and linux (minizip's ioapi.c's `#if defined unix`), and none
      // of C++'s feature names.
      for (auto it = d.begin(); it != d.end();)
        if (it->first.rfind("__cpp_", 0) == 0)
          it = d.erase(it);
        else
          ++it;
      for (const char* name : {"__STRICT_ANSI__", "__GNUC_GNU_INLINE__", "__GXX_EXPERIMENTAL_CXX0X__", "__STDCPP_THREADS__",
                               "__CLANG_ATOMIC_CHAR8_T_LOCK_FREE", "__GCC_ATOMIC_CHAR8_T_LOCK_FREE", "__private_extern__"})
        d.erase(name);
      d["__GNUC_STDC_INLINE__"] = "1";
      d["unix"] = "1";
      if (convertPlatform == "linux")
        d["linux"] = "1";
      return d;
    }
    std::map<std::string, std::string> d = fastDebugDefines;
    for (const char* name : {"_DEBUG", "DEBUG", "DISABLE_EXPRESSION_ID", "__cplusplus", "__cpp_lib_optional", "NOMINMAX", "BUILDING_WARNLESS_C",
                             "CURL_STATICLIB", "SDL_MAIN_HANDLED", "SDL_SENSOR_DISABLED", "LUA_COMPAT_ALL", "LUA_CORE", "LUA_LIB", "lobject_c",
                             "lvm_c", "ltable_c", "__has_include"})
      d.erase(name);
    for (const auto& [name, body] : std::map<std::string, std::string>{
           {"NDEBUG", ""}, {"CHAR_BIT", "8"}, {"SCHAR_MAX", "127"}, {"UCHAR_MAX", "0xff"}, {"SHRT_MAX", "32767"}, {"USHRT_MAX", "0xffff"},
           {"INT_MAX", "2147483647"}, {"UINT_MAX", "0xffffffff"}, {"LONG_MAX", "2147483647L"}, {"ULONG_MAX", "0xffffffffUL"},
           {"LLONG_MAX", "9223372036854775807i64"}, {"ULLONG_MAX", "0xffffffffffffffffui64"}, {"SIZE_MAX", "0xffffffffffffffffui64"},
           {"O_BINARY", "_O_BINARY"}, {"O_EXCL", "_O_EXCL"}, {"O_CREAT", "_O_CREAT"}, {"O_TRUNC", "_O_TRUNC"}, {"O_APPEND", "_O_APPEND"},
           {"O_RDONLY", "_O_RDONLY"}, {"O_WRONLY", "_O_WRONLY"}, {"O_RDWR", "_O_RDWR"},
           // clang-cl 19's own for C on x64 (`clang-cl /E -Xclang -dM`), those the libraries test:
           // zlib's crc32.c braids 64-bit words with __x86_64__
           {"__clang__", "1"}, {"__clang_major__", "19"}, {"__x86_64__", "1"}, {"__x86_64", "1"}, {"__amd64__", "1"}, {"__amd64", "1"},
           {"__MMX__", "1"}, {"__SSE__", "1"}, {"__SSE2__", "1"}, {"__STDC_VERSION__", "201710L"}, {"__STDC_HOSTED__", "1"},
           {"__LITTLE_ENDIAN__", "1"}, {"__ORDER_LITTLE_ENDIAN__", "1234"}, {"__ORDER_BIG_ENDIAN__", "4321"},
           {"__BYTE_ORDER__", "__ORDER_LITTLE_ENDIAN__"}, {"__CHAR_BIT__", "8"}, {"__SIZEOF_POINTER__", "8"}, {"__SIZEOF_LONG__", "4"},
           {"__SIZEOF_LONG_LONG__", "8"}, {"__SIZEOF_INT__", "4"}, {"__SIZEOF_SIZE_T__", "8"}, {"_MSC_VER", "1951"},
           // clang's limits.h defines INT_MAX, UINT_MAX and LONG_MAX by them after the C runtime's, as a library's
           // system-macros-windows.txt has them (OpenSSL's `#if LONG_MAX > SIZE_MAX` and `#if UINT_MAX < UINT32_MAX`)
           {"__INT_MAX__", "2147483647"}, {"__LONG_MAX__", "2147483647L"},
           // (trio's triodef.h knows C89 by _MSC_EXTENSIONS: clang-cl does not define __STDC__)
           // (handleapi.h's and winbase.h's: minizip's iowin32.c defines them if they are not)
           {"INVALID_HANDLE_VALUE", "((HANDLE)(LONG_PTR)-1)"}, {"INVALID_SET_FILE_POINTER", "((DWORD)-1)"},
           // float.h's, which trionan.c tests (`(FLT_RADIX == 2) && (DBL_MAX_EXP == 1024) && (DBL_MANT_DIG ==
           // 53)`: TRIO_IEEE_754, without which a negative zero printed as 0), MSVC's long double a double
           {"FLT_RADIX", "2"}, {"FLT_MANT_DIG", "24"}, {"DBL_MANT_DIG", "53"}, {"LDBL_MANT_DIG", "53"}, {"FLT_DIG", "6"},
           {"DBL_DIG", "15"}, {"LDBL_DIG", "15"}, {"FLT_MAX_EXP", "128"}, {"DBL_MAX_EXP", "1024"}, {"LDBL_MAX_EXP", "1024"},
           {"FLT_MIN_EXP", "(-125)"}, {"DBL_MIN_EXP", "(-1021)"}, {"LDBL_MIN_EXP", "(-1021)"}, {"FLT_MAX_10_EXP", "38"},
           {"DBL_MAX_10_EXP", "308"}, {"LDBL_MAX_10_EXP", "308"},
           // and math.h's classification macros, for `defined(...)` (trionan.c's `defined(PREDEF_STANDARD_C99) &&
           // defined(fpclassify)` takes C99's fpclassify and signbit); their bodies are no #if values
           {"fpclassify", ""}, {"signbit", ""}, {"isnan", ""}, {"isinf", ""}, {"isfinite", ""}, {"isnormal", ""},
           {"INFINITY", ""}, {"NAN", ""}, {"HUGE_VAL", ""}, {"HUGE_VALF", ""}, {"HUGE_VALL", ""},
           // and stddef.h's offsetof, as on Linux
           {"offsetof", ""},
           {"_MSC_EXTENSIONS", "1"}, {"_MSC_FULL_VER", "195136260"}, {"_MT", "1"}, {"_INTEGRAL_MAX_BITS", "64"}, {"__STDC_NO_THREADS__", "1"},
           // the C runtime's that a library's fallback tests (zlib's and trio's `#ifndef NULL`, trio.c's
           // `#if !defined(MB_LEN_MAX)` and `!defined(DECIMAL_DIG)`): vcruntime.h's C NULL, MSVC's limits.h,
           // UCRT's float.h (DBL_DECIMAL_DIG)
           {"NULL", "((void *)0)"}, {"MB_LEN_MAX", "5"}, {"DECIMAL_DIG", "17"},
           // and clang's own function-like tests, as on Linux
           {"__has_attribute", ""}, {"__has_builtin", ""},
           // winapifamily.h's (windows.h includes it) for the game's family, a desktop application
           // (WINAPI_FAMILY_DESKTOP_APP), whose partitions are the desktop's and the store apps': glad.c's UWP test,
           // `#if !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP) && WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_APP)`,
           // is 0, as in the C build
           {"WINAPI_FAMILY_PARTITION", functionMacroEntry("Partitions", "(Partitions)")}, {"WINAPI_PARTITION_DESKTOP", "1"},
           {"WINAPI_PARTITION_APP", "1"}})
      d[name] = body;
    for (const auto& [name, body] : clangCBuildDefines)
      d[name] = body;
    for (const std::string& name : cOptimizationMacros)
      d.erase(name);
    return d;
  }

  // What the game tests that this build leaves undefined, known to be: other platforms, compilers
  // and architectures; the flags of other build types (Steam, demo, headless, packaged, the
  // all-in-one and unity builds, sanitizers, Tracy, the packager tool); cxxopts as the game builds
  // it (without ICU, with RTTI); and the debug switches the sources keep commented out
  // (`// #define ENABLE_DEBUG_LOG`). Every other symbol that no build flag and no converted file
  // defines is undefined too, as in C, and its #if gets a TODO.
  const std::set<std::string> undefinedOnPurpose = {
    "LINUX", "MAC_OSX", "MACOSX", "__APPLE__", "__linux__", "NINTENDO_SWITCH", "NINTENDO_SWITCH1", "NINTENDO_SWITCH2",
    "NINTENDO_SWITCH_PROFILER", "FACTORIO_USE_METAL", "__GNUC__", "__clang__", "_GLIBCXX_RELEASE", "__ARM_ARCH", "_LP64", "__SSE2__",
    "_M_IX86_FP", "ARCH_X86_64", "ARCH_ARM64", "_AddressOfReturnAddress", "NDEBUG", "STEAM", "DEMO", "DISABLE_UPDATER", "HEADLESS",
    "FACTORIO_PACKAGE", "WEGAME", "STEM", "ALL_IN_ONE", "UNITY_BUILD", "PACKAGER", "TRACY_ENABLE", "__SANITIZE_ADDRESS__", "ASAN",
    "TSAN", "UBSAN", "GLAD_DEBUG", "CXXOPTS_USE_UNICODE", "CXXOPTS_NO_RTTI", "ENABLE_DEBUG_LOG", "NOISE_DEBUG_ENABLED",
    "DEBUG_SPRITE_POOL", "TILE_RENDER_BLUR_POLLUTION", "SCALAR_VECTOR_ORIENTATION", "LOADING_TIMER_ENABLED", "LOAD_TIME_PROFILER",
    "PRINT_SIZES", "CHECK_DATA_CONSISTENCY", "FEEDBACK_ENABLED", "FORCE_STATIC_INIT_ENABLED", "GPU_IHV_API_ENABLED",
    "DEBUG_INVALID_REPAIR_ORDERS", "DEBUG_MAP_DESERIALIZATION", "DEBUG_DANGLING_TRAIN_STOP_POINTERS", "DEBUG_PLATFORM_BOUNDS",
    "NVIDIA_G7X_HARDWARE_BUG_FIX", "NVIDIA_7X_HARDWARE_BUG_FIX", "DISABLE_LOG_TIME", "SUPPRESS_FLOAT_CAST", "WINDOWS"};
  // The game's sources that its Windows build does not compile (fastbuild/fbuild.bff,
  // .factorioFilesForOtherPlatforms): PngLoad.cpp is Linux's image loader (`#error Only for
  // linux`), StacktraceToStream.cpp the stack trace printer of the other platforms, and UnitTest++'s
  // Posix directory, which the unit-test library's Windows build excludes. Not converted.
  // (Windows' build leaves out the Linux ones, fbuild.bff's .factorioFilesForOtherPlatforms and
  // UnitTest++\Posix; Linux's the Windows ones, minizip's iowin32.c)
  const std::set<std::string> linuxOnlyFiles = {"src/Graphics/PngLoad.cpp", "src/Util/StacktraceToStream.cpp",
                                                "UnitTest++/Posix/SignalTranslator.cpp", "UnitTest++/Posix/SignalTranslator.h"};
  const std::set<std::string> windowsOnlyFiles = {"minizip/iowin32.c", "minizip/iowin32.h"};
  bool fileForOtherPlatform(const std::string& rel)
  {
    return convertPlatform != "windows" ? windowsOnlyFiles.count(rel) != 0 : linuxOnlyFiles.count(rel) != 0;
  }
  // The library files the game's build leaves out (fbuild.bff's .CompilerInputExcludedFiles): Lua's
  // standalone interpreter and compiler, by their directory and name.
  const std::set<std::string> filesNotBuilt = {"Lua/lua.c", "Lua/luac.c"};
  // The headers the game's build force-includes in every file of a project (fbuild.bff's /FI, the
  // precompiled headers), by their path below a root: included even where no file names them.
  const std::set<std::string> forceIncludedHeaders = {"src/Common.hpp", "Agui/AguiCommon.hpp", "tests/TestCommon.hpp"};
  // A project's header whose macros all its files see first, as through its force-included header:
  // the tests' UnitTest.hpp (UnitTest++), which TestCommon.hpp brings in (SelectionToolDrawResult.hpp
  // includes no UnitTest++ header and uses CHECK_FAILED). Not TestCommon.hpp itself: the conversion
  // reads the game's Common.hpp's debug assert and Lua's printf override among its macros.
  const std::map<std::string, std::string> forcedMacroHeaders = {{"tests/", "tests/UnitTest.hpp"}};
  // Headers that use macros of a header they do not include, which each of their includers includes
  // before them: LuaPrototypeFixture.hpp's CHECK_LUA_NUMBER_EQUALS_SOURCELOCATION is
  // LuaCheckMacros.hpp's (since 9c29b449ce4); imgui_internal.h's IMGUI_VERSION, which it tests (`#ifndef
  // IMGUI_VERSION` `#error Must include imgui.h before imgui_internal.h`), is imgui.h's. The conversion checks
  // that every includer does so.
  const std::map<std::string, std::string> includerMacroHeaders = {{"tests/LuaPrototypeFixture.hpp", "tests/LuaCheckMacros.hpp"},
                                                                   {"imgui/imgui_internal.h", "imgui/imgui.h"}};
  // The headers a library's build force-includes (fbuild.bff: Lua's `/FI"override_printf.h"`), by
  // the library's directory name: its source files see them before their own includes (its headers
  // only where those source files include them).
  const std::map<std::string, std::string> forcedIncludes = {{"Lua", "override_printf.h"}};
  // The C libraries a library keeps calling, by the library's directory name (FileConverter's
  // keptCLibraries): Lua formats through trio, as its C++ build does, and so do CommonUtil's ssprintf
  // and its double-to-text (trio's %g and %.17g are not the C runtime's: `%.17g` of 0.1 is `0.1`).
  const std::map<std::string, std::set<std::string>> keptCLibraries = {{"Lua", {"trio"}}, {"CommonUtil", {"trio"}}};
  // The standard headers `__has_include(<...>)` finds: the ones the game asks about, all in MSVC's
  // library (the experimental one is deprecated there, still present).
  const std::set<std::string> availableHeaders = {"filesystem", "experimental/filesystem", "optional", "variant", "string_view"};
  // What clang (the C libraries' compiler: clang-cl on Windows, clang elsewhere) answers true for its
  // `__has_attribute(X)` and `__has_builtin(X)`, which the C mode defines (cLibraryDefines): the ones the
  // libraries ask about (zstd's compiler.h and mem.h). IfEval answers another one 0 and notes it, an
  // error unless the library's undefined.txt lists it as written (`__has_builtin(__builtin_expect)`).
  // (SDL3's headers ask about the overflow builtins, the traps, the atomic fences, GNU C's fallthrough
  // attribute and the analyzer's noreturn: each 1 for x86_64-linux-gnu, aarch64-linux-gnu,
  // x86_64-unknown-freebsd14.3 and clang-cl's x86_64-pc-windows-msvc, clang 19's `-E` of the #if. Its
  // `__has_builtin(_m_prefetch)` is 0 on each. libpng's pngconf.h asks about the warn_unused_result, noreturn, malloc
  // and deprecated attributes and the unavailable attribute's message, libbacktrace's internal.h about the fallthrough
  // attribute by its plain name: each 1 on the four too.)
  const std::set<std::string> clangFeatures = {"__has_attribute(__target__)", "__has_attribute(target)", "__has_builtin(__builtin_bswap16)",
                                               "__has_builtin(__builtin_bswap32)", "__has_builtin(__builtin_bswap64)",
                                               "__has_builtin(__builtin_mul_overflow)", "__has_builtin(__builtin_add_overflow)",
                                               "__has_builtin(__builtin_debugtrap)", "__has_builtin(__builtin_trap)",
                                               "__has_builtin(__atomic_signal_fence)", "__has_builtin(__atomic_thread_fence)",
                                               "__has_attribute(__fallthrough__)", "__has_attribute(fallthrough)",
                                               "__has_feature(attribute_analyzer_noreturn)",
                                               "__has_attribute(__warn_unused_result__)", "__has_attribute(__noreturn__)",
                                               "__has_attribute(__malloc__)", "__has_attribute(__deprecated__)",
                                               "__has_extension(attribute_unavailable_with_message)"};
  // The compilers' feature tests that IfEval reads with their argument, `__has_cpp_attribute(likely)`: clang's, which
  // GCC and MSVC have some of. A program's system headers file lists those its build's compiler defines, and its
  // answers (SystemHeaders::featureTests).
  const std::set<std::string> featureTestNames = {"__has_attribute",     "__has_builtin",   "__has_warning",       "__has_feature",
                                                  "__has_extension",     "__has_c_attribute", "__has_cpp_attribute", "__has_declspec_attribute"};
  // A query of one as a program's system headers file and IfEval compare it: the test's name and its argument in
  // parentheses, the argument without the spaces outside its string literals (`__has_cpp_attribute(clang::fallthrough)`
  // for a macro's `clang :: fallthrough`).
  std::string featureQuery(const std::string& name, const std::string& argument)
  {
    std::string out = name + "(";
    char quote = 0;
    for (size_t i = 0; i < argument.size(); ++i)
    {
      char ch = argument[i];
      if (quote)
      {
        out += ch;
        if (ch == '\\' && i + 1 < argument.size())
          out += argument[++i];
        else if (ch == quote)
          quote = 0;
      }
      else if (ch == '"' || ch == '\'')
        out += quote = ch;
      else if (!isspace((unsigned char)ch))
        out += ch;
    }
    return out + ")";
  }

  // Macros by name: an object-like one's body (empty for `#define NAME`), a function-like one's
  // functionMacroEntry (the configurations' own function-like names, `__has_attribute` and the math
  // classification macros, are empty: only `defined()` and IfEval's own answers ask about them).
  using MacroTable = std::map<std::string, std::string>;

  // A function-like macro's entry in a MacroTable: a mark no body begins with, its parameters as written
  // between its parentheses, the mark again and its body. An #if evaluates the body with the arguments of
  // the use (IfEval::expand); `defined()` asks only whether the entry is there.
  const char functionMacroMark = '\x01';
  std::string functionMacroEntry(const std::string& parameters, const std::string& body)
  {
    return std::string(1, functionMacroMark) + parameters + functionMacroMark + body;
  }
  bool isFunctionMacroEntry(const std::string& entry) { return !entry.empty() && entry[0] == functionMacroMark; }

  // A C library's system headers as its C build finds them on the platform converted for
  // (overrides/system-macros-PLATFORM.txt, written by programs/factorio/system-macros.py with the platform's
  // compiler and sysroot): what an #include of each defines, the macros of the headers it includes too (clang's
  // -dM of the header alone, with the library's flags), for the names the library's #if lines test, but those
  // whose value differs at -O0 (a debug build's) and at -O2 (optimization: left undefined, cOptimizationMacros);
  // the library's macros whose values change them, as the header's own #if lines test them (depends:
  // system-macros.py defines each as the library does before the header and compares); the headers the build does
  // not find, and those that do not compile alone. An #include of one defines its macros (preprocessText), an
  // error where the build does not find it, where it does not compile alone or where a macro it depends on is not
  // as the build's flags leave it (context) and the file has no section of the header for the library's values there
  // (`with` lines: each context the library's files include it in, as system-macros.py finds them; SDL3's files define
  // _GNU_SOURCE before any system header), and `__has_include(<H>)` is its answer (IfEval). The names the library's
  // code calls are listed too: a function-like macro of one is written out at its uses, as C expands it there
  // (systemFunctionMacros), as kpp's C import reads the header, whose declarations the code compiles against (glibc's
  // fd_set has its member fds_bits there, with _GNU_SOURCE, and __fds_bits in a C build without it), but one whose C or
  // POSIX header declares a function of the name too (`functions`), whose call is the function's (C11 7.1.4: glibc's
  // isupper). So are its object-like macros of an integer 0 that the code names, which the conversion writes nullptr for
  // where the code gives one to a pointer or compares it with one, as C takes it there for a null pointer constant
  // (X11's None: FileConverter::cZeroMacroToNullPointer). And the C declarations kpp's C import has of the functions
  // the library's code calls (`declare`), which the conversion types their calls by
  // (FileConverter::cSystemDeclarations: OpenSSL's `SSL_SESSION_free(ptr)` of a void* ptr gets the cast to the
  // SSL_SESSION* its parameter is, as C converts it), and of the typedefs, enumerations, structs and unions that the
  // code and those declarations name, which it types the code's names of them and their members by (cSystemTypes,
  // cSystemEnumerators: glibc's `getrlimit(resource, ...)` of an int resource gets the cast to its enumeration
  // __rlimit_resource_t, PulseAudio's `spec.format = format` to pa_sample_format_t). The converter reads no system
  // header itself. A program's (a C++ conversion's) file lists its build's compiler's feature tests too, which no -dM
  // prints: the ones it defines, `__has_cpp_attribute`, and its answer to each query the program's #if lines ask,
  // `__has_cpp_attribute(likely)`, 201803L; its conversion defines those tests, and an #if takes the branch of the
  // compiler's answer, where a query the file does not list is an error (Blender's fast_float.h took its `#ifdef
  // __has_cpp_attribute` fallback where clang has the test).
  struct SystemHeaders
  {
    struct Context
    {
      std::map<std::string, std::optional<std::string>> with; // the library's values it holds for (nullopt: #undef)
      MacroTable macros;                                     // what an #include of the header defines there
      std::set<std::string> optimization;                    // and the names it leaves undefined there
      std::set<std::string> functions;                       // and its function-like macros that are functions too there
    };
    struct Header
    {
      MacroTable macros;                  // what an #include of it defines
      std::set<std::string> depends;      // the library's macros that change them: as context has them, or an error
      std::set<std::string> optimization; // the tested names it defines otherwise at -O0 than at -O2: left undefined
      std::set<std::string> functions;    // its function-like macros whose names it declares a function of too
      std::vector<Context> contexts;      // where the library has made `depends` macros otherwise: their sections
    };
    std::map<std::string, Header> found;  // a header as an #include names it
    std::set<std::string> missing;        // the headers the build does not find
    std::set<std::string> failing;        // and those it finds that do not compile alone (an #error off their platform)
    std::set<std::string> optimization;   // the headers' optimization names, all of them (the errors name them so)
    std::vector<std::string> declarations; // the `declare` lines' C declarations: a function's or a type's
    // Their string macros, which the conversion writes at every use as their literals, whatever a file includes
    // (systemStringMacros): each one's body, as the headers define it
    std::map<std::string, std::string> strings;
    std::set<std::string> featureTests;          // the feature tests the build's compiler defines (`feature` lines)
    std::map<std::string, std::string> features; // and its answers, by query (featureQuery), each an #if's number
    // Two texts of an object-like macro's body that clang compiles as one constant, of one value and type (`same`
    // lines), both ways: a section's, and the one C has for the name after the header where another header defined it
    // first, which C keeps. FreeBSD's INT_MAX is sys/limits.h's `__INT_MAX` (machine/_limits.h's 0x7fffffff) in
    // <sys/param.h>'s section, which includes that file alone, and clang's limits.h's `__INT_MAX__` (2147483647) after
    // an #include of it where <limits.h> came first: clang's limits.h includes FreeBSD's, which includes sys/limits.h,
    // then defines its own, and sys/param.h's include of sys/limits.h reads nothing then, the file's guard defined.
    // sameMacro takes one for the other, as the conversion of either makes the same of the code that uses it.
    std::set<std::pair<std::string, std::string>> same;
    std::string file;                     // system-macros-PLATFORM.txt, as the errors name it
    const MacroTable* context = nullptr;  // the build's macros before its files' (SourceConfiguration's cDefines)
  };

  // A C library's system headers' function-like macros that its code may call (systemFunctionMacros), by name: their
  // parameters and body.
  using SystemMacros = std::map<std::string, std::pair<std::vector<std::string>, std::string>>;

  // The file's lines: `#include <H>` begins H's macros, `depends NAME ...` names the library's macros they depend
  // on, `optimization NAME ...` the names they leave undefined and `functions NAME ...` its function-like macros that
  // are functions too, then clang's `#define NAME BODY` and `#define NAME(P) BODY` lines; `missing <H>` names a header
  // the build does not find, `failing <H>` one it finds that does not compile alone; `//` begins a comment. A second
  // `#include <H>` begins H's macros where the library has made some of its `depends` macros otherwise than the
  // build's flags: `with #define NAME BODY` and `with #undef NAME` lines, the library's values there, first, then its
  // `optimization`, `functions` and #define lines. `declare DECLARATION;` lines, after the headers' sections, declare a
  // function or a type (a typedef, an enumeration, a struct, a union) as kpp's C import does. `same NAME BODY`, after a
  // section's `#define NAME BODY` of an object-like macro, is another text of it that C has after the header in some
  // files, one constant with it (SystemHeaders::same). `feature NAME` names a
  // feature test the build's compiler defines (featureTestNames) and `feature NAME(ARGUMENT) VALUE` its answer to a
  // query, a number, outside the headers' sections. Empty on an error, which `error` says.
  SystemHeaders readSystemHeaders(const std::string& text, std::string& error)
  {
    SystemHeaders out;
    SystemHeaders::Header* section = nullptr;
    SystemHeaders::Context* context = nullptr; // (the section's, where it is a context's)
    std::string contextHeader;                 // (its #include line, as an error names it)
    size_t contextLine = 0;
    bool contextChecked = false;
    // NAME and its entry of a `#define NAME BODY` or `#define NAME(P) BODY` line, from `at` on; false without a `)`
    auto definition = [](const std::string& line, size_t at, std::string& name, std::string& entry)
    {
      size_t nameEnd = line.find_first_of(" (", at);
      name = line.substr(at, nameEnd == std::string::npos ? std::string::npos : nameEnd - at);
      if (nameEnd != std::string::npos && line[nameEnd] == '(')
      {
        size_t close = line.find(')', nameEnd);
        if (close == std::string::npos)
          return false;
        entry = functionMacroEntry(line.substr(nameEnd + 1, close - nameEnd - 1), close + 1 < line.size() ? line.substr(close + 2) : std::string());
      }
      else
        entry = nameEnd == std::string::npos ? std::string() : line.substr(nameEnd + 1);
      return true;
    };
    // (a context's section says which values it holds for, and no two say the same)
    auto contextDone = [&]()
    {
      if (!context || contextChecked)
        return true;
      contextChecked = true;
      if (context->with.empty())
      {
        error = "line " + std::to_string(contextLine) + ": a second line of " + contextHeader;
        return false;
      }
      for (const SystemHeaders::Context& other : section->contexts)
        if (&other != context && other.with == context->with)
        {
          error = "line " + std::to_string(contextLine) + ": a second section of " + contextHeader + " with the same values";
          return false;
        }
      return true;
    };
    size_t number = 0;
    for (size_t start = 0; start < text.size();)
    {
      size_t e = text.find('\n', start);
      if (e == std::string::npos)
        e = text.size();
      std::string line = text.substr(start, e - start);
      start = e + 1;
      ++number;
      while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        line.pop_back();
      if (line.empty() || line.rfind("//", 0) == 0)
        continue;
      auto header = [](const std::string& rest)
      {
        size_t a = rest.find_first_not_of(' ');
        if (a == std::string::npos || (rest[a] != '<' && rest[a] != '"') || rest.back() != (rest[a] == '<' ? '>' : '"') || rest.size() - a < 3)
          return std::string();
        return rest.substr(a + 1, rest.size() - a - 2);
      };
      bool with = line.rfind("with ", 0) == 0;
      if (context && !with && !contextDone())
        return {};
      if (line.rfind("#include ", 0) == 0 || line.rfind("missing ", 0) == 0 || line.rfind("failing ", 0) == 0)
      {
        std::string spelled = line.substr(line.find(' ') + 1);
        std::string name = header(spelled);
        if (name.empty())
        {
          error = "line " + std::to_string(number) + ": no header <NAME> or \"NAME\": " + line;
          return {};
        }
        context = nullptr;
        if (line[0] == '#' && out.found.count(name))
        {
          // (a context's section, which its `with` lines must say)
          section = &out.found[name];
          context = &section->contexts.emplace_back();
          contextHeader = spelled;
          contextLine = number;
          contextChecked = false;
          continue;
        }
        if (out.found.count(name) || out.missing.count(name) || out.failing.count(name))
        {
          error = "line " + std::to_string(number) + ": a second line of " + spelled;
          return {};
        }
        section = line[0] == '#' ? &out.found[name] : nullptr;
        if (line[0] == 'm')
          out.missing.insert(name);
        else if (line[0] == 'f')
          out.failing.insert(name);
        continue;
      }
      if (with)
      {
        std::string name, entry;
        if (!context || !context->macros.empty() || !context->optimization.empty() || !context->functions.empty())
        {
          error = "line " + std::to_string(number) + ": a `with` line not after a second #include of a header: " + line;
          return {};
        }
        if (line.rfind("with #define ", 0) == 0 && definition(line, 13, name, entry) && !name.empty())
          context->with[name] = entry;
        else if (line.rfind("with #undef ", 0) == 0 && line.size() > 12 && line.find(' ', 12) == std::string::npos)
          context->with[line.substr(12)] = std::nullopt;
        else
        {
          error = "line " + std::to_string(number) + ": neither `with #define NAME BODY` nor `with #undef NAME`: " + line;
          return {};
        }
        continue;
      }
      if (line.rfind("declare ", 0) == 0)
      {
        if (line.back() != ';')
        {
          error = "line " + std::to_string(number) + ": a declaration without its `;`: " + line;
          return {};
        }
        out.declarations.push_back(line.substr(8));
        section = nullptr; // (a #define after it is no header's)
        context = nullptr;
        continue;
      }
      if (line.rfind("feature ", 0) == 0)
      {
        std::string rest = line.substr(8);
        size_t open = rest.find('('), close = rest.rfind(')');
        std::string name = rest.substr(0, open);
        if (!featureTestNames.count(name))
        {
          error = "line " + std::to_string(number) + ": a feature line of no feature test the converter reads (__has_attribute, " +
                  "__has_cpp_attribute and the like): " + line;
          return {};
        }
        if (open == std::string::npos)
          out.featureTests.insert(name);
        else
        {
          size_t a = close == std::string::npos ? std::string::npos : rest.find_first_not_of(' ', close + 1);
          std::string value = a == std::string::npos ? std::string() : rest.substr(a);
          bool numeric = !value.empty() && isdigit((unsigned char)value[0]) &&
                         std::all_of(value.begin(), value.end(), [](char ch) { return isalnum((unsigned char)ch) != 0; });
          if (close == std::string::npos || close < open || !numeric)
          {
            error = "line " + std::to_string(number) + ": neither `feature NAME` nor `feature NAME(ARGUMENT) VALUE`, a number: " + line;
            return {};
          }
          if (!out.features.emplace(featureQuery(name, rest.substr(open + 1, close - open - 1)), value).second)
          {
            error = "line " + std::to_string(number) + ": a second answer to its query: " + line;
            return {};
          }
        }
        section = nullptr; // (a #define after it is no header's)
        context = nullptr;
        continue;
      }
      bool depends = line.rfind("depends ", 0) == 0, optimization = line.rfind("optimization ", 0) == 0,
           functions = line.rfind("functions ", 0) == 0;
      if ((depends || optimization || functions) && section && (context ? !depends && context->macros.empty() : section->macros.empty()))
      {
        for (size_t a = line.find(' '); (a = line.find_first_not_of(' ', a)) != std::string::npos;)
        {
          size_t b = std::min(line.find(' ', a), line.size());
          (depends        ? section->depends
           : functions    ? (context ? context->functions : section->functions)
           : context      ? context->optimization
                          : section->optimization)
            .insert(line.substr(a, b - a));
          if (optimization)
            out.optimization.insert(line.substr(a, b - a));
          a = b;
        }
        continue;
      }
      if (line.rfind("same ", 0) == 0 && section)
      {
        // (the name's #define before it in the section, an object-like macro's)
        size_t nameEnd = line.find(' ', 5);
        std::string name = line.substr(5, nameEnd == std::string::npos ? std::string::npos : nameEnd - 5);
        const MacroTable& macros = context ? context->macros : section->macros;
        auto defined = macros.find(name);
        if (nameEnd == std::string::npos || defined == macros.end() || isFunctionMacroEntry(defined->second) ||
            defined->second.empty())
        {
          error = "line " + std::to_string(number) + ": a `same NAME BODY` line of no object-like macro the section defines before it: " + line;
          return {};
        }
        out.same.insert({defined->second, line.substr(nameEnd + 1)});
        out.same.insert({line.substr(nameEnd + 1), defined->second});
        continue;
      }
      if (line.rfind("#define ", 0) != 0 || !section)
      {
        error = "line " + std::to_string(number) +
                (section ? ": neither #include, depends, optimization or functions (before the header's #defines), #define, declare, missing nor "
                           "failing: "
                         : ": a #define, depends, optimization or functions before any #include, or after a declare line: ") +
                line;
        return {};
      }
      std::string name, entry;
      if (!definition(line, 8, name, entry))
      {
        error = "line " + std::to_string(number) + ": a function-like macro without its `)`: " + line;
        return {};
      }
      (context ? context->macros : section->macros)[name] = entry;
    }
    if (!contextDone())
      return {};
    for (const auto& [query, value] : out.features)
      if (!out.featureTests.count(query.substr(0, query.find('('))))
      {
        error = "an answer to " + query + ", a feature test no `feature " + query.substr(0, query.find('(')) + "` line says the compiler defines";
        return {};
      }
    return out;
  }

