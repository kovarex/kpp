// A helper of the tests, whose includers have included GoogleTest's header before it.
#pragma once
#include <string>

struct Recorder
{
  std::string text;

  void begin()
  {
    EXPECT_FALSE(recording);
    recording = true;
  }
  void record(const char *what)
  {
    EXPECT_TRUE(recording) << "not recording: " << what;
    text += what;
  }
  void end()
  {
    ASSERT_TRUE(recording);
    recording = false;
  }

private:
  bool recording = false;
};
