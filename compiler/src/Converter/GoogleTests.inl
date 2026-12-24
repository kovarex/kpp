// GoogleTests.inl: GoogleTest's tests written as kpp's own (design.md 8.7), as Catch2's are (CatchTests.inl): a file
// that includes GoogleTest's header, itself or through a header of the conversion, gets its macros with bodies of kpp's
// syntax. An EXPECT is `check`, which goes on after a failure, an ASSERT `require`, which ends the test, where
// GoogleTest's returns from the function it stands in. What is streamed into one, `EXPECT_EQ(a, b) << "row " << r;`, is
// the check's message arguments: a body leaves a mark, a call of a name no program has, which withGoogleTestsResolved
// resolves once the file is written. What kpp's statements have no form for, a fixture's SetUp() and TearDown() and a
// comparison within a tolerance, is of kpp's library testing (libraries/testing), which the converted program uses. The
// other macros of GoogleTest and GoogleMock (TEST_P, EXPECT_THAT, EXPECT_DEATH) stay, compile errors in kpp.

// Whether an include names GoogleTest's header, or GoogleMock's, which includes it.
static bool isGoogleTestHeader(const std::string& header)
{
  std::string base = header.substr(header.find_last_of('/') + 1);
  return base == "gtest.h" || base == "gmock.h";
}

// GoogleTest's macros as kpp's syntax, by name: their parameters and body.
static const std::map<std::string, std::pair<std::vector<std::string>, std::string>>& googleTestMacros()
{
  static const std::map<std::string, std::pair<std::vector<std::string>, std::string>> macros = []
  {
    std::map<std::string, std::pair<std::vector<std::string>, std::string>> m;
    const std::string condition = std::string(1, nativeConditionOpen) + "__VA_ARGS__" + nativeConditionClose;
    const std::string negated = std::string(1, nativeNegatedOpen) + "__VA_ARGS__" + nativeNegatedClose;
    auto operand = [](const char* name) { return std::string(1, googleOperandOpen) + name + nativeOperandClose; };
    for (const char* test : {"TEST", "GTEST_TEST"})
      m[test] = {{"suite", "name"}, "test suite##_##name"};
    m["TEST_F"] = {{"fixture", "name"}, "test fixture##_##name : testing::Running<fixture>"};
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
      m[prefix + "THROW"] = {{"statement", "type"}, (fatal ? "requireThrows" : "checkThrows") + std::string("<type>(statement)")};
    }
    m["ADD_FAILURE"] = {{}, "kpp_googletest_check(false)"};
    m["FAIL"] = {{}, "kpp_googletest_fail()"};
    m["GTEST_FAIL"] = m["FAIL"];
    m["GTEST_SKIP"] = {{}, "return kpp_googletest_skip()"};
    m["SCOPED_TRACE"] = {{"..."}, "kpp_catch_info_mark(" + std::string(1, nativeStreamOpen) + "__VA_ARGS__" + nativeStreamClose + ")"};
    return m;
  }();
  return macros;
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
