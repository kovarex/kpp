// cppinput: GoogleTest's tests become kpp's own (Converter/GoogleTests.inl): TEST and TEST_F, EXPECT as `check`, ASSERT as
// `require`, what is streamed into one as its message, and a fixture run by the library testing's Running
#include "testing.hpp"

#include <stdexcept>

namespace shapes {

struct Point {
  float xy[2];
  float operator[](int i) const { return xy[i]; }
  bool is_origin() const { return xy[0] == 0 && xy[1] == 0; }
};

static int parse(const std::string &text)
{
  if (text.empty()) {
    throw std::invalid_argument("no text");
  }
  return text[0] - '0';
}

static const char *name_of(int sides)
{
  return sides == 3 ? "triangle" : nullptr;
}

TEST(shapes_point, Origin)
{
  Point p = {{0.0f, 0.0f}};
  EXPECT_TRUE(p.is_origin());
  EXPECT_FALSE((p[0] == 1.0f && p[1] == 1.0f));
  EXPECT_EQ(p[0], 0.0f) << "x of " << name_of(3);
  EXPECT_FLOAT_EQ(p[1] + 0.1f, 0.1f);
  Point q = {{0.001f, -0.001f}};
  EXPECT_V2_NEAR(p, q, 0.01f);
}

TEST(shapes_point, Numbers)
{
  std::vector<int> a = {1, 2, 3};
  std::vector<int> b(a);
  EXPECT_EQ_VECTOR(a, b);
  ASSERT_EQ(a.size(), 3);
  ASSERT_NE(a[0], a[1]);
  EXPECT_LT(a[0], a[1]);
  EXPECT_GE(a[2], 3);
  if (a[0] == 1)
    EXPECT_EQ(b[0], 1);
  else
    ADD_FAILURE() << "b is " << b[0] << ", not a's";
}

TEST(shapes_text, Names)
{
  char buffer[16] = "square";
  EXPECT_STREQ(name_of(3), "triangle");
  EXPECT_STREQ("square", buffer);
  EXPECT_STREQ(name_of(4), nullptr);
  EXPECT_STRNE(buffer, "triangle");
  EXPECT_EQ(name_of(4), nullptr);
  EXPECT_EQ(std::string(buffer), "square");
}

TEST(shapes_text, Parse)
{
  EXPECT_EQ(parse("4"), 4);
  EXPECT_THROW(parse(""), std::invalid_argument);
  EXPECT_ANY_THROW(parse(""));
  EXPECT_NO_THROW(parse("1"));
  EXPECT_ANY_THROW({
    int sides = parse("3");
    parse(std::string(sides - 3, 'x'));
  });
}

class ShapesTest : public testing::Test {
 protected:
  void SetUp() override
  {
    sides_ = 4;
    ASSERT_EQ(sides_, 4);
  }
  void TearDown() override
  {
    sides_ = 0;
  }
  bool has_sides(int count) const
  {
    return sides_ == count;
  }
  int sides_ = 0;
};

TEST_F(ShapesTest, Sides)
{
  SCOPED_TRACE("a square");
  EXPECT_TRUE(has_sides(4)) << "it has " << sides_;
  ++sides_;
  EXPECT_EQ(sides_, 5);
}

TEST_F(ShapesTest, SidesAgain)
{
  EXPECT_TRUE(has_sides(4));
}

TEST_F(ShapesTest, Skipped)
{
  if (has_sides(4)) {
    GTEST_SKIP() << "a square is no triangle";
  }
  FAIL() << "not skipped";
}

}  // namespace shapes
