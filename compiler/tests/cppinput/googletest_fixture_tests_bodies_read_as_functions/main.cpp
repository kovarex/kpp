// cppinput: The body of a test with a fixture (GoogleTest's TEST_F, TEST_P and TYPED_TEST) is converted as a function's is: a
// `switch` gets its `fallthrough;` and loses its last `break;`, a member of the fixture gets its `this->`, a range's adaptors
// are called.
// found by Blender (its crazyspace, main and node tests)
#include <gtest/gtest.h>
#include <ranges>
#include <vector>

class Steps : public testing::Test
{
protected:
  int base = 5;
  std::vector<int> all = {1, 2, 3};
  int count(int from)
  {
    int sum = 0;
    switch (from)
    {
      case 0: sum += 1;
      case 1: sum += 10; break;
      default: sum += 100;
    }
    return sum;
  }
};

TEST_F(Steps, runsOnToTheNextCase)
{
  int sum = 0;
  for (int i = 0; i < 3; ++i)
    switch (i)
    {
      case 0: sum += 1;
      case 1: sum += 10; break;
      default: sum += base;
    }
  EXPECT_EQ(sum, 26);
  EXPECT_EQ(count(0) + base, 16);
}

TEST_F(Steps, backwards)
{
  int expected = 3;
  for (int value : all | std::views::reverse)
    EXPECT_EQ(value, expected--);
  int base = 7; // (hides the fixture's)
  EXPECT_EQ(base, 7);
  EXPECT_FALSE(HasFailure());
}

class Given : public testing::TestWithParam<int>
{
protected:
  int more = 1;
};

TEST_P(Given, runsOnToTheNextCase)
{
  int sum = 0;
  switch (GetParam())
  {
    case 1: sum += more;
    case 2: sum += 10; break;
    default: sum += 100;
  }
  EXPECT_EQ(sum, GetParam() == 1 ? 11 : 10);
}

INSTANTIATE_TEST_SUITE_P(Few, Given, testing::Values(1, 2));

template<typename T>
class Typed : public testing::Test
{
protected:
  T zero = T();
};

using Numbers = testing::Types<int, double>;
TYPED_TEST_SUITE(Typed, Numbers);

TYPED_TEST(Typed, runsOnToTheNextCase)
{
  TypeParam sum = this->zero;
  typename TestFixture::Test *test = this;
  switch (sizeof(TypeParam))
  {
    case 4: sum += 1;
    case 8: sum += 10; break;
    default: sum += 100;
  }
  EXPECT_EQ(sum, TypeParam(sizeof(TypeParam) == 4 ? 11 : 10));
  EXPECT_TRUE(test != nullptr);
}
