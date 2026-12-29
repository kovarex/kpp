// GivenMacros.inl: the macros that a program's files give each other, by the place that each text of them holds at.
// Part of convert.cpp.

// A file sees the macros of the headers that it includes, and a header those of the files that include it too. The conversion
// takes them without a place: the first of the files to define a name gives its text (visibleMacros, visibleObjectMacros),
// and an object-like one that is a value is a constant of the program. That is C++'s macro while each name has one text. A
// file may also give another one's macro another text, or none: a header's `#undef CHECK` and `#define CHECK(x) ...` after the
// one that another header defines, or its `#ifndef LIMIT`, which C++ reads or not by what was read before it. A use has the
// text that holds where it stands then. The conversion reads each translation unit as C++ does for such names, and gives a
// file, as #define and #undef lines of its own there (GivenMacro), what its headers and the files that include it say of
// them; and it writes them out at their uses in every file (macrosByPlace).
// Until 2026-12-29 the first text held in all of the file, without a word.

void SourceConfiguration::Impl::findGivenMacros()
{
  givenMacros.assign(results.size(), {});
  heldAtUses.assign(results.size(), {});
  macrosByPlace.clear();
  macrosReadTwoWays.clear();

  // The names that the #define and #undef lines of several files have, or of one around an #include, whose header reads what
  // the first ones say, with more than one text or an #undef: read quickly, a #define's text to the end of its line, in every
  // #if branch and in comments too.
  struct Named
  {
    size_t file = SIZE_MAX; // the last file with a line of it
    size_t at = 0;          // (the line's place there)
    std::string_view text;  // the first #define's
    bool defined = false, several = false, differs = false, around = false;
  };
  auto includesBetween = [&](size_t i, size_t from, size_t to)
  {
    auto line = std::lower_bound(includeLines[i].begin(), includeLines[i].end(), from,
                                 [](const auto& include, size_t at) { return include.first < at; });
    return line != includeLines[i].end() && line->first < to;
  };
  std::unordered_map<std::string_view, Named> named;
  std::vector<std::vector<std::string_view>> namesIn(results.size());
  for (size_t i = 0; i < results.size(); ++i)
    if (results[i])
      forEachMacroLine(texts[i], [&](std::string_view name, std::string_view text, bool undefines)
      {
        Named& n = named[name];
        const size_t at = size_t(name.data() - texts[i].data());
        n.several = n.several || (n.file != SIZE_MAX && n.file != i);
        n.around = n.around || (n.file == i && includesBetween(i, n.at, at));
        n.differs = n.differs || undefines || (n.defined && n.text != text);
        n.file = i;
        n.at = at;
        namesIn[i].push_back(name);
        if (undefines)
          return;
        if (!n.defined)
          n.text = text;
        n.defined = true;
      });

  // Their lines that C++ reads, with the names and the definitions numbered: one number for two texts that write a floating
  // number otherwise (M_PI is 3.14159265358979323846 in one header and 3.1415926535897932 in another, one double).
  auto meant = [](const std::string& line)
  {
    std::string out;
    for (size_t i = 0, end; i < line.size(); i = end)
    {
      end = quotedEnd(line, i);
      if (end == std::string::npos && isIdentChar(line[i]) && !isdigit((unsigned char)line[i]))
        for (end = i + 1; end < line.size() && isIdentChar(line[end]);)
          ++end;
      if (end == std::string::npos)
        if (end = numberEnd(line, i); end != std::string::npos)
        {
          const std::string number = line.substr(i, end - i);
          const bool hex = number.compare(0, 2, "0x") == 0 || number.compare(0, 2, "0X") == 0;
          out += number.find_first_of(hex ? ".pP" : ".eE") != std::string::npos ? numberValueText(number) : number;
          continue;
        }
      end = end == std::string::npos ? i + 1 : end;
      out.append(line, i, end - i);
    }
    return out;
  };
  struct Line
  {
    uint32_t at, after; // (its `#`, and where the text goes on after it)
    size_t name;
    int definition; // (-1: an #undef)
    bool fallback;  // (read only while the name is no macro)
    uint32_t group; // (one that the file by itself does not read: the #if group that is read where the name is a macro)
  };
  std::vector<std::vector<Line>> lines(results.size());
  std::vector<std::string> names, definitions;
  std::vector<char> around; // (by the name's number: Named::around)
  std::unordered_map<std::string, size_t> numbers;
  std::unordered_map<std::string, int> definitionNumbers;
  for (size_t i = 0; i < results.size(); ++i)
  {
    auto isAsked = [&](std::string_view name)
    {
      const Named& n = named.find(name)->second;
      return n.defined && (n.several || n.around) && n.differs;
    };
    if (std::none_of(namesIn[i].begin(), namesIn[i].end(), isAsked))
      continue;
    const std::string& code = results[i]->configured;
    for (const MacroLine& macro : macroLines(texts[i]))
    {
      auto n = named.find(macro.name);
      if (n == named.end() || !isAsked(macro.name) || macro.at >= code.size())
        continue;
      uint32_t group = UINT32_MAX;
      if (code[macro.at] != '#')
      {
        if (macro.whereDefined == SIZE_MAX || !results[i]->conditions.count(uint32_t(macro.whereDefined)))
          continue;
        group = uint32_t(macro.whereDefined);
      }
      int definition = -1;
      if (!macro.undefines)
      {
        std::string line = "#define " + macro.name;
        for (size_t k = 0; macro.params && k < macro.params->size(); ++k)
          line += (k == 0 ? "(" : ", ") + (*macro.params)[k];
        line += macro.params ? macro.params->empty() ? "() " : ") " : " ";
        line += collapsedSpaces(macro.body);
        auto [at, added] = definitionNumbers.emplace(meant(line), int(definitions.size()));
        if (added)
          definitions.push_back(line);
        definition = at->second;
      }
      auto [number, added] = numbers.emplace(macro.name, names.size());
      if (added)
      {
        names.push_back(macro.name);
        around.push_back(n->second.around);
      }
      lines[i].push_back({uint32_t(macro.at), uint32_t(std::min(logicalLineEnd(texts[i], macro.at, false) + 1, texts[i].size())),
                          number->second, definition, macro.fallback, group});
    }
  }
  if (names.empty())
    return;
  // (whether a file leaves the name defined to those that include it, by its own lines)
  std::vector<char> left(names.size(), 0);
  for (const std::vector<Line>& of : lines)
  {
    std::map<size_t, bool> defined;
    for (const Line& line : of)
      if (line.group == UINT32_MAX)
        defined[line.name] = line.definition >= 0;
    for (const auto& [name, is] : defined)
      left[name] = left[name] || is;
  }

  // A use of one of them, or of a macro whose text names it: the definition that holds there (-2: not read yet, or no line of
  // the program's files says what it is there), the offset in the file from which it is given (its own line's where the
  // definition is the file's), and another that holds there where another place reads the file.
  struct Use
  {
    uint32_t at;
    size_t name;
    int definition = -2;
    uint32_t from = 0;
    ReadTwoWays::Reading read;
    int other = -2;
    ReadTwoWays::Reading otherRead;
    bool bare = false; // (the name is no macro there, and the file is converted as one that sees a macro of it)
  };
  std::vector<std::vector<Use>> uses(results.size());

  // Whether a file's #include lines reach another file's #define of the name: without a place, the conversion has it in all
  // of the file.
  std::map<std::pair<size_t, size_t>, bool> reached;
  auto reachesLineOf = [&](size_t i, size_t name)
  {
    auto [at, added] = reached.try_emplace({i, name}, false);
    if (!added)
      return at->second;
    std::vector<char> seen(results.size(), 0);
    std::vector<size_t> work = {i};
    seen[i] = 1;
    while (!work.empty() && !at->second)
    {
      const size_t from = work.back();
      work.pop_back();
      for (const auto& [line, header] : includeLines[from])
        if (!seen[header])
        {
          seen[header] = 1;
          work.push_back(header);
          at->second = at->second || std::any_of(lines[header].begin(), lines[header].end(),
                                                 [&](const Line& of) { return of.name == name && of.definition >= 0; });
        }
    }
    return at->second;
  };

  // Each translation unit that comes to one of the lines read as C++ reads it: what the names are, the file whose line says
  // it, and the number of that change.
  struct Held
  {
    int definition = -1;
    size_t file = SIZE_MAX;
    uint32_t change = 0;
  };
  const std::vector<char> units = translationUnits();
  // (a line of one file on a name that another file's line was the last to change there, or its own before an #include; and
  // one on a macro of another's)
  std::vector<char> crossed(names.size(), 0), changed(names.size(), 0);
  auto readUnits = [&](const std::function<void(size_t unit, bool crossed)>& read)
  {
    std::vector<size_t> files;
    for (size_t i = 0; i < results.size(); ++i)
      if (!lines[i].empty() || !uses[i].empty())
        files.push_back(i);
    const std::vector<size_t> readers = readersOf(files);
    std::vector<char> leads(results.size(), 0), open(results.size(), 0), included(results.size(), 0);
    for (size_t i : readers)
      leads[i] = 1;
    for (const auto& headers : includeLines)
      for (const auto& [at, header] : headers)
        included[header] = 1;
    std::vector<size_t> readIn(results.size(), SIZE_MAX), definedIn(names.size(), SIZE_MAX);
    std::vector<Held> held(names.size());
    std::vector<size_t> readFrom; // (the files being read, the unit's first)
    std::vector<std::pair<size_t, size_t>> bare; // (this unit's uses of names that are no macros there)
    // (guardGroups, of the files that a unit reads twice)
    std::unordered_map<size_t, std::vector<std::pair<size_t, size_t>>> guarded;
    uint32_t changes = 0;
    size_t unit = 0;
    bool crossedHere = false;
    std::function<void(size_t, const ReadTwoWays::Reading&)> readFile = [&](size_t i, const ReadTwoWays::Reading& place)
    {
      if (!results[i] || open[i] || (readIn[i] == unit && (results[i]->pragmaOnce || !results[i]->guard.empty())))
        return;
      const std::vector<std::pair<size_t, size_t>>* once = nullptr;
      if (readIn[i] == unit)
      {
        auto [groups, added] = guarded.try_emplace(i);
        if (added)
          groups->second = guardGroups(texts[i]);
        once = &groups->second;
      }
      // (a part that C++ does not read again)
      auto skipped = [&](uint32_t at)
      {
        return once && std::any_of(once->begin(), once->end(),
                                   [&](const auto& group) { return group.first <= at && at < group.second; });
      };
      readIn[i] = unit;
      open[i] = 1;
      readFrom.push_back(i);
      const uint32_t before = changes;
      // (where the file's text goes on after a change that is none of its own lines': the last change by then, the offset)
      std::vector<std::pair<uint32_t, uint32_t>> given;
      size_t nextLine = 0, nextUse = 0;
      uint32_t group = UINT32_MAX;
      bool groupRead = false;
      auto useTo = [&](uint32_t end)
      {
        for (; nextUse < uses[i].size() && uses[i][nextUse].at < end; ++nextUse)
        {
          Use& use = uses[i][nextUse];
          const Held& h = held[use.name];
          // (nor do the program's files say what a name is that a system header defines and none of their lines has changed)
          auto systemDefines = [&](size_t file) { return results[file]->systemDefined.count(names[use.name]) != 0; };
          if (skipped(use.at) || (h.file == SIZE_MAX && std::any_of(readFrom.begin(), readFrom.end(), systemDefines)))
            continue;
          if (h.definition == -1 && !use.bare && (h.file != SIZE_MAX || reachesLineOf(i, use.name)))
            bare.push_back({i, nextUse});
          if (use.definition == -2)
          {
            use.definition = h.definition;
            use.read = place;
            if (h.change > before)
              for (const auto& [change, from] : given)
                if (change >= h.change)
                {
                  use.from = from;
                  break;
                }
          }
          else if (use.definition != h.definition && use.other == -2)
          {
            use.other = h.definition;
            use.otherRead = place;
          }
        }
      };
      auto readTo = [&](uint32_t end)
      {
        for (; nextLine < lines[i].size() && lines[i][nextLine].at < end; ++nextLine)
        {
          const Line& line = lines[i][nextLine];
          useTo(line.at);
          if (skipped(line.at))
            continue;
          Held& h = held[line.name];
          if (line.group != UINT32_MAX)
          {
            if (line.group != group)
              groupRead = h.definition >= 0;
            group = line.group;
            if (!groupRead)
              continue;
          }
          if (line.definition >= 0)
            definedIn[line.name] = unit;
          if (line.definition == h.definition)
            continue;
          if (h.file != SIZE_MAX && (h.file != i || around[line.name]))
          {
            crossed[line.name] = crossedHere = true;
            changed[line.name] = changed[line.name] || h.definition >= 0;
          }
          ++changes;
          if (line.fallback && h.definition >= 0)
            h.change = changes; // (C++ does not read it: what held before it goes on after it)
          else
            h = {line.definition, i, changes};
          if (line.group != UINT32_MAX || line.fallback)
            given.push_back({changes, line.after});
        }
        useTo(end);
      };
      for (const auto& [at, header] : includeLines[i])
        if (leads[header] && !skipped(at))
        {
          readTo(at);
          const uint32_t was = changes;
          readFile(header, {unit, i, at});
          if (changes != was)
            given.push_back({changes, uint32_t(std::min(logicalLineEnd(texts[i], at, false) + 1, texts[i].size()))});
        }
      readTo(UINT32_MAX);
      open[i] = 0;
      readFrom.pop_back();
    };
    // (a source file that another includes is a unit of its own only where nothing else reads it)
    for (bool alone : {true, false})
      for (size_t i : readers)
        if (units[i] && (alone ? !included[i] : included[i] && readIn[i] == SIZE_MAX))
        {
          unit = i;
          changes = 0;
          crossedHere = false;
          std::fill(held.begin(), held.end(), Held());
          readFile(i, {unit});
          for (const auto& [file, at] : bare)
            if (Use& use = uses[file][at]; left[use.name] && definedIn[use.name] == unit)
              use.bare = true;
          bare.clear();
          if (read)
            read(i, crossedHere);
        }
  };
  // (the files that the units read in which a file's line changes another one's macro)
  std::vector<char> asked(results.size(), 0);
  readUnits([&](size_t unit, bool crossedHere)
  {
    if (!crossedHere)
      return;
    std::vector<size_t> work = {unit};
    while (!work.empty())
    {
      const size_t i = work.back();
      work.pop_back();
      if (asked[i] || !results[i])
        continue;
      asked[i] = 1;
      for (const auto& [at, header] : includeLines[i])
        work.push_back(header);
    }
  });
  if (std::none_of(crossed.begin(), crossed.end(), [](char c) { return c != 0; }))
    return;

  // Their uses, in those files' code: those of the names, and of the macros whose text names one, by others' texts too, which
  // the preprocessor reads again at each use.
  std::unordered_map<std::string, std::set<size_t>> stands; // (a name, and those of the names that a use of it is one of)
  for (size_t n = 0; n < names.size(); ++n)
    if (crossed[n])
      stands[names[n]].insert(n);
  auto forEachCodeLine = [&](size_t i, const auto& code, const auto& directive)
  {
    const std::string_view t = texts[i];
    size_t dropped = 0;
    bool inComment = false;
    for (size_t start = 0, end; start < t.size(); start = end + 1)
    {
      end = std::min(logicalLineEnd(t, start, inComment), t.size());
      const bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(t.substr(start, end - start), inComment);
      while (dropped < results[i]->dropped.size() && results[i]->dropped[dropped].second <= start)
        ++dropped;
      if (dropped < results[i]->dropped.size() && results[i]->dropped[dropped].first <= start)
        continue;
      const size_t first = t.find_first_not_of(" \t", start == 0 ? byteOrderMarkLength(t) : start);
      if (!commentAtStart && first < end && t[first] == '#')
        directive(first, end);
      else
        code(start, end, commentAtStart);
    }
  };
  struct Text
  {
    std::string name;
    std::vector<std::string> words;
  };
  // (a macro whose text is one name, `#define NOTE CHECK`: that name, and the files that define it)
  std::map<std::string, std::pair<std::string, std::set<size_t>>> otherNames;
  std::vector<Text> bodies;
  for (size_t i = 0; i < results.size(); ++i)
    if (asked[i])
      forEachCodeLine(i, [](size_t, size_t, bool) {}, [&](size_t from, size_t to)
      {
        const std::string_view t = texts[i];
        const size_t word = t.find_first_not_of(" \t", from + 1);
        if (word >= to || t.compare(word, 6, "define") != 0)
          return;
        Text text;
        identifiersIn(t, word + 6, to, false, [&](const std::string& name, size_t)
        {
          if (text.name.empty())
            text.name = name;
          else if (name != text.name)
            text.words.push_back(name);
        });
        if (text.words.size() == 1)
        {
          const std::string defined(t.substr(word + 6, to - word - 6));
          std::string code = collapsedSpaces(continuationsAsSpaces(directiveWithoutComments(defined)));
          while (!code.empty() && isspace((unsigned char)code.back()))
            code.pop_back();
          if (code == " " + text.name + " " + text.words[0])
            otherNames.try_emplace(text.name, text.words[0], std::set<size_t>()).first->second.second.insert(i);
        }
        if (!text.words.empty())
          bodies.push_back(std::move(text));
      });
  for (bool more = true; more;)
  {
    more = false;
    for (const Text& text : bodies)
      for (const std::string& word : text.words)
        if (auto of = stands.find(word); of != stands.end())
        {
          const std::set<size_t> through = of->second;
          std::set<size_t>& all = stands[text.name];
          const size_t was = all.size();
          all.insert(through.begin(), through.end());
          more = more || all.size() != was;
        }
  }
  // (a file that names none of them, in comments and strings too, has no use to look for)
  std::unordered_set<std::string_view> wanted;
  bool begins[256] = {};
  for (const auto& [name, of] : stands)
  {
    wanted.insert(name);
    begins[(unsigned char)name[0]] = true;
  }
  auto namesOne = [&](std::string_view t)
  {
    for (size_t at = 0, end; at < t.size(); at = end)
    {
      for (end = at + 1; isIdentChar(t[at]) && end < t.size() && isIdentChar(t[end]);)
        ++end;
      if (begins[(unsigned char)t[at]] && wanted.count(t.substr(at, end - at)))
        return true;
    }
    return false;
  };
  // (by file, the names of byPlace that it uses through another macro's text)
  std::vector<std::set<size_t>> through(results.size());
  for (size_t i = 0; i < results.size(); ++i)
    if (asked[i] && namesOne(texts[i]))
      forEachCodeLine(i, [&](size_t from, size_t to, bool commentOpen)
      {
        identifiersIn(texts[i], from, to, commentOpen, [&](const std::string& name, size_t at)
        {
          if (auto of = stands.find(name); of != stands.end())
            for (size_t n : of->second)
            {
              uses[i].push_back({uint32_t(at), n});
              if (names[n] != name && changed[n])
                through[i].insert(n);
            }
        });
      }, [](size_t, size_t) {});
  for (std::vector<Line>& of : lines)
    std::erase_if(of, [&](const Line& line) { return !crossed[line.name]; });
  readUnits(nullptr);

  // The names that say what they are by the place: those with several definitions, and those that stand somewhere for
  // themselves though a file leaves them defined. One with a single definition is that at each of its uses, wherever the
  // files #undef it and #define it again, and stays the constant that it is (Blender's M_SQRT3, which one file #undefs).
  std::vector<char> byPlace(names.size(), 0);
  std::vector<int> only(names.size(), -1);
  for (const std::vector<Line>& of : lines)
    for (const Line& line : of)
      if (line.definition >= 0)
      {
        byPlace[line.name] = byPlace[line.name] || (only[line.name] >= 0 && only[line.name] != line.definition);
        only[line.name] = line.definition;
      }
  for (const std::vector<Use>& of : uses)
    for (const Use& use : of)
      byPlace[use.name] = byPlace[use.name] || use.bare;
  for (std::set<size_t>& of : through)
  {
    std::erase_if(of, [&](size_t n) { return !byPlace[n]; });
    for (size_t n : of)
      macrosByPlace.insert(names[n]);
  }

  // What each file is given: where a use has another definition than the file's own lines and what it was given by then say.
  for (size_t i = 0; i < results.size(); ++i)
  {
    std::set<size_t> told; // (the uses of one name that C++ reads in two ways are one error)
    std::map<size_t, int> now; // (by name: none, what the other files say)
    size_t nextLine = 0;
    for (const Use& use : uses[i])
    {
      for (; nextLine < lines[i].size() && lines[i][nextLine].at < use.at; ++nextLine)
        if (lines[i][nextLine].group == UINT32_MAX)
          now[lines[i][nextLine].name] = lines[i][nextLine].definition;
      if (use.definition == -2 || !byPlace[use.name])
        continue;
      const std::string& name = names[use.name];
      if (use.other != -2 && told.insert(use.name).second)
      {
        ReadTwoWays way{i, name, use.read, use.otherRead};
        way.one.line = use.definition < 0 ? std::string() : definitions[use.definition];
        way.other.line = use.other < 0 ? std::string() : definitions[use.other];
        macrosReadTwoWays.push_back(std::move(way));
      }
      int& is = now.try_emplace(use.name, -2).first->second;
      // (nor is it given that a name is no macro where the file would not be read as one that sees it)
      if (is == use.definition || (is == -2 && use.definition == -1 && !use.bare) ||
          (writtenByName(name) && !ownMacros[i].count(name)))
        continue;
      is = use.definition;
      givenMacros[i].push_back({use.from, name, use.definition < 0 ? std::string() : definitions[use.definition]});
      macrosByPlace.insert(name);
    }
    std::vector<GivenMacro>& given = givenMacros[i];
    std::stable_sort(given.begin(), given.end(), [](const GivenMacro& a, const GivenMacro& b) { return a.at < b.at; });
    // (and the other names that headers have for a function-like one that it uses: each is the macro that holds where it is
    // used, which one that the headers give without a place is not)
    for (const auto& [name, of] : otherNames)
      if (const auto number = numbers.find(of.first);
          number != numbers.end() && through[i].count(number->second) && !of.second.count(i))
      {
        const std::string head = "#define " + of.first + "(";
        if (std::none_of(definitions.begin(), definitions.end(), [&](const std::string& line) { return line.starts_with(head); }))
          continue;
        auto first = std::find_if(given.begin(), given.end(), [&](const GivenMacro& macro) { return macro.line.starts_with(head); });
        const uint32_t at = first == given.end() ? 0 : first->at;
        given.insert(first == given.end() ? given.begin() : first + 1, {at, name, "#define " + name + " " + of.first});
      }
  }

  // (a name of one definition that all uses in the file have, though a file #undefs it after them)
  for (size_t i = 0; i < results.size(); ++i)
  {
    std::set<size_t> otherwise;
    for (const Use& use : uses[i])
      if (use.definition < 0 || use.other != -2)
        otherwise.insert(use.name);
    for (const Use& use : uses[i])
      if (!byPlace[use.name] && !otherwise.count(use.name))
        heldAtUses[i].insert(names[use.name]);
  }

  // A use of a macro that the headers' one preprocessing has otherwise than C++ (Preprocessed::includerErrors) is no error
  // where the file is given what C++ has there.
  auto without = [](const std::string& text)
  {
    std::string out;
    for (size_t i = 0; i < text.size();)
      if (const size_t literal = quotedEnd(text, i); literal != std::string::npos)
      {
        out.append(text, i, literal - i);
        i = literal;
      }
      else if (isspace((unsigned char)text[i++]) == 0)
        out += text[i - 1];
    return out;
  };
  for (size_t i = 0; i < results.size(); ++i)
    if (results[i])
      std::erase_if(results[i]->includerErrors, [&](const Preprocessed::IncluderError& error)
      {
        if (error.macro.empty())
          return false;
        std::string wanted;
        if (error.value)
        {
          const std::string& value = *error.value;
          const size_t mark = isFunctionMacroEntry(value) ? value.find(functionMacroMark, 1) : 0;
          wanted = "#define " + error.macro +
                   (mark != 0 ? "(" + value.substr(1, mark - 1) + ") " + value.substr(mark + 1) : " " + value);
        }
        return std::any_of(uses[i].begin(), uses[i].end(), [&](const Use& use)
        {
          return use.at == error.at && names[use.name] == error.macro && use.definition != -2 &&
                 without(use.definition < 0 ? std::string() : definitions[use.definition]) == without(wanted);
        });
      });
}
