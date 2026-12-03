// cppinput: an object-like macro that is another name for one written out at its uses because it calls a function
// (re2's `#define LOG_QFATAL LOG_FATAL`, LOG_FATAL being `LogMessageFatal(__FILE__, __LINE__)`): written out at its
// uses too, as the preprocessor does, each use a call of its own with the use's line. It was a constant, made once
// as the program starts (re2's a LogMessageFatal, whose destructor aborts).
int made = 0;

struct Message
{
  Message(int line) : line(line) { ++made; }

  int line;
};

#define MESSAGE Message(__LINE__)
#define QUIET_MESSAGE MESSAGE

int main()
{
  int first = QUIET_MESSAGE.line;
  int second = QUIET_MESSAGE.line;
  return made == 2 && first == 19 && second == 20 ? 0 : 1;
}
