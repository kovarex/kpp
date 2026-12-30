// cppinput: A header that uses GoogleTest's checks and leaves the #include to the files that include it has them as kpp's too, and
// its struct is a test class.
// found by Blender's vk_render_graph_test_types.hh
#include <gtest/gtest.h>
#include "recorder.hpp"

TEST(Recorder, records)
{
  Recorder recorder;
  recorder.begin();
  recorder.record("a");
  recorder.record("b");
  recorder.end();
  EXPECT_EQ(recorder.text, "ab");
}
