// FileConverterLibraryNames.inl: FileConverter's members: the program's functions that have a name of the library's, where C++ finds both.

    // C++ takes the functions of a bare name from the first level that has any, all that it finds there as one overload set
    // ([basic.lookup.unqual], [namespace.udir] 6). At the global level that is the C library's `sqrt`, which <cmath> declares there, what
    // `using namespace std;` finds, and beside them the program's own, a global one or one that `using namespace math;` finds. So `sqrt(4.0)`
    // beside a math::sqrt(float) is the library's, and `sqrt(4.0f)` math's. The conversion writes the library's functions as std's and a
    // removed directive's with its namespace, each of them one alone: until 2026-12-29 both calls were math's, silently, `max(1.5, 2.5)`
    // beside a global max(int, int) was that one's 2, and `abs(-2.5)` beside a global abs(Vector) C's abs(int).

    // The names of the program's functions that the library has functions of (convertToKpp).
    const std::unordered_set<std::string>* functionsNamedAsLibrarys = nullptr;
    // The headers that each file includes and the conversion does not convert, by their file names (convertToKpp).
    const std::vector<std::set<std::string>>* externalIncludes = nullptr;
    mutable std::optional<std::set<std::string>> unitHeaderNames; // (unitHeaders)
    // Those of this file's translation unit, in small letters.
    const std::set<std::string>& unitHeaders() const
    {
      if (unitHeaderNames)
        return *unitHeaderNames;
      unitHeaderNames.emplace();
      if (!externalIncludes || !includedInputs || inputIndex >= includedInputs->size())
        return *unitHeaderNames;
      if (unitFiles.empty())
        unitFiles = unitFilesOf(inputIndex, *includedInputs, readBeforeInEveryUnit);
      for (size_t k = 0; k < externalIncludes->size(); ++k)
        if (k == inputIndex || (k < unitFiles.size() && unitFiles[k]))
          for (std::string name : (*externalIncludes)[k])
          {
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(tolower(c)); });
            unitHeaderNames->insert(std::move(name));
          }
      return *unitHeaderNames;
    }

    // What the conversion knows of a function of the library.
    struct LibrarysFunction
    {
      enum class Takes : uint8_t
      {
        Other,     // (not known)
        Floating,  // <cmath>'s: C's function doubles, C++'s overloads each floating type, and integers as doubles
        Abs,       // C's function an int, C++'s overloads each signed integer from int on and each floating type
        Character, // <cctype>'s: an int
        Same       // min's and max's two values: of one type
      };
      std::string_view header; // C++'s that declares it; empty: any of a container's, a string's or a stream's does
      uint8_t least = 0, most = UINT8_MAX; // how many arguments it takes, with an execution policy or without
      Takes takes = Takes::Other;
    };
    // The library's function of a name, whose number of arguments C++'s overloads and C's have together: std's algorithms, and of C's those
    // whose parameters are known. Null for another name.
    static const LibrarysFunction* librarysFunction(std::string_view name)
    {
      using Takes = LibrarysFunction::Takes;
      static const std::unordered_map<std::string_view, LibrarysFunction> functions = []
      {
        std::unordered_map<std::string_view, LibrarysFunction> out;
        auto add = [&](std::string_view header, uint8_t least, uint8_t most, std::initializer_list<std::string_view> names, Takes takes = Takes::Other)
        {
          for (std::string_view n : names)
            out.emplace(n, LibrarysFunction{header, least, most, takes});
        };
        add("cmath", 1, 1, {"acos", "asin", "atan", "cos", "sin", "tan", "acosh", "asinh", "atanh", "cosh", "sinh", "tanh", "exp", "exp2",
                            "expm1", "ilogb", "log", "log10", "log1p", "log2", "logb", "cbrt", "fabs", "sqrt", "erf", "erfc", "lgamma",
                            "tgamma", "ceil", "floor", "nearbyint", "rint", "lrint", "llrint", "round", "lround", "llround", "trunc",
                            "fpclassify", "isfinite", "isinf", "isnan", "isnormal", "signbit"}, Takes::Floating);
        add("cmath", 2, 2, {"atan2", "pow", "fmod", "remainder", "copysign", "nextafter", "fdim", "fmax", "fmin", "isgreater", "isgreaterequal",
                            "isless", "islessequal", "islessgreater", "isunordered"}, Takes::Floating);
        add("cmath", 2, 3, {"hypot"}, Takes::Floating);
        add("cmath", 3, 3, {"fma"}, Takes::Floating);
        add("cmath", 3, 3, {"lerp"});
        add("cstdlib", 1, 1, {"abs"}, Takes::Abs);
        add("cctype", 1, 1, {"isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph", "islower", "isprint", "ispunct", "isspace",
                             "isupper", "isxdigit", "tolower", "toupper"}, Takes::Character);
        add("", 1, 4, {"min", "max"}, Takes::Same);
        add("", 1, 3, {"minmax", "move"});
        add("", 2, 2, {"swap", "iter_swap"});
        add("", 3, 4, {"copy", "fill"});
        add("", 3, 6, {"equal"});
        add("algorithm", 3, 4, {"all_of", "any_of", "none_of", "for_each", "for_each_n", "count", "count_if", "find", "find_if", "find_if_not",
                                "copy_n", "copy_backward", "move_backward", "fill_n", "generate", "generate_n", "remove_if", "swap_ranges",
                                "reverse_copy", "rotate", "shift_left", "shift_right", "shuffle", "is_partitioned", "partition",
                                "stable_partition", "partition_point"});
        add("algorithm", 1, 4, {"remove"}); // (C's of a file's name too)
        add("algorithm", 3, 6, {"mismatch", "is_permutation"});
        add("algorithm", 4, 6, {"find_end", "find_first_of", "search_n", "lexicographical_compare", "includes", "partial_sort_copy", "transform"});
        add("algorithm", 2, 6, {"search"});
        add("algorithm", 2, 4, {"adjacent_find", "unique", "is_sorted", "is_sorted_until", "sort", "stable_sort", "is_heap", "is_heap_until",
                                "make_heap", "push_heap", "pop_heap", "sort_heap", "max_element", "min_element", "minmax_element",
                                "next_permutation", "prev_permutation"});
        add("algorithm", 4, 5, {"copy_if", "remove_copy", "remove_copy_if", "replace", "replace_if", "rotate_copy"});
        add("algorithm", 5, 6, {"replace_copy", "replace_copy_if", "partition_copy", "sample"});
        add("algorithm", 2, 3, {"reverse"});
        add("algorithm", 3, 5, {"unique_copy", "partial_sort", "nth_element", "lower_bound", "upper_bound", "binary_search", "equal_range",
                                "inplace_merge", "clamp"});
        add("algorithm", 5, 7, {"merge", "set_union", "set_difference", "set_intersection", "set_symmetric_difference"});
        add("numeric", 3, 3, {"iota"});
        add("numeric", 2, 5, {"accumulate", "adjacent_difference", "partial_sum", "reduce"});
        add("numeric", 3, 7, {"exclusive_scan", "inclusive_scan", "inner_product", "transform_reduce"});
        add("numeric", 2, 2, {"gcd", "lcm", "midpoint"});
        add("", 1, 1, {"forward", "as_const", "addressof", "get", "size", "ssize", "empty", "data", "begin", "end", "cbegin", "cend", "rbegin",
                       "rend", "crbegin", "crend", "to_string", "to_wstring"});
        add("", 2, 2, {"exchange", "make_pair", "advance", "distance"});
        add("", 1, 2, {"next", "prev"});
        add("iterator", 1, 2, {"back_inserter", "front_inserter", "inserter", "make_move_iterator", "make_reverse_iterator"});
        add("string", 1, 3, {"stoi", "stol", "stoll", "stoul", "stoull", "stof", "stod", "stold"});
        add("string", 2, 3, {"getline"});
        add("functional", 1, 1, {"ref", "cref", "mem_fn", "not_fn"});
        add("functional", 1, UINT8_MAX, {"bind", "invoke"});
        add("tuple", 2, 2, {"apply"});
        add("tuple", 0, UINT8_MAX, {"make_tuple", "tie", "tuple_cat", "forward_as_tuple"});
        add("memory", 0, UINT8_MAX, {"make_unique", "make_shared"});
        return out;
      }();
      auto it = functions.find(name);
      return it == functions.end() ? nullptr : &it->second;
    }

    // What the library may have of a function's name at a level: the conversion does not read its headers, so more than one may be so.
    struct LibrarysReadings
    {
      bool any() const { return c || cpp; }

      bool none = false; // no function
      bool c = false;    // C's
      bool cpp = false;  // C++'s overloads
    };
    // Whether a header by its file name is one of C's or C++'s that declare no overload of <cmath>'s or of abs in the global namespace.
    static bool declaresNoGlobalOverloads(const std::string& header)
    {
      static const std::set<std::string_view> ofC = {"assert.h", "ctype.h", "errno.h", "fenv.h", "float.h", "inttypes.h", "iso646.h", "limits.h",
                                                     "locale.h", "setjmp.h", "signal.h", "stdalign.h", "stdarg.h", "stdatomic.h", "stdbool.h",
                                                     "stddef.h", "stdint.h", "stdio.h", "stdnoreturn.h", "string.h", "strings.h", "threads.h",
                                                     "time.h", "uchar.h", "unistd.h", "wchar.h", "wctype.h"};
      return ofC.count(header) || std::all_of(header.begin(), header.end(), [](unsigned char c) { return islower(c) || isdigit(c) || c == '_'; });
    }
    // What the library has of the name in the global namespace for a use at offset: C's functions, which each header of C's declares there and,
    // in every library known, C++'s of that header (`<cmath>`); their overloads of std, where the header is C's own (`<math.h>`, `<stdlib.h>`)
    // or the library not GCC's, whose <cmath> declares C's alone; and std's functions where a `using namespace std;` reaches.
    LibrarysReadings librarysAtGlobal(const std::string& name, uint32_t offset) const
    {
      LibrarysReadings out;
      const std::set<std::string>& headers = unitHeaders();
      const std::string_view ofC = cStandardHeaderOf(name);
      const LibrarysFunction* function = librarysFunction(name);
      const std::string around = headerStdNames ? namespaceAround(offset) : std::string();
      const bool directive = std::any_of(stdDirectiveRanges.begin(), stdDirectiveRanges.end(), [&](const auto& r) { return r.first <= offset && offset < r.second; }) ||
                             (headerStdNames && std::any_of(headerStdNames->begin(), headerStdNames->end(), [&](const StdNamesFound& f)
                                                            { return f.all && around.compare(0, f.key.size(), f.key) == 0; }));
      auto included = [&](std::string_view header) { return headers.count(std::string(header)) != 0; };
      if (const std::vector<std::string_view>& theirs = posixHeadersOf(name); std::any_of(theirs.begin(), theirs.end(), included))
        out.c = true;
      if (headers.empty() || (ofC.empty() && !(directive && function)))
      {
        out.none = !out.c;
        return out;
      }
      if (ofC.empty())
      {
        static const std::set<std::string_view> holding = {"algorithm", "array", "deque", "forward_list", "fstream", "functional", "iomanip", "ios", "iostream",
                                                           "istream", "iterator", "list", "map", "memory", "optional", "ostream", "queue", "random", "regex",
                                                           "set", "span", "sstream", "stack", "string", "string_view", "tuple", "unordered_map",
                                                           "unordered_set", "utility", "variant", "vector"};
        out.cpp = true;
        out.none = !(function->header.empty() ? std::any_of(headers.begin(), headers.end(), [&](const std::string& h) { return holding.count(h) != 0; })
                                              : included(function->header));
        return out;
      }
      const bool abs = name == "abs"; // (<cmath>'s and <cstdlib>'s)
      // (<cctype>'s come by every library's streams and locales, whose facets call them, and by GCC's <string>)
      static const std::set<std::string_view> withCharacters = {"fstream", "iomanip", "ios", "iostream", "istream", "locale", "ostream", "regex", "sstream"};
      const bool characters = ofC == "ctype" && (std::any_of(headers.begin(), headers.end(), [&](const std::string& h) { return withCharacters.count(h) != 0; }) ||
                                                 (convertPlatform == "linux" && included("string")));
      const bool own = included(std::string(ofC) + ".h") || (abs && included("math.h"));
      const bool cpps = included("c" + std::string(ofC)) || (abs && included("cmath")) || characters;
      if (convertPlatform != "linux" || directive || (ofC != "math" && !abs))
      {
        out.cpp = true;
        out.none = !own && !cpps;
        return out;
      }
      out.cpp = own || !std::all_of(headers.begin(), headers.end(), declaresNoGlobalOverloads);
      out.c = !own;
      out.none = !own && !cpps;
      return out;
    }

    // What the using-declarations of the name in the innermost block that has one, around offset, name: the namespaces, each as it is written
    // before the name, and the library; and where that block ends. False where one names something else, a class's member.
    bool namedByBlocksUsings(const std::string& name, uint32_t offset, std::set<std::string>& found, bool& library, uint32_t* endOfBlock = nullptr) const
    {
      uint32_t blockEnd = UINT32_MAX;
      bool any = false, known = true;
      for (const auto& [at, place] : usingDeclarationPlaces)
      {
        if (!place.inFunction || !place.holdsAt(offset))
          continue;
        const uint32_t first = uint32_t(std::ranges::lower_bound(toks, at, {}, [](const Token& t) { return t.offset; }) - toks.begin());
        for (uint32_t k = first + 2; k + 1 < toks.size() && !toks[k].is(P::Semi); ++k)
        {
          if (toks[k].getKind() != TokenKind::Identifier || spelling(k) != name || !toks[k - 1].is(P::ColonColon) ||
              !(toks[k + 1].is(P::Semi) || toks[k + 1].is(P::Comma)))
            continue;
          const uint32_t end = place.ranges.front().second;
          if (any && end > blockEnd) // (an outer block's, which the inner one's hides)
            continue;
          if (!any || end < blockEnd)
          {
            found.clear();
            library = false;
            known = true;
          }
          any = true;
          blockEnd = end;
          const std::optional<std::string> written = namespaceWrittenBefore(k - 1);
          const std::string space = written && !written->empty() ? namespaceNamedAt(*written, at) : std::string();
          if (stdNameOfUsing(first) == k || (written && (*written == "std" || *written == "::std")))
            library = true;
          else if (written && written->empty())
          {
            if (globalFunctionFiles && globalFunctionFiles->count(name) && unitDeclaresGlobalFunction(name))
              found.insert("::");
            library = library || librarysAtGlobal(name, at).any();
          }
          else if (!space.empty())
            found.insert(space);
          else
            known = false;
        }
      }
      if (endOfBlock)
        *endOfBlock = blockEnd;
      return any && known;
    }
    // Whether a namespace of the program's, as it is written before a name, has the library's functions of the name by a using-declaration of
    // its own (`namespace ceres { using std::sqrt; ... }`), beside those that it declares.
    bool librarysIn(const std::string& written, const std::string& name) const
    {
      const std::string space = written == "::" ? std::string() : written;
      bool library = false;
      auto look = [&](const std::string& s)
      {
        usingDeclarationsIn(s, name, [&](const UsingDeclarationTarget& target, const std::string& of) { library = library || (of.empty() && unitReads(target.file)); });
      };
      look(space);
      for (const std::string& within : inlineNamespacesOf(space))
        look(within);
      return library;
    }
    // Whether a using-directive whose names are found at the level of scope (its ScopeNames key, "" the global one) finds the library's
    // functions of the name for a use at offset: those that the namespace it names, or one that this one's directives name, has by a
    // using-declaration or by a directive of std.
    bool librarysByDirective(const std::string& scope, const std::string& name, uint32_t offset) const
    {
      std::vector<std::string> pending;
      for (const LeakedRange& r : readRanges)
        if (r.begin <= offset && offset < r.end && r.at == scope)
          pending.push_back(r.key);
      for (const DirectiveRange& r : directiveRanges)
        if (r.removed && r.begin <= offset && offset < r.end && r.at == scope)
          pending.push_back(r.key);
      if (scope.empty() && fileScopeDirectives)
        pending.insert(pending.end(), fileScopeDirectives->begin(), fileScopeDirectives->end());
      std::set<std::string> seen;
      while (!pending.empty())
      {
        const std::string space = std::move(pending.back());
        pending.pop_back();
        if (!seen.insert(space).second)
          continue;
        if (librarysIn(space, name) || (headerStdNames && std::any_of(headerStdNames->begin(), headerStdNames->end(), [&](const StdNamesFound& f) { return f.all && f.key == space; })))
          return true;
        if (namespaceDirectives)
          if (auto nominated = namespaceDirectives->find(space); nominated != namespaceDirectives->end())
            std::copy_if(nominated->second.begin(), nominated->second.end(), std::back_inserter(pending), [&](const std::string& next) { return unitReadsDirective(space, next); });
      }
      return false;
    }
    // The functions of the program and of the library that C++ finds together for a name at offset.
    struct BesideLibrarys
    {
      std::set<std::string> found; // the namespaces of the program's, each as it is written before the name: `::`, `math::`
      LibrarysReadings librarys;
    };
    // Those at the first level that has any: the innermost block with a using-declaration of the name, a namespace around it, and the global
    // one. Nothing where C++ finds the ones of one side alone there, something closer, or something else than functions.
    std::optional<BesideLibrarys> foundBesideLibrarys(const std::string& name, uint32_t offset) const
    {
      if (in.c || !functionsNamedAsLibrarys || !functionsNamedAsLibrarys->count(name) || !namespaceNameFiles || !namespaceFunctionDecls || !scopeNames ||
          !inlineNamespaces || !includedInputs || inputIndex >= includedInputs->size())
        return std::nullopt;
      auto holds = [&](const auto& r) { return r.first <= offset && offset < r.second; };
      if (globalNamed(name) || std::any_of(ownStdBlocks.begin(), ownStdBlocks.end(), holds) || declaredCloserThanNamespaces(name, offset, false))
        return std::nullopt;
      BesideLibrarys out;
      bool library = false;
      if (auto block = blockUsingDeclaredNames.find(name); block != blockUsingDeclaredNames.end() && std::any_of(block->second.begin(), block->second.end(), holds))
      {
        if (!namedByBlocksUsings(name, offset, out.found, library))
          return std::nullopt;
      }
      else
      {
        auto look = [&](const std::string& scope)
        {
          out.found = namespacesFoundAt(scope, name, offset, library);
          library = library || librarysByDirective(scope, name, offset);
        };
        for (const std::string& scope : namespacesAround(offset))
          if (out.found.empty() && !library)
            look(scope);
        if (out.found.empty() && !library)
        {
          look(std::string());
          if (!library && !out.found.empty())
            out.librarys = librarysAtGlobal(name, offset);
        }
      }
      library = library || std::any_of(out.found.begin(), out.found.end(), [&](const std::string& space) { return librarysIn(space, name); });
      if (library)
        out.librarys.cpp = true;
      if (out.found.empty() || !out.librarys.any())
        return std::nullopt;
      for (auto it = out.found.begin(); it != out.found.end();) // (an inline namespace's beside those of the one around it, which finds them)
      {
        std::set<std::string> others = out.found;
        others.erase(*it);
        it = foundInOneOf(others, *it) ? out.found.erase(it) : std::next(it);
      }
      if (!std::all_of(out.found.begin(), out.found.end(), [&](const std::string& space) { return hasFunctionsIn(space, name); }))
        return std::nullopt;
      return out;
    }

    // C++'s arithmetic types in the order of its conversions, by typeText's names: 0 for another type, 10 and more a floating one.
    static int arithmeticOrder(std::string_view type)
    {
      static const std::unordered_map<std::string_view, int> order = {
        {"bool", 1}, {"char", 2}, {"signed char", 2}, {"unsigned char", 2}, {"char8_t", 2}, {"short", 3}, {"unsigned short", 3}, {"char16_t", 3},
        {"wchar_t", 3}, {"char32_t", 3}, {"int", 4}, {"unsigned int", 4}, {"long", 5}, {"unsigned long", 5}, {"long long", 6},
        {"unsigned long long", 6}, {"float", 10}, {"double", 11}, {"long double", 12}};
      auto it = order.find(type);
      return it == order.end() ? 0 : it->second;
    }
    // An arithmetic type after the integral promotions ([conv.prom]).
    static std::string promoted(const std::string& type)
    {
      const int order = arithmeticOrder(type);
      return order == 0 || order >= 4 ? type : type == "char32_t" ? "unsigned int" : "int";
    }
    // The bits of C's long where the program is converted for.
    static int longBits() { return convertPlatform != "windows" || convertPredefines.count("__LP64__") ? 64 : 32; }
    // The type of the usual arithmetic conversions of two arithmetic types ([expr.arith.conv]); empty where one is none.
    static std::string commonArithmetic(const std::string& x, const std::string& y)
    {
      if (!arithmeticOrder(x) || !arithmeticOrder(y))
        return {};
      if (arithmeticOrder(x) >= 10 || arithmeticOrder(y) >= 10)
        return arithmeticOrder(x) >= arithmeticOrder(y) ? x : y;
      const std::string a = promoted(x), b = promoted(y);
      auto isUnsigned = [](const std::string& t) { return t.compare(0, 9, "unsigned ") == 0; };
      if (isUnsigned(a) == isUnsigned(b))
        return arithmeticOrder(a) >= arithmeticOrder(b) ? a : b;
      const std::string& u = isUnsigned(a) ? a : b;
      const std::string& s = isUnsigned(a) ? b : a;
      if (arithmeticOrder(u) >= arithmeticOrder(s))
        return u;
      const int bits = u == "unsigned int" ? 32 : u == "unsigned long" ? longBits() : 64;
      return bits < (s == "long" ? longBits() : 64) ? s : "unsigned " + s;
    }
    // Whether a declaration is a template or stands in one.
    static bool inTemplate(const Decl* d)
    {
      for (; d; d = d->parent)
        if (d->isTemplate || !d->templateParams.empty())
          return true;
      return false;
    }
    // Whether a name is that of one of std's classes that convert to no number, pointer or enumeration by themselves.
    static bool plainClassOfStd(std::string_view name)
    {
      static const std::set<std::string_view> classes = {
        "any", "array", "basic_string", "basic_string_view", "bitset", "complex", "deque", "forward_list", "fstream", "function", "ifstream",
        "initializer_list", "istream", "istringstream", "list", "map", "multimap", "multiset", "ofstream", "optional", "ostream", "ostringstream",
        "pair", "priority_queue", "queue", "set", "shared_ptr", "span", "stack", "string", "string_view", "stringstream", "thread", "tuple",
        "u16string", "u32string", "unique_ptr", "unordered_map", "unordered_multimap", "unordered_multiset", "unordered_set", "variant", "vector",
        "weak_ptr", "wstring", "wstring_view"};
      return classes.count(name) != 0;
    }
    // A type's name in C++, one for each type, without its const and its reference: an arithmetic one's (`unsigned int`; int64_t's by the
    // platform), a class's of the program (`::lib::Vec<float>`), an enumeration's (`enum ::Mode`, `enum : ::Mode` with its underlying type
    // written, `enum class ::Mode`), one of std's plain classes (`std::vector<int>`), and `*` after what a pointer points to or an array holds.
    // Empty where the declarations that the translation unit has do not say it: a template's parameter, a placeholder, another library's.
    std::string typeText(const Type* type, int depth = 0) const
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType  ? static_cast<const ConstType*>(type)->inner
               : type->kind == NodeKind::LRefType ? static_cast<const LRefType*>(type)->referenced
                                                  : static_cast<const RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return {};
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* b = static_cast<const BuiltinType*>(type);
        const std::string sign = b->isUnsigned || b->keyword == Kw::unsigned_ ? "unsigned " : "";
        switch (b->keyword)
        {
          case Kw::char_: return b->isSigned ? "signed char" : sign + "char";
          case Kw::short_: return sign + "short";
          case Kw::int_: case Kw::signed_: case Kw::unsigned_: return sign + (b->longCount == 0 ? "int" : b->longCount == 1 ? "long" : "long long");
          case Kw::long_: return sign + (b->longCount < 2 ? "long" : "long long");
          case Kw::double_: return b->longCount ? "long double" : "double";
          case Kw::bool_: case Kw::float_: case Kw::wchar_t_: case Kw::char8_t_: case Kw::char16_t_: case Kw::char32_t_: case Kw::void_:
            return std::string(keywordSpelling(b->keyword));
          default: return {};
        }
      }
      if (type->kind == NodeKind::PointerType || type->kind == NodeKind::ArrayType)
      {
        const Type* of = type->kind == NodeKind::PointerType ? static_cast<const PointerType*>(type)->pointee : static_cast<const ArrayType*>(type)->element;
        const std::string text = typeText(of, depth + 1);
        return text.empty() ? text : (of->kind == NodeKind::ConstType ? "const " : "") + text + "*";
      }
      if (type->kind != NodeKind::NamedType)
        return {};
      auto* named = static_cast<const NamedType*>(type);
      const QualifiedName& name = named->name;
      if (name.empty() || name.typeQualifier || std::any_of(name.parts.begin(), name.parts.end(), [](const NamePart& p) { return p.symbol == UINT32_MAX; }))
        return {};
      std::string arguments;
      for (const Node* a : name.last().templateArgs)
      {
        const Type* argument = a && a->kind <= NodeKind::PackType ? static_cast<const Type*>(a) : nullptr;
        const std::string text = typeText(argument, depth + 1);
        if (text.empty() || argument->kind == NodeKind::LRefType || argument->kind == NodeKind::RRefType)
          return {};
        arguments += (arguments.empty() ? "<" : ", ") + std::string(argument->kind == NodeKind::ConstType ? "const " : "") + text;
      }
      arguments += arguments.empty() ? "" : ">";
      const std::string_view last = symbols.name(name.last().symbol);
      if (plainClassOfStd(last) && namesStdType(named, {last}))
        return "std::" + std::string(last) + arguments;
      if (Decl* d = global.throughUsing(named->resolved))
      {
        if (!unitHas(d))
          return {};
        if (d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)))
          return inTemplate(d) ? std::string()
                               : typeText(d->kind == NodeKind::UsingAliasDecl ? static_cast<UsingAliasDecl*>(d)->type : static_cast<VariableDecl*>(d)->type, depth + 1);
        // (a class template's name alone is the instance around it, or one that the arguments of a construction say)
        if ((d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl) || inTemplate(d->parent) || (d->isTemplate || !d->templateParams.empty()) == arguments.empty())
          return {};
        const std::string written = "::" + global.qualifiedName(d) + arguments;
        if (d->kind == NodeKind::ClassDecl)
          return written;
        return (static_cast<EnumDecl*>(d)->isClass ? "enum class " : static_cast<EnumDecl*>(d)->underlying ? "enum : " : "enum ") + written;
      }
      if ((name.parts.size() == 1 || (name.parts.size() == 2 && symbols.name(name.parts[0].symbol) == "std")) && arguments.empty())
      {
        static const std::unordered_map<std::string_view, std::string_view> exact = {
          {"int8_t", "signed char"}, {"uint8_t", "unsigned char"}, {"int16_t", "short"}, {"uint16_t", "unsigned short"}, {"int32_t", "int"}, {"uint32_t", "unsigned int"}};
        if (auto it = exact.find(last); it != exact.end())
          return std::string(it->second);
        // (64 bits: a long where C has one, but for macOS's int64_t)
        const bool ofLong = longBits() == 64;
        if (last == "int64_t" || last == "uint64_t")
          return std::string(last[0] == 'u' ? "unsigned " : "") + (ofLong && convertPlatform != "mac" ? "long" : "long long");
        if (last == "size_t" || last == "uintptr_t" || last == "uintmax_t")
          return ofLong ? "unsigned long" : "unsigned long long";
        if (last == "ptrdiff_t" || last == "intptr_t" || last == "intmax_t")
          return ofLong ? "long" : "long long";
      }
      return {};
    }
    // A literal's type ([lex.icon], [lex.fcon], [lex.ccon], [lex.string]), as typeText has it; empty for a literal of the program's.
    std::string literalTypeText(const LiteralExpr* e) const
    {
      if (e->literalKind == TokenKind::Keyword)
        return e->keyword == Kw::true_ || e->keyword == Kw::false_ ? "bool" : e->keyword == Kw::nullptr_ ? "nullptr_t" : "";
      if (e->token >= toks.size())
        return {};
      std::string s(spelling(e->token));
      if (e->literalKind == TokenKind::String)
        return s.size() < 2 || s.back() != '"' ? "" : s[0] == '"' || s[0] == 'R' ? "const char*" : s[0] == 'L' ? "const wchar_t*" : "";
      if (e->literalKind == TokenKind::Char)
        return s.size() < 3 || s.back() != '\'' ? "" : s[0] == 'L' ? "wchar_t" : s[0] != '\'' ? "" : s.size() == 3 || s[1] == '\\' ? "char" : "int";
      if (e->literalKind != TokenKind::Number)
        return {};
      s.erase(std::remove(s.begin(), s.end(), '\''), s.end());
      const char prefix = s.size() > 1 && s[0] == '0' ? char(tolower((unsigned char)s[1])) : '\0';
      const bool hexadecimal = prefix == 'x', binary = prefix == 'b', decimal = s[0] != '0';
      if (s.find_first_of(hexadecimal ? ".pP" : binary ? "" : ".eE") != std::string::npos)
      {
        const char last = char(tolower((unsigned char)s.back()));
        return isdigit((unsigned char)last) || last == '.' ? "double" : last == 'f' ? "float" : last == 'l' ? "long double" : "";
      }
      size_t end = hexadecimal || binary ? 2 : 0;
      while (end < s.size() && (hexadecimal ? isxdigit((unsigned char)s[end]) : isdigit((unsigned char)s[end])))
        ++end;
      bool isUnsigned = false;
      int longs = 0;
      for (size_t k = end; k < s.size(); ++k)
        if (const char c = char(tolower((unsigned char)s[k])); c == 'u')
          isUnsigned = true;
        else if (c == 'l')
          ++longs;
        else
          return {};
      const unsigned long long value = strtoull(s.substr(binary ? 2 : 0, end - (binary ? 2 : 0)).c_str(), nullptr, binary ? 2 : hexadecimal ? 16 : decimal ? 10 : 8);
      static const char* const names[] = {"int", "long", "long long"};
      for (int k = longs; k < 3; ++k)
      {
        const int bits = k == 0 ? 32 : k == 1 ? longBits() : 64;
        if (!isUnsigned && value >> (bits - 1) == 0)
          return names[k];
        if ((isUnsigned || !decimal) && (bits == 64 || value >> bits == 0))
          return std::string("unsigned ") + names[k];
      }
      return {};
    }
    // A call's argument as far as the declarations tell it.
    struct KnownValue
    {
      std::string type;        // (typeText)
      const Decl* of = nullptr; // its class, of the program's
      bool variable = false;   // a variable by its name, which a reference binds, and no const one
    };
    KnownValue knownValueOf(const Type* type) const
    {
      const Decl* of = namedTypeDecl(type);
      return {typeText(type), of && of->kind == NodeKind::ClassDecl ? of : nullptr, false};
    }
    // Of a variable, a parameter or a member: its type's, `auto`'s that of what it is made from.
    KnownValue knownValueOf(Decl* d, int depth)
    {
      if (!d || !unitHas(d) || depth > 16 || (d->kind != NodeKind::ParamDecl && (d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef))))
        return {};
      const Type* type = d->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(d)->type : static_cast<VariableDecl*>(d)->type;
      bool constant = (d->flags & DF_Constexpr) != 0;
      const Type* t = type;
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
      {
        constant = constant || t->kind == NodeKind::ConstType;
        t = t->kind == NodeKind::ConstType  ? static_cast<const ConstType*>(t)->inner
            : t->kind == NodeKind::LRefType ? static_cast<const LRefType*>(t)->referenced
                                            : static_cast<const RRefType*>(t)->referenced;
      }
      KnownValue out;
      if (t && t->kind == NodeKind::AutoType)
      {
        if (rangeForRanges.count(d))
          out = knownValueOf(typeOfDecl(d, 0).type);
        else if (Expr* init = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->init : nullptr)
          out = knownValueOf(init, depth + 1);
      }
      else
        out = knownValueOf(type);
      out.variable = !constant;
      return out;
    }
    // What a call of f gives, where every function of its name in its class or namespace gives the same.
    KnownValue knownResultOf(const FunctionDecl* f) const
    {
      std::vector<const FunctionDecl*> all;
      if (const Decl* owner = global.owningClass(const_cast<FunctionDecl*>(f)))
      {
        if (owner->kind == NodeKind::ClassDecl)
          for (const Decl* m : static_cast<const ClassDecl*>(owner)->members)
            if (auto* g = static_cast<const FunctionDecl*>(m); m && m->kind == NodeKind::FunctionDecl && !g->name.empty() && g->name.last().special == 0 &&
                                                               g->name.last().symbol == f->name.last().symbol)
              all.push_back(g);
      }
      else if (auto functions = namespaceFunctionDecls->find(global.qualifiedName(const_cast<FunctionDecl*>(f))); functions != namespaceFunctionDecls->end())
        for (const FunctionDecl* g : functions->second)
          if (unitHas(g))
            all.push_back(g);
      KnownValue out;
      for (const FunctionDecl* g : all)
      {
        const KnownValue result = inTemplate(g) ? KnownValue() : knownValueOf(g->trailingReturn ? g->trailingReturn : g->returnType);
        if (result.type.empty() || (!out.type.empty() && out.type != result.type))
          return {};
        out = result;
      }
      return out;
    }
    KnownValue knownValueOf(Expr* e, int depth)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 16)
        return {};
      auto arithmetic = [](const std::string& type) { return arithmeticOrder(type) != 0; };
      auto integer = [](const std::string& type) { return arithmeticOrder(type) != 0 && arithmeticOrder(type) < 10; };
      auto pointer = [](const std::string& type) { return !type.empty() && type.back() == '*'; };
      auto pointee = [](const std::string& type) { return type.compare(0, 6, "const ") == 0 ? type.substr(6, type.size() - 7) : type.substr(0, type.size() - 1); };
      auto value = [](std::string type) { return KnownValue{std::move(type), nullptr, false}; };
      switch (e->kind)
      {
        case NodeKind::LiteralExpr: return value(literalTypeText(static_cast<LiteralExpr*>(e)));
        case NodeKind::NameExpr:
        {
          Decl* d = global.throughUsing(static_cast<NameExpr*>(e)->resolved);
          if (d && d->kind == NodeKind::EnumeratorDecl && unitHas(d) && d->parent && d->parent->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d->parent)->name.empty() &&
              !inTemplate(d))
            return value((static_cast<EnumDecl*>(d->parent)->isClass ? "enum class ::" : static_cast<EnumDecl*>(d->parent)->underlying ? "enum : ::" : "enum ::") +
                         global.qualifiedName(d->parent));
          return knownValueOf(d, depth + 1);
        }
        case NodeKind::MemberExpr:
        {
          Decl* d = static_cast<MemberExpr*>(e)->resolved;
          KnownValue out = d ? knownValueOf(d, depth + 1) : knownValueOf(typeOfExpr(e, 0).type);
          out.variable = false; // (its object may be const)
          return out;
        }
        case NodeKind::IndexExpr:
        {
          auto* index = static_cast<IndexExpr*>(e);
          const KnownValue base = knownValueOf(index->base, depth + 1);
          if (pointer(base.type))
            return value(pointee(base.type));
          return base.type.compare(0, 5, "std::") == 0 && base.type != "std::vector<bool>" ? knownValueOf(typeOfExpr(e, 0).type) : KnownValue();
        }
        case NodeKind::CastExpr: return knownValueOf(static_cast<CastExpr*>(e)->type);
        case NodeKind::NamedCastExpr: return knownValueOf(static_cast<NamedCastExpr*>(e)->type);
        case NodeKind::FunctionalCastExpr: return knownValueOf(static_cast<FunctionalCastExpr*>(e)->type);
        case NodeKind::SizeofExpr:
        {
          const Kw of = static_cast<SizeofExpr*>(e)->sizeofKind;
          return value(of != Kw::sizeof_ && of != Kw::alignof_ ? "" : longBits() == 64 ? "unsigned long" : "unsigned long long");
        }
        case NodeKind::CallExpr:
        {
          Expr* callee = static_cast<CallExpr*>(e)->callee;
          Decl* d = callee && callee->kind == NodeKind::NameExpr     ? global.throughUsing(static_cast<NameExpr*>(callee)->resolved)
                    : callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved
                                                                     : nullptr;
          if (!d || !unitHas(d))
            return {};
          if (d->kind == NodeKind::FunctionDecl)
            return knownResultOf(static_cast<FunctionDecl*>(d));
          if (callee->kind != NodeKind::NameExpr || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl && d->kind != NodeKind::UsingAliasDecl &&
                                                     !(d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
            return {};
          NamedType made{}; // (`Vec(1)`, a call of a type's name)
          made.kind = NodeKind::NamedType;
          made.name = static_cast<NameExpr*>(callee)->name;
          made.resolved = d;
          return knownValueOf(&made);
        }
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          const KnownValue of = u->isKeyword ? KnownValue() : knownValueOf(u->operand, depth + 1);
          switch (u->isKeyword ? P::Count : P(u->op))
          {
            case P::Plus: case P::Minus: return value(arithmetic(of.type) ? promoted(of.type) : "");
            case P::Tilde: return value(integer(of.type) ? promoted(of.type) : "");
            case P::Bang: return value(arithmetic(of.type) || pointer(of.type) ? "bool" : "");
            case P::PlusPlus: case P::MinusMinus: return value(arithmetic(of.type) || pointer(of.type) ? of.type : "");
            case P::Star: return pointer(of.type) ? value(pointee(of.type)) : KnownValue();
            case P::Amp: return value(of.type.empty() || !of.variable ? "" : of.type + "*");
            default: return {};
          }
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          if (b->isKeyword)
            return {};
          const KnownValue l = knownValueOf(b->lhs, depth + 1), r = knownValueOf(b->rhs, depth + 1);
          const bool numbers = arithmetic(l.type) && arithmetic(r.type);
          switch (P(b->op))
          {
            case P::Comma: return l.type.empty() || l.of || !(arithmetic(l.type) || pointer(l.type)) ? KnownValue() : r;
            case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign: case P::AmpAssign:
            case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
              return value(arithmetic(l.type) || pointer(l.type) ? l.type : "");
            case P::EqEq: case P::NotEq: case P::Less: case P::Greater: case P::LessEq: case P::GreaterEq: case P::AndAnd: case P::OrOr:
              return value(numbers || (pointer(l.type) && pointer(r.type)) ? "bool" : "");
            case P::Shl: case P::Shr: return value(integer(l.type) && integer(r.type) ? promoted(l.type) : "");
            case P::Plus:
              if (pointer(l.type) != pointer(r.type) && (integer(l.type) || integer(r.type)))
                return value(pointer(l.type) ? l.type : r.type);
              return value(commonArithmetic(l.type, r.type));
            case P::Minus:
              if (pointer(l.type) && integer(r.type))
                return value(l.type);
              return value(commonArithmetic(l.type, r.type));
            case P::Star: case P::Slash: return value(commonArithmetic(l.type, r.type));
            case P::Percent: case P::Amp: case P::Pipe: case P::Caret:
              return value(integer(l.type) && integer(r.type) ? commonArithmetic(l.type, r.type) : "");
            default: return {};
          }
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(e);
          KnownValue a = knownValueOf(c->then, depth + 1);
          const KnownValue b = knownValueOf(c->else_, depth + 1);
          a.variable = false;
          return !a.type.empty() && a.type == b.type ? a : value(commonArithmetic(a.type, b.type));
        }
        default: return {};
      }
    }

    // How a parameter takes an argument ([over.best.ics]), the better the smaller.
    enum class Fit : uint8_t { Itself, Promoted, Converted, Users, None, Unknown }; // (Users: by a conversion that a class declares, if there is one)
    static Fit fitOf(const std::string& to, const std::string& from)
    {
      if (to.empty() || from.empty())
        return Fit::Unknown;
      if (to == from)
        return Fit::Itself;
      const bool toNumber = arithmeticOrder(to) != 0, fromNumber = arithmeticOrder(from) != 0;
      if (toNumber && fromNumber)
        return promoted(from) == to || (from == "float" && to == "double") ? Fit::Promoted : Fit::Converted;
      const bool toPointer = to.back() == '*', fromPointer = from.back() == '*' || from == "nullptr_t";
      if (toPointer && fromPointer)
        return from == "nullptr_t" || to == "const void*" || (to == "void*" && from.compare(0, 6, "const ") != 0) ? Fit::Converted
               : to == "const " + from                                                                            ? Fit::Itself
                                                                                                                  : Fit::Unknown;
      if (fromPointer && toNumber)
        return to == "bool" ? Fit::Converted : Fit::None;
      if (toPointer && fromNumber)
        return from == "int" ? Fit::Unknown : Fit::None; // (the literal 0 is a null pointer)
      const bool toEnumeration = to.compare(0, 5, "enum ") == 0, fromEnumeration = from.compare(0, 5, "enum ") == 0;
      if ((toEnumeration && (fromNumber || fromPointer || fromEnumeration)) || (fromEnumeration && toPointer))
        return Fit::None;
      if (fromEnumeration && toNumber)
        return from.compare(0, 11, "enum class ") == 0 ? Fit::None : from.compare(0, 7, "enum : ") == 0 ? Fit::Unknown : to == "int" ? Fit::Promoted : Fit::Converted;
      const bool toClass = !toNumber && !toPointer && !toEnumeration, fromClass = !fromNumber && !fromPointer && !fromEnumeration;
      if (fromClass && !toClass && from.compare(0, 5, "std::") == 0) // (plainClassOfStd)
        return Fit::None;
      return toClass && fromClass ? Fit::Unknown : Fit::Users; // (a base class, or a conversion of either)
    }
    // Whether a class converts to other types than itself: by a conversion function of its own, or perhaps by one of its bases.
    static bool convertsToOthers(const Decl* c)
    {
      auto* of = static_cast<const ClassDecl*>(c);
      return !of->isDefinition || !of->bases.empty() || std::any_of(of->members.begin(), of->members.end(), [](const Decl* m)
             { return m && m->kind == NodeKind::FunctionDecl && !static_cast<const FunctionDecl*>(m)->name.empty() && static_cast<const FunctionDecl*>(m)->name.last().special == 3; });
    }
    // Whether a class can be made of a value of another type without its name: by a constructor of one argument that is not explicit.
    static bool madeOfOthers(const Decl* c)
    {
      auto* of = static_cast<const ClassDecl*>(c);
      return !of->isDefinition || std::any_of(of->members.begin(), of->members.end(), [&](const Decl* m)
      {
        if (!m || m->kind == NodeKind::UsingNameDecl)
          return m != nullptr; // (a base's constructors, perhaps)
        auto* f = static_cast<const FunctionDecl*>(m);
        if (m->kind != NodeKind::FunctionDecl || f->returnType || (f->flags & (DF_Explicit | DF_Destructor)) || f->name.empty() || f->name.last().special != 0 || f->params.empty())
          return false;
        return std::none_of(f->params.begin() + 1, f->params.end(), [](const Decl* p) { return !static_cast<const ParamDecl*>(p)->defaultValue && !static_cast<const ParamDecl*>(p)->isPack; });
      });
    }
    // How a function takes a call's arguments.
    struct CallFit
    {
      bool viable = true, known = true; // whether it takes them at all; whether the conversion knows how (else it may take them)
      bool isTemplate = false, ambiguous = false; // (ambiguous: several overloads of it alike)
      std::vector<Fit> fits;

      bool byUsers() const { return std::find(this->fits.begin(), this->fits.end(), Fit::Users) != this->fits.end(); }
      void judge()
      {
        this->viable = this->viable && std::find(this->fits.begin(), this->fits.end(), Fit::None) == this->fits.end();
        this->known = this->known && std::find(this->fits.begin(), this->fits.end(), Fit::Unknown) == this->fits.end();
      }
    };
    // A function's of the program. A template is known where each of its parameters is one of types alone, unconstrained, and each
    // argument's type is one of them or none has a part in it.
    CallFit programsFit(const FunctionDecl* f, const std::vector<KnownValue>& arguments, bool templateArguments) const
    {
      CallFit out;
      out.isTemplate = f->isTemplate || !f->templateParams.empty();
      auto needed = [](const Decl* p) { return p->kind == NodeKind::ParamDecl && !static_cast<const ParamDecl*>(p)->defaultValue && !static_cast<const ParamDecl*>(p)->isPack; };
      const bool pack = std::any_of(f->params.begin(), f->params.end(), [](const Decl* p) { return p->kind == NodeKind::ParamDecl && static_cast<const ParamDecl*>(p)->isPack; });
      const size_t least = std::count_if(f->params.begin(), f->params.end(), needed);
      out.viable = least <= arguments.size() && (arguments.size() <= f->params.size() || pack || (f->flags & DF_Variadic)) && (out.isTemplate || !templateArguments);
      if (!out.viable)
        return out;
      auto parameterOf = [&](const Type* t) -> const Decl* // (the function's own that the type is)
      {
        const Decl* d = t && t->kind == NodeKind::NamedType ? global.throughUsing(static_cast<const NamedType*>(t)->resolved) : nullptr;
        return d && std::find(f->templateParams.begin(), f->templateParams.end(), d) != f->templateParams.end() ? d : nullptr;
      };
      auto bare = [](const Type* t)
      {
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
          t = t->kind == NodeKind::ConstType  ? static_cast<const ConstType*>(t)->inner
              : t->kind == NodeKind::LRefType ? static_cast<const LRefType*>(t)->referenced
                                              : static_cast<const RRefType*>(t)->referenced;
        return t;
      };
      if (out.isTemplate)
      {
        auto plain = [](const Decl* p)
        {
          auto* t = static_cast<const TemplateParamDecl*>(p);
          return p->kind == NodeKind::TemplateParamDecl && t->isType && !t->isPack && !t->valueType && !t->defaultArg && t->innerParams.empty();
        };
        const Type* result = bare(f->trailingReturn ? f->trailingReturn : f->returnType);
        out.known = !templateArguments && !f->requiresClause && std::all_of(f->templateParams.begin(), f->templateParams.end(), plain) && result &&
                    (result->kind == NodeKind::AutoType || parameterOf(result) || !typeText(result).empty());
      }
      if (pack || arguments.size() > f->params.size())
        out.known = false;
      std::map<const Decl*, std::string> deduced;
      for (size_t k = 0; k < arguments.size() && out.known; ++k)
      {
        const KnownValue& a = arguments[k];
        const Type* type = f->params[k]->kind == NodeKind::ParamDecl ? static_cast<const ParamDecl*>(f->params[k])->type : nullptr;
        // (`T&`, which binds a variable of the type itself alone, and `T&&`, which binds none)
        const bool reference = type && type->kind == NodeKind::LRefType && static_cast<const LRefType*>(type)->referenced->kind != NodeKind::ConstType;
        const bool temporary = type && type->kind == NodeKind::RRefType;
        const Type* of = bare(type);
        Fit fit = Fit::Unknown;
        if (of && of->kind == NodeKind::AutoType)
          fit = reference && !a.variable ? Fit::Unknown : Fit::Itself, out.isTemplate = true;
        else if (const Decl* parameter = parameterOf(of))
        {
          auto [had, first] = deduced.emplace(parameter, a.type);
          fit = (reference && !a.variable) || (a.type.empty() && arguments.size() > 1) ? Fit::Unknown : first || had->second == a.type ? Fit::Itself : Fit::None;
        }
        else
        {
          fit = fitOf(typeText(of), a.type);
          if (const Decl* c = namedTypeDecl(of); fit == Fit::Users && ((a.of && !convertsToOthers(a.of)) || (c && c->kind == NodeKind::ClassDecl && !madeOfOthers(c))))
            fit = a.of && c && c->kind == NodeKind::ClassDecl ? Fit::Unknown : Fit::None;
          if (reference && fit != Fit::Unknown)
            fit = fit != Fit::Itself ? Fit::None : a.variable ? fit : Fit::Unknown;
          if (temporary && fit == Fit::Itself && a.variable)
            fit = Fit::None;
        }
        out.fits.push_back(fit);
      }
      out.judge();
      return out;
    }
    // The library's: C's function's, or with cpp that of C++'s overloads that takes them best.
    CallFit librarysFit(const LibrarysFunction& function, bool cpp, const std::vector<KnownValue>& arguments, bool templateArguments) const
    {
      using Takes = LibrarysFunction::Takes;
      CallFit out;
      out.viable = function.least <= arguments.size() && arguments.size() <= function.most && (cpp || !templateArguments);
      out.known = !templateArguments;
      auto each = [&](const std::string& parameter)
      {
        for (const KnownValue& a : arguments)
        {
          const Fit fit = fitOf(parameter, a.type);
          out.fits.push_back(fit == Fit::Users && a.of && !convertsToOthers(a.of) ? Fit::None : fit);
        }
      };
      const bool numbers = !arguments.empty() && std::all_of(arguments.begin(), arguments.end(), [](const KnownValue& a) { return arithmeticOrder(a.type) != 0; });
      const std::string first = arguments.empty() ? std::string() : arguments[0].type;
      const bool alike = std::all_of(arguments.begin(), arguments.end(), [&](const KnownValue& a) { return !a.type.empty() && a.type == first; });
      switch (function.takes)
      {
        case Takes::Other: out.known = false; break;
        case Takes::Character: each("int"); break;
        case Takes::Floating:
          if (cpp && numbers)
          {
            out.fits.assign(arguments.size(), Fit::Itself);
            out.isTemplate = !alike || arithmeticOrder(first) < 10; // (the integers' and the mixed ones')
          }
          else
          {
            each("double");
            out.ambiguous = cpp;
          }
          break;
        case Takes::Abs:
          if (cpp && numbers && (arithmeticOrder(first) >= 5 || first == "unsigned int"))
          {
            out.ambiguous = first.compare(0, 9, "unsigned ") == 0;
            out.fits.assign(arguments.size(), out.ambiguous ? Fit::Converted : Fit::Itself);
          }
          else
            each("int");
          break;
        case Takes::Same:
          out.isTemplate = true;
          if (arguments.size() == 2 && !first.empty() && !arguments[1].type.empty())
          {
            out.viable = alike;
            out.fits.assign(2, Fit::Itself);
          }
          else
            out.known = false;
          break;
      }
      if (out.viable)
        out.judge();
      return out;
    }
    // Whose function C++ calls where the program's, own, and the library's are one overload set ([over.match.best.general] 2). Either: the
    // conversion does not know; Neither: the call is an error, so this is not what the library has where the program compiles.
    enum class Whose : uint8_t { Programs, Librarys, Either, Neither };
    static Whose whoseCall(const std::vector<CallFit>& own, const CallFit& librarys)
    {
      bool any = false, known = true, neither = librarys.ambiguous;
      for (const CallFit& f : own)
      {
        any = any || f.viable;
        known = known && (!f.viable || f.known);
        // (no function takes the arguments better, and one of the library's that takes them as well makes the call an error)
        if (f.viable && f.known && !f.isTemplate && std::all_of(f.fits.begin(), f.fits.end(), [](Fit fit) { return fit == Fit::Itself; }))
          return Whose::Programs;
      }
      if (!librarys.viable || !any)
        return any ? Whose::Programs : librarys.viable ? Whose::Librarys : Whose::Neither;
      if (!librarys.known)
        return Whose::Either;
      for (const CallFit& f : own)
      {
        if (!f.viable || !f.known)
          continue;
        bool better = false, worse = false;
        for (size_t k = 0; k < f.fits.size() && k < librarys.fits.size(); ++k)
        {
          better = better || f.fits[k] < librarys.fits[k];
          worse = worse || librarys.fits[k] < f.fits[k];
        }
        if (!better && !worse && f.isTemplate != librarys.isTemplate)
          (librarys.isTemplate ? better : worse) = true;
        const bool sure = !f.byUsers() && !librarys.byUsers(); // (a conversion that a class may have makes one that it may not take)
        if (better && !worse && sure)
          return Whose::Programs;
        if (better || !worse)
        {
          neither = true;
          known = known && sure;
        }
      }
      return !known ? Whose::Either : neither ? Whose::Neither : Whose::Librarys;
    }
    // Whose function a call calls, by its arguments: functions, the program's of the name that C++ finds for it, or the library's. asWritten:
    // the program's are its global ones, which kpp finds beside C's as they are written; own: one of them is the file's own.
    Whose whoseCallIs(const CallExpr& call, const std::string& name, const std::vector<const FunctionDecl*>& functions, const BesideLibrarys& beside, bool asWritten, bool own)
    {
      static const LibrarysFunction unknown;
      const LibrarysFunction* function = librarysFunction(name);
      const LibrarysFunction& librarys = function ? *function : unknown;
      const bool templateArguments = static_cast<const NameExpr*>(call.callee)->name.last().hasTemplateArgs;
      std::vector<KnownValue> arguments;
      bool expands = false;
      for (Expr* a : call.args)
      {
        arguments.push_back(knownValueOf(a, 0));
        expands = expands || !a || (a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword && P(static_cast<UnaryExpr*>(a)->op) == P::Ellipsis);
      }
      std::vector<CallFit> fits;
      for (const FunctionDecl* f : functions)
        fits.push_back(programsFit(f, arguments, templateArguments));
      if (fits.empty()) // (a macro's)
        fits.push_back({true, false, false, false, {}});
      std::optional<Whose> all; // (what each thing that the library may have there makes of it)
      bool one = true;
      auto read = [&](Whose w)
      {
        one = one && (w == Whose::Neither || !all || *all == w);
        all = w == Whose::Neither ? all : w;
      };
      const bool inC = !cStandardHeaderOf(name).empty();
      const CallFit ofC = librarysFit(librarys, false, arguments, templateArguments);
      if (beside.librarys.none)
        read(whoseCall(fits, CallFit{false, true, false, false, {}}));
      if (beside.librarys.c || (asWritten && inC && beside.librarys.none))
        read(whoseCall(fits, ofC));
      if (beside.librarys.cpp)
        read(whoseCall(fits, librarysFit(librarys, true, arguments, templateArguments)));
      const Whose whose = expands || !all || !one ? Whose::Either : *all;
      if (whose == Whose::Librarys && asWritten && !own && inC && ofC.viable && ofC.known && std::all_of(ofC.fits.begin(), ofC.fits.end(), [](Fit f) { return f == Fit::Itself; }))
        return Whose::Programs; // (C's, which kpp finds beside the program's as it is written)
      return whose;
    }
    // The same for the bare name at token i, a call's or another use.
    Whose whoseNameIs(uint32_t i, const std::string& name, const std::vector<const FunctionDecl*>& functions, const BesideLibrarys& beside, bool asWritten, bool own)
    {
      const auto call = bareCallAt.find(i);
      const Whose whose = call == bareCallAt.end() ? Whose::Either : whoseCallIs(*call->second, name, functions, beside, asWritten, own);
      return whose == Whose::Librarys && anotherByArgument(name, i, beside.found, false) ? Whose::Either : whose;
    }
    // Whether a namespace's `using std::NAME;` at offset stays for the use of the name at token i: one in no block, where using-declarations could
    // name both, that C++ takes for the library's functions and those of this namespace together (absl's traits,
    // `using std::swap; void swap(); template<class T> using Swapped = decltype(swap(std::declval<T&>(), std::declval<T&>()));`).
    bool keepsNamespacesUsing(const std::string& name, uint32_t offset, uint32_t i)
    {
      const std::string space = namespaceAround(offset);
      if (space.empty() || blockForUsing(name, toks[i].offset))
        return false;
      const std::optional<BesideLibrarys> beside = foundBesideLibrarys(name, toks[i].offset);
      if (!beside || !beside->librarys.cpp || beside->librarys.none || beside->found.size() != 1 || *beside->found.begin() != space)
        return false;
      const Whose whose = whoseNameIs(i, name, functionsFoundIn(space, name, toks[i].offset), *beside, false, false);
      return whose != Whose::Programs && whose != Whose::Librarys;
    }
    // Writes the bare name at token i, of functions, where C++ finds the program's beside the library's (foundBesideLibrarys): a call of the
    // library's with its name in kpp, and one of the program's as any other name, programs. Where the arguments decide it, or a function's
    // name is no call's, both are named by using-declarations in the block of the use, and the name stays as it is written. An error where that
    // is in no block, or where the conversion does not know whether the library's is found at all. True: the token is written.
    bool writeBesideLibrarys(uint32_t i, bool& programs)
    {
      const std::string name(spelling(i));
      const uint32_t offset = toks[i].offset;
      const std::optional<BesideLibrarys> beside = foundBesideLibrarys(name, offset);
      if (!beside)
        return false;
      std::vector<const FunctionDecl*> functions;
      for (const std::string& space : beside->found)
        for (const FunctionDecl* f : functionsFoundIn(space, name, offset))
          functions.push_back(f);
      // (kpp finds the program's global functions and C's together, as they are written, but not where C's takes the call better than one of
      // the file's own, private in kpp, nor where that one has the file's name after its own)
      const bool renamed = renamedBesideLibrarys(name, *beside), asWritten = !renamed && beside->found.size() == 1 && beside->found.count("::");
      const bool own = std::any_of(functions.begin(), functions.end(), [&](const FunctionDecl* f) { return f->file == in.parsed && ((f->flags & DF_Static) || inUnnamedNamespace(f)); });
      if (asWritten && !own && !beside->librarys.cpp)
        return false;
      Whose whose = whoseNameIs(i, name, functions, *beside, asWritten, own);
      if (whose == Whose::Either && asWritten && (beside->librarys.c || beside->librarys.none))
        whose = Whose::Programs;
      if (whose == Whose::Programs)
      {
        programs = true;
        return false;
      }
      const std::string written = librarysNameOf(name, cRemoveAt(i));
      // (a global one in kpp finds the functions that a private using-declaration has there too: writeDirectiveFunctions)
      if (written.compare(0, 2, "::") != 0)
        directiveNamesQualified.insert(offset);
      if (whose == Whose::Librarys)
      {
        replace(toks[i].offset, toks[i].length, written);
        counts.add("calls of the library's functions that C++ finds beside the program's of their name written as the library's");
        return true;
      }
      if (nameBesideLibrarys(name, offset, *beside, written))
        keepBare(i);
      return true;
    }
    // The namespace, by its ScopeNames key, whose functions of the name C++ finds together with the library's for a name written with a namespace
    // of the program's before it: that one's, or those that a using-declaration in it names (`using lib::max;`), where one of the two has the
    // library's by a using-declaration too ([namespace.qual] 2). Empty for any other name.
    std::string qualifiedBesideLibrarys(const std::string& qualifier, const std::string& name, uint32_t offset, bool global) const
    {
      if (in.c || qualifier.empty() || qualifier == "std" || !functionsNamedAsLibrarys || !functionsNamedAsLibrarys->count(name) || !namespaceFunctionDecls ||
          !scopeNames || !inlineNamespaces || !includedInputs)
        return {};
      std::string space = global ? qualifier + "::" : namespaceNamedAt(qualifier, offset);
      bool library = false;
      for (int depth = 0; !space.empty() && depth < 8; ++depth)
      {
        std::string next;
        if (namespaceAliases && namespaceAliases->count(space)) // (another name of it)
        {
          if (auto of = namespaceDirectives ? namespaceDirectives->find(space) : NamespaceDirectives::const_iterator(); namespaceDirectives && of != namespaceDirectives->end() && of->second.size() == 1)
            next = *of->second.begin();
          space = next;
          continue;
        }
        library = library || librarysIn(space, name);
        if (hasFunctionsIn(space, name))
          return library ? space : std::string();
        usingDeclarationsIn(space, name, [&](const UsingDeclarationTarget& target, const std::string& of) { next = unitReads(target.file) && !of.empty() ? of : next; });
        space = next;
      }
      return {};
    }
    // The error for such a name where the conversion does not know whose function it is: no using-declaration names both for it.
    void qualifiedBesideLibrarysError(const std::string& written, const std::string& space, uint32_t offset)
    {
      error(offset, "C++ takes this " + written + " for the functions of " + space.substr(0, space.size() - 2) + " and the library's together, which it finds there by a " +
                      "using-declaration: the conversion does not know whose this is. Write the namespace of that one");
    }
    // Writes the name of such a call, at the tokens from i on, as the library's where it is. True: the tokens up to the one that i then is are
    // written.
    bool writeQualifiedBesideLibrarys(uint32_t& i)
    {
      std::string qualifier;
      uint32_t n = i;
      for (; n + 2 < toks.size() && toks[n + 1].is(P::ColonColon) && toks[n + 2].getKind() == TokenKind::Identifier; n += 2)
        qualifier += (qualifier.empty() ? "" : "::") + std::string(spelling(n));
      const std::string name(spelling(n));
      const uint32_t offset = toks[i].offset;
      const bool global = i > 0 && toks[i - 1].is(P::ColonColon);
      const std::string space = qualifiedBesideLibrarys(qualifier, name, offset, global);
      if (space.empty())
        return false;
      BesideLibrarys beside;
      beside.found.insert(space);
      beside.librarys.cpp = true;
      const auto call = qualifiedCallAt.find(global ? i - 1 : i);
      const Whose whose = call == qualifiedCallAt.end() ? Whose::Either : whoseCallIs(*call->second, name, functionsFoundIn(space, name, offset), beside, false, false);
      if (whose == Whose::Programs)
        return false;
      if (whose != Whose::Librarys)
      {
        qualifiedBesideLibrarysError(qualifier + "::" + name, space, offset);
        return false;
      }
      const uint32_t from = global ? toks[i - 1].offset : offset;
      replace(from, endOffset(n) - from, librarysNameOf(name, false));
      counts.add("calls of the library's functions that C++ finds beside the program's of their name written as the library's");
      i = n;
      return true;
    }
    // The same for a macro's text, whose names from start on are s's: an error, as the conversion does not know its arguments.
    void findQualifiedBesideLibrarys(const std::string& s, size_t start, uint32_t offset)
    {
      std::string qualifier, name;
      for (size_t at = start;;)
      {
        size_t end = at;
        while (end < s.size() && isIdentChar(s[end]))
          ++end;
        name = s.substr(at, end - at);
        if (end + 2 >= s.size() || s[end] != ':' || s[end + 1] != ':' || !isIdentChar(s[end + 2]))
          break;
        qualifier += (qualifier.empty() ? "" : "::") + name;
        at = end + 2;
      }
      if (const std::string space = qualifiedBesideLibrarys(qualifier, name, offset, start > 1 && s[start - 1] == ':' && s[start - 2] == ':'); !space.empty())
        qualifiedBesideLibrarysError(qualifier + "::" + name, space, offset);
    }
    // Whether the program's of the functions found are the file's own under another name in kpp, whose library has one of theirs (fileAliasRenames).
    bool renamedBesideLibrarys(const std::string& name, const BesideLibrarys& beside) const { return beside.found.count("::") && fileAliasRenames.count(name); }
    static bool inUnnamedNamespace(const Decl* d)
    {
      while (d && !(d->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(d)->name == UINT32_MAX && static_cast<const NamespaceDecl*>(d)->nested.empty()))
        d = d->parent;
      return d != nullptr;
    }
    // The library's name in kpp for a function of C++'s or C's, as it is written: `std::sqrt`, `::cbrt`.
    static std::string librarysNameOf(const std::string& name, bool cRemove)
    {
      auto known = stdNames.find(name);
      return cRemove || known == stdNames.end() ? "::" + name : known->second;
    }
    // Names the program's functions and the library's, which C++ finds together for the name at offset, in the block around it; false, with an
    // error, where the conversion can't.
    bool nameBesideLibrarys(const std::string& name, uint32_t offset, const BesideLibrarys& beside, const std::string& written)
    {
      // (C's function alone, where C++ has no other there)
      const std::string scope = beside.librarys.cpp ? scopeBefore(written, name) : std::string("::");
      const BodyBlock* block = blockForUsing(name, offset);
      const bool renamed = renamedBesideLibrarys(name, beside);
      if (!block && !beside.librarys.none && scope == "std::" && beside.found.size() == 1 && *beside.found.begin() == namespaceAround(offset) &&
          std::any_of(keptStdUsings.begin(), keptStdUsings.end(), [&](const auto& kept) { return kept.name == name && kept.begin < offset && offset < kept.end; }))
        return true; // (the namespace's own using-declaration names the library's beside them: keepsNamespacesUsing)
      if (beside.librarys.none || renamed || scope.empty() || !block)
      {
        error(offset, "C++ takes this " + name + " for the functions of " + listedNamespaces(beside.found) + " and the library's together" +
                        (beside.librarys.none ? ", if a header that it reads declares the library's: none that the file includes is known to. Include the one that does, or write "
                                                "the namespace before the name"
                         : renamed            ? ": the file's own is " + fileAliasRenames.at(name) + " in kpp, no function of one name with them. Give it another name"
                         : scope.empty()      ? ": the library's is " + written + " in kpp, no function of one name with them. Write the namespace before the name"
                                              : ": kpp needs using-declarations of them in the block around it, and it is in none. Write the namespace before the name"));
        return false;
      }
      auto named = [&](const std::string& space) // (by a using-declaration that the block has and keeps)
      {
        return std::any_of(keptStdUsings.begin(), keptStdUsings.end(), [&](const auto& kept)
               { return space == "std::" && kept.name == name && block->begin < kept.begin && kept.begin < offset && kept.end == block->end; });
      };
      std::set<std::string> own; // (the program's that a using-declaration of the block names)
      bool library = false;
      uint32_t end = 0;
      if (!namedByBlocksUsings(name, offset, own, library, &end) || end != block->end)
        own.clear();
      for (const std::string& space : beside.found)
        if (!own.count(space))
          hiddenFunctionUsings.push_back({*block, name, writtenAt(space, offset), HiddenFunctionUsing::Of::Directive});
      if (!named(scope))
        hiddenFunctionUsings.push_back({*block, name, scope, HiddenFunctionUsing::Of::Library});
      counts.add("names of functions of the program and of the library that C++ finds together, named by using-declarations in their block");
      return true;
    }
