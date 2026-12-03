// cppinput: std::once_flag and std::call_once, kpp's std::OnceFlag and std::callOnce (re2's reverse program and
// named groups, made once and on demand), and std::search and std::find_end, kpp's std::search and std::findEnd
// (re2's StringPiece::find and rfind). They lost std:: and were names nothing declares.
#include <algorithm>
#include <mutex>

static std::once_flag once;
static int calls = 0;

int main()
{
  for (int i = 0; i < 3; ++i)
    std::call_once(once, [](int by) { calls += by; }, 2);
  const char text[] = "abcabc";
  const char pattern[] = "bc";
  const char* first = std::search(text, text + 6, pattern, pattern + 2);
  const char* last = std::find_end(text, text + 6, pattern, pattern + 2);
  return calls == 2 && first - text == 1 && last - text == 4 ? 0 : 1;
}
