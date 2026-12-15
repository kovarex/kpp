#include "log.h"

using std::string;

#define DEFINE_JOIN(name) \
  string* name##Join(const string& a, const string& b) { return new string(a + b); }

DEFINE_JOIN(first)
