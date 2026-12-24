# testing

What the tests of a converted [GoogleTest](https://github.com/google/googletest) suite use beside
kpp's own `test`, `check` and `require` ([design.md](../../docs/design.md) 8.6 and 8.7): fixtures
with GoogleTest's `SetUp` and `TearDown`, numbers compared within a tolerance, and skipped tests.
The converter writes GoogleTest's macros in these terms; a test written by hand can use them as
well.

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
| `class Test` | a fixture's base: `SetUp()` and `TearDown()`, virtual, and the static `SetUpTestSuite()` and `TearDownTestSuite()` (`SetUpTestCase()` and `TearDownTestCase()` until GoogleTest 1.10), which a fixture may declare |
| `class Running<Fixture>` | the fixture around one test: a test is `test Name : testing::Running<Fixture>`, and its body a member function of the fixture, as `TEST_F`'s is |
| `bool isNear(left, right, error)` | `EXPECT_NEAR`: at most `error` apart |
| `bool isFloatEqual(left, right)`, `bool isDoubleEqual(left, right)` | `EXPECT_FLOAT_EQ`, `EXPECT_DOUBLE_EQ`: at most four representable numbers apart |
| `bool throwsAny(body)` | `EXPECT_ANY_THROW`: whether calling `body` throws |
| `void skip(why...)` | `GTEST_SKIP`: prints why and ends the test, which passes |
| `class AssertionResult`, `AssertionSuccess()`, `AssertionFailure()` | what a function that checks for a test returns: whether it passed, and a message streamed into it |

A fixture's functions run in GoogleTest's order: `SetUpTestSuite()` before the first test of the
fixture, the constructor, `SetUp()`, the test, `TearDown()`, the destructor, and
`TearDownTestSuite()` before the first test of another fixture and at the process's end. After a
`SetUp()` that failed or skipped the test the body does not run, and `TearDown()` does.

## What differs from GoogleTest

- kpp's runner gives the tests to several processes: each that runs a test of a fixture runs its
  `SetUpTestSuite()`. `--jobs 0` runs all in one process.
- A skipped test counts as passed; the line `skipped: NAME: why` names it.
- An `ASSERT` that fails in a function that a test calls ends the test, where GoogleTest's returns
  from the function.

## Tests

`kpp --test` in this directory, or `kpp --test libraries/testing` anywhere.

## Not yet

`TEST_P` and the other parameterized and typed tests, matchers (`EXPECT_THAT`), death tests and
GoogleMock.
