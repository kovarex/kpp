// FileConverterPreprocessorLines.inl: FileConverter's members: preprocessor lines: #define to kpp, #if marks.
// Part of convert.cpp, included in struct FileConverter's body in Converter/FileConverter.hpp (a file of its own since 2026-11-05, moved without a change).

    // Whether an include of header, whose name (base) a line of c-headers.txt gives, is that interface header: any
    // include of a name a line gives alone; of one that lines give by paths, an include whose path, past its `./` and
    // `../`, ends as one of theirs or one of theirs ends as it does, at a `/` (include/SDL3/SDL_dialog.h is
    // <SDL3/SDL_dialog.h> and "SDL_dialog.h"; sys/types.h is no <opensubdiv/sdc/types.h>, which Blender's conversion
    // imported as C until 2026-12-07, its c-headers.txt giving the C headers of names of its own files by their paths).
    bool cInterfaceInclude(const std::string& header, const std::string& base) const
    {
      if (!cInterfacePaths || !cInterfaceBareNames || cInterfaceBareNames->count(base))
        return true;
      std::string path = header;
      std::replace(path.begin(), path.end(), '\\', '/');
      while (path.rfind("./", 0) == 0 || path.rfind("../", 0) == 0)
        path.erase(0, path.find('/') + 1);
      auto endsAs = [](const std::string& longer, const std::string& end)
      {
        return longer.size() >= end.size() && longer.compare(longer.size() - end.size(), end.size(), end) == 0 &&
               (longer.size() == end.size() || longer[longer.size() - end.size() - 1] == '/');
      };
      return std::any_of(cInterfacePaths->begin(), cInterfacePaths->end(),
                         [&](const std::string& line) { return endsAs(line, path) || endsAs(path, line); });
    }

    // An object-like #define's body as its uses get it: without comments, continuations and runs of spaces.
    std::string objectMacroBody(const std::string& line) const
    {
      size_t p = line.find("define") + 6;
      while (p < line.size() && isspace((unsigned char)line[p]))
        ++p;
      while (p < line.size() && isIdentChar(line[p]))
        ++p;
      std::string text = continuationsAsSpaces(line.substr(p)), body;
      for (size_t i = 0; i < text.size();)
        if (text.compare(i, 2, "//") == 0)
          break;
        else if (text.compare(i, 2, "/*") == 0)
        {
          size_t e = text.find("*/", i + 2);
          body += ' ';
          i = e == std::string::npos ? text.size() : e + 2;
        }
        else if (size_t raw = rawStringEnd(text, i); raw != std::string_view::npos)
        {
          body += text.substr(i, raw - i);
          i = raw;
        }
        else if (text[i] == '"' || (text[i] == '\'' && !isDigitSeparator(text, i)))
        {
          size_t e = i + 1;
          while (e < text.size() && text[e] != text[i])
            e += text[e] == '\\' ? 2 : 1;
          e = std::min(e + 1, text.size());
          body += text.substr(i, e - i);
          i = e;
        }
        else
          body += text[i++];
      body = collapsedSpaces(body);
      size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
      return a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
    }

    std::string macroToKpp(const std::string& line, uint32_t offset)
    {
      const size_t todosBefore = todos.size();
      std::string out = macroToKppText(line, offset);
      if (!isScopeHeader)
        return out;
      // (one between a type's members is its users' as any, OpenSSL's GEN_DNS in its struct GENERAL_NAME_st, one in a
      // function's body the function's)
      const bool fileScope = atFileScope(offset);
      const uint32_t place = fileScope ? offset : behindTypeAround(offset);
      if (place == UINT32_MAX)
        return out;
      size_t p = line.find("define") + 6;
      while (p < line.size() && isspace((unsigned char)line[p]))
        ++p;
      size_t nameStart = p;
      while (p < line.size() && isIdentChar(line[p]))
        ++p;
      std::string name = line.substr(nameStart, p - nameStart);
      bool functionLike = p < line.size() && line[p] == '(';
      std::string body = collapsedSpaces(directiveWithoutComments(collapsedSpaces(continuationsAsSpaces(line.substr(p)))));
      std::vector<std::string> params;
      if (functionLike)
      {
        size_t close = body.find(')');
        std::string list = close == std::string::npos ? std::string() : body.substr(1, close - 1);
        for (size_t start = 0; start <= list.size();)
        {
          size_t comma = list.find(',', start);
          std::string param = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
          size_t a = param.find_first_not_of(" \t"), b = param.find_last_not_of(" \t");
          if (a != std::string::npos)
            params.push_back(param.substr(a, b - a + 1));
          if (comma == std::string::npos)
            break;
          start = comma + 1;
        }
        body = close == std::string::npos ? std::string() : body.substr(close + 1);
        standardVariadicParameter(params, body);
      }
      size_t a = body.find_first_not_of(" \t\r\n"), b = body.find_last_not_of(" \t\r\n");
      body = a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
      interfaceMacros.push_back({name, functionLike, params, body, offset, lineOf(offset)});
      InterfaceMacro& macro = interfaceMacros.back();
      std::string indent = line.substr(0, line.find('#'));
      if (!functionLike && cOwnConstant(name))
      {
        macro.named = true;
        return interfaceMacroNamed(indent, out, offset);
      }
      if (!functionLike && cStandardName(name))
      {
        counts.add("C standard names an interface header defines where C's headers did not (left to them)");
        macro.named = true;
        return out;
      }
      // A string (zlib.h's `#define ZLIB_VERSION "1.3.2"`): a constant array of its characters, as the
      // literal is (sizeof is the literal's). The library's own files keep it written out (a literal
      // may be concatenated with another there).
      if (fileScope && !functionLike && !body.empty() && body[0] == '"' && isStringLiterals(body))
      {
        counts.add("C string macros of the interface written constants of the library's scope");
        macro.named = true;
        return interfaceMacroNamed(indent, indent + "const char " + name + "[] = " + body + ";", offset);
      }
      // A type (zconf.h's `#define z_off_t long long`): an alias of it.
      if (fileScope && !functionLike && isTypeWords(body))
      {
        counts.add("C type macros of the interface written aliases of the library's scope");
        macro.named = true;
        std::string type = body;
        for (size_t k = type.find("__int64"); k != std::string::npos; k = type.find("__int64", k))
          type.replace(k, 7, "long long");
        return interfaceMacroNamed(indent, indent + "using " + name + " = " + type + ";", offset);
      }
      // A guard, or a parameter list's wrapper (zconf.h's `#define OF(args) args`, for K&R C's prototypes)
      if (body.empty() || (functionLike && params.size() == 1 && body == params[0]))
      {
        counts.add("C macros of the interface that are no value (guards, linkage words)");
        return out;
      }
      // Any other is what the output's other files let it be, once all are converted (InterfaceMacros.inl)
      macro.open = true;
      macro.todosBefore = todosBefore;
      counts.add("todo", int(todosBefore) - int(todos.size())); // (what macroToKppText said of it)
      todos.resize(todosBefore);
      // (what stands in the header's converted text for it)
      const std::string mark = "/*kpp:interface " + interfaceMacroID(offset) + "*/";
      if (fileScope)
      {
        macro.written = out;
        return indent + mark;
      }
      insertBefore(place, mark + "\n");
      return out;
    }

    // An interface's #define line in the marks of its converted text
    std::string interfaceMacroID(uint32_t offset) const { return in.path.filename().string() + ":@" + std::to_string(offset); }

    // The name a #define line gives an interface's scope, marked where another platform's conversion may write it otherwise.
    std::string interfaceMacroNamed(const std::string& indent, const std::string& declaration, uint32_t offset) const
    {
      if (!convertMarks)
        return declaration;
      const std::string id = interfaceMacroID(offset);
      return indent + "/*kpp:if " + id + "*/\n" + declaration + "\n" + indent + "/*kpp:endif " + id + "*/";
    }

    // Behind the type that the file's top level declares around an offset, past the comments on its last line; UINT32_MAX for
    // none.
    uint32_t behindTypeAround(uint32_t offset)
    {
      const CTopLevelRange* around = cTopLevelAround(offset);
      if (!around || around->declaration->kind == NodeKind::FunctionDecl)
        return UINT32_MAX;
      auto semicolon = std::find_if(toks.begin(), toks.end(), [&](const Token& t) { return t.offset + t.length >= around->to && t.is(P::Semi); });
      if (semicolon == toks.end())
        return UINT32_MAX;
      size_t at = semicolon->offset + 1;
      while (at < text.size() && text[at] != '\n')
        if (text.compare(at, 2, "/*") == 0)
          at = std::min(text.find("*/", at + 2), text.size() - 2) + 2;
        else if (text.compare(at, 2, "//") == 0)
          at = std::min(text.find('\n', at), text.size());
        else if (isspace((unsigned char)text[at]))
          ++at;
        else
          return uint32_t(at); // (another declaration begins on the line)
      return uint32_t(std::min(at + 1, text.size()));
    }

    // A name of C's standard headers that an interface header defines where they did not (zconf.h's
    // `#ifndef SEEK_SET`): the C headers' (stdio's), never the library's, so not its constant.
    static bool cStandardName(const std::string& name)
    {
      static const std::set<std::string> names = {"SEEK_SET", "SEEK_CUR", "SEEK_END", "NULL", "EOF", "TRUE", "FALSE", "BUFSIZ", "FILENAME_MAX"};
      return names.count(name) != 0;
    }
    // Whether a macro's body is a type of C's words alone (`long long`, `unsigned`, `__int64`).
    static bool isTypeWords(const std::string& body)
    {
      static const std::set<std::string> words = {"unsigned", "signed", "long", "short", "int", "char", "float", "double", "void", "__int64"};
      bool any = false;
      for (size_t i = 0; i < body.size();)
        if (isalpha((unsigned char)body[i]) || body[i] == '_')
        {
          size_t e = i;
          while (e < body.size() && isIdentChar(body[e]))
            ++e;
          if (!words.count(body.substr(i, e - i)))
            return false;
          any = true;
          i = e;
        }
        else if (body[i] == ' ' || body[i] == '\t')
          ++i;
        else
          return false;
      return any;
    }
    // Whether a macro's body is a type's name: a name, or a qualified one, whose last part the program declares or
    // names as a type and never as a value that a name outside a class finds (ProgramNames::typeNames, freeValueNames:
    // Blender's listbase.cc `#define SORT_IMPL_LINKTYPE Link` names DNA_listBase.h's struct Link, beside the enumerator
    // Link of Bullet's `struct eFeature { enum _ { None, Node, Link, ... }; }`; until 2026-12-13 any value of the name
    // made the macro a constant, `const auto SORT_IMPL_LINKTYPE = Link;`, and each use of it as a type an error).
    bool isTypeName(const std::string& body) const
    {
      if (!programNames || body.empty() || !(isalpha((unsigned char)body[0]) || body[0] == '_'))
        return false;
      bool plain = std::all_of(body.begin(), body.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; });
      if (!plain && !isQualifiedName(body))
        return false;
      size_t colon = body.rfind(':');
      std::string last = colon == std::string::npos ? body : body.substr(colon + 1);
      return programNames->typeNames.count(last) && !programNames->freeValueNames.count(last);
    }

    // Turns `#define NAME body` into a constant where the body is one, else a TODO comment.
    std::string macroToKppText(const std::string& line, uint32_t offset)
    {
      size_t p = line.find("define") + 6;
      while (p < line.size() && isspace((unsigned char)line[p]))
        ++p;
      size_t nameStart = p;
      while (p < line.size() && isIdentChar(line[p]))
        ++p;
      std::string name = line.substr(nameStart, p - nameStart);
      bool functionLike = p < line.size() && line[p] == '(';
      std::string body = line.substr(p);
      size_t comment = lineCommentAt(body); // (outside literals: SDL's shader sources)
      std::string trailing;
      if (comment != std::string::npos)
      {
        trailing = " " + body.substr(comment);
        body = body.substr(0, comment);
      }
      // (a `\` at its end continues it onto an empty line)
      while (!body.empty() && (isspace((unsigned char)body.back()) || body.back() == '\\'))
        body.pop_back();
      while (!body.empty() && isspace((unsigned char)body.front()))
        body.erase(body.begin());
      // The Windows version a C++ source gives the Windows headers before it includes them (OpenTTD's stdafx.h, `#define
      // NTDDI_VERSION NTDDI_WIN7` and `#define _WIN32_WINNT 0x0601`): the import's, as a C compiler's -D (design.md 5,
      // `extern "C" define`), the version whose declarations and layouts the headers then give. Until 2026-12-05 a constant
      // of the program's, a second name beside the import's own ("'_WIN32_WINNT' is declared here and in the imported C
      // headers"), and the import had the headers' default version.
      static const std::set<std::string> windowsVersionMacros = {"NTDDI_VERSION", "_WIN32_WINNT", "WINVER", "_WIN32_WINDOWS", "_WIN32_IE"};
      if (!functionLike && !in.c && windowsVersionMacros.count(name))
      {
        counts.add("Windows version macros written as the import's");
        return line.substr(0, line.find('#')) + "extern \"C\" define " + name + (body.empty() ? "" : " = " + body) + ";" + trailing;
      }
      if ((knownMacros.count(name) || knownFunctionMacros.count(name) || argumentMacros.count(name) || argumentMacroFor(name)) &&
          !ownMacro(name))
      {
        counts.add("macro known");
        return ""; // its uses are rewritten
      }
      if (functionLike)
      {
        // A function-like macro of this file (HANDLE_CASE in Listener.cpp): its uses in this file
        // are expanded in place by convertTokens.
        size_t close = body.find(')');
        if (close != std::string::npos)
        {
          LocalMacro m;
          std::string paramText = body.substr(1, close - 1);
          // A parameter list continued over lines (CALCULATE_VERTICES): the line ends are spaces.
          for (char& ch : paramText)
            if (ch == '\\' || ch == '\r' || ch == '\n')
              ch = ' ';
          size_t start = 0;
          while (start <= paramText.size())
          {
            size_t comma = paramText.find(',', start);
            std::string param = paramText.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            while (!param.empty() && isspace((unsigned char)param.front()))
              param.erase(param.begin());
            while (!param.empty() && isspace((unsigned char)param.back()))
              param.pop_back();
            if (!param.empty())
              m.params.push_back(param);
            if (comma == std::string::npos)
              break;
            start = comma + 1;
          }
          m.body = collapsedSpaces(continuationsAsSpaces(body.substr(close + 1)));
          while (!m.body.empty() && isspace((unsigned char)m.body.front()))
            m.body.erase(m.body.begin());
          while (!m.body.empty() && isspace((unsigned char)m.body.back()))
            m.body.pop_back();
          standardVariadicParameter(m.params, m.body);
          if (std::optional<std::string> failure = kppReleaseAssert(name, m.params, m.body))
          {
            counts.add("release_assert written as kpp's statement");
            return line.substr(0, line.find('#')) +
                   "// release_assert is kpp's own statement, which takes its file, line and expression text where\n"
                   "// it is written. A failing one, and a failing assert, comes here, to " + *failure + "\n"
                   "// as the macro called it.\n"
                   "when (!config::tests) extern \"C\" void kpp_assert_failed(const char* file, i32 line, [[maybe_unused]] i32 column, const char* expression) { " + *failure +
                   "(file, line, expression); }\n"
                   "test void testAssertFailed(const char* file, i32 line, [[maybe_unused]] i32 column, const char* expression) { " + *failure +
                   "(file, line, expression); }" + trailing;
          }
          // (one that is nothing, too: GameRenderer.cpp's CHECK_AND_ADVANCE_STATE in Release; its uses
          // go)
          endLocalMacro(name, offset); // a redefinition without #undef replaces the earlier one
          m.from = offset;
          m.name = name;
          localMacros[name].push_back(m);
          counts.add(m.body.empty() ? "local function-like macros that are nothing" : "local function-like macro");
          return "";
        }
      }
      if (!functionLike)
        if (const std::string* value = cOwnConstant(name))
        {
          if (isScopeHeader)
          {
            // (the scope's: its users write zstd::ZSTD_CONTENTSIZE_UNKNOWN, its files the name)
            counts.add("C macro constants of the interface written constants of the library's scope");
            (*cScopeConstants)[name] = *value;
            // (C's null pointer by another name, zlib.h's `#define Z_NULL 0`: nullptr, as its uses are
            // written, so a user's `strm.zalloc = zlib::Z_NULL` is a pointer's)
            bool nullPointer = name.size() >= 4 && name.compare(name.size() - 4, 4, "NULL") == 0 && *value == "0";
            return line.substr(0, line.find('#')) + "const auto " + name + " = " + (nullPointer ? std::string("nullptr") : *value) + ";" + trailing;
          }
          counts.add("C macro constants of a .c file written private constants");
          return line.substr(0, line.find('#')) + "private const auto " + name + " = " + *value + ";" + trailing;
        }
      if (!functionLike && body == name)
      {
        // Crypto.cpp's `#define fileno fileno` (so that curl's `#ifndef fileno` declares nothing):
        // a use is the name itself, as the preprocessor leaves it.
        counts.add("macros naming themselves");
        return "// macro naming itself: " + line;
      }
      // (the text without its comments, as a header's macros are read: Blender's undo_system.cc, `#define undo_stack
      // _wm_undo_stack_disallow /* pass in as a variable always. */`, another name for a variable, until 2026-12-22 a constant;
      // and on one line: Eigen's `#define Unusable \` with the long name of the class on the next line, until 2026-12-27 a constant)
      auto withoutComments = [](const std::string& text)
      {
        std::string code = directiveWithoutComments(continuationsAsSpaces(text));
        size_t a = code.find_first_not_of(" \t\r\n"), b = code.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : code.substr(a, b - a + 1);
      };
      if (const LocalMacro* aliased = functionLike || body == name ? nullptr : localMacroAt(withoutComments(body), offset))
      {
        // Another name for a function-like macro (lobject.h's `#define setobj2s setobj`): that macro
        // under this name, expanded at its uses as the preprocessor expands it (a constant of it
        // would name no value), with the text that it has there (until 2026-12-29 the one that it had here).
        LocalMacro m = *aliased;
        endLocalMacro(name, offset);
        m.from = offset;
        m.to = UINT32_MAX;
        m.aliasOf = withoutComments(body);
        localMacros[name].push_back(m);
        counts.add("local function-like macro");
        return "";
      }
      // Made of string macros (lua.h's LUA_RELEASE): their literals; another name for a macro
      // written out at its uses (luaconf.h's `#define LUALIB_API LUA_API`, LUA_API being `extern
      // "C"`; open-vcdiff's `#define VCD_DFATAL VCD_ERROR`, VCD_ERROR starting an insertion into
      // std::cerr; re2's `#define LOG_QFATAL LOG_FATAL`, LOG_FATAL calling a function, a
      // LogMessageFatal of the use's file and line, which a constant would make once, as the program
      // starts, its destructor aborting): its text.
      if (!functionLike && !isStringLiterals(body) && objectMacros.count(name) &&
          (isStringLiterals(objectMacros.at(name)) || isSplicedMacroBody(objectMacros.at(name)) ||
           isStreamInsertionBody(objectMacros.at(name)) || (functionMacroNames && callsFunction(objectMacros.at(name), *functionMacroNames))))
        body = objectMacros.at(name);
      const std::string code = withoutComments(body);
      const FunctionMacroLookup* functions = functionMacrosSeen ? &functionMacrosSeen : nullptr;
      // (in C++ one whose text names the place of its use, its own words or a macro's that it names or calls, which the
      // file or another header defines: namesPlaceOfUse)
      auto placeOfUse = [&]()
      {
        return namesPlaceOfUse(body,
                               [&](const std::string& macro) -> const std::string*
                               {
                                 if (const LocalMacro* m = macro == name ? nullptr : localMacroAt(macro, offset))
                                   return &m->body;
                                 if (functions && macro != name)
                                   if (FunctionMacroText f = (*functions)(macro); f.body)
                                     return f.body;
                                 auto o = objectMacros.find(macro);
                                 return o == objectMacros.end() || macro == name ? nullptr : &o->second;
                               });
      };
      if (!functionLike && (isSplicedMacroBody(code) || isStreamInsertionBody(code) || isFallthroughAttribute(code) ||
                            (!in.c && functions && splicedCallText(code, *functions)) ||
                            (!in.c && placeOfUse()) || (!in.c && (isOperationBody(code) || isVoidValue(code))) ||
                            (isAliasMacro(name, code) && !localMacroAt(code, offset)) ||
                            (!in.c && namespaceNameMacroNames.count(name) && isPlainName(code)) ||
                            (functionMacroNames && callsFunction(code, *functionMacroNames)) || (!in.c && readsMemberOrElement(code)) ||
                            (!in.c && varyingNames && !isStringLiterals(code) && namesVaryingValue(code, *varyingNames)) ||
                            (!in.c && !isStringLiterals(code) && namesVaryingValue(code, std::set<std::string>{name})) ||
                            (!in.c && (objectMacrosOfSeveralTexts.count(name) || declaringMacros.count(name) ||
                                       (macrosOfOtherPlaces && macrosOfOtherPlaces->count(name)))) ||
                            (!in.c && !isStringLiterals(code) &&
                             (namesMacroOfNoConstant(code, name, objectMacros, functionMacroNames, varyingNames, 0, functions) ||
                              (functions && callsMacroOfNoConstant(code, *functions, objectMacros, functionMacroNames, varyingNames))))))
      {
        // Written out at its uses (convertTokens, objectMacros): declarations, a type, storage words, another name, a
        // namespace's name or one after `::` (eevee's `#define RAYTRACE_RADIANCE_FORMAT UFLOAT_11_11_10`, an
        // enumerator's, until 2026-12-14 a constant), whose uses the conversion wrote out before it read the texts
        // (writeOutNamespaceNameMacros: glog's `#define MUTEX_NAMESPACE glog_internal_namespace_`, until 2026-12-13
        // `const auto MUTEX_NAMESPACE = glog_internal_namespace_;`), the start of an insertion into a stream, a member
        // or an element read (cppWrittenOutObject), a value that may vary, in C++ the place of its use (each use's
        // file, line and function: namesPlaceOfUse), and in C++ a value that names the macro itself: C does not replace
        // the name in the macro's own text, where it names what it names without the macro (Blender's
        // bmesh_opdefines.cc `#define BM_FACE ((eBMOpSlotSubType_Elem)BM_FACE)`, the enumerator BM_FACE as another
        // enumeration's; until 2026-12-07 `const auto BM_FACE = ((eBMOpSlotSubType_Elem)BM_FACE);`, a constant that
        // read itself). In C++ also one whose whole text is a call of a function-like macro whose text is spliced
        // (splicedCallText): Blender's poison `#define U BLI_STATIC_ASSERT(false, "Global 'U' not allowed, only use
        // arguments passed in!")`, a static_assert at each use, of which there are none, was until 2026-12-20 the constant
        // `const auto U = static_assert(...);`, a parse error (blender.cc, preferences.cc, versioning_userdef.cc). C's are
        // C macro constants, written out at their uses too (cppinput's
        // c_object_macro_naming_itself_in_an_expansion). In C++ also one that names another macro written out whose
        // text can be no constant (namesMacroOfNoConstant: Blender's UI_TIME_SCRUB_MARGIN_Y, which names UI_SCALE_FAC,
        // the preferences' scale), wherever that one is defined, and one that calls a function-like macro whose text
        // can be no constant (callsMacroOfNoConstant: libmv's `#define LG VLOG(1)`), wherever the file sees that one
        // (functionMacrosSeen). And in C++ an operation, an operator between two operands outside any brackets, whose
        // operands the operators around each use take apart (isOperationBody: `#define SUM 1 + 2`, whose `SUM * 3` is 7;
        // until 2026-12-14 `const auto SUM = 1 + 2;`, 9, silently; C's macros are all written out at their uses). And in
        // C++ one that the lines the configuration keeps define with more than one text, whose uses read the definition
        // that holds there (objectMacrosOfSeveralTexts: Cycles' bvh.h writes its traversal functions from shadow_all.h and
        // traversal.h in place, each named by the `#define BVH_FUNCTION_NAME bvh_intersect` before it, 12 such texts; until
        // 2026-12-14 each was `const auto BVH_FUNCTION_NAME = bvh_intersect;`, another declaration of the name, and every
        // such function was named BVH_FUNCTION_NAME), one that a source file declares something by (declaringMacros), and one
        // whose text is a value of type void (isVoidValue).
        counts.add("spliced macros");
        definitionWrittenOut = true;
        // (its name alone: the text, the body, may be another on another platform, FileOperations'
        // `#define ftello64 _ftelli64` or `ftello`, where the converted files are to be the same;
        // the lines a continued definition took stay, blank)
        std::string commented = "// macro written out at its uses: " + name;
        for (char c : line)
          if (c == '\n')
            commented += '\n';
        return commented;
      }
      if (!functionLike && !body.empty())
      {
        // Continued over lines (lgc.c's `#define sweepphases \` with its value on the next line):
        // the lines without their backslashes.
        for (size_t k = body.find('\\'); k != std::string::npos; k = body.find('\\', k))
        {
          size_t e = k + 1;
          while (e < body.size() && (body[e] == ' ' || body[e] == '\t' || body[e] == '\r'))
            ++e;
          if (e < body.size() && body[e] == '\n')
            body.erase(k, 1);
          else
            k += 2; // an escape in a literal (`'\\'`)
        }
        bool constant = true;
        int quotes = 0, depth = 0;
        // Checked without its comments, with tabs and line ends as spaces (lstate.h's `#define
        // CIST_LUA\t(1<<0)\t/* ... */`) and with what a character literal holds as `x`
        // (lstrlib.c's `#define L_ESC '%'`).
        std::string checked = directiveWithoutComments(body);
        for (char& c : checked)
          if (c == '\t' || c == '\r' || c == '\n')
            c = ' ';
        for (size_t c = 0; c < checked.size(); ++c)
          if (checked[c] == '"')
          {
            for (++c; c < checked.size() && checked[c] != '"'; ++c)
              if (checked[c] == '\\')
                ++c;
          }
          else if (checked[c] == '\'' && !(c > 0 && isalnum((unsigned char)checked[c - 1]))) // not a digit separator
          {
            for (++c; c < checked.size() && checked[c] != '\''; ++c)
            {
              if (checked[c] == '\\' && c + 1 < checked.size())
                checked[c++] = 'x';
              checked[c] = 'x';
            }
          }
        // A qualified name in a value (re2's dfa.cc: `#define DeadState reinterpret_cast<DFA::State*>(1)`), but not as the
        // whole body, which is written out at its uses, each definition's where a file defines the name more than once
        // (objectMacroAt; OpenTTD's engines.h, `#define S LandscapeType::Tropic` and later `#define S EngineClass::Steam`,
        // whose constants were two of one name), nor in a string, whose `:` makes no constant as before.
        size_t bodyStart = checked.find_first_not_of(' '), bodyEnd = checked.find_last_not_of(' ');
        bool qualifiedName = bodyStart != std::string::npos && isQualifiedName(checked.substr(bodyStart, bodyEnd + 1 - bodyStart));
        // In C++ a choice in parentheses too (Blender's MEM_guardedalloc.h: MEM_MIN_CPP_ALIGNMENT,
        // `(__STDCPP_DEFAULT_NEW_ALIGNMENT__ < alignof(void *) ? __STDCPP_DEFAULT_NEW_ALIGNMENT__ : alignof(void *))`, which
        // its allocators' static_asserts name; until 2026-12-14 a TODO line, and each use "not declared"): a `:` that
        // closes a `?` of its parentheses, not a label's or an access specifier's (`public:`). One outside parentheses is
        // written out at its uses (isOperationBody); C's macros are all written out.
        std::vector<int> choices; // the parentheses' depth at each `?` whose `:` is to come
        for (size_t k = 0; k < checked.size(); ++k)
        {
          char c = checked[k];
          if (c == '"')
            ++quotes;
          else if (c == ':' && k + 1 < checked.size() && checked[k + 1] == ':' && !qualifiedName && quotes % 2 == 0)
            ++k;
          else if (c == '?' && !in.c && quotes % 2 == 0)
            choices.push_back(depth);
          else if (c == ':' && !in.c && quotes % 2 == 0 && !choices.empty() && choices.back() == depth)
            choices.pop_back();
          else if (!(isIdentChar(c) || strchr(" .+-*/()<>|&~!^,'\\xX", c)))
            constant = false;
          else if (quotes % 2 == 0)
          {
            depth += c == '(' ? 1 : c == ')' ? -1 : 0;
            if (c == ',' && depth == 0)
              constant = false; // a list (`2,1,0` for a resource script), not a value
          }
        }
        if (!choices.empty())
          constant = false; // (a `?` without its `:`)
        // A body of declaration words (`#define STBDDEF static`) is no value either; its comments' words are none
        // (lz4hc.h's `#define LZ4_STREAMHC_MINSIZE  262200  /* static size, for inter-version compatibility */`,
        // until 2026-11-22 a TODO, "'LZ4_STREAMHC_MINSIZE' is not declared" in Unreal's copy of LZ4).
        static const std::set<std::string> declarationWords = {"static", "inline", "extern", "const", "volatile", "register", "thread_local",
                                                              "constexpr", "virtual", "explicit", "friend", "typedef", "struct", "class",
                                                              "union", "enum", "template", "typename", "using", "namespace", "__forceinline",
                                                              "__inline", "__declspec", "__cdecl", "__stdcall", "__fastcall"};
        for (size_t k = 0; k < checked.size() && constant;)
        {
          if (checked[k] == '"')
          {
            size_t e = checked.find('"', k + 1);
            k = e == std::string::npos ? checked.size() : e + 1;
          }
          else if (isalpha((unsigned char)checked[k]) || checked[k] == '_')
          {
            size_t e = k;
            while (e < checked.size() && isIdentChar(checked[e]))
              ++e;
            if (declarationWords.count(checked.substr(k, e - k)))
              constant = false;
            k = e;
          }
          else if (isdigit((unsigned char)checked[k]))
          {
            while (k < checked.size() && isIdentChar(checked[k]))
              ++k;
          }
          else
            ++k;
        }
        // (a string of several literals too, written out as its literals: glibc's PRIu64 is `"l" "u"`, so SDL_stdinc.h's
        // `#define SDL_PRIu64 PRIu64` is; until 2026-11-30 a TODO line, which Windows' conversion, of `"llu"`, has not)
        if (constant && (quotes == 0 || quotes == 2 || isStringLiterals(body)) && cWrittenOutMacros &&
            (cWrittenOutMacros->count("*") || cWrittenOutMacros->count(name)))
        {
          counts.add("C macro constants written out at their uses");
          return std::string();
        }
        // (in C++ a string of several literals too: OpenImageIO's OIIO_INTRO_STRING, made of its version's string; and a string
        // whatever its characters are, Blender's `#define PYDOC_FILEPATH_LOAD_TYPE "\n\n:type: list[Callable[[str], None]]"`;
        // until 2026-12-22 a TODO line, their uses in code the literals)
        if (!in.c && isStringLiterals(body) ? true : constant && (quotes == 0 || quotes == 2))
        {
          // Its function-like macros expanded, as at a use (lgc.h's `#define WHITEBITS
          // bit2mask(WHITE0BIT, WHITE1BIT)`), without their pragma operators of diagnostics, as expandMacro writes a use
          // (diagnosticPragmaEnd): nlohmann json's `#define JSON_HEDLEY_NULL
          // JSON_HEDLEY_DIAGNOSTIC_DISABLE_CPP98_COMPAT_WRAP_(nullptr)`, whose macro wraps its argument in clang's
          // `_Pragma("clang diagnostic ignored \"-Wc++98-compat\"")` and two more, a macro json.hpp undefines at its end;
          // until 2026-12-20 its constant kept those, `const auto JSON_HEDLEY_NULL = _Pragma(...) ... nullptr;`, which kpp
          // does not parse ("expected ';' after declaration (at '_Pragma')" in Blender's conversion).
          if (!localMacros.empty())
            body = withoutDiagnosticPragmas(rescanMacros(body, offset, name));
          // A type's other name (Squirrel's `#define CHAINABLE_OBJ SQCollectable`, the base of its collectable
          // objects): an alias, where a constant named a variable as a class's base (until 2026-11-29, `const auto
          // CHAINABLE_OBJ = SQCollectable;`). A name the program declares or names as a type and never as a value.
          bool alias = quotes == 0 && isTypeName(withoutComments(body));
          // (in C++ this file's aliases that another file declares too renamed in it, as in its code: fileRenamesIn)
          if (!in.c)
            body = fileRenamesIn(body, offset);
          // In C++ a NULL in its value is nullptr, as the conversion writes it in code (knownMacros): kpp's import of the
          // C library's headers has C's NULL, `((void*)0)`, which converts to no other pointer without a cast (a
          // header's `#define NO_OVERLAY_TEXT NULL`, passed for a `const char*`). And a number the build defines, which no
          // converted file declares, is that number (Eigen's `#define EIGEN_CPLUSPLUS __cplusplus`).
          if (!in.c)
            for (size_t k = 0; k < body.size();)
            {
              // (a comment, which the constant keeps, is no code: a quote in it opened a literal, which took the code
              // after it for a literal, its NULL left, and a literal after it for code, a "NULL" in it written "nullptr")
              if (size_t end = commentEnd(body, k); end != std::string::npos)
                k = end;
              else if (size_t literal = quotedEnd(body, k); literal != std::string::npos)
                k = literal;
              else if (isalpha((unsigned char)body[k]) || body[k] == '_')
              {
                size_t e = k;
                while (e < body.size() && isIdentChar(body[e]))
                  ++e;
                if (body.compare(k, e - k, "NULL") == 0 && e - k == 4)
                {
                  body.replace(k, 4, "nullptr");
                  e += 3;
                }
                else if (auto number = objectMacros.find(body.substr(k, e - k)); number != objectMacros.end() && isNumberText(number->second))
                {
                  body.replace(k, e - k, number->second);
                  e = k + number->second.size();
                }
                k = e;
              }
              else
                ++k;
            }
          std::string declared = (alias ? "using " : "const auto ") + name + " = " + body + ";";
          counts.add(alias ? "macro naming a type to alias" : "macro to constant");
          std::string indent = line.substr(0, line.find('#'));
          // In a class's definition (StackWalker's `#define MAX_MODULE_NAME32 255` among its
          // members) the constant is the class's, not a data member of each object.
          const ScopeRange* innermost = nullptr;
          for (const ScopeRange& r : scopeRanges)
            if (r.begin <= offset && offset < r.end && (!innermost || r.begin >= innermost->begin))
              innermost = &r;
          if (in.c && innermost && innermost->classBody)
          {
            // C's macros are global (deflate.h's `#define LIT_BUFS 4` among internal_state's
            // members, used in deflate.c): the constant goes before the struct.
            const ScopeRange* outermost = innermost;
            for (const ScopeRange& r : scopeRanges)
              if (r.begin <= offset && offset < r.end && r.begin < outermost->begin)
                outermost = &r;
            size_t lineStart = text.rfind('\n', outermost->begin);
            lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
            cInsertBefore(uint32_t(lineStart), declared + "\n");
            counts.add("C macros defined in a struct written before it");
            return std::string();
          }
          // The same constant again in one scope, its #define after an #undef: the one above it is this one's too (Blender's
          // list_sort_impl.h, which listbase.cc writes in place twice, defines MAX_RANKS each time; until 2026-12-22 two
          // constants, "declared here and at"). Not in a function's body, whose blocks each have their own.
          const FunctionRange* functionAround = functionRangeAt(offset);
          auto again = [&](const std::string& constant)
          {
            if (in.c || (functionAround && functionAround->body <= offset))
              return false;
            auto [at, added] = macroConstantsWritten.emplace(std::pair(innermost ? innermost->begin : UINT32_MAX, name), constant);
            if (added || at->second != constant)
              return false;
            counts.add("macro constants that the file defines again with their text, once");
            return true;
          };
          auto definedAbove = [&]() { return indent + "// macro constant defined above: " + name + std::string(std::count(line.begin(), line.end(), '\n'), '\n'); };
          // A source file's, at its top level: its own, as no other file sees a .cpp file's macros (TraceLog's Codec.cpp
          // and Core's lz4hc.cpp, two copies of LZ4, each with its LZ4_VERSION_RELEASE), unless another file includes it.
          if (!in.c && !isHeader() && !includedElsewhere && !innermost)
          {
            if (braceDepthAt(offset) == 0)
            {
              if (again(declared))
                return definedAbove();
              counts.add("macro constants of a source file written private");
              fileScopeMacroConstants.insert(name);
              return indent + "private " + declared + trailing;
            }
            // (in an `extern "C" {` block, where no declaration is private: before the block, Codec.cpp's LZ4)
            if (uint32_t externAt = outermostExternCAt(offset); externAt != UINT32_MAX)
            {
              size_t lineStart = text.rfind('\n', toks[externAt].offset);
              std::string constant = "private " + declared + trailing;
              if (lineStart == std::string_view::npos)
                insert(0, constant + "\n");
              else
                insert(uint32_t(lineStart), "\n" + constant);
              counts.add("macro constants of a source file written private");
              fileScopeMacroConstants.insert(name);
              return std::string();
            }
            // (in a top-level function's body: the macro is the rest of the file's, not the function's, xxhash's
            // `#define XXH_SECRET_MERGEACCS_START 11` in XXH3_hashLong_64b_internal, which XXH3_hashLong_128b_internal
            // names too: before the function, unless the file defines the name again)
            if (uint32_t start = macroDefinitionLines(name) == 1 ? topLevelFunctionStartAt(offset) : UINT32_MAX; start != UINT32_MAX)
            {
              size_t lineStart = text.rfind('\n', start);
              std::string constant = "private " + declared + trailing;
              if (lineStart == std::string_view::npos)
                insert(0, constant + "\n");
              else
                insert(uint32_t(lineStart), "\n" + constant);
              counts.add("macro constants of a source file's function written private before it");
              fileScopeMacroConstants.insert(name);
              return std::string();
            }
          }
          // Inside a namespace (imgui.cpp's `#define STB_TEXTEDIT_K_LEFT 0x10000` in its namespace ImGuiStb, where it
          // configures the stb_textedit.h included after it): a macro is no namespace's, and the code after the
          // namespace names it too (InputTextEx's `case STB_TEXTEDIT_K_LEFT:`), where the namespace's constant is not
          // declared. A constant the code after its outermost scope names, whose value is literals alone (naming
          // nothing the scope declares), goes before that scope, as the preprocessor makes it every later line's:
          // private in a source file, whose macros no other file sees. (One only its scope's code names stays in it.) Before
          // the `extern "C" {` blocks around that scope too, where no declaration is private: TraceLog's Codec.cpp wraps
          // LZ4 in `extern "C++" { namespace Trace {` inside lz4.h's `extern "C" {` (until 2026-12-07 its LZ4_MEMORY_USAGE,
          // LZ4_MAX_INPUT_SIZE and LZ4_DISTANCE_MAX went in the block: "a private declaration declares a name of its file").
          // Literals are a null pointer's and a truth value's words too, and the names of the file's constants that the
          // conversion wrote at the file's scope before this one (fileScopeMacroConstants: Blender's ED_transform.hh,
          // `#define P_MIRROR_DUMMY (P_MIRROR | (1 << 1))` in namespace blender::ed::transform, and UI_interface_icons.hh's
          // `#define UI_NO_ICON_OVERLAY_TEXT NULL` in namespace blender::ui; until 2026-12-14 they stayed in their
          // namespaces, "not declared" where editmesh_extrude.cc and file_draw.cc name them in others: 27 errors of kpp's
          // check of Blender's conversion).
          // And the names of the program's constants that macros of its headers give, by literals too (literalMacroConstants), and
          // of the built-in types, in a cast: Blender's UI_interface_c.hh has `#define UI_TOOLBAR_COLUMN (1.25f *
          // ICON_DEFAULT_HEIGHT_TOOLBAR)` in namespace blender::ui, which area.cc names in namespace blender, and iTaSC's
          // ControlledObject.hpp `#define CONSTRAINT_ID_ALL ((unsigned int)-1)`. As written, or with its function-like macros
          // expanded: OpenImageIO's dds_pvt.h has `#define DDS_4CC_DXT1 DDS_MAKE4CC('D', 'X', 'T', '1')` in namespace
          // DDS_pvt, which its reader and writer name in others (until 2026-12-22 18 errors of kpp's check).
          auto constantOfTheProgram = [&](const std::string& word)
          { return fileScopeMacroConstants.count(word) || (literalMacroConstants && literalMacroConstants->count(word)); };
          bool literals = isValueOfLiterals(checked, constantOfTheProgram) || isValueOfLiterals(directiveWithoutComments(body), constantOfTheProgram);
          // A header's in the body of a function at its top level, which the code after the function names (the xxhash.h that
          // OpenColorIO has, `#define XXH_SECRET_MERGEACCS_START 11` in XXH3_hashLong_64b_internal, which
          // XXH3_hashLong_128b_internal names): before the function, as a source file's, a constant of the program, where its
          // value is literals, the file names it nowhere before and no file of the conversion gives the name another text.
          if (!in.c && !innermost && literals && !alias && (isHeader() || includedElsewhere) && macroDefinitionLines(name) == 1 &&
              macroNamesOfSeveralTexts && !macroNamesOfSeveralTexts->count(name))
            if (const FunctionRange* function = functionRangeAt(offset); function && function->body <= offset)
            {
              bool namedBefore = false, namedAfter = false;
              for (const Token& t : toks)
                if (t.getKind() == TokenKind::Identifier && text.substr(t.offset, t.length) == name)
                {
                  namedBefore = namedBefore || t.offset < offset;
                  namedAfter = namedAfter || t.offset >= function->end;
                }
              if (uint32_t start = topLevelFunctionStartAt(offset); namedAfter && !namedBefore && start != UINT32_MAX)
              {
                size_t lineStart = text.rfind('\n', start);
                insertBefore(lineStart == std::string_view::npos ? 0 : uint32_t(lineStart + 1), declared + trailing + "\n");
                counts.add("macro constants of a header's function that the code after it names written before it");
                fileScopeMacroConstants.insert(name);
                return std::string();
              }
            }
          if (!in.c && innermost && !innermost->classBody)
          {
            const ScopeRange* outermost = innermost;
            for (const ScopeRange& r : scopeRanges)
              if (r.begin <= offset && offset < r.end && r.begin < outermost->begin)
                outermost = &r;
            bool namedAfter = false;
            for (const Token& t : toks)
              if (t.offset >= outermost->end && t.getKind() == TokenKind::Identifier && text.substr(t.offset, t.length) == name)
                namedAfter = true;
            // In a function's body, a constant is a local, where the macro is the rest of the file's: one that the code
            // after the function names goes before its scope too, where the file defines the name once and names it
            // nowhere before (a use there is no use of the macro in C++, and would become one), private in a source file,
            // or a header's where no file of the conversion gives the name another text (Blender's
            // node_shader_bsdf_principled.cc defines `SOCK_BASE_COLOR_ID 0` and the other sockets' indexes among
            // node_declare's statements, in its namespace blender::nodes::node_shader_bsdf_principled_cc, and its
            // node_shader_gpu names them: until 2026-12-14 they were node_declare's locals, "not declared" there, 76
            // errors of kpp's check of Blender's conversion in eight shader nodes and the walk navigation).
            bool namedAfterFunction = false;
            if (const FunctionRange* function = functionRangeAt(offset); function && function->body <= offset && !namedAfter)
            {
              bool namedBefore = false;
              for (const Token& t : toks)
                if (t.getKind() == TokenKind::Identifier && text.substr(t.offset, t.length) == name)
                {
                  namedBefore = namedBefore || t.offset < offset;
                  namedAfterFunction = namedAfterFunction || t.offset >= function->end;
                }
              namedAfterFunction = namedAfterFunction && !namedBefore && macroDefinitionLines(name) == 1 &&
                                   (!(isHeader() || includedElsewhere) ||
                                    (macroNamesOfSeveralTexts && !macroNamesOfSeveralTexts->count(name)));
            }
            // A header's is its includers' too, in their namespaces as after them (Blender's BKE_node.hh, `#define
            // NODE_CLASS_INPUT 0` in namespace blender::bke, which material.cc names in namespace blender and the shader
            // nodes in their own; until 2026-12-08 the constant was blender::bke's, "not declared" there, 1,046 errors of
            // kpp's check of Blender's conversion): before its namespace too, a constant of the program, where no file of
            // the conversion gives the name another text (macroNamesOfSeveralTexts; one of several stays in its namespace,
            // as another file's of the name would clash with it there).
            bool includersOwn = !namedAfter && (isHeader() || includedElsewhere) && innermost->namespaceBlock &&
                                macroNamesOfSeveralTexts && !macroNamesOfSeveralTexts->count(name);
            if (literals && (namedAfter || includersOwn || namedAfterFunction) && !outermost->classBody && !alias)
            {
              uint32_t before = outermost->begin;
              if (uint32_t externAt = outermostExternCAt(outermost->begin); externAt != UINT32_MAX)
                before = toks[externAt].offset;
              // (at the start of the namespace's line, before what is written there: an insertion at the end of the line
              // before it went with that line where the conversion removes it, Blender's filelist_intern.hh `struct
              // BlendHandle;` before `namespace blender {`, and its FILEDIR_NBR_ENTRIES_UNSET was lost)
              size_t lineStart = text.rfind('\n', before);
              std::string constant = (isHeader() || includedElsewhere ? "" : "private ") + declared + trailing;
              insertBefore(lineStart == std::string_view::npos ? 0 : uint32_t(lineStart + 1), constant + "\n");
              counts.add(namedAfter           ? "macro constants of a namespace that the code after it names written before it"
                         : namedAfterFunction ? "macro constants of a function's body that the code after it names written before its scope"
                                              : "a header's macro constants of a namespace written before it");
              fileScopeMacroConstants.insert(name);
              return std::string();
            }
          }
          std::string written = innermost && innermost->classBody && !alias ? "static constexpr auto " + name + " = " + body + ";" : declared;
          // A source file's directly in a namespace's block, which that namespace's code alone names: private there, the file's
          // own as one at its top level is (Blender's bmesh operators, each with an EDGE_MARK of its own in namespace
          // blender: `#define EDGE_MARK 4`, `#define EDGE_MARK 1`), where another file's of its name does not clash with it.
          auto privately = [&](uint32_t at) -> std::string
          {
            if (in.c || isHeader() || includedElsewhere || !privateStandsAt(at))
              return written;
            counts.add("macro constants of a source file written private");
            return "private " + written;
          };
          // Among an enumeration's enumerators, where no declaration stands (Blender's DNA_space_enums.h defines
          // `SPACE_TYPE_NUM (SPACE_PROJECT + 1)` after eSpace_Type's last one): after the enumeration, whose enumerators its
          // value may name. Until 2026-12-07 it was written in the braces, which kpp's parse refused, losing the enumeration.
          // So among the elements of a declaration's initializer (Blender's uvedit_unwrap_ops.cc defines
          // `PACK_ROTATE_METHOD_AXIS_ALIGNED_OFFSET 3` among pack_rotate_method_items' items, where the ones it counts
          // start): after the declaration. Until 2026-12-12 it was written there, and the parse error ended the file's
          // check (949 errors of kpp's check of Blender's conversion).
          uint32_t enumClose = braceDepthAt(offset) > 0 ? enumBodyCloseAt(offset) : UINT32_MAX;
          uint32_t initializerClose = enumClose == UINT32_MAX && braceDepthAt(offset) > 0 ? initializerBodyCloseAt(offset) : UINT32_MAX;
          if (uint32_t close = enumClose != UINT32_MAX ? enumClose : initializerClose; close != UINT32_MAX)
          {
            uint32_t end = close;
            while (end + 1 < toks.size() && !toks[end].is(P::Semi) && !(end > close && (toks[end].is(P::LBrace) || toks[end].is(P::RBrace))))
              ++end;
            uint32_t head = enumClose != UINT32_MAX ? enumHeadAt(close) : openingBraceOf(close);
            size_t headLine = text.rfind('\n', toks[head != UINT32_MAX ? head : close].offset);
            headLine = headLine == std::string_view::npos ? 0 : headLine + 1;
            std::string headIndent;
            for (size_t k = headLine; k < text.size() && (text[k] == ' ' || text[k] == '\t'); ++k)
              headIndent += text[k];
            insert(endOffset(toks[end].is(P::Semi) ? end : close),
                   "\n" + headIndent + privately(toks[head != UINT32_MAX ? head : close].offset) + trailing);
            counts.add(enumClose != UINT32_MAX ? "macro constants among an enumeration's enumerators written after it"
                                               : "macro constants among an initializer's elements written after its declaration");
            return std::string();
          }
          // Among a switch's statements in C++, which reads a macro through the switch (libmv's brute_region_tracker.cc
          // defines `X 0xff` before its switch's first label, Blender's view3d_navigate_walk.cc JUMP_HEIGHT_FACTOR between
          // two cases, each named by the cases after it): before the switch, a constant in scope through its body. Written
          // there it was a declaration that the labels after it jump past (an error in C++ as in kpp), or, in a case, that
          // case's alone, as each of kpp's cases is a scope of its own: until 2026-12-14 it was written there, "not
          // declared" in the cases after it (23 errors of kpp's check of Blender's conversion). Where its value is literals
          // (naming nothing the switch declares), the file defines the name once, the switch is a statement of a block
          // (after `{`, `}` or `;`, the first on its line; a switch whose body holds it is a statement of that body, so the
          // outermost such), and the block names it nowhere from the switch to the #define nor after the macro's #undef (a
          // use there is no use of the macro, and would become one).
          if (uint32_t at = in.c || !literals ? UINT32_MAX : switchOfBody(innermostOpenBraceAt(offset)); at != UINT32_MAX)
          {
            uint32_t around = innermostOpenBraceAt(toks[at].offset);
            for (uint32_t outer = switchOfBody(around); outer != UINT32_MAX; outer = switchOfBody(around))
            {
              at = outer;
              around = innermostOpenBraceAt(toks[at].offset);
            }
            size_t lineStart = text.rfind('\n', toks[at].offset);
            lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
            bool firstOnLine = text.find_first_not_of(" \t", lineStart) == toks[at].offset;
            uint32_t blockClose = around == UINT32_MAX ? UINT32_MAX : closingBraceOf(around);
            size_t undefined = macroUndefinitionAfter(name, offset);
            bool named = false;
            for (const Token& t : toks)
              if (t.getKind() == TokenKind::Identifier && text.substr(t.offset, t.length) == name &&
                  ((t.offset >= toks[at].offset && t.offset < offset) ||
                   (blockClose != UINT32_MAX && t.offset >= undefined && t.offset < toks[blockClose].offset)))
                named = true;
            if (at > 0 && (toks[at - 1].is(P::LBrace) || toks[at - 1].is(P::RBrace) || toks[at - 1].is(P::Semi)) && firstOnLine &&
                blockClose != UINT32_MAX && !named && macroDefinitionLines(name) == 1)
            {
              insertBefore(uint32_t(lineStart), std::string(text.substr(lineStart, toks[at].offset - lineStart)) + declared + trailing + "\n");
              counts.add("macro constants among a switch's statements written before the switch");
              return std::string();
            }
          }
          // In a function's body, past which a `goto` before it jumps to a label behind it: at the start of the body, where no jump
          // passes it. Written there it was a variable whose initialization the jump skips, an error in C++ as in kpp ([stmt.dcl]
          // 3; until 2026-12-23 Blender's bmesh_polygon_edgenet.cc, which defines `EDGE_IS_NEW BM_ELEM_SELECT_UV` between its
          // `goto finally;` and the label). Not where the body has the name before, which is no use of the macro.
          if (const FunctionRange* function = in.c || alias ? nullptr : functionRangeAt(offset);
              function && function->body <= offset && gotoPasses(*function, offset) && !namedBetween(name, function->body, offset))
          {
            insert(function->body + 1, "\n" + indent + written + trailing);
            counts.add("macro constants of a function's body that a goto passes written at its start");
            return std::string(std::count(line.begin(), line.end(), '\n'), '\n');
          }
          if (again(written))
            return definedAbove();
          return indent + privately(offset) + trailing;
        }
      }
      todo(offset, "macro " + name + (functionLike ? "(...)" : "") + " kept as a comment");
      counts.add("macro todo");
      std::string commented = "// TODO(kpp) macro: ";
      for (char c : line)
      {
        commented += c;
        if (c == '\n')
          commented += "// ";
      }
      return commented;
    }

    void convertPreprocessor()
    {
      // Logical lines with continuations joined. A directive whose block comment goes on past its line (lstate.h's
      // `#define CIST_REENTRY (1<<2) /* call is running on same invocation of`, closed on the next line) ends at the end
      // of the line the comment closes on, as the preprocessor reads it (logicalLineEnd, preprocessText's lines).
      std::vector<std::pair<uint32_t, uint32_t>> lines;
      size_t pos = 0;
      bool commentOpen = false;
      while (pos < text.size())
      {
        size_t start = pos, end = logicalLineEnd(text, pos, commentOpen);
        commentOpen = blockCommentOpenAfter(text.substr(start, end - start), commentOpen);
        lines.push_back({uint32_t(start), uint32_t(end - start)});
        pos = end + 1;
      }
      // The configuration decided which lines stay (preprocessText, shared with the front end).
      Preprocessed own;
      if (!preprocessed)
        own = preprocessText(text, nullptr);
      const Preprocessed& decided = preprocessed ? *preprocessed : own;
      // C++: the object-like macros that the lines the configuration keeps define with more than one text, one of them
      // outside a function's body, whose value varies over the file as the preprocessor replaces each use by the
      // definition that holds there (objectMacrosOfSeveralTexts, written out at their uses). Texts each in a function's
      // body of its own are that function's constants (bmesh_region_match.cc's PRIME_VERT_SMALL, 7 in one function and
      // 11 in the next, each #undef'd at the function's end). A name the file #undefs before its first #define of it
      // has another text before that, its includes', outside any function's body: a header's `#define LIMIT 4`, which a
      // function's `#undef LIMIT` and `#define LIMIT 8` replace for the code after it, where a constant of the
      // function's text, the rest of the file's, would be the file's LIMIT before it too.
      if (!in.c)
      {
        struct Texts
        {
          std::string first;
          bool several = false, outsideFunction = false;
        };
        std::map<std::string, Texts> texts;
        // (and the names the file #undefs before it defines them: their includes' text, outside any function's body)
        std::set<std::string> undefinedFirst;
        size_t drop = 0;
        bool comment = false;
        for (auto [offset, length] : lines)
        {
          while (drop < decided.dropped.size() && decided.dropped[drop].second <= offset)
            ++drop;
          bool kept = !(drop < decided.dropped.size() && decided.dropped[drop].first <= offset);
          std::string line(text.substr(offset, length));
          bool commentAtStart = comment;
          comment = blockCommentOpenAfter(line, comment);
          size_t p = offset == 0 ? byteOrderMarkLength(text) : 0;
          while (p < line.size() && isspace((unsigned char)line[p]))
            ++p;
          if (!kept || commentAtStart || p >= line.size() || line[p] != '#')
            continue;
          ++p;
          while (p < line.size() && isspace((unsigned char)line[p]))
            ++p;
          bool undef = line.compare(p, 5, "undef") == 0;
          if (!undef && line.compare(p, 6, "define") != 0)
            continue;
          size_t n = p + (undef ? 5 : 6);
          while (n < line.size() && isspace((unsigned char)line[n]))
            ++n;
          size_t e = n;
          while (e < line.size() && isIdentChar(line[e]))
            ++e;
          if (n == p + (undef ? 5 : 6) || e == n)
            continue;
          if (undef)
          {
            if (!texts.count(line.substr(n, e - n)))
              undefinedFirst.insert(line.substr(n, e - n));
            continue;
          }
          if (e < line.size() && line[e] == '(')
            continue;
          std::string body = objectMacroBody(line);
          // (one that the program's files give each other by place is written out in each of them)
          if (macrosByPlace && macrosByPlace->count(line.substr(n, e - n)))
            objectMacrosOfSeveralTexts.insert(line.substr(n, e - n));
          const FunctionRange* function = functionRangeAt(offset);
          auto [at, added] = texts.emplace(line.substr(n, e - n), Texts{body});
          bool includes = added && undefinedFirst.count(at->first);
          at->second.several = at->second.several || includes || at->second.first != body;
          at->second.outsideFunction = at->second.outsideFunction || includes || !function || offset < function->body;
        }
        for (const auto& [name, t] : texts)
          if (t.several && t.outsideFunction)
            objectMacrosOfSeveralTexts.insert(name);
        for (size_t k = 0; givenMacros && k < givenMacros->size(); ++k)
          objectMacrosOfSeveralTexts.insert((*givenMacros)[k].name);
        // A source file's whose text is a name and that the file declares something by, itself or through another macro
        // (declaringMacros), written out at its uses too: C++ declares the text's name there, where a constant of the text
        // would be another declaration of the macro's (Blender's list_sort_impl.h, written in place in each file that sorts
        // a list, defines its function as `static list_node *list_sort_do(...)`, `#define list_sort_do SORT_IMPL_FUNC`,
        // and gpencil_cache_utils.cc has `#define SORT_IMPL_FUNC gpencil_tobject_sort_fn_r` before it: until 2026-12-22 a
        // constant SORT_IMPL_FUNC and a function SORT_IMPL_FUNC, declared twice).
        auto otherName = [&](const std::string& name) -> const std::string*
        {
          auto t = texts.find(name);
          return t != texts.end() && isPlainName(t->second.first) && t->second.first != name && !isTypeName(t->second.first) ? &t->second.first : nullptr;
        };
        if (!isHeader() && !includedElsewhere && std::any_of(texts.begin(), texts.end(), [&](const auto& t) { return otherName(t.first) != nullptr; }))
        {
          auto declares = [&](std::string name)
          {
            for (const std::string* text = otherName(name); text; text = otherName(name))
            {
              if (!declaringMacros.insert(name).second)
                break;
              objectMacros.emplace(name, *text);
              name = *text;
            }
          };
          for (uint32_t i = 0; i < toks.size(); ++i)
            if (toks[i].getKind() == TokenKind::Identifier && texts.count(std::string(spelling(i))) && declaredNameAt(i))
              declares(std::string(spelling(i)));
          // (and one that names a GoogleTest test, in code or in a macro's text: Cycles' util_half_test.h, `#define
          // TEST_CATEGORY_NAME util_half` and `TEST(TEST_CATEGORY_NAME, half_to_float)`, where util_half names nothing)
          if (googleTests)
            for (const std::string& name : googleTestNames(text))
              if (texts.count(name))
                declares(name);
        }
        // (a macro whose text names one of them, `#define TOTAL (LIMIT * 2)`, varies as a variable's value would: written
        // out at its uses, where the preprocessor rescans it, LIMIT's text there the one that holds there; a constant
        // would have one of LIMIT's texts for every use)
        if (!objectMacrosOfSeveralTexts.empty())
        {
          if (varyingNames)
            varyingNamesAndSeveralTexts = *varyingNames;
          varyingNamesAndSeveralTexts.insert(objectMacrosOfSeveralTexts.begin(), objectMacrosOfSeveralTexts.end());
          varyingNames = &varyingNamesAndSeveralTexts;
        }
      }
      size_t nextDrop = 0, nextNote = 0;
      bool inComment = false; // as in preprocessText: a line starting inside a block comment is no directive
      // An #if group whose directive is indented, as the code around it (`  #ifdef DEBUG`), with its
      // lines indented one more level (`    postLoadSetupRan = true;`): once the directive goes, its
      // lines are dedented by that level, where they stand as statements of the block around them, so
      // that their indentation says what they belong to (D's misleading-indentation check). The
      // directive's indentation, the dedent of its lines (-1 until its first line), and whether it may
      // dedent: not after a statement's head without a brace (`if (x)` above the #if), whose body the
      // group's line is.
      struct IndentedGroup
      {
        size_t directive;
        int dedent;
        bool allowed;
      };
      std::vector<IndentedGroup> indentedGroups;
      std::string lastCode; // the last code line written out, trimmed
      // A macro undefined at an offset, and defined by a line there, with what is written for the line.
      auto undefineMacro = [&](const std::string& name, uint32_t offset)
      {
        endLocalMacro(name, offset);
        if (auto range = ownMacroRanges.find(name); range != ownMacroRanges.end() && range->second.second == UINT32_MAX)
          range->second.second = offset;
        else if (range == ownMacroRanges.end())
          ownMacroRanges[name] = {0, offset}; // an included header's, until here (zstd_common.c's `#undef ZSTD_isError`)
        if (auto own = ownMacroDefinitions.find(name); own != ownMacroDefinitions.end() && own->second.back().to == UINT32_MAX)
          own->second.back().to = offset;
      };
      auto defineMacro = [&](const std::string& line, const std::string& name, bool functionLike, uint32_t offset)
      {
        if (!name.empty())
        {
          ownMacroRanges[name] = {offset, UINT32_MAX};
          std::vector<OwnMacroDefinition>& own = ownMacroDefinitions[name];
          if (!own.empty() && own.back().to == UINT32_MAX)
            own.back().to = offset; // (a redefinition without #undef replaces the earlier one)
          OwnMacroDefinition definition;
          definition.from = offset;
          definition.functionLike = functionLike;
          if (!functionLike)
            definition.body = objectMacroBody(line);
          own.push_back(std::move(definition));
        }
        definitionWrittenOut = false;
        std::string replacement = macroToKpp(line, offset);
        if (!name.empty() && definitionWrittenOut)
          ownMacroDefinitions[name].back().writtenOut = true;
        return replacement;
      };
      // Those that other files give the file up to an offset (givenMacros), as such lines, of which nothing is written.
      size_t nextGiven = 0;
      auto takeGivenMacros = [&](uint32_t to)
      {
        for (; givenMacros && nextGiven < givenMacros->size() && (*givenMacros)[nextGiven].at <= to; ++nextGiven)
        {
          const GivenMacro& macro = (*givenMacros)[nextGiven];
          if (macro.line.empty())
          {
            undefineMacro(macro.name, macro.at);
            continue;
          }
          const auto counted = counts;
          const size_t nameEnd = std::string_view("#define ").size() + macro.name.size();
          const bool functionLike = nameEnd < macro.line.size() && macro.line[nameEnd] == '(';
          defineMacro(macro.line, macro.name, functionLike, macro.at);
          if (auto local = localMacros.find(macro.name);
              functionLike && local != localMacros.end() && local->second.back().from == macro.at)
            local->second.back().body = replacedMacroBody(macro.name, local->second.back().body);
          counts = counted;
        }
      };
      for (auto [offset, length] : lines)
      {
        takeGivenMacros(offset);
        while (nextDrop < decided.dropped.size() && decided.dropped[nextDrop].second <= offset)
          ++nextDrop;
        bool active = !(nextDrop < decided.dropped.size() && decided.dropped[nextDrop].first <= offset);
        while (nextNote < decided.notes.size() && decided.notes[nextNote].first < offset)
          ++nextNote;
        for (; nextNote < decided.notes.size() && decided.notes[nextNote].first == offset; ++nextNote)
          todo(offset, decided.notes[nextNote].second);
        std::string line(text.substr(offset, length));
        bool commentAtStart = inComment;
        inComment = blockCommentOpenAfter(line, inComment);
        size_t p = offset == 0 ? byteOrderMarkLength(text) : 0;
        while (p < line.size() && isspace((unsigned char)line[p]))
          ++p;
        bool directive = !commentAtStart && p < line.size() && line[p] == '#';
        uint32_t removeLength = length + (offset + length < text.size() ? 1 : 0); // with its newline
        if (!directive)
        {
          if (!active)
          {
            remove(offset, removeLength);
            counts.add("lines dropped by #if");
          }
          else if (!commentAtStart && p < line.size())
          {
            size_t indent = 0;
            while (indent < line.size() && line[indent] == ' ')
              ++indent;
            // (not a line a token goes on into: a raw string's text stays as it is)
            auto inside = std::upper_bound(toks.begin(), toks.end(), offset, [](uint32_t at, const Token& t) { return at < t.offset + t.length; });
            bool inToken = inside != toks.end() && inside->offset < offset;
            // The indentation the block's statements have: its `{` line's and one level (two
            // spaces, the game's), where a line of a group whose directive stands at the block's own
            // level (`{` then `#ifndef HEADLESS` then the line) is already.
            auto statementIndent = [&]() -> size_t
            {
              int depth = 0, parens = 0;
              for (auto k = inside; k != toks.begin();)
              {
                --k;
                // (inside an open parenthesis, a call's arguments: a continuation line, as it is)
                if (k->is(P::RParen))
                  ++parens;
                else if (k->is(P::LParen) && parens-- == 0)
                  return SIZE_MAX;
                if (k->is(P::RBrace))
                  ++depth;
                else if (k->is(P::LBrace) && depth-- == 0)
                {
                  size_t lineStart = text.rfind('\n', k->offset);
                  lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
                  size_t braceIndent = 0;
                  while (lineStart + braceIndent < text.size() && text[lineStart + braceIndent] == ' ')
                    ++braceIndent;
                  return braceIndent + 2;
                }
              }
              return 0;
            };
            // (the outer groups' dedent first; a group's own is its first line's indentation over
            // the directive's and over the block's statements')
            size_t dedent = 0;
            for (IndentedGroup& g : indentedGroups)
            {
              if (g.dedent < 0)
              {
                size_t at = indent - std::min(indent, dedent), expected = std::max(g.directive, statementIndent());
                g.dedent = g.allowed && !inToken && expected != SIZE_MAX && at > expected ? int(at - expected) : 0;
              }
              dedent += size_t(g.dedent);
            }
            if (dedent > 0 && indent >= dedent && offset != 0 && !inToken)
            {
              remove(offset, uint32_t(dedent));
              counts.add("lines of an indented #if group dedented");
            }
            size_t last = line.find_last_not_of(" \t\r");
            lastCode = line.substr(p, last + 1 - p);
          }
          continue;
        }
        ++p;
        while (p < line.size() && isspace((unsigned char)line[p]))
          ++p;
        size_t ws = p;
        while (p < line.size() && isalpha((unsigned char)line[p]))
          ++p;
        std::string word = line.substr(ws, p - ws);
        std::string rest = line.substr(p);
        size_t c = lineCommentAt(rest);
        if (c != std::string::npos)
          rest = rest.substr(0, c);
        for (char& ch : rest)
          if (ch == '\\' || ch == '\r')
            ch = ' ';
        if (word == "endif" && !indentedGroups.empty())
          indentedGroups.pop_back();
        if (word == "if" || word == "ifdef" || word == "ifndef")
        {
          counts.add("#if");
          {
            size_t hash = line.find('#');
            bool spaces = hash > 0 && line.find_first_not_of(' ') == hash;
            auto endsWith = [&](const char* end) { return lastCode.size() >= strlen(end) && lastCode.compare(lastCode.size() - strlen(end), strlen(end), end) == 0; };
            bool head = endsWith(")") || endsWith("else") || endsWith("do");
            indentedGroups.push_back({spaces ? hash : 0, spaces ? -1 : 0, !head});
          }
          // (written where the text around it is: a drop its own condition starts begins at it)
          bool around = active || (nextDrop < decided.dropped.size() && decided.dropped[nextDrop].first == offset);
          openIfGroups.push_back({nextIfGroup++, around});
          if (convertMarks && around)
          {
            replace(offset, length, "/*kpp:if " + in.path.filename().string() + ":" + std::to_string(openIfGroups.back().first) + "*/");
            continue;
          }
        }
        else if (word == "endif" && !openIfGroups.empty())
        {
          auto [group, written] = openIfGroups.back();
          openIfGroups.pop_back();
          if (convertMarks && written)
          {
            replace(offset, length, "/*kpp:endif " + in.path.filename().string() + ":" + std::to_string(group) + "*/");
            continue;
          }
        }
        else if (word == "elif" || word == "else" || word == "endif")
        {
        }
        else if (!active)
        {
          // A directive inside a dropped branch. (An interface's #define between a type's members, written behind the type and
          // so outside its #if group, is nothing in this platform's text of the merge)
          if (word == "define" && isScopeHeader && convertMarks && !atFileScope(offset))
            if (const uint32_t place = behindTypeAround(offset); place != UINT32_MAX)
              insertBefore(place, "/*kpp:if " + interfaceMacroID(offset) + "*/\n/*kpp:endif " + interfaceMacroID(offset) + "*/\n");
        }
        else if (word == "include")
        {
          // (the classes of a header included under a pack are packed in C++, and a packing header packs those after
          // it: the conversion does not carry a pack into another file)
          if (pack != 0)
            error(offset, "#include under #pragma pack(" + std::to_string(pack) + "): C++ packs the included header's classes, and the "
                          "conversion does not carry a pack into another file");
          if (rest.find("pshpack") != std::string::npos || rest.find("poppack") != std::string::npos)
            error(offset, "#include" + rest + ": a header that sets #pragma pack, which the conversion does not read across files");
          // (a computed include, `#include FT_FREETYPE_H`, is the header its macro names there, as the configuration
          // expanded it: an import of freetype/freetype.h where the macro is FreeType's)
          if (auto computed = decided.computedIncludes.find(offset); computed != decided.computedIncludes.end())
          {
            rest = " " + computed->second;
            counts.add("computed includes read as the header their macro names");
          }
          // (code that C++ reads here, a file's without an include guard: in a function's, an enumeration's or an
          // initializer's braces it is theirs, and the conversion writes each file once, on its own. Until 2026-12-22 such a
          // line went without a word: the 1,994 shader descriptions that Blender's gpu_shader_create_info_list.cc includes in a function)
          if (decided.codeIncludes.count(offset) && insideCodeBraces(offset))
            error(offset, "#include" + rest + " inside braces that are no namespace's: " + (in.c ? "C" : "C++") + " reads the file's code here, and "
                          "the conversion writes each file once, on its own (in-place-includes.txt writes the file here)");
          // C headers become imports; C++ and project headers go (every project symbol is visible).
          static const std::set<std::string> cHeaders = {"windows.h", "stdio.h", "stdlib.h", "string.h", "math.h", "ctype.h", "errno.h",
                                                         "stdarg.h", "stdint.h", "stddef.h", "time.h", "io.h", "fcntl.h", "direct.h",
                                                         "process.h", "signal.h", "locale.h", "wchar.h", "float.h", "limits.h", "assert.h",
                                                         "conio.h", "intrin.h", "malloc.h", "memory.h", "wctype.h", "inttypes.h",
                                                         "shellapi.h", "shlobj.h", "winsock2.h", "ws2tcpip.h", "psapi.h", "dbghelp.h",
                                                         "tlhelp32.h", "shlwapi.h", "timeapi.h", "versionhelpers.h", "iphlpapi.h", "windns.h",
                                                         // (OpenTTD's Windows code: WinHTTP, Uniscribe, the multimedia
                                                         // timer, BCryptGenRandom, its locale and registry names; they
                                                         // were removed as headers the conversion does not know, their
                                                         // names undeclared. Not tchar.h, whose names the conversion
                                                         // writes itself, tcharNames and knownMacros)
                                                         "winhttp.h", "usp10.h", "mmsystem.h", "bcrypt.h", "winnls.h",
                                                         "processthreadsapi.h", "regstr.h",
                                                         // (fenv.h: Blender's expr_pylike_eval.cc, `#include <cfenv>`
                                                         // for its fetestexcept(FE_DIVBYZERO | FE_INVALID); setjmp.h by
                                                         // C++'s name <csetjmp>, OpenImageIO's jpeg_pvt.h; until
                                                         // 2026-12-22 both were removed as headers the conversion does
                                                         // not know, their names undeclared)
                                                         "fenv.h", "setjmp.h"};
          size_t open = rest.find_first_of("<\"");
          size_t close = rest.find_first_of(">\"", open + 1);
          std::string header = open != std::string::npos && close != std::string::npos ? rest.substr(open + 1, close - open - 1) : "";
          std::string base = header.substr(header.find_last_of('/') + 1);
          static const std::map<std::string, std::string> cxxToC = {{"cmath", "math.h"}, {"cstdio", "stdio.h"}, {"cstring", "string.h"},
                                                                    {"cstdlib", "stdlib.h"}, {"cctype", "ctype.h"}, {"cerrno", "errno.h"},
                                                                    {"cstdarg", "stdarg.h"}, {"ctime", "time.h"}, {"cwchar", "wchar.h"},
                                                                    {"cfloat", "float.h"}, {"climits", "limits.h"}, {"cstdint", "stdint.h"},
                                                                    {"cstddef", "stddef.h"}, {"cassert", "assert.h"}, {"csignal", "signal.h"},
                                                                    {"clocale", "locale.h"}, {"cwctype", "wctype.h"}, {"cinttypes", "inttypes.h"},
                                                                    {"cfenv", "fenv.h"}, {"csetjmp", "setjmp.h"}};
          bool cInterface = cInterfaceHeaders && cInterfaceHeaders->count(base) && cInterfaceInclude(header, base);
          if (siblingIncludes && siblingIncludes->count(header))
          {
            // A converted file of this file's directory (Lua's own headers, by names a C library's
            // prefix would otherwise take for an import), never an interface header of the library (c-headers.txt),
            // whatever its name: its symbols are the program's.
            remove(offset, removeLength);
            counts.add("includes removed");
            continue;
          }
          // A scoped library's interface header (`zstd/zstd.h`, --convert-library): nothing to import, its
          // names are the library's, written qualified (convertTokens). Another header of its directory
          // (stb_image's stb_dxt.h, which is no interface of it) stays a C import.
          if (const std::string* library = scopedHeaders ? scopedLibraryOfHeader(*scopedHeaders, header) : nullptr)
          {
            // (the C headers the library's header gave its includer stay imported: its library's C
            // imports, scopedHeaderImports)
            if (scopedHeaderImports)
            {
              auto imports = scopedHeaderImports->find(*library);
              if (imports != scopedHeaderImports->end())
                for (const std::string& imported : imports->second)
                  importC(imported);
            }
            remove(offset, removeLength);
            counts.add("includes of a scoped library's headers removed");
            continue;
          }
          auto cxx = cxxToC.find(base);
          if (cxx != cxxToC.end())
            base = cxx->second;
          // MSVC's intrin0.h (Visual Studio 2017's, opus's celt/ecintrin.h where _MSC_VER >= 1910) is the part of
          // intrin.h that its own headers include, _BitScanReverse's declaration among it: imported as intrin.h,
          // which declares all of it on each target (clang's intrin0.h is MSVC's alone: elsewhere it includes the
          // next one, which MinGW-w64 has none of, and off Windows the import of intrin.h takes immintrin.h).
          if (base == "intrin0.h")
            base = "intrin.h";
          // So are clang's and GCC's x86 intrinsic headers, by either spelling of the include (OpenTTD's
          // viewport_sprite_sorter_sse4.cpp writes "smmintrin.h", which C++ finds among the system's headers, its
          // blitters <emmintrin.h>): they were removed as headers the conversion did not know, which left their _mm_
          // functions undeclared, and intrin.h is the import a merge of platforms writes in x86's file of its own. (A C
          // library's build that found one as a system header imports it by its name, below.)
          static const std::set<std::string> x86IntrinsicHeaders = {"mmintrin.h", "xmmintrin.h", "emmintrin.h", "pmmintrin.h",
                                                                    "tmmintrin.h", "smmintrin.h", "nmmintrin.h", "wmmintrin.h",
                                                                    "ammintrin.h", "immintrin.h", "x86intrin.h"};
          if (x86IntrinsicHeaders.count(base))
            base = "intrin.h";
          // C libraries the game uses, by their include path prefix, and OpenTTD's liblzma (lzma.h).
          // (stb_rect_pack, jc_voronoi and sdf are header-only C libraries whose implementations the
          // game compiles in its own .cpp files; OpenSSL is the sysroot's, which curl's TLS code and
          // hashes call on Linux and FreeBSD.)
          static const char* cLibraries[] = {"SDL3/", "SDL2/", "SDL", "zlib", "zconf", "curl/", "png", "jpeg", "zstd", "opus", "ogg",
                                             "vorbis", "minizip", "stb_image", "fontstash", "imgui/stb_rect_pack", "jc_voronoi/", "sdf/", "glad/",
                                             "CL/", "openssl/", "lzma"};
          bool cLibrary = false;
          for (const char* prefix : cLibraries)
            if (header.rfind(prefix, 0) == 0)
              cLibrary = true;
          if (keptCLibraries)
            for (const std::string& prefix : *keptCLibraries)
              if (header.rfind(prefix, 0) == 0)
                cLibrary = true;
          static const std::set<std::string> directXHeaders = {"d3d11.h", "d3d11_1.h", "d3d11sdklayers.h", "dxgi.h", "dxgi1_2.h", "dxgi1_3.h",
                                                               "dxgi1_4.h", "dxgi1_5.h", "dxgi1_6.h", "d3dcommon.h", "d3d9.h", "d3dcompiler.h",
                                                               "wincodec.h", "objidl.h", "wbemidl.h", "wbemcli.h"};
          std::string lowered = base;
          for (char& ch : lowered)
            ch = (char)tolower((unsigned char)ch);
          if (directXHeaders.count(lowered))
          {
            // DirectX, DXGI, WIC, WMI and the COM headers: programs/factorio/native/include/kpp_directx.h,
            // which leaves out the C structs of the interfaces kpp declares as classes
            // (overrides/added/src/Graphics/DX11/ComInterfaces.kpp, generate_com.py).
            importC("kpp_directx.h");
            remove(offset, removeLength);
            counts.add("includes to imports");
            continue;
          }
          // (and the POSIX headers the game's Linux code includes, imported by their paths; curl's connect.c's for
          // Unix sockets, interface names and TCP's options too, Linux's own <linux/tcp.h> where curl_config.h has it,
          // and its select.c's <sys/select.h>, fd_set's and FD_SET's; sys/ioctl.h, netinet/tcp.h and net/if.h OpenTTD's
          // network code: ioctl's FIONBIO, TCP_NODELAY, IFF_BROADCAST, which were "not declared"; sys/random.h and
          // sys/statvfs.h OpenTTD's random_func.cpp and unix.cpp on glibc: getrandom, statvfs; and OpenTTD's macOS code's,
          // which were removed as headers the conversion did not know, their names undeclared: unix.cpp's sys/mount.h
          // (statfs), sys/sysctl.h and iconv.h, crashlog_osx.cpp's and survey_osx.cpp's mach-o/arch.h (NXGetLocalArchInfo),
          // and Apple's frameworks: osx_stdafx.h's CoreServices.h and ApplicationServices.h (CoreText's fonts, CoreGraphics),
          // font_osx.h's and string_osx.cpp's CoreFoundation.h, and AvailabilityMacros.h; and its macOS game's sound and
          // music drivers', cocoa_s.cpp's and cocoa_m.cpp's AudioUnit.h and AudioToolbox.h: AudioUnit, MusicPlayer)
          static const std::set<std::string> sysHeaders = {"sys/stat.h", "sys/types.h", "sys/timeb.h", "sys/utime.h", "unistd.h", "poll.h",
                                                           "sys/poll.h", "termios.h", "arpa/inet.h", "arpa/nameser.h", "resolv.h",
                                                           "netinet/in.h", "netdb.h", "ifaddrs.h", "sys/socket.h", "sys/wait.h", "sys/file.h",
                                                           "sys/inotify.h", "sys/param.h", "sys/resource.h", "dlfcn.h", "execinfo.h", "pwd.h",
                                                           "setjmp.h", "cpuid.h", "pthread.h", "backtrace.h", "utime.h", "sys/mman.h", "sys/time.h",
                                                           "sys/utsname.h", "sys/sysinfo.h", "dirent.h", "glob.h", "langinfo.h",
                                                           "sys/un.h", "net/if.h", "netinet/tcp.h", "linux/tcp.h", "sys/select.h",
                                                           "sys/ioctl.h", "sys/random.h", "sys/statvfs.h", "sys/mount.h", "sys/sysctl.h",
                                                           "iconv.h", "mach-o/arch.h", "AvailabilityMacros.h", "CoreFoundation/CoreFoundation.h",
                                                           "CoreServices/CoreServices.h", "ApplicationServices/ApplicationServices.h",
                                                           "AudioUnit/AudioUnit.h", "AudioToolbox/AudioToolbox.h"};
          // (zlib's gzguts.h: _S_IREAD for _wopen; and C: any system header the library's C build finds,
          // system-macros-PLATFORM.txt's: SDL3's X11, D-Bus, ALSA, libdrm and evdev headers)
          bool sysHeader = sysHeaders.count(header) != 0 || (cSystemIncludes && cSystemIncludes->count(header));
          if (cHeaders.count(lowered) || cLibrary || cInterface || sysHeader) // Windows' headers by any case (<Psapi.h>, <TlHelp32.h>)
          {
            // A C library that the game configures with #defines before its include imports through a
            // header of programs/factorio/native/include that gives the import the same configuration
            // (jc_voronoi in double precision, as Triangulation.cpp has it).
            static const std::map<std::string, std::string> configuredImports = {{"jc_voronoi/jc_voronoi.h", "kpp_jc_voronoi.h"},
                                                                                 {"stb_image/stb_dxt.h", "kpp_stb_dxt.h"}};
            auto configured = configuredImports.find(header);
            std::string imported = configured != configuredImports.end() ? configured->second : cLibrary || cInterface || sysHeader ? header : lowered;
            if (cInterface && cImportSpellings)
              if (auto spelled = cImportSpellings->find(header); spelled != cImportSpellings->end())
              {
                imported = spelled->second;
                counts.add("includes of an interface header by a relative path, imported from the libraries' directory");
              }
            if (cInterface && cConfiguredImports)
              if (auto c = cConfiguredImports->find(base); c != cConfiguredImports->end())
                imported = c->second;
            importC(imported);
            remove(offset, removeLength);
            counts.add("includes to imports");
            continue;
          }
          // (nor one of a file that the conversion was not given: its code is missing here)
          if (open != std::string::npos && rest[open] == '"' && inputIncludes && !inputIncludes->count(offset) && insideCodeBraces(offset))
            error(offset, "#include" + rest + " inside braces that are no namespace's: the file is none of the conversion's input, and its code is "
                          "missing here");
          // (outside them too, where it is no header, which might be another library's: until 2026-12-23 OpenImageIO's table
          // of blue noise, a definition in `bluenoise.inc`, was left out without a word, and only the link missed it)
          else if (unreadIncludes && unreadIncludes->count(offset))
            error(offset, "#include" + rest + ": the file is none of the conversion's input, and its code is missing here (in-place-includes.txt "
                          "writes it here)");
          counts.add("includes removed");
        }
        else if (word == "pragma" || word == "undef" || word == "error" || word == "warning")
        {
          if (word == "pragma")
            notePack(rest, offset);
          // (`#pragma weak NAME` is the attribute of NAME's declarations: collectWeak)
          if (word == "pragma" && rest.find('=') != std::string::npos && rest.compare(rest.find_first_not_of(" \t"), 5, "weak ") == 0)
            todo(offset, "#pragma" + rest + ": another name of a function or variable, which kpp has none of");
          if (word == "error")
            todo(offset, "#error" + rest + ": an #error this configuration reaches (a file for another platform or build?)");
          if (word == "undef")
          {
            size_t n = rest.find_first_not_of(" \t");
            size_t e = n == std::string::npos ? n : rest.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_", n);
            if (n != std::string::npos)
            {
              undefineMacro(rest.substr(n, e == std::string::npos ? std::string::npos : e - n), offset);
            }
          }
          counts.add("#" + word + " removed");
        }
        else if (word == "define")
        {
          const size_t n = rest.find_first_not_of(" \t");
          const size_t e = n == std::string::npos ? n : rest.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_", n);
          std::string name = n == std::string::npos ? std::string() : rest.substr(n, e == std::string::npos ? std::string::npos : e - n);
          if (std::string replacement = defineMacro(line, name, e != std::string::npos && rest[e] == '(', offset);
              !replacement.empty())
          {
            replace(offset, length, replacement);
            continue;
          }
        }
        remove(offset, removeLength);
      }
      takeGivenMacros(UINT32_MAX);
      // (a pack left in force packs the classes of the files that include this one, which their conversions do not see)
      if (pack != 0)
        error(uint32_t(text.empty() ? 0 : text.size() - 1), "#pragma pack(" + std::to_string(pack) + ") is still in force at the end of the file: C++ packs the "
                                     "classes of the files that include it, and the conversion does not");
    }

    // --- token-level rewrites ---

