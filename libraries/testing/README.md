# testing

What the tests of a converted [GoogleTest](https://github.com/google/googletest) suite use beside
kpp's own `test`, `check` and `require` ([design.md](../../docs/design.md) 8.6 and 8.7): fixtures
with GoogleTest's `SetUp` and `TearDown`, tests that run once for each value of a list or for each
type, matchers, checks that a function ends the program, numbers compared within a tolerance, and
skipped tests. The converter writes GoogleTest's macros in these terms; a test written by hand can
use them as well.

```cpp
class QueueTest : public testing::Test
{
protected:
  std::Vector<i32> queue;

  void SetUp() override { this.queue.push_back(1); }
};

test QueueTest_StartsWithOne : testing::Running<QueueTest>  // TEST_F(QueueTest, StartsWithOne)
{
  check(this.queue.size() == 1);
  check(testing::isNear(std::sqrt(2.0), 1.414, 0.001));
}
```

## API

| | |
|---|---|
| `class Test` | a fixture's base: `SetUp()` and `TearDown()`, virtual, and the static `SetUpTestSuite()` and `TearDownTestSuite()` (`SetUpTestCase()` and `TearDownTestCase()` until GoogleTest 1.10), which a fixture may declare; `HasFailure()`, `HasFatalFailure()` and `HasNonfatalFailure()` say whether a check of the running test has failed by now |
| `class Running<Fixture>` | the fixture around one test: a test is `test Name : testing::Running<Fixture>`, and its body a member function of the fixture, as `TEST_F`'s is |
| `bool isNear(left, right, error)` | `EXPECT_NEAR`: at most `error` apart |
| `bool isFloatEqual(left, right)`, `bool isDoubleEqual(left, right)` | `EXPECT_FLOAT_EQ`, `EXPECT_DOUBLE_EQ`: at most four representable numbers apart |
| `bool throwsAny(body)` | `EXPECT_ANY_THROW`: whether calling `body` throws |
| `void skip(why...)` | `GTEST_SKIP`: prints why and ends the test, which passes |
| `class AssertionResult`, `AssertionSuccess()`, `AssertionFailure()` | what a function that checks for a test returns: whether it passed, and a message streamed into it |
| `String PrintToString(value)` | a value as text, for a message: `{ 1, 2 }` for a list, `"text"` in quotes, an object that no stream takes as its bytes |
| `bool isEqualIgnoringCase(left, right)` | `EXPECT_STRCASEEQ`: two C strings alike but for the case of ASCII's letters |
| `UnitTest::GetInstance()->current_test_info()` | the running test as a `TestInfo` with GoogleTest's names, `test_suite_name()` and `name()`; the suite's name ends at the first `_` of the test's |

A fixture's functions run in GoogleTest's order: `SetUpTestSuite()` before the first test of the
fixture, the constructor, `SetUp()`, the test, `TearDown()`, the destructor, and
`TearDownTestSuite()` before the first test of another fixture and after the process's last test, where a failure
fails the run. After a `SetUp()` that failed or skipped the test the body does not run, and `TearDown()` does.

A process that comes to a fixture again after another one's tests runs its `SetUpTestSuite()` again,
unless the fixture has no `TearDownTestSuite()`: then what the first call made is still there.

### Tests with a parameter

```cpp
class SquareTest : public testing::TestWithParam<i32> {};

test class SquareTest_Positive_Test : public SquareTest { public: void TestBody(); };  // TEST_P(SquareTest, Positive)
suite SquareTest_Positive { generate Cases { testing::addCases<SquareTest, SquareTest_Positive_Test>(this); } }
test void SquareTest_Positive_Test::TestBody() { check(This::GetParam() * This::GetParam() > 0); }

private testing::Instances<SquareTest> Few_SquareTest_instances{"Few", [] { return testing::Values(1, 2, 3); }};
```

| | |
|---|---|
| `class TestWithParam<T>`, `class WithParamInterface<T>` | the base of a fixture whose tests have a parameter, `GetParam()` |
| `class Instances<Fixture>` | `INSTANTIATE_TEST_SUITE_P`: a variable of it gives the fixture's tests values, computed when the tests are listed, with a prefix and a function that names each (`TestParamInfo<T>`, `PrintToStringParamName`) |
| `addCases<Fixture, Case>(tests)` | called in `generate`: a test of the class `Case` for each value of each `Instances<Fixture>` |
| `Values`, `ValuesIn`, `Bool`, `Range`, `Combine` | the lists of values |
| `Types<...>`, `TypedSuite<List>`, `addTypes<Case, Suite>(tests)` | `TYPED_TEST`: a test of the class template `Case` for each type |

A test is named `SquareTest_Positive.Cases.Few/0`, where GoogleTest names it `Few/SquareTest.Positive/0`,
and a typed one `NAME.Types.0`. A fixture that no `Instances` gives a value has one test that fails, as
GoogleTest's `UninstantiatedParameterizedTestSuite` does; `Instances<Fixture> name{};` allows it.

### Matchers

`check(matches(value, matcher))` is `EXPECT_THAT`. A matcher is an object of a class derived from
`MatcherBase` with a function `matches(value)`, and any other object matches what equals it.

| | |
|---|---|
| any value | `_`, `An<T>()`, `A<T>()` |
| comparisons | `Eq`, `Ne`, `Lt`, `Le`, `Gt`, `Ge`, `IsNull`, `NotNull`, `IsTrue`, `IsFalse`, `FloatEq`, `DoubleEq`, `FloatNear`, `DoubleNear`, `IsNan` |
| texts | `StrEq`, `StrNe`, `HasSubstr`, `StartsWith`, `EndsWith`, `ContainsRegex`, `MatchesRegex` |
| lists | `IsEmpty`, `SizeIs`, `Each`, `Contains`, `ElementsAre`, `ElementsAreArray`, `UnorderedElementsAre`, `UnorderedElementsAreArray`, `Pointwise` |
| parts | `Pair`, `Key`, `Pointee`, `Optional`, `Field`, `Property`, `ResultOf`, `Truly` |
| of other matchers | `Not`, `AllOf`, `AnyOf`; `Matcher<T>` holds any matcher of a T |

### Death tests

`check(dies(body, text))` is `EXPECT_DEATH`, `check(ends(body, ended, text))` `EXPECT_EXIT`, with
`ExitedWithCode(code)` or `KilledBySignal(signal)`: `body` runs in a copy of the process (`fork`), which is to end as
asked and to have written `text`, a regular expression, to its standard error. The copy leaves no crash record. An
`assert` that fails in it writes its text there and aborts, as outside a test, unless the program has a
`testAssertFailed` of its own.

## What differs from GoogleTest

- kpp's runner gives the tests to several processes: each that runs a test of a fixture runs its
  `SetUpTestSuite()`, and again where it comes back to the fixture after another's tests; one without a
  `TearDownTestSuite()` is set up once in a process. `--jobs 0` runs all in one process.
- A skipped test counts as passed; the line `skipped: NAME: why` names it.
- An `ASSERT` that fails in a function that a test calls ends the test, where GoogleTest's returns
  from the function.
- A failed `EXPECT_THAT` names the check, not what a matcher says about the value: a `MATCHER`'s
  `result_listener` keeps nothing.
- On Windows, which has no `fork`, a test that comes to a death test is skipped there.

## Tests

`kpp --test` in this directory, or `kpp --test libraries/testing` anywhere.

## Not yet

`TYPED_TEST_P` and `REGISTER_TYPED_TEST_SUITE_P`, and GoogleMock's mocks (`MOCK_METHOD`,
`EXPECT_CALL`).
