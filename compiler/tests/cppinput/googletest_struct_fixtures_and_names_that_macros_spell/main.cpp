// cppinput: GoogleTest's macros hand their arguments on to macros of its own, so that a test's name may be a macro: its
// text is the name. And a fixture that is a struct is a class in kpp, as every class with virtual functions is. A test in
// an anonymous namespace is a test as any other, never `private`.
// found by Blender (Cycles' tests of half floats, `TEST(TEST_CATEGORY_NAME, float_to_half)`, and libmv's VectorTest)
#include <gtest/gtest.h>

#define CATEGORY half
#define WIDTH 8
#define FIXTURE Counted
#define EACH_WIDTH(name) TEST(CATEGORY, name##_WIDTH) { EXPECT_EQ(WIDTH, 8); }

TEST(CATEGORY, rounds)
{
  EXPECT_EQ(WIDTH, 8);
}

TEST(half, WIDTH)
{
  EXPECT_EQ(WIDTH * 2, 16);
}

EACH_WIDTH(each)

struct Counted : public ::testing::Test {
  Counted() { made = 3; }
  int made = 0;
};

TEST_F(FIXTURE, starts)
{
  EXPECT_EQ(made, 3);
}

// A struct that derives from such a struct, and one whose base is written without an access.
struct More : Counted {
  void SetUp() override { made++; }
};

TEST_F(More, WIDTH)
{
  EXPECT_EQ(made, 4);
}

struct Doubled : testing::TestWithParam<int> {
  int twice() const { return GetParam() * 2; }
};

TEST_P(Doubled, CATEGORY)
{
  EXPECT_EQ(twice() / 2, GetParam());
}

INSTANTIATE_TEST_SUITE_P(CATEGORY, Doubled, testing::Values(1, 2));

namespace {

TEST(kept, half)
{
  EXPECT_EQ(WIDTH / 2, 4);
}

}  // namespace
