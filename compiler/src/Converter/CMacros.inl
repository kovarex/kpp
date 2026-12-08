// CMacros.inl: the C libraries' macros collected.
// Part of convert.cpp, included where it stood (a file of its own since 2026-11-05, moved without a change).

namespace
{
  // A text with its comments blanked, its newlines and literals kept: a `#define` in a comment defines nothing
  // (SDL_begin_code.h's `/** FIXME` block holds MSVC's SDL_MALLOC under GCC's, whose taken definition, an
  // attribute, was then one of two and not read as nothing). A line comment goes on past a backslash at its end,
  // as C splices the lines before it reads comments. A block comment that a directive's line opens, its first or a
  // continued one, loses its line ends too, so that the directive goes on after it, as C reads it (logicalLineEnd:
  // `#define SUM 1 /* ...`, the comment closed on the next line before its `+ 2`; logicalLineStart).
  std::string commentsBlanked(const std::string& t)
  {
    std::string out;
    out.reserve(t.size());
    bool directive = false; // (whether the line is a directive's, as preprocessText reads its lines)
    auto lineStarts = [&](size_t at)
    {
      size_t first = t.find_first_not_of(" \t", at);
      directive = first != std::string::npos && t[first] == '#';
    };
    lineStarts(byteOrderMarkLength(t));
    for (size_t i = 0; i < t.size();)
    {
      if (t.compare(i, 2, "/*") == 0)
      {
        size_t end = t.find("*/", i + 2);
        end = end == std::string::npos ? t.size() : end + 2;
        for (size_t k = i; k < end; ++k)
          if (t[k] != '\n' && t[k] != '\r')
            out += ' ';
          else if (!directive)
            out += t[k];
        i = end;
      }
      else if (t.compare(i, 2, "//") == 0)
      {
        size_t end = i;
        for (;;)
        {
          end = t.find('\n', end);
          if (end == std::string::npos)
          {
            end = t.size();
            break;
          }
          size_t last = end;
          while (last > i && (t[last - 1] == '\r' || t[last - 1] == ' ' || t[last - 1] == '\t'))
            --last;
          if (last == i || t[last - 1] != '\\')
            break;
          ++end;
        }
        for (size_t k = i; k < end; ++k)
          out += t[k] == '\n' || t[k] == '\r' ? t[k] : ' ';
        i = end;
      }
      else if (t[i] == '"' || (t[i] == '\'' && !isDigitSeparator(t, i)))
      {
        size_t from = i;
        char quote = t[i++];
        while (i < t.size() && t[i] != quote && t[i] != '\n')
          i += t[i] == '\\' && i + 1 < t.size() ? 2 : 1;
        if (i < t.size() && t[i] == quote)
          ++i;
        out.append(t, from, std::min(i, t.size()) - from);
      }
      else
      {
        out += t[i];
        if (t[i++] == '\n' && !continuedAt(t, i - 1))
          lineStarts(i);
      }
    }
    return out;
  }

  // CMacros::declaration and attributeOnly, from the macros' expansions as the preprocessor writes them out: a use's
  // words, its macros (those of one definition) replaced by their bodies, a function-like one's parameters by its
  // arguments, written out first, and the result read again without the macros it was written out of. A body with `#`
  // or `##` is none of them.
  void cDeclarationMacros(const std::map<std::string, std::set<std::string>>& bodies, CMacros& out)
  {
    auto words = [](const std::string& text)
    {
      std::vector<std::string> w;
      for (size_t k = 0; k < text.size();)
        if (isspace((unsigned char)text[k]))
          ++k;
        else if (isIdentChar(text[k]))
        {
          size_t e = k;
          while (e < text.size() && isIdentChar(text[e]))
            ++e;
          w.push_back(text.substr(k, e - k));
          k = e;
        }
        else if (text[k] == '"' || text[k] == '\'')
        {
          size_t e = k + 1;
          while (e < text.size() && text[e] != text[k])
            e += text[e] == '\\' ? 2 : 1;
          e = std::min(e + 1, text.size());
          w.push_back(text.substr(k, e - k));
          k = e;
        }
        else
          w.push_back(std::string(1, text[k++]));
      return w;
    };
    size_t budget = 0; // (words written, all expansions together: a bound on a macro that writes itself out at length)
    std::function<std::optional<std::vector<std::string>>(const std::vector<std::string>&, const std::set<std::string>&)> expand =
      [&](const std::vector<std::string>& in, const std::set<std::string>& painted) -> std::optional<std::vector<std::string>>
    {
      std::vector<std::string> result;
      for (size_t k = 0; k < in.size(); ++k)
      {
        auto macro = bodies.find(in[k]);
        if (macro == bodies.end() || macro->second.size() != 1 || painted.count(in[k]))
        {
          result.push_back(in[k]);
          continue;
        }
        const std::string& d = *macro->second.begin();
        std::set<std::string> inner = painted;
        inner.insert(in[k]);
        if (d[0] == ' ')
        {
          std::vector<std::string> body = words(d.substr(1));
          if (std::count(body.begin(), body.end(), "#"))
            return std::nullopt;
          std::optional<std::vector<std::string>> e = expand(body, inner);
          if (!e)
            return std::nullopt;
          result.insert(result.end(), e->begin(), e->end());
          continue;
        }
        if (k + 1 >= in.size() || in[k + 1] != "(")
        {
          result.push_back(in[k]);
          continue;
        }
        std::vector<std::vector<std::string>> args(1);
        size_t j = k + 2;
        for (int depth = 0; j < in.size(); ++j)
        {
          if (in[j] == ")" && depth == 0)
            break;
          depth += in[j] == "(" ? 1 : in[j] == ")" ? -1 : 0;
          if (in[j] == "," && depth == 0)
            args.emplace_back();
          else
            args.back().push_back(in[j]);
        }
        size_t close = d.find(") ");
        std::vector<std::string> params;
        for (const std::string& w : words(d.substr(1, close - 1)))
          if (w != ",")
            params.push_back(w);
        std::vector<std::string> body = words(d.substr(close + 2));
        if (j >= in.size() || std::count(body.begin(), body.end(), "#") ||
            (args.size() != params.size() && !(params.empty() && args.size() == 1 && args[0].empty())))
          return std::nullopt;
        std::vector<std::string> substituted;
        for (const std::string& w : body)
          if (auto p = std::find(params.begin(), params.end(), w); p != params.end())
          {
            std::optional<std::vector<std::string>> arg = expand(args[size_t(p - params.begin())], painted);
            if (!arg)
              return std::nullopt;
            substituted.insert(substituted.end(), arg->begin(), arg->end());
          }
          else
            substituted.push_back(w);
        budget += substituted.size();
        if (budget > 1000000)
          return std::nullopt;
        std::optional<std::vector<std::string>> e = expand(substituted, inner);
        if (!e)
          return std::nullopt;
        result.insert(result.end(), e->begin(), e->end());
        k = j;
      }
      return result;
    };
    // (the words from k that GCC's or MSVC's attribute takes, `__attribute__((...))` or `__declspec(...)`, or 0; 0 too for
    // one that lays something out, packed, aligned, ..., which the conversion keeps, attributesOnly)
    auto attribute = [](const std::vector<std::string>& w, size_t k) -> size_t
    {
      if ((w[k] != "__attribute__" && w[k] != "__declspec") || k + 1 >= w.size() || w[k + 1] != "(")
        return 0;
      for (size_t j = k + 1, depth = 0; j < w.size(); ++j)
        if (w[j] == "(")
          ++depth;
        else if (w[j] == ")" && --depth == 0)
        {
          std::string text;
          for (size_t a = k; a <= j; ++a)
            text += w[a] + " ";
          return attributesOnly(text) ? j + 1 - k : 0;
        }
      return 0;
    };
    // (an object-like macro each of whose definitions is attributes that lay nothing out, or nothing: libpng's
    // PNG_DEPRECATED, `__attribute__((__deprecated__))` in pngconf.h and nothing in pngpriv.h, which the library's
    // files include first)
    for (const auto& [name, defined] : bodies)
    {
      bool attributes = true;
      for (const std::string& d : defined)
      {
        std::optional<std::vector<std::string>> e = d[0] == ' ' ? expand(words(d.substr(1)), {name}) : std::nullopt;
        attributes = attributes && e.has_value();
        for (size_t k = 0; attributes && k < e->size();)
        {
          size_t n = attribute(*e, k);
          attributes = n > 0;
          k += n;
        }
      }
      if (attributes)
        out.attributeOnly.insert(name);
    }
    static const std::set<std::string> storageWords = {"extern", "static", "inline"};
    for (const auto& [name, defined] : bodies)
    {
      if (defined.size() != 1 || (*defined.begin())[0] != '(')
        continue;
      const std::string& d = *defined.begin();
      size_t params = 0;
      for (const std::string& w : words(d.substr(1, d.find(") ") - 1)))
        params += w != "," && w != "...";
      if (params < 2 || d.find("...") < d.find(") "))
        continue;
      std::vector<std::string> use = {name, "("};
      for (size_t p = 0; p < params; ++p)
      {
        if (p)
          use.push_back(",");
        use.push_back("__kppArgument" + std::to_string(p));
      }
      use.push_back(")");
      std::optional<std::vector<std::string>> e = expand(use, {});
      if (!e)
        continue;
      auto argument = [&](size_t k) -> std::optional<size_t>
      {
        if ((*e)[k].rfind("__kppArgument", 0) != 0)
          return std::nullopt;
        return size_t(std::stoul((*e)[k].substr(13)));
      };
      CMacros::Declaration declaration;
      std::vector<std::pair<size_t, bool>> order;
      bool declares = true;
      for (size_t k = 0; declares && k < e->size();)
        if (order.empty() && storageWords.count((*e)[k]))
          declaration.storage += (*e)[k++] + " ";
        else if (size_t n = attribute(*e, k))
          k += n;
        else if (std::optional<size_t> a = argument(k))
        {
          order.push_back({*a, false});
          ++k;
        }
        else if ((*e)[k] == "(" && k + 2 < e->size() && argument(k + 1) && (*e)[k + 2] == ")")
        {
          order.push_back({*argument(k + 1), true});
          k += 3;
        }
        else
          declares = false;
      // (the arguments in their order after those that come first out of it, which are attributes at a use)
      size_t first = order.size();
      while (first > 0 && (first == order.size() || order[first - 1].first < order[first].first))
        --first;
      std::set<size_t> seen;
      for (const auto& [a, parenthesized] : order)
        declares = declares && seen.insert(a).second;
      for (size_t k = 0; declares && k < first; ++k)
        declares = !order[k].second;
      if (!declares || order.size() - first < 2)
        continue;
      for (size_t k = 0; k < first; ++k)
        declaration.attributes.push_back(order[k].first);
      declaration.kept.assign(order.begin() + long(first), order.end());
      out.declaration[name] = std::move(declaration);
    }
  }

  // emptyDefines: the library's defines that are empty (defines.txt's `TRIO_PUBLIC=`), which hold
  // over its own definitions of them, so that another name for one is empty too (triostr.h's
  // `#define TRIO_PUBLIC_STRING TRIO_PUBLIC`).
  CMacros collectCMacros(const std::vector<const std::string*>& configuredTexts, const std::set<std::string>& emptyDefines)
  {
    std::map<std::string, std::set<std::string>> bodies; // name -> "(param) body" or " body", every definition
    for (const std::string* text : configuredTexts)
    {
      const std::string t = commentsBlanked(*text);
      for (size_t at = 0; at < t.size();)
      {
        size_t end = t.find('\n', at);
        if (end == std::string::npos)
          end = t.size();
        std::string line = t.substr(at, end - at);
        // continuation lines
        while (!line.empty() && (line.back() == '\\' || (line.size() > 1 && line.back() == '\r' && line[line.size() - 2] == '\\')) && end < t.size())
        {
          line.erase(line.find_last_of('\\'));
          size_t next = t.find('\n', end + 1);
          if (next == std::string::npos)
            next = t.size();
          line += " " + t.substr(end + 1, next - end - 1);
          end = next;
        }
        at = end + 1;
        size_t p = line.find_first_not_of(" \t");
        if (p == std::string::npos || line[p] != '#')
          continue;
        p = line.find_first_not_of(" \t", p + 1);
        if (p == std::string::npos || line.compare(p, 6, "define") != 0)
          continue;
        p = line.find_first_not_of(" \t", p + 6);
        if (p == std::string::npos)
          continue;
        size_t n = p;
        while (n < line.size() && isIdentChar(line[n]))
          ++n;
        if (n == p)
          continue;
        std::string name = line.substr(p, n - p), params;
        if (n < line.size() && line[n] == '(')
        {
          size_t close = line.find(')', n);
          if (close == std::string::npos)
            continue;
          params = line.substr(n + 1, close - n - 1);
          n = close + 1;
        }
        // (its comments are blanked already: a `//` or `/*` left is a literal's, SDL's shader sources'
        // `"uniform vec4 texel_size; // texel size\n" \`)
        std::string body = line.substr(n);
        size_t a = body.find_first_not_of(" \t\r"), b = body.find_last_not_of(" \t\r");
        body = a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
        size_t pa = params.find_first_not_of(" \t"), pb = params.find_last_not_of(" \t");
        params = pa == std::string::npos ? std::string() : params.substr(pa, pb - pa + 1);
        bodies[name].insert(n > p && line[p + name.size()] == '(' ? "(" + params + ") " + body : " " + body);
      }
    }
    for (const std::string& name : emptyDefines)
      bodies[name] = {" "};
    static const std::set<std::string> keywords = {"static", "const", "extern", "inline", "volatile", "register"};
    CMacros out;
    for (const auto& [name, defined] : bodies)
    {
      if (defined.size() != 1)
        continue;
      const std::string& d = *defined.begin();
      if (d[0] == ' ')
      {
        std::string body = d.substr(1);
        if (body.empty())
          out.empty.insert(name);
        else if (keywords.count(body))
          out.keyword[name] = body;
      }
      else
      {
        size_t close = d.find(") ");
        std::string param = d.substr(1, close - 1), body = d.substr(close + 2);
        bool identifier = !param.empty();
        for (char c : param)
          identifier = identifier && isIdentChar(c);
        size_t stars = body.find_first_not_of("* \t");
        if (identifier && body == param)
          out.identity.insert(name);
        else if (identifier && stars != std::string::npos && stars > 0 && body.compare(stars, std::string::npos, param) == 0 &&
                 body.find('*') < stars)
        {
          std::string prefix;
          for (size_t k = 0; k < stars; ++k)
            if (body[k] == '*')
              prefix += '*';
          out.pointerTo[name] = prefix;
        }
        else if (body.empty())
          out.emptyCall.insert(name);
        else
        {
          // (list, a1, ..., an) -> (a1,...,an)
          std::vector<std::string> params;
          std::string compact;
          for (size_t a = 0; a <= param.size();)
          {
            size_t comma = param.find(',', a);
            if (comma == std::string::npos)
              comma = param.size();
            std::string one = param.substr(a, comma - a);
            size_t x = one.find_first_not_of(" \t"), y = one.find_last_not_of(" \t");
            params.push_back(x == std::string::npos ? std::string() : one.substr(x, y - x + 1));
            a = comma + 1;
          }
          for (char ch : body)
            if (ch != ' ' && ch != '\t')
              compact += ch;
          std::string expected = "(";
          for (size_t k = 1; k < params.size(); ++k)
            expected += (k > 1 ? "," : "") + params[k];
          expected += ")";
          if (params.size() >= 2 && compact == expected)
            out.dropFirst.insert(name);
        }
      }
    }
    // body: statements (CMacros::statement), which start with a brace or a statement's keyword, or have a `;` outside
    // parentheses (declarations and expression statements), and end with a `;` or a brace; their braces need not
    // balance, as a macro's that opens loops another closes
    {
      auto isStatements = [](const std::string& body)
      {
        size_t first = body.find_first_not_of(" \t"), last = body.find_last_not_of(" \t");
        if (first == std::string::npos || (body[last] != ';' && body[last] != '}'))
          return false;
        if (body[first] == '{' || body[first] == '}')
          return true;
        size_t wordEnd = first;
        while (wordEnd < body.size() && isIdentChar(body[wordEnd]))
          ++wordEnd;
        static const std::set<std::string> statementWords = {"if", "for", "while", "switch", "do",
                                                             "return", "break", "continue", "goto"};
        if (statementWords.count(body.substr(first, wordEnd - first)))
          return true;
        int depth = 0;
        for (size_t k = first; k < last; ++k)
          if (body[k] == '"' || (body[k] == '\'' && !isDigitSeparator(body, k)))
            for (char quote = body[k++]; k < body.size() && body[k] != quote; ++k)
              k += body[k] == '\\';
          else if (body[k] == '(' || body[k] == '[')
            ++depth;
          else if (body[k] == ')' || body[k] == ']')
            --depth;
          else if (body[k] == ';' && depth == 0)
            return true;
        return false;
      };
      // A use of a function-like macro whose body is statements is a statement in another macro's body, a block to
      // isStatements: yuv_rgb_sse_func.h's PACK_PIXEL, declarations and then two uses of PACK_RGB565_32, whose body is a
      // block (its RGB24 variant ends in PACK_RGB24_32, five uses of PACK_RGB24_32_STEP1 and _STEP2, whose bodies are
      // assignments), used as SAVE_LINE1 after it is. Each definition of such a name is statements or nothing; they are
      // found until no more are, as a macro's body may use one that is found after it.
      std::set<std::string> functionStatements;
      auto literalEnd = [](const std::string& body, size_t k) // (k at a quote)
      {
        for (char quote = body[k++]; k < body.size() && body[k] != quote; ++k)
          k += body[k] == '\\';
        return std::min(k + 1, body.size());
      };
      auto withBlocks = [&](const std::string& body)
      {
        std::string blocks;
        for (size_t k = 0; k < body.size();)
        {
          if (body[k] == '"' || (body[k] == '\'' && !isDigitSeparator(body, k)))
          {
            size_t end = literalEnd(body, k);
            blocks.append(body, k, end - k);
            k = end;
            continue;
          }
          if (!isIdentChar(body[k]))
          {
            blocks += body[k++];
            continue;
          }
          size_t end = k;
          while (end < body.size() && isIdentChar(body[end]))
            ++end;
          size_t open = body.find_first_not_of(" \t", end), close = std::string::npos;
          bool use = functionStatements.count(body.substr(k, end - k)) && open != std::string::npos && body[open] == '(';
          for (size_t at = open, depth = 0; use && at < body.size() && close == std::string::npos; ++at)
            if (body[at] == '"' || (body[at] == '\'' && !isDigitSeparator(body, at)))
              at = literalEnd(body, at) - 1;
            else if (body[at] == '(')
              ++depth;
            else if (body[at] == ')' && --depth == 0)
              close = at;
          if (close == std::string::npos)
          {
            blocks.append(body, k, end - k);
            k = end;
            continue;
          }
          blocks += "{}";
          k = close + 1;
        }
        return blocks;
      };
      for (bool more = true; more;)
      {
        more = false;
        for (const auto& [name, defined] : bodies)
        {
          bool statements = false, others = false;
          for (const std::string& d : defined)
          {
            std::string body = d[0] == '(' ? d.substr(d.find(") ") + 2) : std::string();
            if (d[0] != '(')
              others = true;
            else if (isStatements(withBlocks(body)))
              statements = true;
            else if (body.find_first_not_of(" \t") != std::string::npos)
              others = true;
          }
          if (statements && !others && functionStatements.insert(name).second)
            more = true;
        }
      }
      // Function-like ones whose body ends a statement or declaration, the uses of others of them in it each a `;`
      // (CMacros::functionStatement): it ends in a `;` outside brackets, or in a block's `}` (after a `)`, `else`, `do` or
      // another statement, not a struct's or an initializer's, as BSD's `LIST_HEAD(name, type) head;` writes one). Each
      // definition of the name is such a body or nothing.
      auto endsStatement = [&](const std::string& body)
      {
        std::string ended;
        for (size_t k = 0; k < body.size();)
        {
          if (body[k] == '"' || (body[k] == '\'' && !isDigitSeparator(body, k)))
          {
            size_t end = literalEnd(body, k);
            ended.append(body, k, end - k);
            k = end;
            continue;
          }
          if (!isIdentChar(body[k]))
          {
            ended += body[k++];
            continue;
          }
          size_t end = k;
          while (end < body.size() && isIdentChar(body[end]))
            ++end;
          size_t open = body.find_first_not_of(" \t", end), close = std::string::npos;
          bool use = out.functionStatement.count(body.substr(k, end - k)) && open != std::string::npos && body[open] == '(';
          for (size_t at = open, depth = 0; use && at < body.size() && close == std::string::npos; ++at)
            if (body[at] == '"' || (body[at] == '\'' && !isDigitSeparator(body, at)))
              at = literalEnd(body, at) - 1;
            else if (body[at] == '(')
              ++depth;
            else if (body[at] == ')' && --depth == 0)
              close = at;
          if (close == std::string::npos)
          {
            ended.append(body, k, end - k);
            k = end;
            continue;
          }
          ended += ";";
          k = close + 1;
        }
        std::vector<size_t> open; // the brackets open, by offset
        size_t block = std::string::npos; // the `{` of the last block closed
        for (size_t k = 0; k < ended.size(); ++k)
          if (ended[k] == '"' || (ended[k] == '\'' && !isDigitSeparator(ended, k)))
            k = literalEnd(ended, k) - 1;
          else if (ended[k] == '(' || ended[k] == '[' || ended[k] == '{')
            open.push_back(k);
          else if (ended[k] == ')' || ended[k] == ']' || ended[k] == '}')
          {
            if (open.empty() || ended[open.back()] != (ended[k] == ')' ? '(' : ended[k] == ']' ? '[' : '{'))
              return false;
            block = open.back();
            open.pop_back();
          }
        size_t last = ended.find_last_not_of(" \t");
        if (!open.empty() || last == std::string::npos || (ended[last] != ';' && ended[last] != '}'))
          return false;
        if (ended[last] == ';')
          return true;
        size_t before = block == 0 ? std::string::npos : ended.find_last_not_of(" \t", block - 1);
        if (before == std::string::npos || ended[before] == ')' || ended[before] == ';' || ended[before] == '}')
          return true;
        size_t word = before + 1;
        while (word > 0 && isIdentChar(ended[word - 1]))
          --word;
        std::string keyword = ended.substr(word, before + 1 - word);
        return keyword == "else" || keyword == "do";
      };
      for (bool more = true; more;)
      {
        more = false;
        for (const auto& [name, defined] : bodies)
        {
          bool statements = false, others = false;
          for (const std::string& d : defined)
          {
            std::string body = d[0] == '(' ? d.substr(d.find(") ") + 2) : std::string();
            if (d[0] != '(')
              others = true;
            else if (endsStatement(body))
              statements = true;
            else if (body.find_first_not_of(" \t") != std::string::npos)
              others = true;
          }
          if (statements && !others && out.functionStatement.insert(name).second)
            more = true;
        }
      }
      // (A function-like definition of the name is not one of its object-like uses, which cStatementMacroEnds reads: a use
      // of it is followed by a `(`, which takes no `;` before it. yuv_rgb_std_func.h's PACK_PIXEL(rgb_ptr) is beside
      // yuv_rgb_sse_func.h's PACK_PIXEL.)
      for (const auto& [name, defined] : bodies)
      {
        bool statements = false, others = false;
        for (const std::string& d : defined)
          if (d[0] != ' ')
            continue;
          else if (isStatements(withBlocks(d.substr(1))))
            statements = true;
          else if (d.find_first_not_of(" \t") != std::string::npos)
            others = true;
        if (statements && !others)
          out.statement.insert(name);
      }
    }
    // body: one parameter, or an identity macro of one; or one parameter in parentheses, after a cast to a type or not
    // (CMacros::keepParenthesizedArgument)
    auto trimmed = [](const std::string& s)
    {
      size_t x = s.find_first_not_of(" \t"), y = s.find_last_not_of(" \t");
      return x == std::string::npos ? std::string() : s.substr(x, y - x + 1);
    };
    // s without the parentheses around all of it, or nothing
    auto unparenthesized = [&](const std::string& text) -> std::optional<std::string>
    {
      std::string s = trimmed(text);
      if (s.size() < 2 || s.front() != '(' || s.back() != ')')
        return std::nullopt;
      int depth = 0;
      for (size_t k = 0; k < s.size(); ++k)
        if (s[k] == '(')
          ++depth;
        else if (s[k] == ')' && --depth == 0 && k + 1 < s.size())
          return std::nullopt;
      return trimmed(s.substr(1, s.size() - 2));
    };
    auto isName = [](const std::string& s)
    {
      return !s.empty() && !isdigit((unsigned char)s[0]) && std::all_of(s.begin(), s.end(), isIdentChar);
    };
    for (const auto& [name, defined] : bodies)
    {
      if (defined.size() != 1 || (*defined.begin())[0] != '(' || out.identity.count(name))
        continue;
      const std::string& d = *defined.begin();
      size_t close = d.find(") ");
      std::string params = d.substr(1, close - 1), body = d.substr(close + 2);
      std::vector<std::string> parameters;
      for (size_t a = 0; a <= params.size();)
      {
        size_t comma = std::min(params.find(',', a), params.size());
        parameters.push_back(trimmed(params.substr(a, comma - a)));
        a = comma + 1;
      }
      if (std::optional<std::string> inner = unparenthesized(body))
      {
        // (the cast only to a void*, a qualified one too, to which no postfix operator of C applies: `(T*)(x)[0]` is no
        // `((T*)(x))[0]`)
        std::string cast, argument = *inner;
        size_t typeEnd = inner->find(')');
        if (!inner->empty() && inner->front() == '(' && typeEnd != std::string::npos)
        {
          std::string type, word;
          int voids = 0, stars = 0;
          bool qualifiers = true;
          for (char ch : inner->substr(1, typeEnd - 1) + " ")
            if (isIdentChar(ch))
              word += ch;
            else
            {
              voids += word == "void";
              qualifiers = qualifiers && (word.empty() || word == "void" || word == "const" || word == "volatile") &&
                           (ch == ' ' || ch == '\t' || ch == '*') && (stars == 0 || (word.empty() && ch != '*'));
              stars += ch == '*';
              type += word + (ch == '*' ? "*" : !word.empty() ? " " : "");
              word.clear();
            }
          std::optional<std::string> value = unparenthesized(inner->substr(typeEnd + 1));
          argument = qualifiers && voids == 1 && stars == 1 && value ? *value : std::string();
          cast = "(" + trimmed(type) + ")";
        }
        auto parameter = std::find(parameters.begin(), parameters.end(), argument);
        if (isName(argument) && parameter != parameters.end())
        {
          out.keepParenthesizedArgument[name] = {size_t(parameter - parameters.begin()), cast};
          continue;
        }
      }
      std::string compact;
      for (char ch : body)
        if (ch != ' ' && ch != '\t')
          compact += ch;
      size_t open = compact.find('(');
      if (open != std::string::npos && compact.back() == ')' && out.identity.count(compact.substr(0, open)))
        compact = compact.substr(open + 1, compact.size() - open - 2);
      size_t index = 0;
      for (size_t a = 0; a <= params.size(); ++index)
      {
        size_t comma = params.find(',', a);
        if (comma == std::string::npos)
          comma = params.size();
        std::string one = params.substr(a, comma - a);
        size_t x = one.find_first_not_of(" \t"), y = one.find_last_not_of(" \t");
        if (x != std::string::npos && one.substr(x, y - x + 1) == compact)
        {
          out.keepArgument[name] = index;
          break;
        }
        a = comma + 1;
      }
    }
    // storage words, through other macros and past attributes (one word: a keyword macro; none:
    // an empty one), the attributes that lay something out kept (layout: CMacros::layoutAttributes), and whether one
    // says noreturn (CMacros::noreturn)
    {
      // Whether an attribute's text (`__attribute__((__packed__))`, `__declspec(align(16))`) names one of these words,
      // with or without its underscores, outside its literals (`section("aligned")` does not).
      auto names = [](const std::string& attribute, const std::set<std::string>& these)
      {
        for (size_t k = 0; k < attribute.size();)
        {
          if (attribute[k] == '"')
          {
            for (++k; k < attribute.size() && attribute[k] != '"'; ++k)
              k += attribute[k] == '\\';
            ++k;
            continue;
          }
          if (!isIdentChar(attribute[k]))
          {
            ++k;
            continue;
          }
          size_t e = k;
          while (e < attribute.size() && isIdentChar(attribute[e]))
            ++e;
          std::string word = attribute.substr(k, e - k);
          k = e;
          if (word.size() > 4 && word.compare(0, 2, "__") == 0 && word.compare(word.size() - 2, 2, "__") == 0)
            word = word.substr(2, word.size() - 4);
          if (these.count(word))
            return true;
        }
        return false;
      };
      static const std::set<std::string> layoutWords = {"packed", "aligned", "mode", "vector_size", "align"}, noreturnWords = {"noreturn"};
      std::function<bool(const std::string&, std::vector<std::string>&, std::string&, bool&, int)> words =
        [&](const std::string& body, std::vector<std::string>& out, std::string& layout, bool& noreturn, int depth) -> bool
      {
        static const std::map<std::string, std::string> storageWords = {
          {"static", "static"}, {"extern", "extern"}, {"inline", "inline"}, {"__inline", "inline"}, {"__inline__", "inline"},
          {"__forceinline", "inline"}, {"const", "const"}, {"volatile", "volatile"}, {"register", "register"}};
        for (size_t k = 0; k < body.size();)
        {
          if (body[k] == ' ' || body[k] == '\t')
          {
            ++k;
            continue;
          }
          if (!isIdentChar(body[k]))
            return false;
          size_t e = k;
          while (e < body.size() && isIdentChar(body[e]))
            ++e;
          std::string word = body.substr(k, e - k);
          k = e;
          if (word == "__attribute__" || word == "__declspec")
          {
            // its parenthesized argument goes with it
            while (k < body.size() && body[k] == ' ')
              ++k;
            if (k >= body.size() || body[k] != '(')
              return false;
            size_t open = k;
            int depth2 = 0;
            for (; k < body.size(); ++k)
            {
              if (body[k] == '(')
                ++depth2;
              else if (body[k] == ')' && --depth2 == 0)
              {
                ++k;
                break;
              }
            }
            std::string attribute = word + body.substr(open, k - open);
            noreturn = noreturn || names(attribute, noreturnWords);
            if (names(attribute, layoutWords))
            {
              // kept, as one text without spaces (but in its literals), for the parse to read in the name's place
              std::string compact;
              for (size_t c = 0; c < attribute.size(); ++c)
              {
                if (attribute[c] == '"')
                {
                  size_t q = c + 1;
                  for (; q < attribute.size() && attribute[q] != '"'; ++q)
                    q += attribute[q] == '\\';
                  compact += attribute.substr(c, q + 1 - c);
                  c = q;
                }
                else if (attribute[c] != ' ' && attribute[c] != '\t')
                  compact += attribute[c];
              }
              layout += (layout.empty() ? "" : " ") + compact;
            }
            continue;
          }
          if (auto w = storageWords.find(word); w != storageWords.end())
          {
            if (std::find(out.begin(), out.end(), w->second) == out.end())
              out.push_back(w->second);
            continue;
          }
          // C11's function specifier, GCC's noreturn attribute in C11's spelling (OpenSSL's e_os2.h: `#define
          // ossl_noreturn _Noreturn` in C11, `__attribute__((noreturn))` before it, nothing elsewhere)
          if (word == "_Noreturn")
          {
            noreturn = true;
            continue;
          }
          auto other = bodies.find(word);
          if (depth > 8 || other == bodies.end() || other->second.size() != 1 || (*other->second.begin())[0] != ' ' ||
              !words(other->second.begin()->substr(1), out, layout, noreturn, depth + 1))
            return false;
        }
        return true;
      };
      for (const auto& [name, defined] : bodies)
      {
        // (a name defined several times, where each definition gives the same words and attributes: SDL's SDL_DECLSPEC,
        // `__attribute__ ((visibility("default")))` in SDL_begin_code.h and nothing in SDL_internal.h, is nothing; noreturn
        // where one says it, libpng's PNG_NORETURN, whose fallback of nothing an #ifndef skips in the C build)
        std::vector<std::string> found;
        std::string layout;
        bool agree = true, noreturn = false;
        for (auto d = defined.begin(); d != defined.end() && agree; ++d)
        {
          std::vector<std::string> these;
          std::string theirs;
          agree = (*d)[0] == ' ' && words(d->substr(1), these, theirs, noreturn, 0);
          if (agree && d == defined.begin())
          {
            found = these;
            layout = theirs;
          }
          else if (agree)
            agree = std::set<std::string>(these.begin(), these.end()) == std::set<std::string>(found.begin(), found.end()) &&
                    theirs == layout;
        }
        if (!agree)
          continue;
        if (found.empty() && !layout.empty())
          out.layoutAttributes[name] = layout;
        else if (found.empty() && noreturn)
          out.noreturn.insert(name);
        else if (found.empty())
          out.empty.insert(name);
        else if (found.size() == 1)
        {
          out.keyword[name] = found[0];
          // (with attributes that lay something out: the parse reads the name as the word, the conversion writes the
          // word and them, convertTokens)
          if (!layout.empty())
            out.storage[name] = found[0] + " " + layout;
        }
        else
        {
          // static first, as C writes it
          std::stable_sort(found.begin(), found.end(), [](const std::string& a, const std::string& b) { return a == "static" && b != "static"; });
          std::string joined;
          for (const std::string& w : found)
            joined += (joined.empty() ? "" : " ") + w;
          out.storage[name] = joined + (layout.empty() ? "" : " " + layout);
          // (a name shorter than its first word, vorbis's `#define STIN static __inline`, leaves the parse no
          // room to read that word in its place: the parse reads the name as the word, as a macro of one
          // keyword, and the conversion writes all the words, convertTokens)
          if (name.size() < found[0].size())
            out.keyword[name] = found[0];
        }
      }
    }
    // body: nothing but calls of function-like macros that are nothing and object-like macros that are nothing, also
    // through others: nothing too, as C expands it (SDL_mutex.h's `#define SDL_GUARDED_BY(x)
    // SDL_THREAD_ANNOTATION_ATTRIBUTE__(guarded_by(x))`, whose attribute macro is nothing without
    // SDL_THREAD_SAFETY_ANALYSIS, and SDL_syssensor.h's `#define _guarded SDL_GUARDED_BY(SDL_sensor_lock)` after a
    // member's declarator, which the parse took for a second name)
    {
      auto nothingBut = [&](const std::string& body)
      {
        size_t k = 0, items = 0;
        for (;;)
        {
          k = body.find_first_not_of(" \t", k);
          if (k == std::string::npos)
            return items > 0;
          size_t e = k;
          while (e < body.size() && isIdentChar(body[e]))
            ++e;
          if (e == k)
            return false;
          std::string word = body.substr(k, e - k);
          ++items;
          if (out.empty.count(word))
          {
            k = e;
            continue;
          }
          if (!out.emptyCall.count(word))
            return false;
          k = body.find_first_not_of(" \t", e);
          if (k == std::string::npos || body[k] != '(')
            return false;
          int depth = 0;
          for (; k < body.size(); ++k)
          {
            if (body[k] == '"' || body[k] == '\'')
            {
              char quote = body[k];
              for (++k; k < body.size() && body[k] != quote; ++k)
                k += body[k] == '\\';
              continue;
            }
            if (body[k] == '(')
              ++depth;
            else if (body[k] == ')' && --depth == 0)
              break;
          }
          if (k >= body.size())
            return false;
          ++k;
        }
      };
      // (a name defined several times is nothing where each definition is, of one kind: SDL_sysjoystick.h,
      // SDL_syssensor.h and SDL_gamepad.c each define a `_guarded` of their own lock, and #undef it at their end)
      for (bool grew = true; grew;)
      {
        grew = false;
        for (const auto& [name, defined] : bodies)
        {
          if (out.empty.count(name) || out.emptyCall.count(name))
            continue;
          bool function = (*defined.begin())[0] == '(', nothing = true;
          for (const std::string& d : defined)
          {
            std::string body = d[0] == '(' ? d.substr(d.find(") ") + 2) : d.substr(1);
            nothing = nothing && (d[0] == '(') == function &&
                      (body.find_first_not_of(" \t") == std::string::npos || nothingBut(body));
          }
          if (!nothing)
            continue;
          (function ? out.emptyCall : out.empty).insert(name);
          grew = true;
        }
      }
    }
    // `*(...)`
    for (const auto& [name, defined] : bodies)
      if (defined.size() == 1 && (*defined.begin())[0] == ' ')
      {
        std::string body = defined.begin()->substr(1);
        if (body.size() > 3 && body[0] == '*' && body.find_first_not_of(" ", 1) != std::string::npos && body[body.find_first_not_of(" ", 1)] == '(' &&
            body.back() == ')')
          out.postfix[name] = body;
      }
    // `-60`, `+15`: a sign and an integer literal (digits, or 0x and hex digits, then u and l suffixes)
    for (const auto& [name, defined] : bodies)
      if (defined.size() == 1 && (*defined.begin())[0] == ' ')
      {
        std::string body = defined.begin()->substr(1);
        size_t digits = body.find_first_not_of(" ", 1);
        if (body.size() < 2 || (body[0] != '-' && body[0] != '+') || digits == std::string::npos || !isdigit((unsigned char)body[digits]))
          continue;
        bool hex = body.compare(digits, 2, "0x") == 0 || body.compare(digits, 2, "0X") == 0;
        size_t k = digits + (hex ? 2 : 0);
        while (k < body.size() && (hex ? isxdigit((unsigned char)body[k]) : isdigit((unsigned char)body[k])))
          ++k;
        while (k < body.size() && strchr("uUlL", body[k]))
          ++k;
        if (k == body.size() && k > digits + (hex ? 2 : 0))
          out.signedNumber[name] = body;
      }
    // a `*` among empty macros and calling conventions
    for (const auto& [name, defined] : bodies)
    {
      if (defined.size() != 1 || (*defined.begin())[0] != ' ')
        continue;
      std::string body = defined.begin()->substr(1), left;
      static const std::set<std::string> conventions = {"__stdcall", "__cdecl", "__fastcall", "__vectorcall", "WINAPI", "APIENTRY", "CALLBACK"};
      for (size_t k = 0; k < body.size();)
      {
        if (isIdentChar(body[k]))
        {
          size_t e = k;
          while (e < body.size() && isIdentChar(body[e]))
            ++e;
          std::string word = body.substr(k, e - k);
          if (!out.empty.count(word) && !conventions.count(word))
            left += word;
          k = e;
        }
        else if (body[k] == ' ' || body[k] == '\t')
          ++k;
        else
          left += body[k++];
      }
      if (left == "*")
        out.pointer.insert(name);
    }
    // an object-like name for one of them (`#define TRIO_VARGS2 TRIO_ARGS2`)
    for (const auto& [name, defined] : bodies)
      if (defined.size() == 1 && (*defined.begin())[0] == ' ' && out.dropFirst.count(defined.begin()->substr(1)))
        out.dropFirst.insert(name);
    cDeclarationMacros(bodies, out);
    return out;
  }
}

