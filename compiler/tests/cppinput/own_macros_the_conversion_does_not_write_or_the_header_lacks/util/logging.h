#pragma once

class LogMessage
{
public:
  LogMessage& stream() { return *this; }
  LogMessage& operator<<(const char*) { return *this; }
};

#define LOG_INFO LogMessage()
#define LOG(severity) LOG_##severity.stream()
#define LOGGED_AT_ALL 1
