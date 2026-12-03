#pragma once

#include <string>

std::string logged;

class LogMessage
{
public:
  LogMessage(const char* severity, int line) : severity(severity), line(line) {}
  ~LogMessage()
  {
    logged += severity;
    logged += std::to_string(line);
    logged += " ";
    logged += text;
    logged += "|";
  }
  LogMessage& stream() { return *this; }
  LogMessage& operator<<(const char* s)
  {
    text += s;
    return *this;
  }
  LogMessage& operator<<(int n)
  {
    text += std::to_string(n);
    return *this;
  }

private:
  const char* severity;
  int line;
  std::string text;
};

#define LOG_INFO LogMessage("I", __LINE__)
#define LOG_ERROR LogMessage("E", __LINE__)
#define LOG(severity) LOG_##severity.stream()
