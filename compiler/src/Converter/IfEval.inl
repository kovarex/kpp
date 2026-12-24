// IfEval.inl: the #if evaluator.
// Part of convert.cpp, included where it stood in its anonymous namespace (a file of its own since 2026-11-05, moved without a change).

  // Evaluates an #if expression as C's preprocessor does, in intmax_t and uintmax_t (Value): defined(X),
  // X (its body, evaluated in turn; inside its own body X is a name, 0, as C leaves it unexpanded there:
  // `#define X X`), X(ARGUMENTS) (a function-like macro's body with its arguments: expand), __has_include,
  // numbers (0b101 too), character constants, the unary ! (or `not`), - + ~, then * / %, + -, << >>, the
  // comparisons, & ^ |, && and || (`and`, `or`), then ?:, with C's precedence and parentheses
  // (luaconf.h's `#if INT_MAX-20 < 32760`, lopcodes.h's `#if SIZE_Bx < LUAI_BITSINT-1`). A name the
  // table does not have is 0; those neither in undefinedOnPurpose nor in `known` (the names some
  // converted file defines, in a branch this build drops) are collected in `undefined`. An expression
  // it does not read to its end (an operand missing, a token it does not know, text left after it, a
  // macro's body that is no expression) is `unread`, which preprocessText reports as an error: the
  // value it has then is a guess, which C's preprocessor would not make. So is a value the compilers
  // differ on or reject where it is computed (guess): a character constant past 0x7f, a division by 0,
  // a shift by 64 or more or by a negative count. An operand that && || or ?: does not evaluate is read
  // as C reads it, its syntax, but not computed (skipping). A C library's file (c) is read as clang reads it
  // for the library's build: the names of an operand not evaluated are not collected (their values do not
  // count), clang's __LINE__, __FILE__ and the like are unread, and __has_include(<H>) is what the library's
  // system headers say of H (SystemHeaders), unread where they say nothing.
  struct IfEval
  {
    // A value as C's #if has it, the bits of an intmax_t, or of a uintmax_t when u: a constant with a u
    // suffix or past LLONG_MAX, and what an operator makes of one by C's usual arithmetic conversions
    // (curl's select.c, `#if TIMEDIFF_T_MAX >= ULONG_MAX`, compares unsigned: false on Linux).
    struct Value
    {
      long long v = 0;
      bool u = false;
    };
    static Value of(unsigned long long bits, bool u) { return Value{(long long)bits, u}; }
    static Value truth(bool b) { return Value{b ? 1 : 0, false}; }
    // A value only a guess would give, where it is computed: unread (see above).
    void guess()
    {
      if (!skipping)
        unread = true;
    }
    bool unexpected(const std::string& name) const { return !undefinedOnPurpose.count(name) && !(known && known->count(name)); }
    // Whether a name nothing defines is collected here: in C, not in an operand that is not evaluated, whose
    // value does not count (`defined(SDL_PLATFORM_LINUX) || defined(__GLIBC__)` on Linux), where such a name is
    // an error unless the library's undefined.txt lists it; C++'s TODO names them all.
    bool noted() const { return undefined && (!c || !skipping); }
    void skipSpace()
    {
      while (p < s.size() && isspace((unsigned char)s[p]))
        ++p;
    }
    Value symbol(const std::string& name)
    {
      if (looked && !skipping)
        looked->insert(name);
      auto it = table.find(name);
      if (it == table.end())
      {
        if (noted() && unexpected(name))
          undefined->insert(name);
        // (And its arguments where C++ does not read the operand's value: a function-like macro of a header that the files
        // including this one include first, `#if defined(EIGEN_VECTORIZE_AVX) && EIGEN_CLANG_STRICT_LESS_THAN(8, 0, 0)`
        // without AVX. Until 2026-12-22 "the converter cannot evaluate".)
        if (skipping && !c)
          skipArguments();
        return Value{};
      }
      // (C: clang's __LINE__, __FILE__ and the like, defined, whose values are no #if value it computes)
      if (c && clangValueMacros.count(name))
      {
        guess();
        return Value{};
      }
      if (isFunctionMacroEntry(it->second))
        return expand(it->second);
      if (it->second.empty())
        return truth(true);
      for (const IfEval* e = this; e; e = e->outer)
        if (e->macro == name)
          return Value{};
      return nested(it->second, name);
    }
    // Past the parentheses at p, if there are any; not when they do not close.
    void skipArguments()
    {
      size_t end = p;
      while (end < s.size() && isspace((unsigned char)s[end]))
        ++end;
      if (end == s.size() || s[end] != '(')
        return;
      for (int nesting = 0; end < s.size(); ++end)
        if (s[end] == '(')
          ++nesting;
        else if (s[end] == ')' && --nesting == 0)
        {
          p = end + 1;
          return;
        }
    }
    // A macro's body, or a function-like macro's with its arguments, evaluated on its own (`name` the
    // object-like macro it is the body of): unread when it is not read to its end, or when the macros go
    // deeper than 16 (the converter's limit, not C's).
    Value nested(const std::string& text, const std::string& name = std::string())
    {
      if (depth > 16)
      {
        unread = true;
        return Value{};
      }
      IfEval inner{text, table, undefined, known, depth + 1};
      inner.outer = this;
      inner.macro = name;
      inner.skipping = skipping;
      inner.system = system;
      inner.c = c;
      inner.looked = looked;
      Value v = inner.expression();
      if (!inner.readToEnd())
        unread = true;
      return v;
    }
    // A function-like macro's use, at p after its name: its body with each parameter replaced by the
    // argument's text, `##` joining what it stands between, evaluated in turn (a macro of the body or of
    // an argument too), as C's preprocessor expands it. Its name with no `(` after it is no use: C
    // leaves it a name, which an #if takes for 0.
    Value expand(const std::string& entry)
    {
      skipSpace();
      if (p >= s.size() || s[p] != '(')
        return Value{};
      std::vector<std::string> arguments;
      int nesting = 0;
      size_t from = ++p;
      for (; p < s.size(); ++p)
        if (s[p] == '(')
          ++nesting;
        else if (s[p] == ')' && nesting-- == 0)
          break;
        else if (s[p] == ',' && nesting == 0)
        {
          arguments.push_back(s.substr(from, p - from));
          from = p + 1;
        }
      arguments.push_back(s.substr(from, p - from));
      if (p < s.size())
        ++p;
      else
        unread = true; // (no `)` closes the arguments)
      auto trimmed = [](const std::string& text)
      {
        size_t a = text.find_first_not_of(" \t\n"), b = text.find_last_not_of(" \t\n");
        return a == std::string::npos ? std::string() : text.substr(a, b - a + 1);
      };
      size_t mark = entry.find(functionMacroMark, 1);
      std::string list = entry.substr(1, mark - 1), body = entry.substr(mark + 1);
      std::vector<std::string> parameters;
      if (!trimmed(list).empty())
        for (size_t at = 0;;)
        {
          size_t comma = list.find(',', at);
          parameters.push_back(trimmed(list.substr(at, comma == std::string::npos ? std::string::npos : comma - at)));
          if (comma == std::string::npos)
            break;
          at = comma + 1;
        }
      // (`...` last: __VA_ARGS__ is the arguments from its place on, as written between their commas)
      standardVariadicParameter(parameters, body);
      size_t named = !parameters.empty() && parameters.back() == "..." ? parameters.size() - 1 : parameters.size();
      std::string expanded;
      for (size_t i = 0; i < body.size();)
      {
        if (!isIdentChar(body[i]))
        {
          expanded += body[i++];
          continue;
        }
        size_t j = i;
        while (j < body.size() && isIdentChar(body[j]))
          ++j;
        std::string word = body.substr(i, j - i);
        i = j;
        if (isdigit((unsigned char)word[0]))
        {
          expanded += word;
          continue;
        }
        size_t k = size_t(std::find(parameters.begin(), parameters.begin() + named, word) - parameters.begin());
        if (k < named)
          expanded += k < arguments.size() ? trimmed(arguments[k]) : std::string();
        else if (named < parameters.size() && word == "__VA_ARGS__")
          for (k = named; k < arguments.size(); ++k)
            expanded += (k == named ? "" : ", ") + trimmed(arguments[k]);
        else
          expanded += word;
      }
      for (size_t paste; (paste = expanded.find("##")) != std::string::npos;)
      {
        size_t a = paste, b = paste + 2;
        while (a > 0 && isspace((unsigned char)expanded[a - 1]))
          --a;
        while (b < expanded.size() && isspace((unsigned char)expanded[b]))
          ++b;
        expanded.erase(a, b - a);
      }
      return nested(expanded);
    }
    bool isDefined(const std::string& name)
    {
      if (looked && !skipping)
        looked->insert(name);
      if (table.count(name))
        return true;
      if (noted() && unexpected(name))
        undefined->insert(name);
      return false;
    }
    std::string word()
    {
      size_t start = p;
      while (p < s.size() && isIdentChar(s[p]))
        ++p;
      return s.substr(start, p - start);
    }
    Value primary()
    {
      skipSpace();
      if (p < s.size() && s[p] == '!')
      {
        ++p;
        return truth(primary().v == 0);
      }
      if (p < s.size() && (s[p] == '-' || s[p] == '+' || s[p] == '~'))
      {
        char op = s[p++];
        Value v = primary();
        return op == '-' ? of(0 - (unsigned long long)v.v, v.u) : op == '~' ? of(~(unsigned long long)v.v, v.u) : v;
      }
      if (p < s.size() && s[p] == '(')
      {
        ++p;
        Value v = expression();
        skipSpace();
        if (p < s.size() && s[p] == ')')
          ++p;
        else
          unread = true;
        return v;
      }
      if (p < s.size() && s[p] == '\'')
        return character();
      if (p < s.size() && isdigit((unsigned char)s[p]))
      {
        // (0b101 too, C23's and the compilers' binary constant, which strtoull does not read; unsigned with a
        // u in its suffix, 0xffffffffUL or MSVC's 0xffffffffffffffffui64, or past LLONG_MAX)
        bool binary = s.compare(p, 2, "0b") == 0 || s.compare(p, 2, "0B") == 0;
        unsigned long long v = strtoull(s.c_str() + p + (binary ? 2 : 0), nullptr, binary ? 2 : 0);
        size_t start = p;
        while (p < s.size() && isIdentChar(s[p]))
          ++p;
        std::string token = s.substr(start, p - start);
        return of(v, token.find_first_of("uU") != std::string::npos || v > (unsigned long long)LLONG_MAX);
      }
      std::string name = word();
      if (name == "not")
        return truth(primary().v == 0);
      if (name == "defined")
      {
        skipSpace();
        bool paren = p < s.size() && s[p] == '(';
        if (paren)
          ++p;
        skipSpace();
        std::string sym = word();
        skipSpace();
        if (paren && p < s.size() && s[p] == ')')
          ++p;
        else if (paren || sym.empty())
          unread = true;
        return truth(isDefined(sym));
      }
      // __has_include(<header>) or ("header"), read as written: a header named by a macro is unread.
      if (name == "__has_include")
      {
        skipSpace();
        size_t open = p < s.size() && s[p] == '(' ? s.find_first_not_of(" \t\n", p + 1) : std::string::npos;
        char closing = open == std::string::npos ? 0 : s[open] == '<' ? '>' : s[open] == '"' ? '"' : 0;
        size_t close = closing ? s.find(closing, open + 1) : std::string::npos;
        size_t paren = close == std::string::npos ? close : s.find_first_not_of(" \t\n", close + 1);
        if (paren == std::string::npos || s[paren] != ')')
        {
          unread = true;
          return Value{};
        }
        std::string header = s.substr(open + 1, close - open - 1);
        p = paren + 1;
        // (C: the library's system headers' answer, a header that does not compile alone found too, as clang finds
        // it; and none, a guess, for a header they do not name or without them)
        if (c)
        {
          if (system && (system->found.count(header) || system->failing.count(header) || system->missing.count(header)))
            return truth(!system->missing.count(header));
          guess();
          return Value{};
        }
        // (C++: the build's answer where the conversion has its system headers and they name the header, Blender's
        // fast_float.h `__has_include(<endian.h>)`; else the standard headers the game asks about)
        if (system && (system->found.count(header) || system->failing.count(header) || system->missing.count(header)))
          return truth(!system->missing.count(header));
        return truth(availableHeaders.count(header) != 0);
      }
      if (name.empty())
      {
        // (no operand here: the expression's end, an operator or a token the evaluator does not know)
        unread = true;
        if (p < s.size())
          ++p;
        return Value{};
      }
      // clang's feature tests, __has_attribute(X) and __has_builtin(X), __has_warning("-Wx"), __has_feature(X),
      // __has_extension(X), __has_cpp_attribute(X) and the like (imgui's `#ifdef __clang__` `#if
      // __has_warning("-Wreserved-id-macro")`), where no function-like macro of the name is in the table, read
      // with their argument: clangFeatures' answer where the table has the name (the C mode's __has_attribute and
      // __has_builtin, cLibraryDefines), and otherwise 0, the query noted as a name nothing defines (the C mode's
      // error unless the library's undefined.txt lists it as written, the game's TODO). A program's (C++ with its
      // system headers, where they list the tests its build's compiler defines): the compiler's answer as they list
      // it, and where they do not, 0, the query noted where it is evaluated, an error (convertToKpp). (A file's own
      // macro of the name, a fallback where the compiler has none, is expanded as any other.)
      if (featureTestNames.count(name) && looked && !skipping)
        looked->insert(name);
      if (featureTestNames.count(name) && !(table.count(name) && isFunctionMacroEntry(table.at(name))))
      {
        skipSpace();
        if (p < s.size() && s[p] == '(')
        {
          size_t close = s.find(')', p);
          std::string argument = s.substr(p + 1, (close == std::string::npos ? s.size() : close) - p - 1);
          p = close == std::string::npos ? s.size() : close + 1;
          if (close == std::string::npos)
            unread = true;
          size_t a = argument.find_first_not_of(" \t"), b = argument.find_last_not_of(" \t");
          std::string query = name + "(" + (a == std::string::npos ? std::string() : argument.substr(a, b - a + 1)) + ")";
          if (!c && system && system->featureTests.count(name) && table.count(name))
          {
            std::string asked = featureQuery(name, argument);
            if (auto answer = system->features.find(asked); answer != system->features.end())
              return IfEval{answer->second, table}.expression();
            if (undefined && !skipping)
              undefined->insert(asked);
            return Value{};
          }
          if (table.count(name) && clangFeatures.count(query))
            return truth(true);
          if (noted() && unexpected(query))
            undefined->insert(query);
          return Value{};
        }
      }
      return symbol(name);
    }
    // Whether the operator op comes next (and not a longer one it starts: `<` is not `<<` or `<=`,
    // `&` not `&&`); taken when it does.
    bool next(const char* op)
    {
      skipSpace();
      size_t n = strlen(op);
      if (s.compare(p, n, op) != 0)
        return false;
      char after = p + n < s.size() ? s[p + n] : 0;
      if ((n == 1 && (op[0] == '<' || op[0] == '>') && (after == op[0] || after == '=')) || (n == 1 && (op[0] == '&' || op[0] == '|') && after == op[0]) ||
          (n == 1 && op[0] == '!' && after == '=') || (n == 2 && (op[0] == '<' || op[0] == '>') && op[1] == op[0] && after == '='))
        return false;
      p += n;
      return true;
    }
    // C's binary operator op of a and b. The arithmetic and bitwise ones and the comparisons are unsigned
    // when either operand is (the usual arithmetic conversions); a shift has its left operand's type, and a
    // signed one's >> keeps the sign, as the compilers shift. They wrap, as the compilers' do.
    Value apply(const std::string& op, Value a, Value b)
    {
      bool u = a.u || b.u;
      unsigned long long x = (unsigned long long)a.v, y = (unsigned long long)b.v;
      if (op == "*")
        return of(x * y, u);
      if (op == "+")
        return of(x + y, u);
      if (op == "-")
        return of(x - y, u);
      if (op == "&")
        return of(x & y, u);
      if (op == "^")
        return of(x ^ y, u);
      if (op == "|")
        return of(x | y, u);
      if (op == "/" || op == "%")
      {
        if (y == 0)
        {
          guess();
          return Value{0, u};
        }
        if (u)
          return of(op == "/" ? x / y : x % y, true);
        if (a.v == LLONG_MIN && b.v == -1)
          return Value{op == "/" ? LLONG_MIN : 0, false};
        return Value{op == "/" ? a.v / b.v : a.v % b.v, false};
      }
      if (op == "<<" || op == ">>")
      {
        if (y >= 64) // (a negative count too)
        {
          guess();
          return Value{0, a.u};
        }
        if (op == "<<")
          return of(x << y, a.u);
        return a.u ? of(x >> y, true) : Value{a.v >> y, false};
      }
      if (op == "==")
        return truth(x == y);
      if (op == "!=")
        return truth(x != y);
      bool less = u ? x < y : a.v < b.v, greater = u ? x > y : a.v > b.v;
      if (op == "<")
        return truth(less);
      if (op == ">")
        return truth(greater);
      if (op == "<=")
        return truth(!greater);
      return truth(!less); // >=
    }
    Value mulExpr()
    {
      Value l = primary();
      for (;;)
        if (next("*"))
          l = apply("*", l, primary());
        else if (next("/"))
          l = apply("/", l, primary());
        else if (next("%"))
          l = apply("%", l, primary());
        else
          return l;
    }
    Value addExpr()
    {
      Value l = mulExpr();
      for (;;)
        if (next("+"))
          l = apply("+", l, mulExpr());
        else if (next("-"))
          l = apply("-", l, mulExpr());
        else
          return l;
    }
    Value shiftExpr()
    {
      Value l = addExpr();
      for (;;)
        if (next("<<"))
          l = apply("<<", l, addExpr());
        else if (next(">>"))
          l = apply(">>", l, addExpr());
        else
          return l;
    }
    Value relExpr()
    {
      Value l = shiftExpr();
      for (;;)
        if (next("<="))
          l = apply("<=", l, shiftExpr());
        else if (next(">="))
          l = apply(">=", l, shiftExpr());
        else if (next("<"))
          l = apply("<", l, shiftExpr());
        else if (next(">"))
          l = apply(">", l, shiftExpr());
        else
          return l;
    }
    Value cmpExpr()
    {
      Value l = relExpr();
      for (;;)
        if (next("=="))
          l = apply("==", l, relExpr());
        else if (next("!="))
          l = apply("!=", l, relExpr());
        else
          return l;
    }
    Value bitAndExpr()
    {
      Value l = cmpExpr();
      while (next("&"))
        l = apply("&", l, cmpExpr());
      return l;
    }
    Value bitXorExpr()
    {
      Value l = bitAndExpr();
      while (next("^"))
        l = apply("^", l, bitAndExpr());
      return l;
    }
    Value bitExpr()
    {
      Value l = bitXorExpr();
      while (next("|"))
        l = apply("|", l, bitXorExpr());
      return l;
    }
    // An operand read with skipping set when `skip` (one that && || or ?: does not evaluate).
    template <typename Read>
    Value operand(bool skip, Read read)
    {
      bool was = skipping;
      skipping = was || skip;
      Value v = read();
      skipping = was;
      return v;
    }
    Value andExpr()
    {
      Value l = bitExpr();
      for (;;)
      {
        skipSpace();
        if (s.compare(p, 2, "&&") == 0)
          p += 2;
        else if (s.compare(p, 3, "and") == 0 && (p + 3 >= s.size() || !isIdentChar(s[p + 3])))
          p += 3;
        else
          return l;
        Value r = operand(l.v == 0, [&] { return this->bitExpr(); });
        l = truth(l.v != 0 && r.v != 0);
      }
    }
    Value orExpr()
    {
      Value l = andExpr();
      for (;;)
      {
        skipSpace();
        if (s.compare(p, 2, "||") == 0)
          p += 2;
        else if (s.compare(p, 2, "or") == 0 && (p + 2 >= s.size() || !isIdentChar(s[p + 2])))
          p += 2;
        else
          return l;
        Value r = operand(l.v != 0, [&] { return this->andExpr(); });
        l = truth(l.v != 0 || r.v != 0);
      }
    }
    // The whole expression: C's conditional, `c ? a : b`, of || expressions (right to left), unsigned when
    // a or b is.
    Value expression()
    {
      Value c = orExpr();
      skipSpace();
      if (p >= s.size() || s[p] != '?')
        return c;
      ++p;
      Value a = operand(c.v == 0, [&] { return this->expression(); });
      skipSpace();
      if (p < s.size() && s[p] == ':')
        ++p;
      else
        unread = true;
      Value b = operand(c.v != 0, [&] { return this->expression(); });
      return Value{c.v != 0 ? a.v : b.v, a.u || b.u};
    }
    // A character constant at p: 'x' or one escape (\n, \t, \0, \x41, \101, \\, \', ...), its value as an
    // int. One past 0x7f is unread: its value is a char's, signed on x86-64 ('\xff' is -1) and unsigned on
    // Linux's arm64. Anything else, such as 'ab' or a prefix, is unread too.
    Value character()
    {
      size_t q = p + 1;
      long long v = 0;
      if (q < s.size() && s[q] == '\\' && q + 1 < s.size())
      {
        char e = s[q + 1];
        q += 2;
        if (e == 'x')
        {
          size_t digits = q;
          for (; q < s.size() && isxdigit((unsigned char)s[q]); ++q)
            if (v <= 0xff)
              v = v * 16 + (isdigit((unsigned char)s[q]) ? s[q] - '0' : tolower((unsigned char)s[q]) - 'a' + 10);
          if (q == digits || v > 0xff)
            unread = true;
        }
        else if (e >= '0' && e <= '7')
        {
          v = e - '0';
          for (int n = 1; n < 3 && q < s.size() && s[q] >= '0' && s[q] <= '7'; ++n, ++q)
            v = v * 8 + (s[q] - '0');
          if (v > 0xff)
            unread = true;
        }
        else
        {
          static const std::string from = "ntrabfv\\'\"?", to = "\n\t\r\a\b\f\v\\'\"?";
          size_t k = from.find(e);
          if (k == std::string::npos)
            unread = true;
          else
            v = (unsigned char)to[k];
        }
      }
      else if (q < s.size() && s[q] != '\'')
        v = (unsigned char)s[q++];
      else
        unread = true;
      if (q < s.size() && s[q] == '\'')
        ++q;
      else
        unread = true;
      if (v > 0x7f)
        guess();
      p = q;
      return Value{v, false};
    }
    // Whether the expression was read to its end, with nothing unread.
    bool readToEnd()
    {
      skipSpace();
      return !unread && p >= s.size();
    }

    // An #if line with its macros written out as C's preprocessor writes them before it evaluates the line (C11
    // 6.10.1p4, 6.10.3), for a line the evaluator does not read macro by macro, a macro whose body is no expression
    // of its own (libpng's png.c: `#if 0 PNG_KNOWN_CHUNKS < 0`, an X macro's list of `PNG_CHUNK(IHDR, 0)` uses where
    // PNG_CHUNK is `!= (index) || ((index)+1)`; preprocessText reads it again so). A use of a macro of `table` is its
    // body, a function-like one's with its parameters replaced by their arguments, each written out first unless `#`
    // or `##` takes it as written, `##` joining the words it stands between; the result is read again with what
    // follows, where neither the macro nor those it was written out of are written out again (C's 6.10.3.4: the names
    // each word was made by), a name so left being 0. Left as written: `defined`'s operand, clang's feature tests and
    // __has_include with their arguments, a name whose entry is empty (a -D define without a value, which the
    // evaluator takes as true) and clang's __LINE__ and the like. The macros written out go into `looked`. False
    // where a use's arguments do not close or the line grows past 100,000 words. `code`: text of code, not of an #if
    // line, where a macro of nothing is nothing and a name left unwritten is that name (braceMacroText); false also where a
    // use has more or fewer arguments than its macro parameters, or a macro has C++20's __VA_OPT__. `leave`: the macros,
    // by name and entry, whose uses stay as they are written.
    static bool writeOutMacros(const std::string& text, const MacroTable& table, std::string& out, std::set<std::string>* looked,
                               bool code = false, const std::function<bool(const std::string&, const std::string&)>* leave = nullptr)
    {
      struct Word
      {
        std::string text; // " " for any whitespace
        bool name = false;
        std::set<std::string> madeBy;
      };
      auto split = [](const std::string& t)
      {
        std::vector<Word> words;
        for (size_t i = 0; i < t.size();)
        {
          char ch = t[i];
          size_t j = i + 1;
          if (isspace((unsigned char)ch))
          {
            while (j < t.size() && isspace((unsigned char)t[j]))
              ++j;
            words.push_back({" "});
            i = j;
            continue;
          }
          if (isIdentChar(ch) && !isdigit((unsigned char)ch))
          {
            while (j < t.size() && isIdentChar(t[j]))
              ++j;
            words.push_back({t.substr(i, j - i), true});
          }
          else if (isdigit((unsigned char)ch) || (ch == '.' && j < t.size() && isdigit((unsigned char)t[j])))
          {
            // (a pp-number: 0x1fU, 1e+5)
            auto exponentSign = [&](size_t k) { return (t[k] == '+' || t[k] == '-') && strchr("eEpP", t[k - 1]); };
            while (j < t.size() && (isIdentChar(t[j]) || t[j] == '.' || exponentSign(j) || (t[j] == '\'' && isDigitSeparator(t, j))))
              ++j;
            words.push_back({t.substr(i, j - i)});
          }
          else if (ch == '\'' || ch == '"')
          {
            while (j < t.size() && t[j] != ch)
              j += t[j] == '\\' ? 2 : 1;
            j = std::min(j + 1, t.size());
            words.push_back({t.substr(i, j - i)});
          }
          else
          {
            static const char* const pairs[] = {"##", "&&", "||", "<<", ">>", "<=", ">=", "==", "!="};
            for (const char* pair : pairs)
              if (t.compare(i, 2, pair) == 0)
                j = i + 2;
            words.push_back({t.substr(i, j - i)});
          }
          i = j;
        }
        return words;
      };
      auto nonSpace = [](const std::vector<Word>& words, size_t k)
      {
        while (k < words.size() && words[k].text == " ")
          ++k;
        return k;
      };
      // (`##` in a replacement: the words before and after it joined, one word where their text is one; an empty
      // argument beside it is a placemarker, an empty word, which joined with a word is that word (C11 6.10.3.3p2-3:
      // json.hpp's `json_abi ## a ## b` of two empty tags is `json_abi`), and goes once all are joined)
      auto paste = [&](std::vector<Word>& words)
      {
        for (size_t k = 0; k < words.size(); ++k)
        {
          if (words[k].text != "##")
            continue;
          size_t a = k;
          while (a > 0 && words[a - 1].text == " ")
            --a;
          size_t b = nonSpace(words, k + 1);
          if (a == 0 || b >= words.size())
            continue;
          std::vector<Word> joined;
          if (words[a - 1].text.empty() || words[b].text.empty())
            joined = {words[a - 1].text.empty() ? words[b] : words[a - 1]};
          else
          {
            joined = split(words[a - 1].text + words[b].text);
            for (Word& w : joined)
              w.madeBy = words[a - 1].madeBy;
          }
          words.erase(words.begin() + (a - 1), words.begin() + (b + 1));
          words.insert(words.begin() + (a - 1), joined.begin(), joined.end());
          k = a - 1;
        }
        std::erase_if(words, [](const Word& w) { return w.text.empty(); });
      };
      static const std::set<std::string> kept = {"__has_attribute", "__has_builtin", "__has_warning", "__has_feature",
                                                  "__has_extension", "__has_cpp_attribute", "__has_c_attribute",
                                                  "__has_declspec_attribute", "__has_include", "__has_include_next"};
      size_t grown = 0;
      std::function<bool(std::vector<Word>&)> expand = [&](std::vector<Word>& words)
      {
        for (size_t i = 0; i < words.size();)
        {
          const Word& w = words[i];
          if (!w.name)
          {
            ++i;
            continue;
          }
          if (w.text == "defined")
          {
            size_t k = nonSpace(words, i + 1);
            if (k < words.size() && words[k].text == "(")
              k = nonSpace(words, nonSpace(words, k + 1) + 1);
            i = k + 1;
            continue;
          }
          if (kept.count(w.text))
          {
            size_t k = nonSpace(words, i + 1);
            if (k < words.size() && words[k].text == "(")
            {
              for (int nesting = 0; k < words.size(); ++k)
                if (words[k].text == "(")
                  ++nesting;
                else if (words[k].text == ")" && --nesting == 0)
                  break;
            }
            i = k < words.size() && words[k].text == ")" ? k + 1 : i + 1;
            continue;
          }
          auto found = table.find(w.text);
          if (found == table.end() || (found->second.empty() && !code) || w.madeBy.count(w.text) || clangValueMacros.count(w.text) ||
              (leave && (*leave)(w.text, found->second)))
          {
            ++i;
            continue;
          }
          const std::string& entry = found->second;
          if (code && entry.find("__VA_OPT__") != std::string::npos)
            return false;
          std::set<std::string> madeBy = w.madeBy;
          std::vector<Word> replacement;
          size_t last = i;
          if (!isFunctionMacroEntry(entry))
            replacement = split(entry);
          else
          {
            size_t open = nonSpace(words, i + 1);
            if (open >= words.size() || words[open].text != "(")
            {
              ++i; // (no use: a name)
              continue;
            }
            std::vector<std::vector<Word>> arguments(1);
            size_t close = open + 1;
            for (int nesting = 0; close < words.size(); ++close)
            {
              const std::string& t = words[close].text;
              if (t == ")" && nesting-- == 0)
                break;
              if (t == "(")
                ++nesting;
              if (t == "," && nesting == 0)
                arguments.emplace_back();
              else
                arguments.back().push_back(words[close]);
            }
            if (close >= words.size())
              return false;
            last = close;
            // (C's painted names: what both the name and the `)` were made by, and the macro)
            std::set<std::string> both;
            for (const std::string& m : madeBy)
              if (words[close].madeBy.count(m))
                both.insert(m);
            madeBy = both;
            size_t mark = entry.find(functionMacroMark, 1);
            std::string list = entry.substr(1, mark - 1);
            // (the parameters between their commas; `...` last is __VA_ARGS__, GNU's `args...` args)
            std::vector<std::string> parameters;
            bool variadic = false;
            if (list.find_first_not_of(" \t\n") != std::string::npos)
              for (size_t at = 0;;)
              {
                size_t comma = list.find(',', at);
                std::string parameter = list.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
                size_t a = parameter.find_first_not_of(" \t\n"), b = parameter.find_last_not_of(" \t\n");
                parameter = a == std::string::npos ? std::string() : parameter.substr(a, b - a + 1);
                if (parameter.size() >= 3 && parameter.compare(parameter.size() - 3, 3, "...") == 0)
                {
                  variadic = true;
                  parameter = parameter.size() == 3 ? "__VA_ARGS__" : parameter.substr(0, parameter.size() - 3);
                }
                parameters.push_back(parameter);
                if (comma == std::string::npos)
                  break;
                at = comma + 1;
              }
            auto trim = [&](std::vector<Word> words)
            {
              while (!words.empty() && words.back().text == " ")
                words.pop_back();
              size_t a = nonSpace(words, 0);
              words.erase(words.begin(), words.begin() + std::min(a, words.size()));
              return words;
            };
            const bool noArgument = arguments.size() == 1 && nonSpace(arguments[0], 0) == arguments[0].size();
            if (code && !(noArgument && parameters.empty()) &&
                (variadic ? arguments.size() + 1 < parameters.size() : arguments.size() != parameters.size()))
              return false;
            std::vector<Word> body = split(entry.substr(mark + 1));
            for (size_t b = 0; b < body.size(); ++b)
            {
              size_t k = body[b].name ? size_t(std::find(parameters.begin(), parameters.end(), body[b].text) - parameters.begin())
                                      : parameters.size();
              if (k == parameters.size())
              {
                replacement.push_back(body[b]);
                continue;
              }
              std::vector<Word> argument;
              if (variadic && k == parameters.size() - 1)
                for (size_t a = k; a < arguments.size(); ++a)
                {
                  if (a > k)
                    argument.push_back({","});
                  argument.insert(argument.end(), arguments[a].begin(), arguments[a].end());
                }
              else if (k < arguments.size())
                argument = arguments[k];
              argument = trim(argument);
              size_t before = replacement.size();
              while (before > 0 && replacement[before - 1].text == " ")
                --before;
              bool pasted = (before > 0 && replacement[before - 1].text == "##") ||
                            (nonSpace(body, b + 1) < body.size() && body[nonSpace(body, b + 1)].text == "##");
              if (before > 0 && replacement[before - 1].text == "#")
              {
                // (a literal's quotes and backslashes escaped, [cpp.stringize] 2)
                std::string written;
                for (const Word& a : argument)
                  if (a.text.find('"') == std::string::npos && a.text.find('\'') == std::string::npos)
                    written += a.text;
                  else
                    for (char ch : a.text)
                    {
                      if (ch == '"' || ch == '\\')
                        written += '\\';
                      written += ch;
                    }
                replacement.resize(before - 1);
                replacement.push_back({"\"" + written + "\""});
                continue;
              }
              // (GNU's `, ##__VA_ARGS__` of no arguments: nothing, the comma gone with them)
              if (code && variadic && k == parameters.size() - 1 && argument.empty() && before > 0 && replacement[before - 1].text == "##")
              {
                size_t comma = before - 1;
                while (comma > 0 && replacement[comma - 1].text == " ")
                  --comma;
                if (comma > 0 && replacement[comma - 1].text == ",")
                {
                  replacement.resize(comma - 1);
                  continue;
                }
              }
              if (!pasted && !expand(argument))
                return false;
              if (!pasted)
                replacement.push_back({" "});
              if (pasted && argument.empty())
                replacement.push_back({""});
              replacement.insert(replacement.end(), argument.begin(), argument.end());
              if (!pasted)
                replacement.push_back({" "});
            }
          }
          paste(replacement);
          // (spaces around it: its first and last words are no part of the words beside it)
          replacement.insert(replacement.begin(), Word{" "});
          replacement.push_back({" "});
          madeBy.insert(w.text);
          for (Word& r : replacement)
            r.madeBy.insert(madeBy.begin(), madeBy.end());
          if (looked)
            looked->insert(w.text);
          grown += replacement.size();
          if (grown > 100000)
            return false;
          words.erase(words.begin() + i, words.begin() + (last + 1));
          words.insert(words.begin() + i, replacement.begin(), replacement.end());
        }
        return true;
      };
      std::vector<Word> words = split(text);
      if (!expand(words))
        return false;
      // (a name left unwritten because it is the macro it was made by is 0, as any name C leaves after the expansion; in
      // code, a space where the words around it need none, after another or a `(` and before a `)`, is left out:
      // json.hpp's `JSON_CATCH (std::out_of_range&)`, `catch(std::out_of_range&)`)
      out.clear();
      for (size_t k = 0; k < words.size(); ++k)
        if (!code || words[k].text != " " ||
            (!out.empty() && out.back() != ' ' && out.back() != '(' && !(nonSpace(words, k) < words.size() && words[nonSpace(words, k)].text == ")")))
          out += words[k].name && words[k].madeBy.count(words[k].text) && !code ? "0" : words[k].text;
      return true;
    }

    std::string s;
    const MacroTable& table;
    std::set<std::string>* undefined = nullptr;
    const std::set<std::string>* known = nullptr;
    int depth = 0;
    size_t p = 0;
    bool unread = false;
    bool skipping = false;         // in an operand that && || or ?: does not evaluate (guess)
    const IfEval* outer = nullptr; // the expression whose macro this one is the body of (nested)
    std::string macro;             // that object-like macro's name
    bool c = false;                        // a C library's file (--c-sources), read as clang reads it (preprocessText)
    const SystemHeaders* system = nullptr; // and the library's system headers, which answer __has_include
    std::set<std::string>* looked = nullptr; // the names whose definition the value read (not in an operand not evaluated)
  };

