// GoogleTests.inl: GoogleTest's tests written as kpp's own (design.md 8.7), as Catch2's are (CatchTests.inl): a file
// that includes GoogleTest's header, itself or through a header of the conversion, gets its macros with bodies of kpp's
// syntax. An EXPECT is `check`, which goes on after a failure, an ASSERT `require`, which ends the test, where
// GoogleTest's returns from the function it stands in. What is streamed into one, `EXPECT_EQ(a, b) << "row " << r;`, is
// the check's message arguments: a body leaves a mark, a call of a name no program has, which withGoogleTestsResolved
// resolves once the file is written. What kpp's statements have no form for, a fixture's SetUp() and TearDown(), a
// comparison within a tolerance, matchers and death tests, is of kpp's library testing (libraries/testing), which the
// converted program uses. A parameterized or typed test is a suite that generates a test for each value or type, and its
// body a member function of a class derived from the fixture. The other macros (TYPED_TEST_P, MOCK_METHOD, EXPECT_CALL)
// stay, compile errors in kpp.

// Whether an include names GoogleTest's header, or GoogleMock's, which includes it.
static bool isGoogleTestHeader(const std::string& header)
{
  std::string base = header.substr(header.find_last_of('/') + 1);
  return base == "gtest.h" || base == "gmock.h";
}

// GoogleTest's macros as kpp's syntax, by name: their parameters and body. What one declares beside its tests, a matcher or a
// list of types, is a source file's own (two of them may each have a MATCHER of one name) and a header's shared.
static const std::map<std::string, std::pair<std::vector<std::string>, std::string>>& googleTestMacros(bool header)
{
  auto make = [](const std::string& own)
  {
    std::map<std::string, std::pair<std::vector<std::string>, std::string>> m;
    const std::string condition = std::string(1, nativeConditionOpen) + "__VA_ARGS__" + nativeConditionClose;
    const std::string negated = std::string(1, nativeNegatedOpen) + "__VA_ARGS__" + nativeNegatedClose;
    auto operand = [](const char* name) { return std::string(1, googleOperandOpen) + name + nativeOperandClose; };
    for (const char* test : {"TEST", "GTEST_TEST"})
      m[test] = {{"suite", "name"}, "test suite##_##name"};
    m["TEST_F"] = {{"fixture", "name"}, "test fixture##_##name : testing::Running<fixture>"};
    // (the class of a test that is generated, with the words before its body: `head TestBody()` follows)
    m["TEST_P"] = {{"fixture", "name"},
                   "test class fixture##_##name##_Test : public fixture { public: void TestBody(); }; "
                   "suite fixture##_##name { generate Cases { testing::addCases<fixture, fixture##_##name##_Test>(*this); } } "
                   "test void fixture##_##name##_Test::TestBody()"};
    for (const char* instances : {"INSTANTIATE_TEST_SUITE_P", "INSTANTIATE_TEST_CASE_P"})
      m[instances] = {{"prefix", "fixture", "..."},
                      "private testing::Instances<fixture> prefix##_##fixture##_instances"
                      "{kpp_googletest_instances(#prefix, __VA_ARGS__)}"};
    m["GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST"] = {{"fixture"},
                                                          "private testing::Instances<fixture> fixture##_instances{}"};
    for (const char* types : {"TYPED_TEST_SUITE", "TYPED_TEST_CASE"})
      m[types] = {{"fixture", "..."}, own + "using fixture##_types = testing::TypedSuite<__VA_ARGS__>"};
    m["TYPED_TEST"] = {{"fixture", "name"},
                       "test template<typename TypeParam> class fixture##_##name##_Test : public fixture<TypeParam> "
                       "{ public: using TestFixture = fixture<TypeParam>; void TestBody(); }; "
                       "suite fixture##_##name { generate Types "
                       "{ testing::addTypes<fixture##_##name##_Test, fixture##_types>(*this); } } "
                       "test template<typename TypeParam> void fixture##_##name##_Test<TypeParam>::TestBody()"};
    for (int count = 0; count <= 10; ++count)
    {
      // MATCHER(name, description) and MATCHER_P2(name, first, second, description): a class with the parameters as its
      // members, whose matches(arg) has the body, and a function that makes one.
      const std::string matcher = "name##Matcher";
      std::vector<std::string> parameters = {"name"};
      std::string types, given, members, taken, passed, kept;
      for (int i = 0; i < count; ++i)
      {
        const std::string p = "p" + std::to_string(i), comma = i ? ", " : "";
        parameters.push_back(p);
        types += comma + "typename " + p + "##_type";
        given += comma + p + "##_type";
        members += p + "##_type " + p + "; ";
        taken += comma + p + "##_type " + p;
        passed += comma + p;
        kept += comma + p + "(" + p + ")";
      }
      parameters.push_back("description");
      const std::string head = count ? "template<" + types + "> " : "", type = matcher + (count ? "<" + given + ">" : "");
      const std::string decides = "matches(const arg_type& arg, [[maybe_unused]] testing::MatchResultListener* result_listener";
      const std::string constructor = count ? matcher + "(" + taken + ") : " + kept + " {} " : "";
      const std::string declared = own + head + "class " + matcher + " : public testing::MatcherBase { public: " + members +
                                   constructor + "template<typename arg_type> bool " + decides +
                                   " = testing::listener()) const; }; ";
      const std::string makes = own + head + type + " name(" + taken + ") { return " + type + "(" + passed + "); } ";
      m[count ? "MATCHER_P" + (count == 1 ? std::string() : std::to_string(count)) : "MATCHER"] = {
          parameters, declared + makes + head + "template<typename arg_type> bool " + type + "::" + decides + ") const"};
    }
    for (bool fatal : {false, true})
    {
      const std::string prefix = fatal ? "ASSERT_" : "EXPECT_";
      const std::string check = fatal ? "kpp_googletest_require(" : "kpp_googletest_check(";
      m[prefix + "TRUE"] = {{"..."}, check + condition + ")"};
      m[prefix + "FALSE"] = {{"..."}, check + "!" + negated + ")"};
      for (const auto& [name, op] : {std::pair("EQ", "=="), std::pair("NE", "!="), std::pair("LT", "<"), std::pair("LE", "<="), std::pair("GT", ">"), std::pair("GE", ">=")})
      {
        m[prefix + name] = {{"left", "right"}, check + operand("left") + " " + op + " " + operand("right") + ")"};
        if (fatal)
          m[std::string("GTEST_ASSERT_") + name] = m[prefix + name];
      }
      m[prefix + "STREQ"] = {{"left", "right"}, check + "kpp_googletest_same_text(left, right))"};
      m[prefix + "STRNE"] = {{"left", "right"}, check + "kpp_googletest_other_text(left, right))"};
      m[prefix + "FLOAT_EQ"] = {{"left", "right"}, check + "testing::isFloatEqual(left, right))"};
      m[prefix + "DOUBLE_EQ"] = {{"left", "right"}, check + "testing::isDoubleEqual(left, right))"};
      m[prefix + "NEAR"] = {{"left", "right", "error"}, check + "testing::isNear(left, right, error))"};
      m[prefix + "ANY_THROW"] = {{"..."}, check + "testing::throwsAny([&] { __VA_ARGS__; }))"};
      // (an exception that leaves a test fails it and ends it, as a failed ASSERT_NO_THROW does)
      m[prefix + "NO_THROW"] = {{"..."}, "__VA_ARGS__"};
      m[prefix + "NO_FATAL_FAILURE"] = {{"..."}, "__VA_ARGS__"};
      m[prefix + "THAT"] = {{"value", "matcher"}, check + "testing::matches(value, matcher))"};
      for (const char* death : {"DEATH", "DEATH_IF_SUPPORTED"})
        m[prefix + death] = {{"statement", "text"}, check + "testing::dies([&] { statement; }, text))"};
      m[prefix + "EXIT"] = {{"statement", "predicate", "text"}, check + "testing::ends([&] { statement; }, predicate, text))"};
      m[prefix + "STRCASEEQ"] = {{"left", "right"}, check + "testing::isEqualIgnoringCase(left, right))"};
      m[prefix + "STRCASENE"] = {{"left", "right"}, check + "!testing::isEqualIgnoringCase(left, right))"};
      std::vector<std::string> values;
      std::string texts, passed;
      for (int count = 1; count <= 5; ++count)
      {
        const std::string v = "v" + std::to_string(count);
        values.push_back(v);
        texts += "#" + v + ", ";
        passed += (count == 1 ? "" : ", ") + v;
        std::vector<std::string> parameters = {"predicate"};
        parameters.insert(parameters.end(), values.begin(), values.end());
        m[prefix + "PRED" + std::to_string(count)] = {parameters, check + "predicate(" + passed + "))"};
        m[prefix + "PRED_FORMAT" + std::to_string(count)] = {parameters, check + "predicate(" + texts + passed + "))"};
      }
      m[prefix + "THROW"] = {{"statement", "type"}, (fatal ? "requireThrows" : "checkThrows") + std::string("<type>(statement)")};
    }
    m["SUCCEED"] = {{}, "kpp_googletest_check(true)"};
    m["GTEST_SUCCEED"] = m["SUCCEED"];
    m["ADD_FAILURE"] = {{}, "kpp_googletest_check(false)"};
    m["FAIL"] = {{}, "kpp_googletest_fail()"};
    m["GTEST_FAIL"] = m["FAIL"];
    m["GTEST_SKIP"] = {{}, "return kpp_googletest_skip()"};
    m["SCOPED_TRACE"] = {{"..."}, "kpp_catch_info_mark(" + std::string(1, nativeStreamOpen) + "__VA_ARGS__" + nativeStreamClose + ")"};
    return m;
  };
  static const std::map<std::string, std::pair<std::vector<std::string>, std::string>> macros[] = {make("private "), make("")};
  return macros[header];
}

// The words that name the tests of a GoogleTest file's text, in code or in its macros' texts: those that are whole
// arguments of the macros that define tests (`TEST(TEST_CATEGORY_NAME, half_to_float)`).
std::set<std::string> googleTestNames(std::string_view text)
{
  static const std::set<std::string_view> definers = {
    "TEST",       "TEST_F",           "TEST_P",          "INSTANTIATE_TEST_SUITE_P", "INSTANTIATE_TEST_CASE_P",
    "TYPED_TEST", "TYPED_TEST_SUITE", "TYPED_TEST_CASE",
  };
  std::set<std::string> names;
  for (size_t at = text.find("TEST"); at != std::string_view::npos; at = text.find("TEST", at))
  {
    size_t begin = at, end = at;
    while (begin > 0 && isIdentChar(text[begin - 1]))
      --begin;
    while (end < text.size() && isIdentChar(text[end]))
      ++end;
    at = end;
    size_t k = text.find_first_not_of(" \t", end);
    if (!definers.count(text.substr(begin, end - begin)) || k == std::string_view::npos || text[k] != '(')
      continue;
    // (from the `(` or a `,` to the next `,` or the `)`, over a macro's lines too)
    while (text[k] != ')')
    {
      const size_t word = std::min(text.find_first_not_of(" \t\r\n\\", k + 1), text.size());
      size_t after = word;
      while (after < text.size() && isIdentChar(text[after]))
        ++after;
      k = text.find_first_not_of(" \t\r\n\\", after);
      if (after == word || k == std::string_view::npos || (text[k] != ',' && text[k] != ')'))
        break;
      names.emplace(text.substr(word, after - word));
    }
  }
  return names;
}

// The marks of GoogleTest's macros in a written file resolved: what is streamed into a check, its message arguments;
// EXPECT_STREQ's texts, StringViews (a null pointer stays one: `text == nullptr`).
static std::string withGoogleTestsResolved(std::string text, Counts& counts)
{
  using namespace catchtests;
  if (text.find("kpp_googletest_") == std::string::npos)
    return withMessagesResolved(std::move(text), counts);
  auto replaceEach = [&](const std::string& mark, auto&& edited)
  {
    const Scanned s(text);
    std::vector<std::pair<size_t, std::pair<size_t, std::string>>> edits; // (offset, (length, new text)), none inside another
    for (size_t at = s.masked.find(mark); at != std::string::npos; at = s.masked.find(mark, at + 1))
      if (size_t open = at + mark.size() - 1, close = closing(s.masked, open); close != std::string::npos)
        edited(s, at, open, close, edits);
    std::sort(edits.begin(), edits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [at, edit] : edits)
      text.replace(at, edit.first, edit.second);
  };
  using Edits = std::vector<std::pair<size_t, std::pair<size_t, std::string>>>;
  for (const char* op : {"==", "!="})
    replaceEach(op[0] == '=' ? "kpp_googletest_same_text(" : "kpp_googletest_other_text(", [&](const Scanned& s, size_t at, size_t open, size_t close, Edits& edits)
    {
      std::vector<std::string> both = arguments(s, open, close);
      if (both.size() != 2)
        return;
      auto null = [](const std::string& a) { return a == "nullptr" || a == "NULL" || a == "0"; };
      std::string left = both[0], right = both[1];
      if (null(left) || null(right))
        left = null(left) ? right : left, right = "nullptr";
      else
        for (std::string* side : {&left, &right})
          if (!stringValue(*side) || (side == &right && stringValue(left)))
            *side = "std::StringView(" + *side + ")";
      edits.push_back({at, {close + 1 - at, left + " " + op + " " + right}});
    });
  // INSTANTIATE_TEST_SUITE_P's: the values are computed when the tests are listed, as GoogleTest does, in a function; and a
  // variable that an empty prefix gave no first word is named by the fixture alone.
  replaceEach("kpp_googletest_instances(", [&](const Scanned& s, size_t at, size_t open, size_t close, Edits& edits)
  {
    std::vector<std::string> parts = arguments(s, open, close);
    if (parts.size() < 2)
      return;
    std::string written = parts[0] + ", [] { return " + parts[1] + "; }";
    for (size_t i = 2; i < parts.size(); ++i)
      written += ", " + parts[i];
    edits.push_back({at, {close + 1 - at, written}});
    size_t name = s.masked.find_last_of(" >", at);
    if (parts[0] == "\"\"" && name != std::string::npos && s.masked[name + 1] == '_')
      edits.push_back({name + 1, {1, s.masked[name] == ' ' ? "" : " "}});
  });
  static const std::pair<std::string, std::string> marks[] = {{"kpp_googletest_check(", "check("},
                                                              {"kpp_googletest_require(", "require("},
                                                              {"kpp_googletest_fail(", "fail("},
                                                              {"kpp_googletest_skip(", "testing::skip("}};
  for (const auto& [mark, written] : marks)
    replaceEach(mark, [&, &written = written](const Scanned& s, size_t at, size_t open, size_t close, Edits& edits)
    {
      counts.add("GoogleTest checks written as kpp's");
      edits.push_back({at, {open + 1 - at, written}});
      // (the pieces of `<< "row " << r`, to the `;` or the bracket that ends the statement)
      auto streams = [&](size_t k) { return k != std::string::npos && s.masked.compare(k, 2, "<<") == 0; };
      size_t k = s.masked.find_first_not_of(" \t\r\n", close + 1);
      if (!streams(k))
        return;
      std::string pieces;
      size_t end = k;
      while (streams(end))
      {
        size_t from = end + 2;
        for (end = from; end < s.masked.size() && !streams(end) && !strchr(";,)]}", s.masked[end]); ++end)
          if (strchr("([{", s.masked[end]))
            if (end = closing(s.masked, end); end == std::string::npos)
              return;
        std::string piece = trimmed(s.text.substr(from, end - from));
        if (piece != "std::endl" && piece != "\"\\n\"")
          pieces += (pieces.empty() && close == open + 1 ? "" : ", ") + piece;
      }
      size_t last = s.masked.find_last_not_of(" \t\r\n", end - 1) + 1;
      edits.push_back({close, {last - close, pieces + ")"}});
    });
  return withMessagesResolved(std::move(text), counts);
}
