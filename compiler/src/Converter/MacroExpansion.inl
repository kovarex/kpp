// MacroExpansion.inl: what C's preprocessor makes of a macro, token by token (C11 6.10.3).
// Part of convert.cpp, included where it stands.

namespace
{
  // A token of a macro's text as C's preprocessor passes it on (MacroExpansion).
  struct MacroToken
  {
    enum class Kind
    {
      Name,
      Number,
      Literal, // a string's or a character's
      Other
    };

    const std::string& spelling() const { return this->written.empty() ? this->text : this->written; }

    Kind kind = Kind::Other;
    std::string text;
    std::string written;          // what kpp has in its place (InterfaceMacros::writeInKpp)
    bool spaced = false;          // blanks stand before it
    bool stays = false;           // a macro's name that the text keeps, as the scope or C's headers have it
    size_t parameter = SIZE_MAX;  // which parameter it is of the macro being written
    std::set<std::string> hidden; // the macros it comes from the text of, which C expands no more in it
  };

  // The preprocessing tokens of a macro's text, which has no comment and is one line.
  std::vector<MacroToken> preprocessingTokens(const std::string& text)
  {
    // (`//` and `/*` for macroText, which keeps two tokens from making one)
    static const std::set<std::string> punctuators = {"...", "<<=", ">>=", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||",
                                                      "*=",  "/=",  "%=",  "+=", "-=", "&=", "^=", "|=", "##", "//", "/*"};
    std::vector<MacroToken> out;
    bool spaced = false;
    for (size_t i = 0; i < text.size();)
    {
      const char c = text[i];
      if (isspace((unsigned char)c))
      {
        spaced = true;
        ++i;
        continue;
      }
      MacroToken token;
      size_t end = i + 1;
      if (isIdentChar(c) && !isdigit((unsigned char)c))
      {
        token.kind = MacroToken::Kind::Name;
        while (end < text.size() && isIdentChar(text[end]))
          ++end;
      }
      else if (isdigit((unsigned char)c) || (c == '.' && end < text.size() && isdigit((unsigned char)text[end])))
      {
        token.kind = MacroToken::Kind::Number;
        while (end < text.size() && (isIdentChar(text[end]) || text[end] == '.' ||
                                     (text[end] == '\'' && isDigitSeparator(text, end)) ||
                                     ((text[end] == '+' || text[end] == '-') && strchr("eEpP", text[end - 1]))))
          ++end;
      }
      else if (size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        token.kind = MacroToken::Kind::Literal;
        end = literal;
      }
      else
        for (size_t length : {3, 2})
          if (end == i + 1 && punctuators.count(text.substr(i, length)))
            end = std::min(i + length, text.size());
      token.text = text.substr(i, end - i);
      token.spaced = spaced;
      out.push_back(std::move(token));
      spaced = false;
      i = end;
    }
    return out;
  }

  // The tokens as text, with blanks where C has them and where two would read as other tokens; places: where each begins.
  std::string macroText(const std::vector<MacroToken>& tokens, std::map<size_t, const MacroToken*>* places = nullptr)
  {
    std::string out;
    for (size_t i = 0; i < tokens.size(); ++i)
    {
      if (i > 0 && (tokens[i].spaced || preprocessingTokens(tokens[i - 1].text + tokens[i].text)[0].text != tokens[i - 1].text))
        out += ' ';
      if (places)
        places->emplace(out.size(), &tokens[i]);
      out += tokens[i].spelling();
    }
    return out;
  }

  // What C's preprocessor makes of a macro's text (C11 6.10.3; the algorithm is Prosser's, whose tokens each know the
  // macros they come from).
  class MacroExpansion
  {
  public:
    struct Definition
    {
      bool operator==(const Definition& other) const { return this->functionLike == other.functionLike && this->params == other.params && this->text == other.text; }

      bool functionLike = false;
      std::vector<std::string> params;
      std::string text;
      std::vector<MacroToken> tokens;
    };

    MacroExpansion(const std::map<std::string, Definition>& definitions, std::function<bool(const std::string&)> stays)
      : definitions(definitions), stays(std::move(stays)) {}

    std::vector<MacroToken> expanded(std::vector<MacroToken> tokens)
    {
      std::vector<MacroToken> out;
      std::reverse(tokens.begin(), tokens.end()); // (read from its end, where a macro's text goes in)
      while (!tokens.empty() && this->failure.empty())
      {
        MacroToken token = std::move(tokens.back());
        tokens.pop_back();
        auto macro = token.kind == MacroToken::Kind::Name && token.parameter == SIZE_MAX && !token.hidden.count(token.text)
                       ? this->definitions.find(token.text)
                       : this->definitions.end();
        const bool found = macro != this->definitions.end() && (!macro->second.functionLike || (!tokens.empty() && tokens.back().text == "("));
        token.stays = token.stays || (found && this->stays(token.text));
        if (!found || token.stays)
        {
          out.push_back(std::move(token));
          continue;
        }
        std::vector<std::vector<MacroToken>> arguments;
        std::set<std::string> hidden = std::move(token.hidden);
        if (macro->second.functionLike && !this->takeArguments(macro->first, macro->second, tokens, arguments, hidden))
          break;
        hidden.insert(macro->first);
        std::vector<MacroToken> text = this->substituted(macro->second, arguments);
        for (MacroToken& t : text)
          t.hidden.insert(hidden.begin(), hidden.end());
        if (!text.empty())
          text.front().spaced = token.spaced;
        else if (!tokens.empty())
          tokens.back().spaced = tokens.back().spaced || token.spaced;
        std::move(text.rbegin(), text.rend(), std::back_inserter(tokens));
      }
      return out;
    }

    std::string failure;  // why the text is that of no function or constant
    bool spelled = false; // a name that stays goes to a `#` or `##`, where C has its macro's text

  private:
    // A call's arguments, off the tokens after the macro's name; hidden, the name's, becomes what its `)` has too.
    bool takeArguments(const std::string& name, const Definition& macro, std::vector<MacroToken>& tokens,
                       std::vector<std::vector<MacroToken>>& arguments, std::set<std::string>& hidden)
    {
      const bool variadic = !macro.params.empty() && macro.params.back() == "...";
      arguments.emplace_back();
      for (int depth = 0; !tokens.empty();)
      {
        MacroToken token = std::move(tokens.back());
        tokens.pop_back();
        if (token.text == "(" && depth++ == 0)
          continue;
        if (token.text == ")" && --depth == 0)
        {
          std::erase_if(hidden, [&](const std::string& h) { return !token.hidden.count(h); });
          if (macro.params.empty() && arguments.size() == 1 && arguments[0].empty())
            arguments.clear();
          if (variadic && arguments.size() + 1 == macro.params.size())
            arguments.emplace_back();
          if (arguments.size() != macro.params.size())
            this->fail("gives " + name + " another number of arguments than it takes");
          return this->failure.empty();
        }
        if (token.text == "," && depth == 1 && !(variadic && arguments.size() == macro.params.size()))
          arguments.emplace_back();
        else
          arguments.back().push_back(std::move(token));
      }
      this->fail("leaves the arguments of " + name + " open");
      return false;
    }

    std::vector<MacroToken> substituted(const Definition& macro, const std::vector<std::vector<MacroToken>>& arguments)
    {
      auto argumentOf = [&](size_t i) -> const std::vector<MacroToken>*
      {
        if (!macro.functionLike || i >= macro.tokens.size() || macro.tokens[i].kind != MacroToken::Kind::Name)
          return nullptr;
        const std::string name = macro.tokens[i].text == "__VA_ARGS__" ? "..." : macro.tokens[i].text;
        const size_t k = std::find(macro.params.begin(), macro.params.end(), name) - macro.params.begin();
        return k < macro.params.size() ? &arguments[k] : nullptr;
      };
      auto pasteAt = [&](size_t i) { return i > 0 && i + 1 < macro.tokens.size() && macro.tokens[i].text == "##"; };
      std::vector<MacroToken> out;
      bool nothing = false; // the operand before a `##` is an argument without tokens
      for (size_t i = 0; i < macro.tokens.size() && this->failure.empty(); ++i)
      {
        if (pasteAt(i))
          continue;
        const bool pastes = i > 0 && pasteAt(i - 1);
        std::vector<MacroToken> text;
        if (const std::vector<MacroToken>* argument = argumentOf(i))
          text = pastes || pasteAt(i + 1) ? *argument : this->expanded(*argument);
        else if (const std::vector<MacroToken>* spelling = macro.tokens[i].text == "#" ? argumentOf(i + 1) : nullptr)
          text.push_back(this->spelledOut(*spelling));
        else
          text.push_back(macro.tokens[i]);
        if (!text.empty())
          text.front().spaced = macro.tokens[i].spaced;
        if (macro.tokens[i].text == "#" && argumentOf(i + 1))
          ++i;
        if (text.empty())
        {
          nothing = nothing || !pastes;
          continue;
        }
        if (pastes && !nothing && !out.empty())
        {
          this->paste(out.back(), text.front());
          text.erase(text.begin());
        }
        nothing = false;
        std::move(text.begin(), text.end(), std::back_inserter(out));
      }
      return out;
    }

    void paste(MacroToken& left, const MacroToken& right)
    {
      if (left.parameter != SIZE_MAX || right.parameter != SIZE_MAX)
        this->fail("makes a name of an argument (##)");
      this->spelled = this->spelled || left.stays || right.stays;
      std::vector<MacroToken> one = preprocessingTokens(left.text + right.text);
      if (one.size() != 1)
        this->fail("pastes " + left.text + " and " + right.text + ", which make no token");
      left.text = one[0].text;
      left.kind = one[0].kind;
      left.stays = false;
      std::erase_if(left.hidden, [&](const std::string& h) { return !right.hidden.count(h); });
    }

    MacroToken spelledOut(const std::vector<MacroToken>& argument)
    {
      for (const MacroToken& t : argument)
      {
        if (t.parameter != SIZE_MAX)
          this->fail("spells an argument out (#)");
        this->spelled = this->spelled || t.stays;
      }
      MacroToken token;
      token.kind = MacroToken::Kind::Literal;
      token.text = stringize(macroText(argument));
      return token;
    }

    void fail(const std::string& why)
    {
      if (this->failure.empty())
        this->failure = why;
    }

    const std::map<std::string, Definition>& definitions;
    std::function<bool(const std::string&)> stays;
  };
}
