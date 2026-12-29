// Another source file with a matcher of its own of the same name, and a function that says why a check fails.
#include "numbers.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace numbers {

MATCHER_P2(IsNearPoint, expected, eps, "")
{
  return std::abs(arg.x - expected.x) <= eps;
}

static testing::AssertionResult is_doubled(const Point &p, const Point &from)
{
  if (p.x == from.x * 2 && p.y == from.y * 2) {
    return testing::AssertionSuccess();
  }
  return testing::AssertionFailure() << std::endl
                                     << "x is " << testing::PrintToString(p.x) << ", twice " << testing::PrintToString(from.x) << std::endl;
}

TEST(points, Matcher)
{
  EXPECT_THAT((Point{1.0f, 2.0f}), IsNearPoint(Point{1.25f, 9.0f}, 0.5));
}

TEST(points, Doubled)
{
  EXPECT_TRUE(is_doubled(Point{2.0f, 4.0f}, Point{1.0f, 2.0f}));
  EXPECT_STREQ(is_doubled(Point{2.5f, 4.0f}, Point{1.0f, 2.0f}).failure_message(), "\nx is 2.5, twice 1\n");
  EXPECT_EQ(testing::PrintToString(std::vector<int>{1, 2}), "{ 1, 2 }");
}

}  // namespace numbers
