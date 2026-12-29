// cppinput: GoogleTest's parameterized and typed tests become suites that generate a test for each value and type, and its
// matchers and death tests checks of the library testing's functions (Converter/GoogleTests.inl)
#include "numbers.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

using ::testing::Combine;
using ::testing::ElementsAre;
using ::testing::Eq;
using ::testing::Not;
using ::testing::Pointwise;
using ::testing::Values;

namespace numbers {

// A fixture with a parameter, run with several lists of them.

class ParityTest : public ::testing::TestWithParam<int> {
 protected:
  static int suites;
  static void SetUpTestSuite() { suites++; }
  void SetUp() override { twice_ = GetParam() * 2; }
  int twice_ = 0;
};
int ParityTest::suites = 0;

TEST_P(ParityTest, TwiceIsEven)
{
  EXPECT_TRUE(is_even(twice_)) << "of " << GetParam();
  EXPECT_EQ(twice_ / 2, GetParam());
}

TEST_P(ParityTest, NextIsOdd)
{
  const int next = this->GetParam() * 2 + 1;
  ASSERT_FALSE(is_even(next));
  EXPECT_GE(suites, 1);
}

INSTANTIATE_TEST_SUITE_P(Few, ParityTest, Values(1, 2, 5));
INSTANTIATE_TEST_SUITE_P(Range, ParityTest, ::testing::Range(10, 20, 4));
static const int listed[] = {7, 8};
INSTANTIATE_TEST_SUITE_P(Listed, ParityTest, ::testing::ValuesIn(listed), ::testing::PrintToStringParamName());

// A parameter of several parts beside another base, with names of the tests.

enum class Shape { Square, Circle };

struct Drawing {
  bool filled;
};

class DrawingTest : public Drawing, public ::testing::Test, public ::testing::WithParamInterface<std::tuple<bool, Shape, float>> {
 public:
  DrawingTest() { filled = std::get<0>(GetParam()); }
};

TEST_P(DrawingTest, Area)
{
  const Shape shape = std::get<1>(GetParam());
  const float size = std::get<2>(GetParam());
  EXPECT_EQ(filled, std::get<0>(GetParam()));
  EXPECT_NEAR(area(shape == Shape::Circle, size), shape == Shape::Circle ? 3.1416f * size * size : size * size, 0.01f);
}

INSTANTIATE_TEST_SUITE_P(,
                         DrawingTest,
                         Combine(::testing::Bool(), Values(Shape::Square, Shape::Circle), Values(0.5f, 2.0f)),
                         [](const testing::TestParamInfo<DrawingTest::ParamType> &info) {
                           const std::string name = std::get<0>(info.param) ? "filled" : "open";
                           const bool square = std::get<1>(info.param) == Shape::Square;
                           return name + (square ? "Square" : "Circle") + std::to_string(info.index);
                         });

// Tests of several types.

template<typename T> class LimitTest : public testing::Test {
 public:
  T largest() const { return std::numeric_limits<T>::max(); }
  T value_ = T(3);
};

using LimitTypes = ::testing::Types<char, short, double>;
TYPED_TEST_SUITE(LimitTest, LimitTypes);

TYPED_TEST(LimitTest, LargerThanValue)
{
  TypeParam three = this->value_;
  EXPECT_GT(this->largest(), three);
  EXPECT_EQ(TestFixture::largest(), std::numeric_limits<TypeParam>::max());
  EXPECT_LE(sizeof(TypeParam), sizeof(double));
}

// Matchers.

MATCHER(IsPositive, "is positive")
{
  return arg > 0;
}

MATCHER_P2(IsNearPoint, expected, eps, "")
{
  const Point difference = {arg.x - expected.x, arg.y - expected.y};
  if (std::abs(difference.x) > eps) {
    *result_listener << "x is " << arg.x;
    return false;
  }
  return std::abs(difference.y) <= eps;
}

TEST(matchers, Lists)
{
  const std::vector<int> primes = first_primes(4);
  EXPECT_THAT(primes, ElementsAre(2, 3, 5, 7));
  EXPECT_THAT(primes, Not(ElementsAre(2, 3, 5)));
  EXPECT_THAT(primes, Pointwise(Eq(), {2, 3, 5, 7}));
  EXPECT_THAT(primes, ElementsAre(2, ::testing::_, IsPositive(), ::testing::Gt(5)));
  EXPECT_THAT(primes, ::testing::Each(::testing::Lt(8)));
  EXPECT_THAT(primes, ::testing::Contains(5));
  EXPECT_THAT(primes, ::testing::SizeIs(4));
  ASSERT_THAT(first_primes(0), ::testing::IsEmpty());
}

TEST(matchers, Values)
{
  const Point p = {1.0f, 2.0f};
  EXPECT_THAT(p, IsNearPoint(Point{1.001f, 2.0f}, 0.01f)) << "p moved";
  EXPECT_THAT(p, Not(IsNearPoint(Point{1.1f, 2.0f}, 0.01f)));
  EXPECT_THAT(std::string("a square"), ::testing::HasSubstr("square"));
  EXPECT_THAT(p.x, ::testing::AllOf(::testing::Ge(1.0f), ::testing::Le(1.5f)));
  EXPECT_THAT(p.y, ::testing::FloatEq(2.0f));
  EXPECT_THAT(p.y, 2.0f);
}

// What ends the process.

TEST(divide, ByZeroDeathTest)
{
  EXPECT_EQ(divide(6, 3), 2);
  EXPECT_DEATH(divide(1, 0), "divided by zero");
  EXPECT_EXIT(finish(3), ::testing::ExitedWithCode(3), "");
}

}  // namespace numbers
