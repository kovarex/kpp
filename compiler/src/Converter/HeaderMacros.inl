// HeaderMacros.inl: the headers' macros, and SourceConfiguration.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

// A file's #define or #undef line, as readHeaderMacros reads them in order (its `directives`): where the line starts in
// the file's text (Preprocessed::configured), the name, and the value an object-like #define gives its definedObjects
// there, none for an #undef, a function-like #define or one that gives none.
struct MacroDirective
{
  size_t at;
  std::string name;
  std::optional<std::string> object;
};

// A function-like macro as readHeaderMacros keeps it: its parameters, from the text between its parentheses, and its
// body, the text after them with its spaces collapsed and C's NULL, a cast of 0 to void* and not a constant the import
// makes, written nullptr.
std::pair<std::vector<std::string>, std::string> functionMacroDefinition(const std::string& paramText, const std::string& bodyText)
{
  std::vector<std::string> params;
  for (size_t start = 0; start <= paramText.size();)
  {
    size_t comma = paramText.find(',', start);
    std::string param = paramText.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    size_t a = param.find_first_not_of(" \t"), b = param.find_last_not_of(" \t");
    if (a != std::string::npos)
      params.push_back(param.substr(a, b - a + 1));
    if (comma == std::string::npos)
      break;
    start = comma + 1;
  }
  size_t a = bodyText.find_first_not_of(" \t"), b = bodyText.find_last_not_of(" \t");
  std::string body = a == std::string::npos ? std::string() : collapsedSpaces(bodyText.substr(a, b - a + 1));
  for (size_t at = body.find("NULL"); at != std::string::npos; at = body.find("NULL", at + 1))
    if ((at == 0 || !(isalnum((unsigned char)body[at - 1]) || body[at - 1] == '_')) &&
        (at + 4 >= body.size() || !(isalnum((unsigned char)body[at + 4]) || body[at + 4] == '_')))
      body.replace(at, 4, "nullptr");
  standardVariadicParameter(params, body);
  return {params, body};
}

std::map<std::string, std::pair<std::vector<std::string>, std::string>> readHeaderMacros(
  const std::vector<std::filesystem::path>& paths, const SourceConfiguration* configuration,
  std::map<std::string, std::string>* aliases, std::map<std::string, std::string>* objects = nullptr,
  std::map<std::string, std::string>* definedObjects = nullptr, const std::set<std::string>* functionMacroNames = nullptr,
  const std::set<std::string>* writtenOut = nullptr, std::set<std::string>* values = nullptr,
  std::set<std::string>* definedValues = nullptr, const std::filesystem::path* stopAtInclude = nullptr,
  const std::set<std::string>* varyingNames = nullptr, std::vector<MacroDirective>* directives = nullptr,
  std::map<std::string, std::string>* names = nullptr, std::map<std::string, std::string>* definedNames = nullptr,
  std::set<std::string>* severalTextsOut = nullptr, std::map<std::string, std::string>* objectTexts = nullptr)
{
  std::map<std::string, std::pair<std::vector<std::string>, std::string>> macros;
  // (a C library's system headers' string macros, which its own may name: SDL_stdinc.h's `#define SDL_PRIu32 PRIu32`;
  // and a C++ conversion's, where it has its system headers)
  const std::map<std::string, std::string>* systemStrings =
    configuration && configuration->impl->includedSystemHeaders() ? &configuration->impl->cSystemStrings : nullptr;
  for (const std::filesystem::path& path : paths)
  {
    std::string raw;
    if (const Preprocessed* decided = configuration ? configuration->impl->find(path) : nullptr)
      raw = decided->configured; // a converted header: its branches as the configuration selects them with its includes
    else if (readFile(path, raw))
      raw = preprocessText(raw, nullptr).configured;
    else
    {
      fprintf(stderr, "convert: cannot read the macro header %s\n", path.string().c_str());
      continue;
    }
    size_t bom = byteOrderMarkLength(raw);
    raw.erase(0, bom);
    // The dropped #if branches are blank; comments out (they may hold a #define or span lines). One that a directive's
    // logical line opens, on its first line or a continued one (logicalLineStart), is a space, its line ends gone, so
    // that the directive goes on after it, as C reads it (logicalLineEnd).
    std::string text;
    std::set<size_t> joined; // (the line ends of raw gone so: each other one is one of text's, in order)
    for (size_t i = 0; i < raw.size();)
    {
      if (raw.compare(i, 2, "/*") == 0)
      {
        size_t end = raw.find("*/", i + 2);
        end = end == std::string::npos ? raw.size() : end + 2;
        size_t first = text.find_first_not_of(" \t", logicalLineStart(text, text.size()));
        bool directive = first != std::string::npos && text[first] == '#';
        for (size_t k = i; k < end; ++k)
          if (!directive)
            text += raw[k] == '\n' ? '\n' : ' ';
          else if (raw[k] != '\n' && raw[k] != '\r')
            text += ' ';
          else if (raw[k] == '\n')
            joined.insert(k);
        i = end;
      }
      else if (raw.compare(i, 2, "//") == 0)
      {
        while (i < raw.size() && raw[i] != '\n')
          ++i;
      }
      else if (raw[i] == '"' || (raw[i] == '\'' && !isDigitSeparator(raw, i)))
      {
        char quote = raw[i];
        text += raw[i++];
        while (i < raw.size() && raw[i] != quote && raw[i] != '\n')
        {
          if (raw[i] == '\\' && i + 1 < raw.size())
            text += raw[i++];
          text += raw[i++];
        }
        if (i < raw.size() && raw[i] == quote)
          text += raw[i++];
      }
      else
        text += raw[i++];
    }
    // (where each line of text starts in raw, for `directives`)
    std::vector<size_t> lineAt;
    if (directives)
    {
      lineAt.push_back(0);
      for (size_t k = raw.find('\n'); k != std::string::npos; k = raw.find('\n', k + 1))
        if (!joined.count(k))
          lineAt.push_back(k + 1);
    }
    // The object-like macros its kept lines define with more than one text, one of them outside a function's body,
    // which the file's conversion writes out at their uses (FileConverter's objectMacrosOfSeveralTexts), as its
    // includers do with the text it leaves them; one it #undefs before it defines it has its includes' text before
    // that. With no parse here, a brace opens a function's body where the code before it, since the last `;`, `{` or
    // `}`, has a `(` before any class key (`int f(int x)`, `S::S() : a(1)`, `[](int x)`; not `struct alignas(16) S`,
    // `namespace ccl`, `extern "C"`, `= {`), a template's head aside (`template <class T> T f(T)`); a function's braces
    // that a macro writes are not seen.
    std::set<std::string> severalTexts;
    {
      auto opensFunction = [](const std::string& h) -> bool
      {
        size_t k = 0;
        auto word = [&](const char* w)
        {
          size_t n = strlen(w);
          return h.compare(k, n, w) == 0 && (k + n >= h.size() || !isIdentChar(h[k + n]));
        };
        while (k < h.size())
        {
          if (isspace((unsigned char)h[k]))
            ++k;
          else if (word("template"))
          {
            // (its parameters, to the `>` that closes them, where no parentheses hold it: `template <int N = (1 > 0)>`)
            k = h.find('<', k);
            int angles = 0, parentheses = 0;
            for (; k < h.size(); ++k)
            {
              if (h[k] == '(')
                ++parentheses;
              else if (h[k] == ')')
                --parentheses;
              else if (parentheses == 0 && h[k] == '<')
                ++angles;
              else if (parentheses == 0 && h[k] == '>' && --angles == 0)
                break;
            }
            if (k < h.size())
              ++k;
          }
          else if (word("class") || word("struct") || word("union") || word("enum"))
            return false;
          else if (h[k] == '(')
            return true;
          else if (h[k] == '"' || (h[k] == '\'' && !isDigitSeparator(h, k)))
          {
            char quote = h[k++];
            while (k < h.size() && h[k] != quote)
              k += h[k] == '\\' ? 2 : 1;
            ++k;
          }
          else if (isIdentChar(h[k]))
            while (k < h.size() && isIdentChar(h[k]))
              ++k;
          else
            ++k;
        }
        return false;
      };
      struct Texts
      {
        std::string first;
        bool several = false, outsideFunction = false;
      };
      std::map<std::string, Texts> texts;
      // (and the names it #undefs before it defines them: their includes' text, outside any function's body)
      std::set<std::string> undefinedFirst;
      std::vector<bool> inFunction; // for each brace open: whether the code in it is in a function's body
      std::string head;             // the code since the last `;`, `{` or `}`
      std::string line;
      for (size_t pos = 0; pos <= text.size(); ++pos)
      {
        if (pos < text.size() && text[pos] != '\n')
        {
          line += text[pos];
          continue;
        }
        size_t last = line.find_last_not_of(" \t\r");
        if (last != std::string::npos && line[last] == '\\')
        {
          line.erase(last);
          line += ' ';
          continue;
        }
        size_t p = line.find_first_not_of(" \t");
        if (p != std::string::npos && line[p] == '#')
        {
          p = line.find_first_not_of(" \t", p + 1);
          size_t n = p == std::string::npos ? p : line.find_first_not_of(" \t", p + 6), e = n;
          while (e < line.size() && isIdentChar(line[e]))
            ++e;
          if (p != std::string::npos && line.compare(p, 6, "define") == 0 && n != std::string::npos && n > p + 6 && e > n &&
              (e >= line.size() || line[e] != '('))
          {
            std::string body = line.substr(e);
            size_t a = body.find_first_not_of(" \t\r"), b = body.find_last_not_of(" \t\r");
            body = a == std::string::npos ? std::string() : collapsedSpaces(body.substr(a, b - a + 1));
            auto [at, added] = texts.emplace(line.substr(n, e - n), Texts{body});
            bool includes = added && undefinedFirst.count(at->first);
            at->second.several = at->second.several || includes || at->second.first != body;
            at->second.outsideFunction =
              at->second.outsideFunction || includes || inFunction.empty() || !inFunction.back();
          }
          else if (p != std::string::npos && line.compare(p, 5, "undef") == 0)
          {
            size_t u = line.find_first_not_of(" \t", p + 5), v = u;
            while (v < line.size() && isIdentChar(line[v]))
              ++v;
            if (u != std::string::npos && u > p + 5 && v > u && !texts.count(line.substr(u, v - u)))
              undefinedFirst.insert(line.substr(u, v - u));
          }
        }
        else
        {
          for (size_t k = 0; k < line.size(); ++k)
          {
            char c = line[k];
            if (c == '"' || (c == '\'' && !isDigitSeparator(line, k)))
            {
              size_t from = k++;
              while (k < line.size() && line[k] != c)
                k += line[k] == '\\' ? 2 : 1;
              head.append(line, from, std::min(k + 1, line.size()) - from);
            }
            else if (c == '{')
            {
              inFunction.push_back((!inFunction.empty() && inFunction.back()) || opensFunction(head));
              head.clear();
            }
            else if (c == '}' || c == ';')
            {
              if (c == '}' && !inFunction.empty())
                inFunction.pop_back();
              head.clear();
            }
            else
              head += c;
          }
          head += ' ';
        }
        line.clear();
      }
      for (const auto& [name, macro] : texts)
        if (macro.several && macro.outsideFunction)
          severalTexts.insert(name);
    }
    if (severalTextsOut)
      severalTextsOut->insert(severalTexts.begin(), severalTexts.end());
    // (and one whose text names one of them, as a value that may vary, with that one's name kept in its text: each use's
    // text of it is the one that holds there, as FileConverter's varyingNamesAndSeveralTexts has it)
    std::set<std::string> varyingAndSeveralTexts;
    const std::set<std::string>* varying = varyingNames;
    if (!severalTexts.empty())
    {
      if (varyingNames)
        varyingAndSeveralTexts = *varyingNames;
      varyingAndSeveralTexts.insert(severalTexts.begin(), severalTexts.end());
      varying = &varyingAndSeveralTexts;
    }
    // The file's object-like macros so far, each with its text (stringMacroText), but for those of several texts, and its
    // function-like ones.
    std::map<std::string, std::string> fileObjects;
    const ObjectMacroLookup objectMacro = [&](const std::string& name)
    {
      auto o = fileObjects.find(name);
      return o == fileObjects.end() ? nullptr : &o->second;
    };
    const FunctionMacroLookup functionMacro = [&](const std::string& name)
    {
      auto m = macros.find(name);
      return m == macros.end() ? FunctionMacroText{} : FunctionMacroText{&m->second.first, &m->second.second};
    };
    size_t textLine = 0;
    for (size_t pos = 0; pos < text.size();)
    {
      // A logical line, continuations joined.
      std::string line;
      size_t at = bom + (textLine < lineAt.size() ? lineAt[textLine] : raw.size()); // (where it starts in the file's text)
      while (pos < text.size())
      {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos)
          end = text.size();
        std::string part = text.substr(pos, end - pos);
        pos = end + 1;
        ++textLine;
        while (!part.empty() && (part.back() == '\r' || part.back() == ' ' || part.back() == '\t'))
          part.pop_back();
        bool continued = !part.empty() && part.back() == '\\';
        if (continued)
          part.pop_back();
        line += part + " ";
        if (!continued)
          break;
      }
      size_t p = line.find_first_not_of(" \t");
      if (p == std::string::npos || line[p] != '#')
        continue;
      p = line.find_first_not_of(" \t", p + 1);
      // (stopAtInclude: the macros a file defines before the line that includes that header, includerMacros)
      if (stopAtInclude && p != std::string::npos && line.compare(p, 7, "include") == 0)
      {
        size_t open = line.find_first_of("<\"", p + 7);
        size_t close = open == std::string::npos ? open : line.find(line[open] == '<' ? '>' : '"', open + 1);
        std::string spelled = close == std::string::npos ? std::string() : std::filesystem::path(line.substr(open + 1, close - open - 1)).generic_string();
        std::string target = stopAtInclude->generic_string();
        if (!spelled.empty() && target.size() >= spelled.size() && target.compare(target.size() - spelled.size(), spelled.size(), spelled) == 0 &&
            (target.size() == spelled.size() || target[target.size() - spelled.size() - 1] == '/'))
          break;
        continue;
      }
      if (p != std::string::npos && line.compare(p, 5, "undef") == 0)
      {
        // What the header leaves defined is what its includers see.
        size_t n = line.find_first_not_of(" \t", p + 5), e = n;
        while (e < line.size() && (isalnum((unsigned char)line[e]) || line[e] == '_'))
          ++e;
        if (n != std::string::npos)
        {
          macros.erase(line.substr(n, e - n));
          fileObjects.erase(line.substr(n, e - n));
          if (objects)
            objects->erase(line.substr(n, e - n));
          if (values)
            values->erase(line.substr(n, e - n));
          if (names)
            names->erase(line.substr(n, e - n));
          if (directives && e > n)
            directives->push_back({at, line.substr(n, e - n), std::nullopt});
        }
        continue;
      }
      if (p == std::string::npos || line.compare(p, 6, "define") != 0)
        continue;
      p = line.find_first_not_of(" \t", p + 6);
      if (p == std::string::npos)
        continue;
      size_t nameEnd = p;
      while (nameEnd < line.size() && (isalnum((unsigned char)line[nameEnd]) || line[nameEnd] == '_'))
        ++nameEnd;
      if (nameEnd == p || nameEnd >= line.size() || line[nameEnd] != '(')
      {
        // Object-like: the import makes the constants. One whose body is another name (glad's
        // `#define glGenTextures glad_glGenTextures`, the function pointer the loader fills) is an
        // alias the converted code is written through; when that name is a function-like macro
        // (lobject.h's `#define setobj2s setobj`), the alias is that macro under its own name.
        if (nameEnd > p)
        {
          std::string body = line.substr(nameEnd);
          size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
          body = a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
          if (!severalTexts.count(line.substr(p, nameEnd - p)))
            fileObjects[line.substr(p, nameEnd - p)] = body;
          // A value (`#define UE_INV_SQRT_2 (0.7071f)`, `#define COUNT 4`, `-1`): no type starts with a digit, a
          // parenthesis or an operator, so a declaration given it in parentheses is an object (objectOfMacroArguments).
          if (!body.empty() && (values || definedValues) && (isdigit((unsigned char)body[0]) || strchr("(-+~!'\".", body[0])))
          {
            if (values)
              values->insert(line.substr(p, nameEnd - p));
            if (definedValues)
              definedValues->insert(line.substr(p, nameEnd - p));
          }
          static const std::set<std::string> keywords = {"extern", "static", "const", "volatile", "inline", "void", "char", "short", "int", "long",
                                                         "float", "double", "signed", "unsigned", "struct", "union", "enum", "typedef", "register"};
          bool identifier = !body.empty() && (isalpha((unsigned char)body[0]) || body[0] == '_');
          for (char c : body)
            identifier = identifier && (isalnum((unsigned char)c) || c == '_');
          if (identifier && !keywords.count(body))
          {
            if (auto macro = macros.find(body); macro != macros.end())
              macros[line.substr(p, nameEnd - p)] = macro->second;
            else if (aliases)
              (*aliases)[line.substr(p, nameEnd - p)] = body;
          }
        }
        // One whose body is string literals (`#define UTF8_BULLET "\xE2\x80\xA2"`: the conversion
        // makes it a constant, and a use inside a literal concatenation gets its text) or a
        // qualified name (`#define vkCreateInstance VulkanImpl::CreateInstanceWrapper`: every use
        // gets it).
        if ((objects || definedObjects) && nameEnd > p)
        {
          std::string body = line.substr(nameEnd);
          size_t a = body.find_first_not_of(" \t"), b = body.find_last_not_of(" \t");
          body = a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
          // A call of a function-like macro the file defines before it whose text is text C++ splices in: that text
          // (splicedCallText: Eigen's `#define EIGEN_ALIGN16 EIGEN_ALIGN_TO_BOUNDARY(16)`, `alignas(16)`), written out at
          // its uses as a spliced macro's own, in the file, its includers and the shared headers that get it
          // (readCommonMacros: Eigen's GenericPacketMath.h, which Eigen/Core includes after ConfigureVectorization.h).
          if (std::optional<std::string> spliced = splicedCallText(body, functionMacro))
            body = *spliced;
          // Another name for one of them (luaconf.h's `#define LUALIB_API LUA_API`): its text, unless that one has several
          // texts (severalTexts), whose text at each use is the one that holds there.
          if (objects && objects->count(body) && !severalTexts.count(body))
            body = objects->at(body);
          // (one of another header's, which this header's includers see too, as the file's names: visibleObjectMacros; and a
          // value that names other names, one of which may be such a macro whose text can be no constant there; definedNames
          // all of them, also one the file #undefs after its uses, as definedObjects)
          else if ((names || definedNames) &&
                   ((isPlainName(body) && body != line.substr(p, nameEnd - p) && !macros.count(body)) ||
                    (!isStringLiterals(body) && !isPlainName(body) &&
                     std::any_of(body.begin(), body.end(), [](char c) { return isalpha((unsigned char)c) || c == '_'; }))))
          {
            if (names)
              (*names)[line.substr(p, nameEnd - p)] = body;
            if (definedNames)
              (*definedNames)[line.substr(p, nameEnd - p)] = body;
          }
          // One whose text names the place of its use (namesPlaceOfUse: Blender's `#define AT __FILE__ ":"
          // STRINGIFY(__LINE__)`, glog's `#define LOG_OCCURRENCES LOG_EVERY_N_VARNAME(occurrences_, __LINE__)`), in its
          // own words or a macro's that it names or calls, is written out at its uses, which give it their file and
          // line: its text, never literals made where it is defined.
          bool placeOfUse = namesPlaceOfUse(body, [&](const std::string& name) -> const std::string*
                                            {
                                              if (auto m = macros.find(name); m != macros.end())
                                                return &m->second.second;
                                              if (objects)
                                                if (auto o = objects->find(name); o != objects->end())
                                                  return &o->second;
                                              return nullptr;
                                            });
          // Made of string macros and literals (lua.h's `#define LUA_RELEASE LUA_VERSION "."
          // LUA_VERSION_RELEASE`, luaconf.h's `#define LUA_QS LUA_QL("%s")`): their literals.
          if (!isStringLiterals(body) && objects && !placeOfUse && !namesVaryingValue(body, severalTexts))
            if (std::string literals = stringMacroText(body, *objects, functionMacro, systemStrings, 0, &objectMacro); !literals.empty())
              body = literals;
          if (!isStringLiterals(body) && !isQualifiedName(body) && (isSplicedMacroBody(body) || isStreamInsertionBody(body)) &&
              objects && !namesVaryingValue(body, severalTexts))
            body = splicedMacroText(body, *objects);
          // One that calls a function (callsFunction) is written out too, one that reads a member or an element
          // (readsMemberOrElement), and one that names a value that may vary (namesVaryingValue).
          // (Not one that names a macro of severalTexts: its text as written, where each use's text of that macro is the one
          // that holds there.)
          bool spliced = objects && !isStringLiterals(body) && !namesVaryingValue(body, severalTexts);
          if (spliced && (placeOfUse || (functionMacroNames && callsFunction(body, *functionMacroNames))))
            body = splicedMacroText(body, *objects);
          else if (spliced && (readsMemberOrElement(body) || (varyingNames && namesVaryingValue(body, *varyingNames))))
            body = splicedMacroText(body, *objects);
          // (An alias of a function-like macro, lobject.h's `#define setobj2s setobj`, is that macro, above.) And one whose
          // text is an operation, whose operands the operators around each use take apart (isOperationBody: Cycles'
          // `#define BVH_FUNCTION_FEATURES BVH_MOTION | BVH_HAIR`), and one that its kept lines define with more than one
          // text (severalTexts).
          if (placeOfUse || isStringLiterals(body) || isQualifiedName(body) || isSplicedMacroBody(body) || isStreamInsertionBody(body) ||
              isFallthroughAttribute(body) || isOperationBody(body) || isVoidValue(body) || severalTexts.count(line.substr(p, nameEnd - p)) ||
              (writtenOut && (writtenOut->count("*") || writtenOut->count(line.substr(p, nameEnd - p)))) ||
              (isAliasMacro(line.substr(p, nameEnd - p), body) && !macros.count(body)) ||
              // (and a name, of a namespace or after `::`, whose uses the conversion wrote out before it read the texts:
              // writeOutNamespaceNameMacros, eevee's `#define RAYTRACE_RADIANCE_FORMAT UFLOAT_11_11_10`)
              (namespaceNameMacroNames.count(line.substr(p, nameEnd - p)) && isPlainName(body)) ||
              (functionMacroNames && callsFunction(body, *functionMacroNames)) || readsMemberOrElement(body) ||
              (varying && !isStringLiterals(body) && namesVaryingValue(body, *varying)) ||
              // (and one whose text names the macro itself, which C does not replace there: Blender's `#define BM_FACE
              // ((eBMOpSlotSubType_Elem)BM_FACE)`, written out at its uses, where its BM_FACE is the enumerator)
              (!isStringLiterals(body) && namesVaryingValue(body, std::set<std::string>{line.substr(p, nameEnd - p)})))
          {
            if (objects)
              (*objects)[line.substr(p, nameEnd - p)] = body;
            if (definedObjects)
              (*definedObjects)[line.substr(p, nameEnd - p)] = body;
            if (directives)
              directives->push_back({at, line.substr(p, nameEnd - p), body});
          }
          else if (directives)
            directives->push_back({at, line.substr(p, nameEnd - p), std::nullopt});
        }
        continue;
      }
      if (directives)
        directives->push_back({at, line.substr(p, nameEnd - p), std::nullopt}); // (a function-like one)
      size_t close = line.find(')', nameEnd);
      if (close == std::string::npos)
        continue;
      // (one that is nothing too, whose uses go as the preprocessor's do: Blender's PRF_scope(category) built without Tracy,
      // in each of its includers; until 2026-12-07 a header's was left out, and its uses stayed calls of nothing declared)
      macros[line.substr(p, nameEnd - p)] = functionMacroDefinition(line.substr(nameEnd + 1, close - nameEnd - 1), line.substr(close + 1));
    }
    if (objectTexts)
      *objectTexts = std::move(fileObjects);
  }
  return macros;
}

// The function-like macros of readHeaderMacros that are something: the converter expands only these of a C header (C's
// uses of one that is nothing go by the C configuration's macros, cMacros) and of the headers it expands in every file
// (expand-macros.txt).
void eraseMacrosOfNothing(std::map<std::string, std::pair<std::vector<std::string>, std::string>>& macros)
{
  std::erase_if(macros, [](const auto& macro) { return macro.second.second.empty(); });
}

SourceConfiguration::SourceConfiguration(const std::vector<std::filesystem::path>& paths, const std::vector<std::string_view>& texts,
                                         const std::vector<std::filesystem::path>& roots, bool cSources,
                                         const std::filesystem::path& overridesDir, const std::set<std::string>* braceMacros,
                                         const std::set<std::string>* codeBraceMacros)
  : impl(std::make_unique<Impl>())
{
  if (!cSources && braceMacros)
    impl->braceMacros = *braceMacros;
  if (!cSources && codeBraceMacros)
    impl->codeBraceMacros = *codeBraceMacros;
  if (cSources)
  {
    impl->includeDirectories = cIncludeDirectories(overridesDir, roots);
    impl->cBuild = true;
    impl->cDefines = cLibraryDefines();
    // (a C library's Windows build is clang-cl's for MSVC's C runtime, cLibraryDefines: the predefines of another
    // compiler, --convert-predefines with --convert-platform windows, are a C++ build's, which it does not take)
    if (convertPlatform == "windows" && !convertPredefines.empty())
      impl->cDefineErrors.push_back("--convert-predefines with --convert-platform windows is another compiler's C++ build; a C library "
                                    "converts for Windows as clang-cl's C build, MSVC's predefines");
    // The library's system headers as its C build finds them on this platform (SystemHeaders): Linux arm64's
    // its own (system-macros-linux-arm64.txt, where the predefines are aarch64's). With them, clang's
    // __has_include is defined, and they answer it; without, it is undefined, which the library's undefined.txt
    // then says of a test of it. Their macros were made with the library's flags: cDefines, with its defines.txt.
    if (!overridesDir.empty())
    {
      std::string name = "system-macros-" + convertPlatform + (convertPredefines.count("__aarch64__") ? "-arm64" : "") + ".txt", text;
      if (readFile(overridesDir / name, text))
      {
        std::string error;
        impl->cSystem = readSystemHeaders(text, error);
        if (!error.empty())
          impl->cDefineErrors.push_back(name + ", " + error);
        impl->cSystem->file = name;
        impl->cSystem->context = &impl->cDefines;
        impl->cDefines["__has_include"] = "";
        impl->cSystemStrings = systemStringMacros(*impl->cSystem);
        for (const auto& [header, found] : impl->cSystem->found)
        {
          impl->cSystemFunctions.insert(found.functions.begin(), found.functions.end());
          for (const SystemHeaders::Context& context : found.contexts)
            impl->cSystemFunctions.insert(context.functions.begin(), context.functions.end());
        }
      }
    }
    impl->cLibraryBase = impl->cDefines;
    // The library's own: `NAME` or `NAME=VALUE` a line, as build.kpp's define() gives them, and one of some
    // platforms only after their names and a colon, as define(NAME, Platform::Linux) gives it (`linux freebsd:
    // HAVE_CONFIG_H`, curl's: Linux's curl_config.h): the platforms windows, linux, freebsd and mac.
    std::string list;
    if (!overridesDir.empty())
      if (FILE* f = fopen((overridesDir / "defines.txt").string().c_str(), "rb"))
      {
        char buffer[4096];
        size_t n;
        while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
          list.append(buffer, n);
        fclose(f);
      }
    for (size_t pos = 0; pos < list.size();)
    {
      size_t end = list.find('\n', pos);
      if (end == std::string::npos)
        end = list.size();
      std::string line = list.substr(pos, end - pos);
      pos = end + 1;
      size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
      if (a == std::string::npos || line[a] == '#')
        continue;
      line = line.substr(a, b - a + 1);
      if (size_t colon = line.find(':'); colon != std::string::npos && line.find('=') > colon)
      {
        bool here = false;
        std::istringstream platforms(line.substr(0, colon));
        for (std::string platform; platforms >> platform;)
          if (platform == "windows" || platform == "linux" || platform == "freebsd" || platform == "mac")
            here = here || platform == convertPlatform;
          else
            impl->cDefineErrors.push_back("defines.txt names the platform `" + platform + "` (windows, linux, freebsd and mac are): " + line);
        line = line.substr(colon + 1);
        a = line.find_first_not_of(" \t");
        if (!here || a == std::string::npos)
          continue;
        line = line.substr(a);
      }
      size_t equals = line.find('=');
      impl->cDefines[line.substr(0, equals)] = equals == std::string::npos ? std::string() : line.substr(equals + 1);
      if (equals != std::string::npos && equals + 1 < line.size() && (isalpha((unsigned char)line[equals + 1]) || line[equals + 1] == '_') &&
          std::all_of(line.begin() + equals + 1, line.end(), [](char c) { return isIdentChar(c); }))
        impl->cNameDefines[line.substr(0, equals)] = line.substr(equals + 1);
      if (equals != std::string::npos && isStringLiterals(line.substr(equals + 1)))
        impl->cStringDefines[line.substr(0, equals)] = line.substr(equals + 1);
      if (equals != std::string::npos && equals + 1 == line.size())
        impl->cEmptyDefines.insert(line.substr(0, equals));
    }
    // Names the library keeps to its own files that another part of the program declares too, one a
    // line: stb_truetype.h's fallback rect packer (stbrp_context, stbrp_init_target, ... without
    // STB_RECT_PACK_VERSION), private to fontstash.cpp's translation unit, beside the game's
    // stb_rect_pack, which kpp's C import makes one program's names.
    if (!overridesDir.empty())
      if (FILE* f = fopen((overridesDir / "private-names.txt").string().c_str(), "rb"))
      {
        std::string names;
        char buffer[4096];
        size_t n;
        while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
          names.append(buffer, n);
        fclose(f);
        for (size_t pos = 0; pos < names.size();)
        {
          size_t end = names.find('\n', pos);
          if (end == std::string::npos)
            end = names.size();
          std::string line = names.substr(pos, end - pos);
          pos = end + 1;
          size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
          if (a != std::string::npos && line[a] != '#')
            impl->cPrivateNames.insert(line.substr(a, b - a + 1));
        }
      }
    // Headers whose #if lines test a macro of a header they do not include, or whose code uses one, which
    // each of their includers includes before them, `HEADER PROVIDER` a line by file name: minizip's crypt.h
    // tests zlib.h's ZLIB_VERNUM (`#if ZLIB_VERNUM < 0x1270`, its own z_crc_t), and crypt.c, unzip.c and
    // zip.c include zlib.h first; opus's Inlines.h calls SigProc_FIX.h's macros, which SigProc_FIX.h defines
    // before including it. The header is configured with what the provider leaves defined, or where the provider
    // reaches it, and its code expands the provider's macros (convertToKpp's includerProvider). A line
    // `* PROVIDER` gives it to every header of the library that has no line of its own: SDL3's SDL_internal.h,
    // which every file of SDL3's includes first.
    if (!overridesDir.empty())
      if (FILE* f = fopen((overridesDir / "includer-headers.txt").string().c_str(), "rb"))
      {
        std::string lines;
        char buffer[4096];
        size_t n;
        while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
          lines.append(buffer, n);
        fclose(f);
        for (size_t pos = 0; pos < lines.size();)
        {
          size_t end = lines.find('\n', pos);
          if (end == std::string::npos)
            end = lines.size();
          std::string line = lines.substr(pos, end - pos);
          pos = end + 1;
          size_t a = line.find_first_not_of(" \t\r");
          if (a == std::string::npos || line[a] == '#')
            continue;
          size_t space = line.find_first_of(" \t", a), b = space == std::string::npos ? space : line.find_first_not_of(" \t", space);
          size_t c = b == std::string::npos ? b : line.find_last_not_of(" \t\r");
          if (b != std::string::npos)
            impl->cIncluderHeaders[line.substr(a, space - a)] = line.substr(b, c - b + 1);
        }
      }
  }
  // A C++ conversion's system headers as its build finds them, where its overrides have them: the C library's
  // system-macros-PLATFORM.txt, in its format (SystemHeaders; Blender's kpp/tools/system-macros.py writes it with its C++
  // build's flags). An #include of one defines its macros, which the #if lines after it test as the build's do, and
  // they answer __has_include. Without them the converter reads no header that it does not convert, and an #if of such a
  // macro answers as if it were undefined: Blender's Cycles took `RTC_VERSION < 40400`, Embree's older interface, its
  // GHOST X11 text input the one without X11's X_HAVE_UTF8_STRING, and BLI_simd.hh left the flush-to-zero mode unset,
  // without xmmintrin.h's _MM_SET_FLUSH_ZERO_MODE (154 of its #if lines outside volk.h's, and volk.h's Vulkan device
  // table had none of its functions without VK_VERSION_1_0).
  if (!cSources && !overridesDir.empty())
  {
    std::string name = "system-macros-" + convertPlatform + (convertPredefines.count("__aarch64__") ? "-arm64" : "") + ".txt", text;
    if (readFile(overridesDir / name, text))
    {
      std::string error;
      impl->cSystem = readSystemHeaders(text, error);
      if (!error.empty())
        impl->cDefineErrors.push_back(name + ", " + error);
      impl->cSystem->file = name;
      impl->cSystem->context = &buildDefines();
      // (their string macros, written out at the conversion's uses as a C library's are: glibc's `"%" PRId64`)
      impl->cSystemStrings = systemStringMacros(*impl->cSystem);
      // (and their function-like macros of a declared name, whose uses the configuration writes out as it does those of
      // the program's own (cppBraceMacroNames' declaratorNameMacros): glog's symbolize.cc declares `ElfW(Half) sh_num` and
      // `ElfW(Ehdr) elf_header;` with link.h's `#define ElfW(type) _ElfW (Elf, __ELF_NATIVE_CLASS, type)`, which pastes
      // Elf64_Half; until 2026-12-14 their uses stayed, the parse lost at the parameters, "expected ')' after parameters",
      // and kpp has no such macro)
      if (braceMacros)
      {
        std::map<std::string, std::set<std::pair<std::vector<std::string>, std::string>>> definitions;
        auto add = [&](const MacroTable& macros)
        {
          for (const auto& [name, entry] : macros)
          {
            if (!isFunctionMacroEntry(entry))
              continue;
            size_t mark = entry.find(functionMacroMark, 1);
            std::vector<std::string> parameters;
            for (size_t at = 1; at < mark;)
            {
              size_t comma = std::min(entry.find(',', at), mark);
              size_t a = entry.find_first_not_of(" \t", at), b = entry.find_last_not_of(" \t", comma - 1);
              if (a < comma && b != std::string::npos && b >= a)
                parameters.push_back(entry.substr(a, b - a + 1));
              at = comma + 1;
            }
            definitions[name].insert({std::move(parameters), entry.substr(mark + 1)});
          }
        };
        for (const auto& [header, found] : impl->cSystem->found)
        {
          add(found.macros);
          for (const SystemHeaders::Context& context : found.contexts)
            add(context.macros);
        }
        for (const std::string& name : declaratorNameMacros(definitions, {}))
          impl->braceMacros.insert(name);
      }
      // (and its compiler's feature tests, defined in every file, as the build's predefines are)
      if (!impl->cSystem->featureTests.empty())
      {
        impl->programDefines = buildDefines();
        for (const std::string& test : impl->cSystem->featureTests)
          impl->programDefines->try_emplace(test, "");
      }
    }
  }
  // The #if names nothing defines that the library's C build leaves undefined too, one a line,
  // checked against clang-cl's -dM of each of its source files with the library's flags: any other
  // is an error (convertToKpp), as the converter does not read the C runtime's and Windows' headers
  // (trionan.c's FLT_RADIX, DBL_MAX_EXP and DBL_MANT_DIG were taken as undefined: a negative zero
  // printed 0).
  if (cSources && !overridesDir.empty())
    if (FILE* f = fopen((overridesDir / "undefined.txt").string().c_str(), "rb"))
    {
      std::string names;
      char buffer[4096];
      size_t n;
      while ((n = fread(buffer, 1, sizeof buffer, f)) > 0)
        names.append(buffer, n);
      fclose(f);
      for (size_t pos = 0; pos < names.size();)
      {
        size_t end = names.find('\n', pos);
        if (end == std::string::npos)
          end = names.size();
        std::string line = names.substr(pos, end - pos);
        pos = end + 1;
        size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a != std::string::npos && line[a] != '#')
          impl->cKnownUndefined.insert(line.substr(a, b - a + 1));
      }
    }
  // Linux's (--convert-platform linux): the names Windows' build defines, MSVC's and the SDK's, are
  // undefined there, as clang's -dM for x86_64-linux-gnu has them.
  if (cSources && convertPlatform != "windows")
    for (const char* name : {"_WIN32", "_WIN64", "WIN32", "WIN64", "_WINDOWS", "_MSC_VER", "_MSC_EXTENSIONS", "_M_X64", "_M_AMD64", "O_BINARY"})
      impl->cKnownUndefined.insert(name);
  impl->paths = paths;
  impl->texts = texts;
  impl->roots = roots;
  for (const auto& root : roots)
    if (std::error_code ec; std::filesystem::is_directory(root, ec))
      impl->cRoots.push_back(root);
  impl->results.resize(paths.size());
  impl->state.assign(paths.size(), 0);
  impl->runOf.assign(paths.size(), SIZE_MAX);
  impl->includers.assign(paths.size(), {});
  impl->startPreprocessing();
  // C: a name whose every #define is a fallback is no name the library defines, which would make its
  // tests' answer the library's own: a header the conversion does not read may define it first
  // (`#ifndef M_PI` `#define M_PI ...`, which math.h answers), so its tests are decisions
  // (undefined.txt; preprocessText).
  std::map<std::string, std::string> fallbacks; // name -> the first fallback's file:line
  // t's #define lines (not those in comments: a comment's `#define X` defines nothing), each with whether it
  // is a fallback: in an #if group taken only while the name is undefined, at any depth (`#ifndef X`; an
  // #if or #elif with `!defined(X)` anywhere in it, as trio's `#if defined(PREDEF_STANDARD_C99) &&
  // !defined(isascii)`; an #elif or #else after one testing `defined(X)`). It may call more #defines
  // fallbacks than C would, never fewer: each costs a decision.
  struct Define
  {
    std::string name;
    size_t line = 0;
    bool fallback = false;
  };
  auto cDefines = [](std::string_view t)
  {
    std::vector<Define> found;
    size_t lines = 1, counted = 0; // (the line of offset `counted`)
    struct Group
    {
      std::set<std::string> undefinedHere, definedBefore;
    };
    std::vector<Group> groups;
    // (the names expr tests by `defined X` or `defined(X)`: after a `!`, or not)
    auto tested = [](const std::string& expr, bool negated)
    {
      std::set<std::string> names;
      for (size_t at = expr.find("defined"); at != std::string::npos; at = expr.find("defined", at + 7))
      {
        if ((at > 0 && isIdentChar(expr[at - 1])) || (at + 7 < expr.size() && isIdentChar(expr[at + 7])))
          continue;
        size_t b = at;
        while (b > 0 && (expr[b - 1] == ' ' || expr[b - 1] == '\t' || expr[b - 1] == '('))
          --b;
        if ((b > 0 && expr[b - 1] == '!') != negated)
          continue;
        size_t n = at + 7;
        while (n < expr.size() && (expr[n] == ' ' || expr[n] == '\t' || expr[n] == '('))
          ++n;
        size_t e = n;
        while (e < expr.size() && isIdentChar(expr[e]))
          ++e;
        if (e > n)
          names.insert(expr.substr(n, e - n));
      }
      return names;
    };
    auto firstWord = [](const std::string& rest)
    {
      size_t n = rest.find_first_not_of(" \t");
      if (n == std::string::npos)
        return std::string();
      size_t e = n;
      while (e < rest.size() && isIdentChar(rest[e]))
        ++e;
      return rest.substr(n, e - n);
    };
    bool inComment = false;
    for (size_t pos = 0; pos < t.size();)
    {
      // a logical line, as preprocessText reads it
      size_t start = pos, end = logicalLineEnd(t, pos, inComment);
      pos = end + 1;
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(t.substr(start, end - start), inComment);
      size_t p = start == 0 ? byteOrderMarkLength(t) : start;
      while (p < end && (t[p] == ' ' || t[p] == '\t'))
        ++p;
      if (commentAtStart || p >= end || t[p] != '#')
        continue;
      size_t hashAt = p++;
      while (p < end && (t[p] == ' ' || t[p] == '\t'))
        ++p;
      size_t ws = p;
      while (p < end && isalpha((unsigned char)t[p]))
        ++p;
      std::string word(t.substr(ws, p - ws));
      std::string rest = continuationsAsSpaces(directiveWithoutComments(std::string(t.substr(p, end - p))));
      if (word == "ifndef")
        groups.push_back({{firstWord(rest)}, {}});
      else if (word == "ifdef")
        groups.push_back({{}, {firstWord(rest)}});
      else if (word == "if")
        groups.push_back({tested(rest, true), tested(rest, false)});
      else if (word == "elif" && !groups.empty())
      {
        Group& g = groups.back();
        g.undefinedHere = tested(rest, true);
        g.undefinedHere.insert(g.definedBefore.begin(), g.definedBefore.end());
        for (const std::string& name : tested(rest, false))
          g.definedBefore.insert(name);
      }
      else if (word == "else" && !groups.empty())
        groups.back().undefinedHere = groups.back().definedBefore;
      else if (word == "endif" && !groups.empty())
        groups.pop_back();
      else if (word == "define")
      {
        std::string name = firstWord(rest);
        if (name.empty())
          continue;
        bool fallback = false;
        for (const Group& g : groups)
          fallback = fallback || g.undefinedHere.count(name) != 0;
        lines += std::count(t.begin() + counted, t.begin() + hashAt, '\n');
        counted = hashAt;
        found.push_back({name, lines, fallback});
      }
    }
    return found;
  };
  // (the names t's `#WORD NAME` lines name, in any branch, comments too)
  auto directiveNames = [](std::string_view t, std::string_view word, auto&& f)
  {
    for (size_t at = t.find(word); at != std::string_view::npos; at = t.find(word, at + word.size()))
    {
      size_t hash = at;
      while (hash > 0 && (t[hash - 1] == ' ' || t[hash - 1] == '\t'))
        --hash;
      if (hash == 0 || t[hash - 1] != '#')
        continue;
      size_t n = at + word.size(), e;
      while (n < t.size() && (t[n] == ' ' || t[n] == '\t'))
        ++n;
      for (e = n; e < t.size() && isIdentChar(t[e]); ++e)
      {
      }
      if (e > n && n > at + word.size())
        f(std::string(t.substr(n, e - n)));
    }
  };
  for (size_t i = 0; i < paths.size(); ++i)
  {
    impl->byPath[pathKeyOf(paths[i])] = i;
    std::string_view t = texts[i];
    for (std::string_view word : {"define", "undef"})
      directiveNames(t, word, [&](std::string name) { impl->varying.insert(std::move(name)); });
    if (cSources)
    {
      for (const Define& d : cDefines(t))
        if (d.fallback)
          fallbacks.emplace(d.name, paths[i].string() + ":" + std::to_string(d.line));
        else
          impl->defines.insert(d.name);
      continue;
    }
    directiveNames(t, "define", [&](std::string name) { impl->defines.insert(std::move(name)); });
  }
  for (const auto& [name, where] : fallbacks)
    if (!impl->defines.count(name))
      impl->cFallbacks.emplace(name, where);
  // (and those a system header's #include or math.h's defines or leaves undefined)
  if (impl->cSystem)
    for (const auto& [header, found] : impl->cSystem->found)
    {
      for (const auto& [name, body] : found.macros)
        impl->varying.insert(name);
      impl->varying.insert(found.optimization.begin(), found.optimization.end());
      for (const SystemHeaders::Context& context : found.contexts)
      {
        for (const auto& [name, body] : context.macros)
          impl->varying.insert(name);
        impl->varying.insert(context.optimization.begin(), context.optimization.end());
      }
    }
  for (const auto& [constant, value] : mathHeaderConstants)
    impl->varying.insert(constant);
  // A C++ conversion's predefines are its program's (--convert-predefines: Blender's are the -D flags of all its C++
  // sources, each one some target's). A file whose build lacks some of them is preprocessed without them (overridesDir's
  // file-undefines.txt: `PATH: NAME NAME ...` a line, PATH the end of one input's path, # a comment): Blender's
  // quadriflow, built without the WITH_TBB and WITH_CUDA of Cycles' and blenlib's targets, took their branches, and so
  // did node_context_path.cc's WITH_FREESTYLE and creator.cc's BUILD_DATE, silently where both compile. A header too,
  // where the build of every file that includes it lacks them (quadriflow's hierarchy.hpp, whose `#ifdef WITH_CUDA`
  // includes <glm/glm.hpp> and declares CUDA's members). Their reads are varying: C++ reads a header that the converter
  // preprocessed with such a predefine otherwise in a file without it, an error where the conversion would differ there,
  // but in a class's or an enum's members (preprocessText's fileUndefined, headerDifference's membersMayDiffer).
  if (!cSources && !overridesDir.empty())
    if (std::string list; readFile(overridesDir / "file-undefines.txt", list))
    {
      size_t lineNumber = 0;
      for (size_t pos = 0; pos < list.size();)
      {
        size_t end = list.find('\n', pos);
        end = end == std::string::npos ? list.size() : end;
        std::string line = list.substr(pos, end - pos);
        pos = end + 1;
        ++lineNumber;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
          line.pop_back();
        size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line[first] == '#')
          continue;
        auto error = [&](const std::string& message)
        { impl->cDefineErrors.push_back("file-undefines.txt, line " + std::to_string(lineNumber) + ": " + message + ": " + line); };
        size_t colon = line.find(':', first);
        std::string path = colon == std::string::npos ? std::string() : line.substr(first, colon - first);
        std::vector<std::string> names;
        for (size_t at = colon == std::string::npos ? line.size() : colon + 1; at < line.size();)
        {
          size_t from = line.find_first_not_of(" \t", at);
          if (from == std::string::npos)
            break;
          size_t to = line.find_first_of(" \t", from);
          to = to == std::string::npos ? line.size() : to;
          names.push_back(line.substr(from, to - from));
          at = to;
        }
        if (path.empty() || names.empty())
        {
          error("no `PATH: NAME ...`");
          continue;
        }
        std::vector<size_t> inputs; // (those whose path ends with it)
        for (size_t i = 0; i < paths.size(); ++i)
        {
          std::string p = paths[i].generic_string();
          if (p.size() >= path.size() && p.compare(p.size() - path.size(), path.size(), path) == 0 &&
              (p.size() == path.size() || p[p.size() - path.size() - 1] == '/'))
            inputs.push_back(i);
        }
        if (inputs.size() != 1)
        {
          error(inputs.empty() ? "it names no input" : "it names " + std::to_string(inputs.size()) + " inputs");
          continue;
        }
        MacroTable& base = impl->fileBases.try_emplace(inputs[0], impl->programBase()).first->second;
        for (const std::string& name : names)
          if (!buildDefines().count(name))
            error(name + " is no predefine of the conversion");
          else
          {
            base.erase(name);
            impl->fileUndefined.insert(name);
            impl->varying.insert(name);
          }
      }
    }
  for (size_t i = 0; i < paths.size(); ++i)
    impl->of(i);
  // C++: a header that every #include of the program's translation units reads otherwise, each with one value of a name
  // its #if lines read, preprocessed again with it, and the files that include it, directly or not, with it
  // (headersAsIncluded, preprocessAgain), as many times as headers of such headers need, four at most; the lines of a
  // header that they all drop otherwise, an error (checkHeadersAsIncluded).
  if (!impl->cBuild)
  {
    for (int again = 0; again < 4; ++again)
    {
      std::vector<size_t> given = impl->headersAsIncluded();
      if (given.empty())
        break;
      impl->preprocessAgain(given);
      for (size_t i = 0; i < paths.size(); ++i)
        impl->of(i);
      ++impl->includerPasses;
    }
    impl->checkHeadersAsIncluded();
  }
  if (!impl->braceMacros.empty())
    impl->writeOutBraceMacros();
  // (the #include lines of an include cycle's that C reads otherwise than the converter: checkCycles; one at a line)
  std::set<std::pair<size_t, uint32_t>> cycleErrorAt;
  for (auto& [file, error] : impl->cycleErrors)
    if (cycleErrorAt.insert({file, error.at}).second)
      impl->addLaterError(file, std::move(error));
  if (cSources)
  {
    std::vector<const std::string*> configured;
    for (auto& result : impl->results)
      if (result)
        configured.push_back(&result->configured);
    // (A library define that is empty goes at its uses, as one its sources define empty: trio's
    // `TRIO_PUBLIC int trio_printf`, whose own definitions the define leaves out.)
    impl->cMacros = collectCMacros(configured, impl->cEmptyDefines);
    // C's restrict qualifies a pointer for the optimizer only (xxhash.c's `XXH32_state_t* restrict
    // dstState`): nothing, as kpp has no restrict
    for (const char* restrictWord : {"restrict", "__restrict", "__restrict__"})
      impl->cMacros.empty.insert(restrictWord);
  }
  for (size_t i = 0; i < impl->results.size(); ++i)
    if (impl->results[i])
      impl->blank(i);
}

std::vector<size_t> SourceConfiguration::writeOutMacrosNotRead(const std::function<std::vector<uint32_t>(size_t, const std::string&)>& errorsIn,
                                                               const std::function<void(size_t, const std::function<void(size_t)>&)>& parallel)
{
  std::vector<std::unique_ptr<Preprocessed>>& results = impl->results;
  std::vector<char> unread(results.size());
  parallel(results.size(), [&](size_t i) { unread[i] = results[i] && !errorsIn(i, results[i]->configured).empty(); });
  // (a file of an include cycle keeps its uses, as in writeOutBraceMacros)
  for (size_t i : impl->cycledFiles())
    unread[i] = 0;
  std::vector<size_t> files, edited;
  for (size_t i = 0; i < unread.size(); ++i)
    if (unread[i])
      files.push_back(i);
  impl->keptUses = unread;
  for (size_t i : files)
    impl->runAgain(i);
  // (a header of them, with the macros that its includers define before they include it: Eigen's Visitor.h, which includes
  // nothing and has `if EIGEN_PREDICT_FALSE (done) return;`)
  std::vector<char> asking(results.size());
  for (size_t i : files)
    asking[i] = !results[i]->undefinedMacros.empty();
  std::set<size_t> includers;
  for (const auto& site : impl->sites)
    if (asking[site.header] && impl->runs[site.run].parent == SIZE_MAX)
      includers.insert(impl->runs[site.run].file);
  for (size_t i : includers)
    impl->includesAgain(i);
  impl->macrosAsIncluded(&asking);
  impl->keptUses.clear();
  for (size_t i : files)
    impl->blank(i);
  std::vector<std::string> written(files.size());
  parallel(files.size(), [&](size_t k)
  {
    Preprocessed& result = *results[files[k]];
    written[k] = macrosNotReadWrittenOut(result.configured, impl->texts[files[k]], result.macroUses,
                                         [&](const std::string& text) { return errorsIn(files[k], text); });
    result.macroUses = {};
  });
  for (size_t k = 0; k < files.size(); ++k)
    if (!written[k].empty())
    {
      impl->preprocessEdited(files[k], std::move(written[k]));
      impl->blank(files[k]);
      edited.push_back(files[k]);
    }
  return edited;
}

const std::map<std::string, std::string>& SourceConfiguration::cKeywordMacros() const { return impl->cMacros.keyword; }
const std::set<std::string>& SourceConfiguration::cStatementMacros() const { return impl->cMacros.statement; }
const std::set<std::string>& SourceConfiguration::cFunctionStatementMacros() const { return impl->cMacros.functionStatement; }

SourceConfiguration::~SourceConfiguration() = default;

std::vector<ParsedFile::MacroPlaces>
SourceConfiguration::macroPlaces(const std::map<std::string, std::vector<MacroDefinitions>, std::less<>>& macros,
                                 const std::function<void(size_t, const std::function<void(size_t)>&)>& parallel) const
{
  const size_t count = impl->paths.size();
  auto definedBy = [](const std::vector<MacroDefinitions>& definers, size_t i) -> const MacroDefinitions*
  {
    auto own = std::find_if(definers.begin(), definers.end(), [&](const MacroDefinitions& of) { return of.text == i; });
    return own == definers.end() ? nullptr : &*own;
  };
  // (by file, the names that stand where no definition of its own holds)
  std::vector<std::set<std::string, std::less<>>> names(count);
  parallel(count, [&](size_t i)
  {
    if (macros.empty())
      return;
    const std::string code = significantText(configuredText(i)); // (its comments blanked)
    identifiersIn(code, 0, code.size(), false, [&](const std::string& name, size_t at)
    {
      if (auto m = macros.find(name); m != macros.end())
        if (const MacroDefinitions* own = definedBy(m->second, i); !own || !own->holdsAt(at))
          names[i].insert(name);
    });
  });
  // (by file, the files that read it, itself among them, as the bits of words: a file and the headers its #include lines
  // reach, Impl::reaches)
  std::vector<std::vector<uint64_t>> readers(count, std::vector<uint64_t>(count / 64 + 1));
  for (size_t i = 0; i < count; ++i)
  {
    std::vector<size_t> work = {i};
    while (!work.empty())
    {
      const size_t j = work.back();
      work.pop_back();
      if (uint64_t& word = readers[j][i / 64]; !(word >> (i % 64) & 1))
      {
        word |= uint64_t(1) << (i % 64);
        for (const auto& [header, lines] : impl->reaches[j])
          work.push_back(header);
      }
    }
  }
  const std::vector<char> units = impl->translationUnits();
  std::vector<char> included(count, 0);
  for (const auto& files : impl->reaches)
    for (const auto& [header, lines] : files)
      included[header] = 1;
  std::vector<ParsedFile::MacroPlaces> places(count);
  parallel(count, [&](size_t i)
  {
    auto readBy = [&](size_t j) { return (readers[i][j / 64] >> (j % 64) & 1) != 0; };
    const bool readOnce = impl->results[i]->pragmaOnce || !impl->results[i]->guard.empty();
    // (whether a macro of another file is one in this file)
    auto holdsHere = [&](const MacroDefinitions& of)
    {
      if (of.text == i)
        return false;
      // (a header that no file includes: what reads it is not known here)
      const std::string extension = impl->paths[of.text].extension().string();
      if (units[of.text] && extension != ".cpp" && extension != ".cc")
        return true;
      // (in the headers that its #include lines read where it holds)
      for (const auto& [header, lines] : impl->reaches[of.text])
        if (readBy(header) && (lines.empty() || std::any_of(lines.begin(), lines.end(), [&](uint32_t line) { return of.holdsAt(line); })))
          return true;
      // (and one that a header leaves defined, in what a file that includes the header reads after it: not in a header that
      // it includes itself before, which C++ has read then)
      if (!included[of.text] || of.ranges.back().second != SIZE_MAX || (readOnce && readBy(of.text)))
        return false;
      for (size_t w = 0; w < readers[i].size(); ++w)
        if (readers[i][w] & readers[of.text][w])
          return true;
      return false;
    };
    for (const std::string& name : names[i])
    {
      const std::vector<MacroDefinitions>& definers = macros.find(name)->second;
      if (std::any_of(definers.begin(), definers.end(), holdsHere))
        continue;
      const MacroDefinitions* own = definedBy(definers, i);
      places[i].emplace(name, own ? own->ranges : std::vector<std::pair<size_t, size_t>>());
    }
  });
  return places;
}

const std::string& SourceConfiguration::configuredText(size_t i) const { return impl->results[i]->configured; }

const std::string* SourceConfiguration::editedText(size_t i) const
{
  auto edited = impl->editedTexts.find(i);
  return edited == impl->editedTexts.end() ? nullptr : &edited->second;
}

