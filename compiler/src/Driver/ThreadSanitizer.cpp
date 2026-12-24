// The driver: --sanitize thread for Windows, where ThreadSanitizer cannot intercept the C library's and the system's
// functions in the running process as it does on Linux: a sanitized module names the runtime's wrappers instead.
#include "Driver.hpp"

namespace driver
{
// The C functions whose uses become uses of the runtime's wrapper, wrapperPrefix before the name.
static const std::vector<std::string_view> wrappedFunctions = {
  // compiler/tsan/threads.cpp
  "CreateThread", "WaitForSingleObject",
  // compiler/tsan/heap.cpp
  "_aligned_free", "_aligned_malloc", "_aligned_realloc", "_strdup", "_wcsdup", "calloc", "free", "malloc", "realloc", "strdup",
  // compiler/tsan/locks.cpp
  "AcquireSRWLockExclusive", "AcquireSRWLockShared", "ReleaseSRWLockExclusive", "ReleaseSRWLockShared", "SleepConditionVariableSRW",
  "TryAcquireSRWLockExclusive", "TryAcquireSRWLockShared",
};
static constexpr std::string_view wrapperPrefix = "kpp_tsan_";

static bool isWrapped(std::string_view name)
{
  if (std::find(wrappedFunctions.begin(), wrappedFunctions.end(), name) != wrappedFunctions.end())
    return true;
  // KPP_TEST_TSAN_WRAP=NAME,NAME (spec kpp/sanitize_thread_on_windows_calls_the_runtime): more, which a stand-in runtime wraps.
  const char* test = getenv("KPP_TEST_TSAN_WRAP");
  return test && ("," + std::string(test) + ",").find("," + std::string(name) + ",") != std::string::npos;
}

static size_t symbolEnd(std::string_view text, size_t at)
{
  while (at < text.size() && (isalnum((unsigned char)text[at]) || text[at] == '_' || text[at] == '.' || text[at] == '$' || text[at] == '-'))
    ++at;
  return at;
}

void nameSanitizerWrappers(std::string& text)
{
  // Only what the module declares: a function of that name the program defines itself stays its own.
  std::unordered_set<std::string_view> declared;
  for (size_t at = text.starts_with("declare ") ? 0 : text.find("\ndeclare "); at != std::string::npos; at = text.find("\ndeclare ", at + 1))
  {
    size_t name = text.find('@', at) + 1;
    if (name == 0)
      break;
    std::string_view symbol = std::string_view(text).substr(name, symbolEnd(text, name) - name);
    if (isWrapped(symbol))
      declared.insert(symbol);
  }
  if (declared.empty())
    return;
  std::string out;
  out.reserve(text.size() + text.size() / 16);
  size_t from = 0, line = 0;
  bool quoted = false; // (a string's bytes or a quoted name; LLVM writes a `"` inside one as `\22`)
  for (size_t i = 0; i < text.size(); ++i)
  {
    if (text[i] == '\n')
      quoted = false, line = i + 1;
    else if (text[i] == '"')
      quoted = !quoted;
    if (text[i] != '@' || quoted)
      continue;
    size_t end = symbolEnd(text, i + 1);
    if (!declared.count(std::string_view(text).substr(i + 1, end - i - 1)))
      continue;
    // A dllimport declaration's uses go through __imp_NAME, which only a DLL's import library has; the runtime is linked in.
    static constexpr std::string_view import = "dllimport ";
    if (text.compare(line, 8, "declare ") == 0)
      if (size_t at = text.find(import, line); at < i)
      {
        out.append(text, from, at - from);
        from = at + import.size();
      }
    out.append(text, from, i + 1 - from);
    out += wrapperPrefix;
    from = i + 1;
    i = end - 1;
  }
  out.append(text, from, std::string::npos);
  text = std::move(out);
}
}
