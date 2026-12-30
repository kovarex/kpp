// The build: a kept session, the levels of instantiations on the emitters' threads, assembling the
// modules (generateLLVM, rebuildLLVM). A translation unit of its own since 2026-11-05: what
// codegen.cpp held after the emitters, and its prologue (codegen.cpp split, stage 2), moved without
// a change.
#include "Emitter.hpp"
#include "KeptThreads.hpp"
#include "host.hpp"
#include <array>
#include <condition_variable>
#include <deque>
#include <iterator>
#include <mutex>
#ifdef _WIN32
// SEH wrapper: catches stack overflow that C++ try/catch can't.
// Returns 0 on success, 1 on stack overflow.
static int callWithStackGuard(void(*fn)(void*), void* arg)
{
  __try { fn(arg); return 0; }
  __except(GetExceptionCode() == EXCEPTION_STACK_OVERFLOW ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
  { _resetstkoflw(); return 1; }
}
#endif

// Object model of the v0 code generator:
// - Scalars are SSA values. Class objects always live in memory; a Value of class type holds the
//   object's address.
// - A class parameter is passed as a pointer to a caller-made copy that the callee owns and
//   destroys. A class return value is constructed into a hidden `sret` slot provided by the
//   caller.
// - Locals (and temporaries) of class types that need destruction are destroyed at the end of
//   their scope, in reverse order; `return`, `break` and `continue` destroy the scopes they leave.
// - Templates: a struct layout exists per instantiation type; an instantiated function is
//   emitted on first use from a worklist, after the type checker re-typed its body for the
//   concrete arguments. All declaration types are read through declType(), which applies the
//   arguments of the instantiation being emitted (or of the class whose metadata is inspected).

using namespace codegen;

// The tables of a polymorphic class whose layout a rebuild drops, as the declarations of the modules that stored them have them
// (rebuildModules: the class laid out again makes them again).
struct KeptTables
{
  const Ty* key;
  std::string vtableText, descriptorText;
  std::string vtableName, typeInfoName; // (a class made again under its name takes them out of the modules)
};

// What a build keeps for the next (CodegenSessionPtr): the shared state the emitters wrote, the
// emitters, and what assembling a module needs.
struct CodegenSession
{
  CodegenResult result; // the build's counts (and the result Shared refers to)
  std::unique_ptr<Shared> shared;
  std::vector<std::unique_ptr<Emitter>> emitters;
  std::string prefix;   // a module's first lines
  unsigned threads = 1;
  bool usable = false;  // a build of several modules without errors, its texts kept
  std::vector<std::pair<std::string, GlobalScope::TypedInstance>> droppedInstances; // the ones whose definitions a rebuild's rounds dropped, by name
  std::vector<const Ty*> heldByFailed; // what the failed layouts held that went with the last build (forgetFailures)
  std::vector<KeptTables> tablesOfFailed; // and the tables that the modules have of the failed ones
  std::vector<std::string> helpersOfFailed; // the helpers of changed layouts that a build with errors did not make again
  // The functions that the next round makes in place of kept ones of the same names (Emitter::askedTaken), and all of a build's.
  std::map<std::string, Instantiation> takenOver, takenOverAll;
  // The functions that have another name now (renamedFunctions), each with the one it had (empty: its instances alone had one), and the
  // names that went for them, which no text may have once the build is done.
  std::vector<std::pair<FunctionDecl*, std::string>> renamed;
  std::vector<std::string> oldNames;
  NameKeySet wentWithInstance; // the functions that a build's rounds dropped with their class instances (goesWithInstance)
};

void CodegenSessionDeleter::operator()(CodegenSession* session) const
{
  delete session;
}

static CodegenResult generate(std::vector<std::unique_ptr<ParsedFile>>& files, GlobalScope& global, const SymbolTable& symbols,
                              const CodegenOptions& options, CodegenSessionPtr* keep, PieceStream* stream);

// What the session has of closures that go, but for their names (Shared::irTypeNames) and what the emitters remember of them
// (Emitter::forgetClosure, before it: they point here).
static void forgetClosures(Shared& sh, const std::vector<const Ty*>& closures)
{
  for (const Ty* t : closures)
  {
    sh.finalClosures.erase(t);
    sh.closures.erase(t);
    sh.closureWriters.erase(t);
  }
}

// The layouts and the closures that could not be made go with the build whose errors they are, so that its session can be kept: each use of
// one is an error of the function or the instance that uses it, which the next build emits again (Shared::erroring) and which makes it then
// as it is then. What such a layout held may be held by nothing else (held). Until 2026-12-22 a build with one kept no session: the name of
// a type mistyped in a function's body (`Mter meter;`) generated the whole program twice, for its error and for its correction (1.9 s each
// in a program of 4,600 files; spec kpp/server_undeclared_type_keeps_the_rest_of_the_program).
static void forgetFailures(Shared& sh, const std::vector<std::unique_ptr<Emitter>>& emitters, std::vector<const Ty*>& held)
{
  if (!sh.failedLayouts)
    return;
  sh.failedLayouts = 0;
  std::unordered_set<const StructInfo*> gone;
  std::vector<const Ty*> keys;
  for (const auto& [key, info] : sh.structs)
    if (info.failed)
    {
      gone.insert(&info);
      keys.push_back(key);
      held.insert(held.end(), info.fieldTypes.begin(), info.fieldTypes.end());
      held.insert(held.end(), info.memberTypes.begin(), info.memberTypes.end());
    }
  std::erase_if(sh.structsByType, [&](const auto& entry) { return gone.count(entry.second) != 0; });
  for (const Ty* key : keys)
    sh.takeOutLayout(key);
  std::vector<const Ty*> closures;
  for (const auto& [t, info] : sh.closures)
    if (!info.failure.empty())
      closures.push_back(t);
  std::atomic<size_t> next{0};
  auto forget = [&](unsigned)
  {
    for (size_t i; (i = next++) < emitters.size();)
    {
      emitters[i]->forgetLayoutAnswers();
      for (const Ty* t : closures)
        emitters[i]->forgetClosure(t);
    }
  };
  onThreads(unsigned(std::max<size_t>(1, emitters.size())), forget);
  sh.finalLayouts.clear();
  sh.finalSizes.clear();
  sh.finalDestruction.clear();
  if (!closures.empty())
  {
    // (their names too: the lambda's type once its error is corrected is another)
    std::unordered_set<const Ty*> of(closures.begin(), closures.end());
    erase_if(sh.irTypeNames, [&](const auto& named) { return of.count(named.second) != 0; });
  }
  forgetClosures(sh, closures);
}

// The sorted elements of list from added on merged in among the sorted ones before them, as std::inplace_merge merges them, for
// a few among many whose comparison is dear: the place of each is found by a binary search.
template<typename T, typename Less>
static void mergeIn(std::vector<T>& list, size_t added, const Less& less)
{
  std::vector<T> few(std::make_move_iterator(list.begin() + added), std::make_move_iterator(list.end()));
  for (size_t n = few.size(), end = added; n; --n)
  {
    const size_t at = std::upper_bound(list.begin(), list.begin() + end, few[n - 1], less) - list.begin();
    std::move_backward(list.begin() + at, list.begin() + end, list.begin() + end + n);
    list[at + n - 1] = std::move(few[n - 1]);
    end = at;
  }
}

// The functions that the emitters write once for the program and for one class, each named by its layout after what it does: destroys
// an object of it (Emitter::destructorThunk) or what a typed union holds (alternativeDestructorHelper), copies, moves or assigns one
// (copyHelper).
static std::vector<std::string> classHelpers(const StructInfo& info)
{
  std::vector<std::string> names;
  for (std::string_view kind : {"@kpp.dtor.", "@kpp.dtor.alt.", "@kpp.copy.", "@kpp.move.", "@kpp.assign.", "@kpp.moveassign."})
    names.push_back(std::string(kind) + info.name.substr(std::min<size_t>(8, info.name.size())));
  return names;
}

// The elements of list at places, in order, go: the others keep their order.
template<typename T>
static void takeOutAt(std::vector<T>& list, const std::vector<uint32_t>& places)
{
  if (places.empty())
    return;
  size_t kept = places.front();
  for (size_t i = kept, next = 0; i < list.size(); ++i)
    if (next < places.size() && places[next] == i)
      ++next;
    else
      list[kept++] = std::move(list[i]);
  list.erase(list.begin() + kept, list.end());
}

// work(i), or work(i, the thread's number), for each i below count, on so many threads at most. A bad_alloc on any of them is
// thrown here once all are done, as a loop on one thread throws it.
template<typename F>
static void forEachOnThreads(unsigned threads, size_t count, const F& work)
{
  std::atomic<size_t> next{0};
  std::atomic<bool> outOfMemory{false};
  auto take = [&](unsigned thread)
  {
    try
    {
      for (size_t i; (i = next++) < count;)
        if constexpr (std::is_invocable_v<const F&, size_t, unsigned>)
          work(i, thread);
        else
          work(i);
    }
    catch (const std::bad_alloc&)
    {
      outOfMemory = true;
    }
  };
  onThreads(unsigned(std::max<size_t>(1, std::min<size_t>(threads, count))), take);
  if (outOfMemory)
    throw std::bad_alloc();
}

// How many threads emit a level of so many functions: one of a few is one thread's (waking another takes 50 us, a tenth of what
// many a function takes), and until 2026-12-29 one of up to 63 was. The last levels of the game's debug build, each asked for
// by the one before, took 24 ms so.
static unsigned threadsForLevel(size_t count, unsigned threads)
{
  return unsigned(std::min<size_t>(threads, count < 64 ? 1 + count / 4 : count));
}

// SharedText::finish on `threads` threads, the same text: the entries sorted in parts at once, then cut into as many ranges by
// their order, each range merged out of the parts and copied to its place in the text on a thread of its own. (On one thread
// the shared declarations' finish was 12 ms of the game's debug build, with every other core idle; merged pairwise, level by
// level, until 2026-12-29, the last merges on one thread and on two, 6 ms.) A bad_alloc on any thread is thrown here, as
// finish threw it.
static void finishOnThreads(SharedText& shared, unsigned threads)
{
  std::vector<std::string>& entries = shared.entries;
  const size_t n = entries.size(), parts = std::min<size_t>(threads, std::min<size_t>(32, n / 4096));
  if (parts < 2)
  {
    shared.finish();
    return;
  }
  using Views = std::vector<std::string_view>;
  std::vector<Views> sorted(parts), ranges(parts);
  forEachOnThreads(unsigned(parts), parts, [&](size_t i)
  {
    sorted[i].assign(entries.begin() + n * i / parts, entries.begin() + n * (i + 1) / parts);
    std::sort(sorted[i].begin(), sorted[i].end());
  });
  // (a range begins at one of the entries that divide the parts evenly: equal ones, the same text, are in one range)
  Views dividing;
  for (const Views& part : sorted)
    for (size_t i = 1; i < parts; ++i)
      dividing.push_back(part[part.size() * i / parts]);
  std::sort(dividing.begin(), dividing.end());
  auto beginIn = [&](const Views& part, size_t r)
  {
    return r == 0 ? part.begin() : r == parts ? part.end() : std::lower_bound(part.begin(), part.end(), dividing[dividing.size() * r / parts]);
  };
  std::vector<size_t> at(parts + 1);
  forEachOnThreads(unsigned(parts), parts, [&](size_t r)
  {
    Views& range = ranges[r];
    std::vector<size_t> runs{0}; // where each part's entries end in it
    for (const Views& part : sorted)
    {
      range.insert(range.end(), beginIn(part, r), beginIn(part, r + 1));
      runs.push_back(range.size());
    }
    while (runs.size() > 2)
    {
      std::vector<size_t> merged{0};
      for (size_t i = 0; i + 1 < runs.size(); i += 2)
      {
        merged.push_back(runs[std::min(i + 2, runs.size() - 1)]);
        std::inplace_merge(range.begin() + runs[i], range.begin() + runs[i + 1], range.begin() + merged.back());
      }
      runs = std::move(merged);
    }
    for (std::string_view entry : range)
      at[r + 1] += entry.size();
  });
  at[0] = shared.text.size();
  std::partial_sum(at.begin(), at.end(), at.begin());
  shared.text.resize(at[parts]);
  forEachOnThreads(unsigned(parts), parts, [&](size_t r)
  {
    char* to = shared.text.data() + at[r];
    for (std::string_view entry : ranges[r])
    {
      memcpy(to, entry.data(), entry.size());
      to += entry.size();
    }
  });
  forEachOnThreads(unsigned(parts), parts, [&](size_t i)
  {
    for (size_t e = n * i / parts; e < n * (i + 1) / parts; ++e)
      std::string().swap(entries[e]);
  });
  entries.clear();
}

// A module's definitions in the order SharedText puts entries: by their text. Their places are sorted, and each definition is
// moved once: it is some 400 bytes, and moving them as they were sorted took 15 ms of the game's debug build on every thread.
static void sortByText(std::vector<Shared::Definition>& definitions)
{
  std::vector<std::pair<std::string_view, uint32_t>> order;
  order.reserve(definitions.size());
  for (const Shared::Definition& d : definitions)
    order.push_back({d.text, uint32_t(order.size())});
  std::sort(order.begin(), order.end());
  std::vector<Shared::Definition> sorted;
  sorted.reserve(definitions.size());
  for (const auto& [text, place] : order)
    sorted.push_back(std::move(definitions[place]));
  definitions = std::move(sorted);
}

// --stub-missing: the definition of a function that was left out, which reports it and aborts when
// called (ret and params as its declaration has them, or `void` and `()` for one known by name only:
// a call names it with its own type). In every module that uses it: linkonce_odr.
std::string codegen::stubText(const std::string& name, const std::string& ret, const std::string& params, const std::string& message)
{
  std::string inner = name.size() > 2 && name[1] == '"' ? name.substr(2, name.size() - 3) : name.substr(1);
  std::string bytes = message + '\0', escaped;
  for (unsigned char c : bytes)
    if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\')
      escaped += char(c);
    else
    {
      char buf[8];
      snprintf(buf, sizeof buf, "\\%02X", c);
      escaped += buf;
    }
  std::string constant = "@\"kpp.missing:" + inner + "\"";
  return "$" + name.substr(1) + " = comdat any\n" + constant + " = private unnamed_addr constant [" + std::to_string(bytes.size()) + " x i8] c\"" +
         escaped + "\"\ndefine linkonce_odr " + ret + " " + name + params + " comdat {\nentry:\n  call void @kpp_missing(ptr " + constant +
         ")\n  unreachable\n}\n";
}

// The global names a module's text uses without a definition or declaration (functions an error
// left out, with --keep-going), each declared as `declare void @name()`: with opaque pointers a
// call may name a function of another type, so the module compiles and the link reports the name.
// With stubs (--stub-missing), each is defined as a stub instead (stubText), its message the one
// stubs gives it or its name.
static std::string declareUndefined(const std::string& text, const NameKeyMap<std::string>* stubs = nullptr,
                                    NameKeySet* stubbed = nullptr)
{
  auto nameAt = [&](size_t i) -> std::string
  {
    size_t end;
    if (i + 1 < text.size() && text[i + 1] == '"')
    {
      end = text.find('"', i + 2);
      end = end == std::string::npos ? text.size() : end + 1;
    }
    else
    {
      end = i + 1;
      while (end < text.size() && (isalnum((unsigned char)text[end]) || strchr("-$._", text[end])))
        ++end;
    }
    return text.substr(i, end - i);
  };
  NameKeySet known, used;
  for (size_t line = 0; line < text.size();)
  {
    size_t next = text.find('\n', line);
    next = next == std::string::npos ? text.size() : next + 1;
    if (text.compare(line, 7, "define ") == 0 || text.compare(line, 8, "declare ") == 0)
    {
      size_t at = text.find(" @", line);
      if (at != std::string::npos && at < next)
        known.insert(nameAt(at + 1));
    }
    else if (text[line] == '@')
      known.insert(nameAt(line)); // `@name = ... global ...`
    line = next;
  }
  // A quoted name or string (`@"f::__lambda_1_2@10834::operator()()"`, c"name@factorio.com") and a
  // comment are skipped whole: an '@' inside them names nothing.
  for (size_t i = text.find_first_of("\"@;"); i != std::string::npos; i = text.find_first_of("\"@;", i + 1))
  {
    if (text[i] == '"' || text[i] == ';')
    {
      i = text.find(text[i] == '"' ? '"' : '\n', i + 1);
      if (i == std::string::npos)
        break;
      continue;
    }
    std::string name = nameAt(i);
    if (name.size() > 1 && name.rfind("@llvm.", 0) != 0 && !known.count(name))
      used.insert(name);
    i += name.size() - 1;
  }
  // The stubs' runtime is a shared function, which a debug build of several modules defines in one
  // home module: the others declare it for their stubs (made after their declarations were, or in
  // their text already: a program piece's), never stub it. Taken for a function left out, it was
  // defined twice there, `declare void @kpp_missing(ptr)` and a stub `define ... @kpp_missing()`, and
  // clang rejected the module (spec language/stub_missing_in_several_modules).
  bool usesRuntime = used.erase("@kpp_missing") > 0;
  std::vector<std::string> sorted(used.begin(), used.end());
  std::sort(sorted.begin(), sorted.end());
  std::string out = sorted.empty() && !usesRuntime ? "" : "\n; left out by codegen errors (--keep-going)\n";
  if (((stubs && !sorted.empty()) || usesRuntime) && !known.count("@kpp_missing"))
    out += "declare void @kpp_missing(ptr)\n";
  for (const std::string& name : sorted)
    if (stubs)
    {
      auto it = stubs->find(name);
      out += stubText(name, "void", "()", it != stubs->end() ? it->second : name);
      if (stubbed)
        stubbed->insert(name);
    }
    else
      append(out, "declare void ", name, "()\n");
  return out;
}

std::string_view codegen::Shared::homeKey(std::string_view name)
{
  if (const size_t lambda = name.find("::__lambda_"); lambda != std::string_view::npos)
  {
    // (back to where the name of the function that writes it starts: an argument's after its < or comma)
    size_t start = lambda;
    for (int depth = 0; start > 0; --start)
    {
      const char c = name[start - 1];
      if (c == '>' || c == ')')
        ++depth;
      else if (depth == 0 && (c == '<' || c == '(' || c == ',' || c == ' ' || c == '"'))
        break;
      else if (c == '<' || c == '(')
        --depth;
    }
    return name.substr(start, lambda - start);
  }
  std::string_view key = name;
  bool instance = false; // (a < outside () came before)
  int depth = 0;
  for (size_t i = 0; i < name.size() && (name[i] != '(' || depth != 0); ++i)
  {
    if (name[i] == '<')
    {
      ++depth;
      instance = true;
    }
    else if (name[i] == '>')
      --depth;
    else if (instance && depth == 0 && name.substr(i).starts_with("::"))
      key = name.substr(0, i++);
  }
  return key;
}

// Where in the shared declarations' text, its entries in order (SharedText::finish), the first one starts that does not sort
// before `key`, an entry or how one begins. Before the first type line an entry starts at a comdat's line (the global's line
// after it may be its second), from there on at each line that begins with a sigil, `declare ` or `define ` (no line of a
// definition's body does).
static size_t entryPlace(const Shared& sh, std::string_view key)
{
  const std::string_view text = sh.decls.text;
  const size_t types = sh.typeLines.empty() ? text.size() : size_t(sh.typeLines.front().line.data() - text.data());
  auto starts = [&](size_t line)
  {
    const std::string_view rest = text.substr(line);
    if (line < types)
      return rest.starts_with("$");
    return rest.starts_with("%") || rest.starts_with("@") || rest.starts_with("declare ") || rest.starts_with("define ");
  };
  size_t low = 0, high = text.size(); // (the entries before low sort before key, the one at high and those after it do not)
  while (low < high)
  {
    size_t entry = low + (high - low) / 2; // (a byte of an entry: the start of that one)
    for (;; --entry)
    {
      const size_t end = entry ? text.rfind('\n', entry - 1) : std::string_view::npos;
      entry = end == std::string_view::npos ? 0 : end + 1;
      if (entry <= low || starts(entry))
        break;
    }
    if (text.substr(entry, key.size()) >= key)
    {
      high = entry;
      continue;
    }
    low = entry;
    do
    {
      const size_t end = text.find('\n', low);
      low = end == std::string_view::npos ? text.size() : end + 1;
    } while (low < text.size() && !starts(low));
  }
  return low;
}

// The two lines of the shared declarations' text that define global `name` in its own comdat: `$name = comdat any` and its
// definition (one entry of the text, a string's or a reference's, or two). Both empty where the text has no such definition.
struct KeptGlobal
{
  std::string_view comdat, definition;
};

static KeptGlobal keptGlobal(const Shared& sh, std::string_view name)
{
  const std::string_view text = sh.decls.text;
  auto lineAt = [&](size_t at, const std::string& head)
  { return text.substr(at).starts_with(head) ? text.substr(at, text.find('\n', at) - at + 1) : std::string_view(); };
  const std::string comdat = "$" + std::string(name.substr(1)) + " = comdat any\n", head = std::string(name) + " = linkonce_odr ";
  KeptGlobal kept;
  const size_t at = entryPlace(sh, comdat);
  kept.comdat = lineAt(at, comdat);
  if (kept.comdat.empty())
    return {};
  kept.definition = lineAt(at + comdat.size(), head);
  if (kept.definition.empty())
    kept.definition = lineAt(entryPlace(sh, head), head);
  return kept.definition.empty() ? KeptGlobal() : kept;
}

// The global whose definition in its own comdat an entry of the shared declarations holds, or one of its two lines
// (keptGlobal's); an empty name for any other entry.
static std::string globalOfEntry(std::string_view entry)
{
  static constexpr std::string_view comdat = " = comdat any\n", definition = " = linkonce_odr ";
  std::string name;
  if (entry.starts_with("$"))
  {
    const size_t is = entry.find(comdat);
    if (is == std::string_view::npos || entry.find('\n') + 1 != is + comdat.size())
      return {};
    name = "@" + std::string(entry.substr(1, is - 1));
    entry.remove_prefix(is + comdat.size());
    if (entry.empty())
      return name;
  }
  const size_t is = entry.find(definition);
  if (!entry.starts_with("@") || is == std::string_view::npos || entry.find('\n') + 1 != entry.size() || (!name.empty() && entry.substr(0, is) != name))
    return {};
  return std::string(entry.substr(0, is));
}

// Calls part(text) for the shared declarations' text in parts, without the definitions of the globals that are no more
// (Shared::globalsGone), which name what they were made for.
template<typename F>
static void eachKeptDeclarations(const Shared& sh, F&& part)
{
  const std::string_view text = sh.decls.text;
  std::vector<std::string_view> gone;
  for (const std::string& name : sh.globalsGone)
    if (const KeptGlobal kept = keptGlobal(sh, name); !kept.definition.empty())
      gone.insert(gone.end(), {kept.comdat, kept.definition});
  std::sort(gone.begin(), gone.end(), [](std::string_view a, std::string_view b) { return a.data() < b.data(); });
  const char* from = text.data();
  for (std::string_view line : gone)
  {
    if (line.data() > from)
      part(std::string_view(from, size_t(line.data() - from)));
    from = line.data() + line.size();
  }
  if (from < text.data() + text.size())
    part(std::string_view(from, size_t(text.data() + text.size() - from)));
}

// What a compile server's build changes in the shared declarations' text: whole lines taken out of it, and entries put in where
// they sort, as in a build from scratch.
struct DeclarationChanges
{
  explicit DeclarationChanges(Shared& sh) : sh(sh) {}
  void takeOut(std::string_view lines) { this->replace(lines, std::string()); }
  void replace(std::string_view lines, std::string by)
  {
    this->changes.push_back({size_t(lines.data() - this->sh.decls.text.data()), lines.size(), std::move(by)});
  }
  void putIn(std::string entry)
  {
    const size_t at = entryPlace(this->sh, entry);
    this->changes.push_back({at, 0, std::move(entry)});
  }
  // The text with them, the tables made from it made again.
  void make(Emitter& e)
  {
    if (this->changes.empty())
      return;
    // (what goes in at a place in its entries' order, before what goes from there)
    std::sort(this->changes.begin(), this->changes.end(), [](const Change& a, const Change& b)
    { return std::tuple(a.at, a.length != 0, std::string_view(a.entry)) < std::tuple(b.at, b.length != 0, std::string_view(b.entry)); });
    const std::string_view text = this->sh.decls.text;
    std::string made;
    size_t size = text.size(), from = 0;
    for (const Change& change : this->changes)
      size += change.entry.size();
    made.reserve(size);
    for (const Change& change : this->changes)
    {
      made.append(text.substr(from, change.at - from));
      made += change.entry;
      from = change.at + change.length;
    }
    made.append(text.substr(from));
    this->sh.decls.text = std::move(made);
    this->sh.typeLines.clear();
    this->sh.typeIndex.clear();
    e.prepareModuleTexts();
  }

  struct Change
  {
    size_t at, length;
    std::string entry;
  };
  Shared& sh;
  std::vector<Change> changes;
};

// The entry of the shared definitions' text (SharedText::finish's) that defines function `name` in its own comdat, its
// `$name = comdat any` line and its definition (Emitter::emitEnumStr's), or empty.
static std::string sharedEntryOf(std::string_view text, const std::string& name)
{
  const std::string comdat = "$" + name.substr(1) + " = comdat any\n";
  size_t at = text.starts_with(comdat) ? 0 : text.find("\n" + comdat);
  if (at == std::string_view::npos)
    return {};
  at += at ? 1 : 0;
  size_t define = at + comdat.size(), end = text.find("\n}\n", define);
  if (!text.substr(define).starts_with("define ") || text.substr(define, text.find('\n', define) - define).find(" " + name + "(") == std::string_view::npos ||
      end == std::string_view::npos)
    return {};
  return std::string(text.substr(at, end + 3 - at));
}

// Module k's own definitions of string literals the shared declarations (which every module carries)
// came to define too, after the module's: dropped (Emitter::constantName), with the module's record of them
// (Shared::LiteralShard::modules): once the shared declarations define one no more, the module defines it again.
static void dropSharedLiterals(Shared& sh, unsigned k, std::vector<std::string>& entries)
{
  std::erase_if(entries, [&](const std::string& e) {
    if (!e.starts_with("$.str.") && !e.starts_with("$.wstr.") && !e.starts_with("$.data.") && !e.starts_with("$.params."))
      return false;
    std::string name = "@" + e.substr(1, e.find(" = comdat") - 1);
    Shared::LiteralShard& shard = sh.literalShard(name);
    std::lock_guard lock(shard.mutex);
    if (!shard.shared.count(name))
      return false;
    if (k < shard.modules.size())
      shard.modules[k].erase(name);
    return true;
  });
}

// A module's own literals (`$.str.X = comdat any` with its definition) that none of its texts names any more: the ones of a
// body edited or removed since (its literal changed, its function gone), which a build from scratch does not have (until
// 2026-11-22 a release build's server kept them: --verify-incremental, "what it wrote differs", after a test was renamed).
// The module's record of each literal dropped goes with it (Shared::LiteralShard::modules, each emitter's constantCache), so
// that a later use defines it again (until 2026-11-23 a literal changed and changed back named an undefined literal). A
// function's parameter names (`@.params.`, a `methods(T)` descriptor's parameterNames) are one too: until 2026-12-13 a table
// asked for by an instance that an edit took out stayed in its module, with the strings it names, where a build from scratch
// defines it in the module of the instance that asks for it now
// (spec kpp/server_parameter_names_of_an_instance_taken_out_go_with_it). A build from scratch whose modules are written with
// all of their own declarations (a release build's: moduleText) drops them too, where an inlined call left out its argument's
// (`take("dropped")` emitted as the body of `i32 take(const char*) { return 1; }`): until 2026-12-13 it kept them, and the
// server's build that assembled the module again after an edit did not (spec kpp/server_literal_of_an_argument_inlined_away_
// is_in_no_module). Gives the keys of the literals dropped in the emitters' constantCache, which forgetConstants takes out.
static std::vector<std::string> dropUnusedLiterals(Shared& sh, unsigned k, std::vector<std::string>& entries)
{
  auto literal = [](const std::string& e)
  { return e.starts_with("$.str.") || e.starts_with("$.wstr.") || e.starts_with("$.data.") || e.starts_with("$.params."); };
  NameViewKeySet named; // (the literals' names alone, `@.str.X`: the only ones asked for)
  auto scan = [&](std::string_view text)
  {
    irNamesIn(text, [&](size_t at, size_t length)
    {
      if (length > 2 && text[at + 1] == '.')
        named.insert(text.substr(at, length));
    });
  };
  // (a definition's names: every name its text names, once, Shared::definitionOf. Until 2026-12-14 each whole text was scanned
  // again: the game's codegen after a data member was added, which assembles every module again, took 2.68 s, now 2.43 s)
  for (const Shared::Definition& d : sh.definitions[k])
    for (auto [at, length] : d.names)
      if (length > 2 && d.text[at + 1] == '.')
        named.insert(std::string_view(d.text).substr(at, length));
  for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
    scan(o.text);
  for (const std::string& e : entries)
    if (!literal(e))
      scan(e);
  // (a literal named by another literal's data, a constant array of pointers to them, stays with it)
  for (bool more = true; more;)
  {
    more = false;
    for (const std::string& e : entries)
      if (literal(e) && named.count("@" + e.substr(1, e.find(" = comdat") - 1)))
        irNamesIn(e, [&](size_t at, size_t length)
        {
          if (length > 2 && e[at + 1] == '.')
            more |= named.insert(std::string_view(e).substr(at, length)).second;
        });
  }
  std::vector<std::string> dropped, keys;
  std::erase_if(entries, [&](const std::string& e)
  {
    std::string name = "@" + e.substr(1, e.find(" = comdat") - 1);
    if (!literal(e) || named.count(name))
      return false;
    dropped.push_back(std::move(name));
    return true;
  });
  for (const std::string& name : dropped)
  {
    Shared::LiteralShard& shard = sh.literalShard(name);
    std::string contents;
    {
      std::lock_guard lock(shard.mutex);
      if (k < shard.modules.size())
        shard.modules[k].erase(name);
      if (auto it = shard.contents.find(name); it != shard.contents.end())
        contents = it->second;
    }
    size_t dot = name.find('.', 2); // (`@.str.`, `@.wstr.`, `@.data.`, `@.params.`: the prefix constantName was given)
    keys.push_back(std::to_string(k) + "|" + name.substr(0, dot + 1) + "|" + contents);
  }
  return keys;
}

// The literals dropUnusedLiterals dropped, out of every emitter's constantCache (a later use defines them again).
static void forgetConstants(std::vector<std::unique_ptr<Emitter>>& emitters, const std::vector<std::string>& keys)
{
  for (const std::string& key : keys)
    for (auto& em : emitters)
      em->constantCache.erase(key);
}

// A module's own vtables and descriptors (an entry of its declarations each: Emitter::useVtable, useDescriptor) that it is
// no longer asked for: no text of it stores the vtable or names the descriptor any more (Shared::tableUsers: the functions
// that did are gone or emitted again without it), and for a descriptor no table that stays names it either (a vtable its
// class's, a descriptor its bases'). A build from scratch gives a module the tables its texts ask for and no other; a debug
// build's pieces left the others out where they are written (Emitter::moduleText), a release build's module, written with
// all of its declarations, kept them (until 2026-11-25: kpp/server_class_no_longer_constructed_keeps_no_vtable_release). The
// module's record of each goes with it (Shared::vtablesIn), so that a later use gives it the table again.
static void dropUnusedTables(Shared& sh, unsigned k, std::vector<std::string>& entries)
{
  NameKeyMap<std::vector<uint64_t>>& users = sh.tableUsers[k];
  NameKeySet& have = sh.vtablesIn[k];
  struct Table
  {
    size_t entry;
    std::string name; // the name the module records it by: the vtable's, the descriptor's
    bool kept;
  };
  std::vector<Table> tables;
  for (size_t i = 0; i < entries.size(); ++i)
  {
    std::string_view text = entries[i];
    if (!text.starts_with("$\""))
      continue; // (a table's entry starts with its comdat's line, `$"vtable.X" = comdat any`, `$"??_7X@@6B@"`, `$"typeinfo.X"`)
    for (size_t from = 0; from < text.size();)
    {
      size_t end = text.find('\n', from);
      end = end == std::string_view::npos ? text.size() : end + 1;
      std::string_view line = text.substr(from, end - from);
      if (size_t is = line.find(" = "); line.starts_with("@") && is != std::string_view::npos)
        if (auto recorded = have.find(line.substr(0, is)); recorded != have.end())
        {
          auto asked = users.find(*recorded);
          tables.push_back({i, *recorded, asked != users.end() && !asked->second.empty()});
          break;
        }
      from = end;
    }
  }
  if (std::all_of(tables.begin(), tables.end(), [](const Table& t) { return t.kept; }))
    return;
  for (bool more = true; more;)
  {
    more = false;
    NameViewKeySet named;
    for (const Table& t : tables)
      if (t.kept)
        irNamesIn(entries[t.entry], [&](size_t at, size_t length) { named.insert(std::string_view(entries[t.entry]).substr(at, length)); });
    for (Table& t : tables)
      if (!t.kept && named.count(t.name))
        t.kept = more = true;
  }
  std::vector<char> gone(entries.size(), 0);
  for (const Table& t : tables)
    if (!t.kept)
    {
      gone[t.entry] = 1;
      have.erase(t.name);
      users.erase(t.name);
    }
  std::vector<std::string> left;
  for (size_t i = 0; i < entries.size(); ++i)
    if (!gone[i])
      left.push_back(std::move(entries[i]));
  entries = std::move(left);
}

unsigned codegenOutputModules(unsigned moduleCount, bool debug, bool optimize)
{
  return moduleCount > 1 && debug && !optimize ? 2 * moduleCount : moduleCount;
}

unsigned codegenEditPieces(const CodegenSession& session)
{
  return session.shared ? unsigned(session.shared->editFiles.size()) : 0;
}

size_t addEditPieces(CodegenSession& session, const std::vector<std::string>& paths, std::vector<std::string>& pieces)
{
  if (!session.shared || !session.shared->splitPieces)
    return 0;
  Shared& sh = *session.shared;
  size_t added = 0;
  for (const std::string& path : paths)
    for (auto& [file, module] : sh.fileModule)
      if (file->path == path && !sh.editPieceOfFile.count(file))
      {
        const size_t e = size_t(std::find(sh.editFiles.begin(), sh.editFiles.end(), nullptr) - sh.editFiles.begin());
        if (e == sh.editFiles.size())
        {
          sh.editFiles.push_back(nullptr);
          pieces.push_back(std::string());
        }
        sh.editFiles[e] = file;
        pieces[e] = path;
        sh.editPieceOfFile[file] = unsigned(e);
        sh.editModulesNow.push_back(module);
        ++added;
        break;
      }
  return added;
}

// The module of each of the program's files, in their list's order, as the division says: a file it has not takes the one of the file
// before it (the first ones: of the first that it has), which the division has from now on.
static std::vector<unsigned> modulesOfFiles(const std::vector<std::unique_ptr<ParsedFile>>& files, FileModules& division)
{
  constexpr unsigned none = ~0u;
  std::vector<unsigned> modules(files.size(), none);
  for (size_t i = 0; i < files.size(); ++i)
    if (auto it = division.moduleOf.find(files[i]->path); it != division.moduleOf.end())
      modules[i] = it->second;
  auto first = std::find_if(modules.begin(), modules.end(), [](unsigned module) { return module != none; });
  unsigned last = first == modules.end() ? 0 : *first;
  for (size_t i = 0; i < files.size(); ++i)
    if (modules[i] != none)
      last = modules[i];
    else
      modules[i] = division.moduleOf[files[i]->path] = last;
  return modules;
}

bool fileModulesNow(CodegenSession& session, const std::vector<std::unique_ptr<ParsedFile>>& files, FileModules& division)
{
  if (!session.shared || division.moduleOf.empty())
    return false;
  Shared& sh = *session.shared;
  const std::vector<unsigned> modules = modulesOfFiles(files, division);
  if (division.moduleOf.size() > division.files + std::max<size_t>(16, division.files / 8))
    return false;
  std::unordered_map<ParsedFile*, unsigned> now;
  now.reserve(files.size());
  for (size_t i = 0; i < files.size(); ++i)
    now.emplace(files[i].get(), modules[i]);
  for (const ParsedFile*& file : sh.editFiles)
    if (file && !now.count(const_cast<ParsedFile*>(file)))
    {
      sh.editPieceOfFile.erase(file);
      file = nullptr;
      sh.editModulesNow.push_back(0); // (an empty piece is module 0's: Shared::editModule)
    }
  sh.fileModule = std::move(now);
  return true;
}

// The edit pieces of module k (Shared::editFiles): their output modules.
static std::vector<unsigned> editPiecesOf(const Shared& sh, unsigned k)
{
  std::vector<unsigned> pieces;
  for (unsigned e = 0; e < sh.editFiles.size(); ++e)
    if (sh.editModule(e) == k)
      pieces.push_back(2 * sh.moduleCount + e);
  return pieces;
}

// Which of module k's pieces an owner's texts go in (a debug build in pieces): 0 its program piece, 1 its instance piece, 2 + e
// edit piece e (as programPieceText's edit and moduleText's instancePiece take them).
static unsigned pieceOfOwner(const Shared& sh, unsigned k, const std::string& owner)
{
  if (!sh.programOwned(owner))
    return 1;
  int piece = sh.editPieceOf(owner);
  return piece >= 0 && sh.editModule(unsigned(piece)) == k ? 2 + unsigned(piece) : 0;
}

// A debug build in pieces (Shared::splitPieces): what each of module k's pieces is assembled from, one hash a piece, into inputs
// by output number (its program piece k, its instance piece M + k, its edit pieces 2M + e; never 0). A piece's own texts
// (pieceOfOwner's): its definitions, and a program or edit piece's owned entries (an instance's are its module's declarations);
// the instance piece's also the names the module's other pieces define (it declares those it names), the debug definitions of the
// classes homed in it and, module 0's, the startup list; and folding's (Shared::foldInstances): the names of the instances left
// out of the piece, whose texts are not in it (it declares those it names, by a function's declare line: its trace), and the
// aliases it defines of each one kept. Each text's hash is summed into its piece's, as the pieces sort their texts. Then what a
// piece takes units from by name: its module's own declarations (the kept entries and the instances' owned entries), and shared:
// the shared declarations but their type lines, and the shared definitions. What else a piece takes by name or key, a type line,
// a debug type or a global's debug text, a function's declare line, is its trace's (Shared::PieceTrace), and a literal is named by
// its contents. A piece whose inputs are those its last assembly took, and whose trace stands, has the text it had (rebuildModules).
static void pieceInputsOf(Emitter& e, const Shared& sh, unsigned k, uint64_t shared, std::vector<uint64_t>& inputs)
{
  const size_t slots = 2 + sh.editFiles.size();
  std::vector<uint64_t> sums(slots, 0), counts(slots, 0);
  auto addHash = [&](unsigned slot, uint64_t kind, uint64_t hash)
  {
    uint64_t h = hash ^ kind;
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull; // (splitmix64's finish: the sum's terms each well mixed)
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    sums[slot] += h ^ (h >> 31);
    ++counts[slot];
  };
  auto add = [&](unsigned slot, uint64_t kind, std::string_view text) { addHash(slot, kind, NameHash::hash(text.data(), text.size())); };
  std::string aliases;
  for (const Shared::Definition& d : sh.definitions[k])
  {
    unsigned slot = pieceOfOwner(sh, k, d.owner);
    const bool leftOut = sh.folded.count(d.name) != 0;
    if (!leftOut)
      addHash(slot, 1, d.text.hash()); // (kept with the text)
    if (slot != 1 && !d.name.empty())
      add(1, 2, d.name);
    if (leftOut)
      add(slot, 7, d.name);
    else if (auto it = sh.foldedInto.find(d.name); it != sh.foldedInto.end())
    {
      aliases = d.name; // (its aliases in their order, as its piece's text writes them)
      for (const std::string& name : it->second)
        append(aliases, " ", name);
      add(slot, 8, aliases);
    }
  }
  for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
    if (sh.programOwned(o.owner))
      add(pieceOfOwner(sh, k, o.owner), 3, o.text);
  if (k == 0)
    add(1, 4, e.ctorsText(0));
  if (k < sh.debugHomes.size())
    for (uint64_t key : sh.debugHomes[k])
      if (const Shared::DebugTypeText* type = sh.findDebugType(key))
      {
        add(1, 5 + key * 0x9E3779B97F4A7C15ull, type->definition);
        add(1, 6 + key * 0x9E3779B97F4A7C15ull, type->text);
      }
  const std::string& own = sh.moduleDecls[k].text;
  const uint64_t module = NameHash::hash(own.data(), own.size());
  for (unsigned slot = 0; slot < slots; ++slot)
  {
    if (slot >= 2 && sh.editModule(slot - 2) != k)
      continue;
    const uint64_t parts[] = {sums[slot], counts[slot], module, shared, std::min(slot, 2u)};
    const uint64_t h = NameHash::hash(reinterpret_cast<const char*>(parts), sizeof parts);
    inputs[slot == 0 ? k : slot == 1 ? sh.moduleCount + k : 2 * sh.moduleCount + (slot - 2)] = h ? h : 1;
  }
}

// What every piece takes by name from the program's shared texts (pieceInputsOf's shared): the shared declarations but their type
// lines, which each piece's trace holds those of (Shared::PieceTrace: a class's layout changed, the pieces that hold its line are
// assembled again, not every piece), how many type lines there are, and the shared definitions.
static uint64_t pieceSharedInputs(const Shared& sh, unsigned threads)
{
  const std::string& text = sh.decls.text;
  const char* const end = text.data() + text.size();
  auto after = [&](const Shared::TypeLine& t) { return std::min(end, t.line.data() + t.line.size() + 1); };
  // The declarations between the type lines in parts, each of so many type lines and what stands before them, the last with what
  // stands after them all; and the shared definitions, the largest text, by themselves.
  constexpr size_t together = 1024;
  const size_t lines = sh.typeLines.size(), parts = lines / together + 1;
  std::vector<uint64_t> hashes(parts + 1, 0);
  std::atomic<bool> inText{true}; // (the type lines are views into the text, in its order: else it is hashed whole)
  std::atomic<size_t> next{0};
  auto hash = [&](unsigned)
  {
    for (size_t part; (part = next++) <= parts;)
    {
      if (part == 0)
      {
        hashes[parts] = NameHash::hash(sh.shared.text.data(), sh.shared.text.size());
        continue;
      }
      const size_t first = (part - 1) * together, last = std::min(lines, part * together);
      const char* from = first ? after(sh.typeLines[first - 1]) : text.data();
      uint64_t h = 0;
      for (size_t t = first; t < last; ++t)
      {
        std::string_view line = sh.typeLines[t].line;
        if (line.data() < from || line.data() + line.size() > end)
        {
          inText = false;
          return;
        }
        h = (h ^ NameHash::hash(from, size_t(line.data() - from))) * 0x9E3779B97F4A7C15ull;
        from = after(sh.typeLines[t]);
      }
      if (part == parts)
        h = (h ^ NameHash::hash(from, size_t(end - from))) * 0x9E3779B97F4A7C15ull;
      hashes[part - 1] = h;
    }
  };
  onThreads(unsigned(std::max<size_t>(1, std::min<size_t>(threads, parts + 1))), hash);
  if (!inText)
    hashes.assign({NameHash::hash(text.data(), text.size()), hashes[parts], 1});
  hashes.push_back(lines);
  return NameHash::hash(reinterpret_cast<const char*>(hashes.data()), hashes.size() * sizeof hashes[0]);
}

// The hashes of the texts a piece's trace takes by name or key (Shared::PieceTrace): each type line's, and each debug type's text
// and definition, made again as each build assembles, its texts made by then. (A build of few modules takes those it asks about
// alone, Shared::takenTextsHashed.)
static void hashTakenTexts(Shared& sh, unsigned threads)
{
  sh.takenTextsHashed = true;
  const size_t lines = sh.typeLines.size();
  sh.typeLineHashes.resize(lines);
  constexpr size_t together = 1024;
  std::atomic<size_t> nextLines{0}, nextShard{sh.fullDebugInfo ? 0 : Shared::debugTypeShardCount};
  auto hash = [&](unsigned)
  {
    for (size_t from; (from = nextLines.fetch_add(together)) < lines;)
      for (size_t t = from; t < std::min(lines, from + together); ++t)
        sh.typeLineHashes[t] = takenTextHash(sh.typeLines[t].line);
    for (size_t s; (s = nextShard++) < Shared::debugTypeShardCount;)
      for (auto& entry : sh.debugTypeShards[s].types)
      {
        entry.second.textHash = takenTextHash(entry.second.text);
        entry.second.definitionHash = takenTextHash(entry.second.definition);
      }
  };
  onThreads(std::max(1u, threads), hash);
}

// Whether each text a piece's last assembly took by name or key is the one there now (its trace, Shared::PieceTrace).
static bool pieceTraceStands(const Shared& sh, const Shared::PieceTrace& trace)
{
  if (!trace.complete)
    return false;
  for (auto [t, hash] : trace.types)
    if (t >= sh.typeLines.size() || takenTypeLineHash(sh, t) != hash)
      return false;
  for (const Shared::TakenDebugType& taken : trace.debugTypes)
    if (takenDebugTypeHash(sh, sh.findDebugType(taken.key), taken.homed) != taken.hash)
      return false;
  for (auto [key, hash] : trace.debugGlobals)
    if (takenDebugGlobalHash(sh, key) != hash)
      return false;
  for (const auto& [name, hash] : trace.declarations)
    if (takenDeclarationHash(sh, name, trace.requests) != hash)
      return false;
  return true;
}

CodegenResult generateLLVM(std::vector<std::unique_ptr<ParsedFile>>& files, GlobalScope& global, const SymbolTable& symbols,
                           const CodegenOptions& options, CodegenSessionPtr* keep, PieceStream* stream)
{
  // The emitter recurses as deep as the code it walks (long else-if chains, nested expressions),
  // so it runs on a thread with a 1 GB stack, reserved and committed only as it is used (on every
  // host: Linux's 8 MB main stack is less than the game needs).
  struct Job
  {
    std::vector<std::unique_ptr<ParsedFile>>* files;
    GlobalScope* global;
    const SymbolTable* symbols;
    const CodegenOptions* options;
    CodegenSessionPtr* keep;
    PieceStream* stream;
    CodegenResult result;
  } job{&files, &global, &symbols, &options, keep, stream, {}};
  host::LargeStackThread thread;
  if (host::startOnLargeStack(size_t(1) << 30, [](void* p)
  {
    auto* j = static_cast<Job*>(p);
    j->result = generate(*j->files, *j->global, *j->symbols, *j->options, j->keep, j->stream);
  }, &job, thread))
  {
    host::joinThread(thread);
    return std::move(job.result);
  }
  return generate(files, global, symbols, options, keep, stream);
}

// --stub-missing: the functions used without a definition that declsFor defines as stubs.
static size_t countUndefinedStubs(Shared& sh)
{
  size_t n = 0;
  if (sh.stubMissing)
    for (auto& [name, f] : sh.undefinedUses)
      n += !sh.definedIn.count(name);
  return n;
}

// emitFunction with the stack overflow caught. With a 1 GB stack an overflow means recursion
// without end; the fault may have struck inside the allocator, leaving the heap mid-update (a
// later allocation then spins forever), so nothing is allocated after it: the function's name
// goes out through a fixed buffer and the process ends.
static void emitInstantiation(Emitter& em, const Instantiation& item)
{
  if (item.depth > Emitter::maxInstantiationDepth)
  {
    em.reportTooDeep(item);
    return;
  }
  em.currentModule = item.module;
  em.currentRequestedBy = item.requestedBy;
  em.currentRequestedByContext = item.requestedByContext;
  em.currentChain = item.chain;
  em.currentDepth = item.depth;
  struct EmitCall { Emitter* e; const Instantiation* item; };
  EmitCall call{&em, &item};
#ifdef _WIN32
  if (callWithStackGuard([](void* p) {
    auto* c = static_cast<EmitCall*>(p);
    c->e->emitFunction(c->item->f, c->item->args, c->item->classTy, c->item->name, c->item->spelled);
  }, &call))
  {
    static char message[1024];
    int n = snprintf(message, sizeof message, "codegen: out of stack (recursion without end) in %.900s\n", em.currentFunctionName.c_str());
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, DWORD(n > 0 ? std::min(n, int(sizeof message) - 1) : 0), &written, nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
  }
#else
  em.emitFunction(item.f, item.args, item.classTy, item.name, item.spelled);
#endif
  em.currentRequestedBy.clear();
  em.currentChain.reset();
  em.currentDepth = 0;
}

// A function that the program writes, as a level's item: in its file's module.
static Instantiation programFunction(const Shared& sh, FunctionDecl* f)
{
  auto it = sh.fileModule.find(f->file);
  return {f, {}, nullptr, it == sh.fileModule.end() ? 0 : it->second, "", "", 0};
}

// An instantiation's step of the chain that asked for it (an error's notes): its first request's.
static std::shared_ptr<const RequestStep> requestStep(const Request& r)
{
  return std::make_shared<const RequestStep>(RequestStep{r.file, r.offset, r.fileEdits, r.byContext.empty() ? r.by : r.byContext, r.chain});
}

// Once everything that was asked for is emitted: the call operators that code calls and whose closures no code made
// (Emitter::emitUnmadeCallOperator), the lambdas of `using F = decltype([](i32 n) { ... });` where F's objects are made by F() alone. Not
// while there is an error, which may have kept the code that makes them from it, but where the program is built in spite of its
// errors (--stub-missing). How many there were: what they ask for is next.
static size_t emitUnmadeOperators(Shared& sh, std::vector<std::unique_ptr<Emitter>>& emitters)
{
  const auto failed = [](const std::unique_ptr<Emitter>& em) { return !em->errors.empty() || em->hiddenErrors; };
  if (!sh.stubMissing && std::any_of(emitters.begin(), emitters.end(), failed))
    return 0;
  std::vector<const Ty*> unmade;
  for (const auto& [name, closure] : sh.closureCalls)
    if (!sh.definedIn.count(name))
      unmade.push_back(closure);
  size_t emitted = 0;
  for (const Ty* closure : unmade)
    try
    {
      emitted += emitters[0]->emitUnmadeCallOperator(closure);
    }
    catch (Emitter::Unsupported&)
    {
      ++emitted; // (its error says why)
    }
  return emitted;
}

// The next level: what the emitters asked for (each function once: the names were claimed), in
// the order of their names, each with its first requester by name over all emitters
// (Emitter::levelRequests). A large one is collected on the emitters' threads (collectInParallel).
static bool collectInParallel(std::vector<std::unique_ptr<Emitter>>& emitters, std::vector<Instantiation>& level);
static void collectNextLevel(std::vector<std::unique_ptr<Emitter>>& emitters, std::vector<Instantiation>& level)
{
  if (collectInParallel(emitters, level))
    return;
  NameKeyMap<Request*> first;
  for (const Instantiation& item : level)
    first.emplace(item.name, nullptr);
  for (auto& em : emitters)
    for (auto& [name, r] : em->levelRequests)
      if (auto it = first.find(name); it != first.end() && (!it->second || r.by < it->second->by))
        it->second = &r;
  for (Instantiation& item : level)
    if (Request* r = first[item.name])
    {
      item.requestedBy = r->by;
      item.requestedByContext = r->byContext;
      item.depth = r->depth;
      item.chain = requestStep(*r);
    }
  for (auto& em : emitters)
    em->levelRequests.clear();
  std::sort(level.begin(), level.end(), [](const Instantiation& a, const Instantiation& b) { return a.name < b.name; });
}

// collectNextLevel's work for a level of at least 1,024 functions, all of it on as many threads as there are emitters
// (a sample sort): the emitters' worklists gathered, each on its emitter's thread, in their order; the names split
// into ranges by splitters taken from a sample of them; each range's items given their first requesters and sorted on
// a thread of its own; the ranges, in the splitters' order, are the level in the order of the names. On one thread,
// the gathering, an index of the names and a merge of sorted chunks took 17 of the 22 ms the game's largest
// collection took with the other emitters idle. Otherwise (a smaller level, a name twice or an empty one, whose order
// only the serial way gives) false, with the level gathered in the worklists' order and the requests kept.
static bool collectInParallel(std::vector<std::unique_ptr<Emitter>>& emitters, std::vector<Instantiation>& level)
{
  const unsigned threads = unsigned(emitters.size());
  std::vector<size_t> from(threads + 1); // emitter e's worklist goes to level[from[e], from[e + 1])
  for (unsigned e = 0; e < threads; ++e)
    from[e + 1] = from[e] + emitters[e]->worklist.size();
  const size_t n = from[threads];
  level.clear();
  auto gather = [&](unsigned e)
  {
    std::move(emitters[e]->worklist.begin(), emitters[e]->worklist.end(), level.begin() + from[e]);
    emitters[e]->worklist.clear();
  };
  const bool parallel = threads >= 2 && n >= 1024 && n < UINT32_MAX;
  level.resize(n);
  if (!parallel)
  {
    for (unsigned e = 0; e < threads; ++e)
      gather(e);
    return false;
  }
  onThreads(threads, gather);
  // The splitters: a sample of the names, sorted, each name once. Range b holds the names from splitters[b - 1] up to
  // splitters[b] (the first range from the start, the last to the end): a name's range does not depend on the
  // sample, which spreads the names over the threads.
  std::vector<std::string_view> splitters;
  {
    const size_t samples = std::min<size_t>(n, size_t(threads) * 16);
    splitters.reserve(samples);
    for (size_t s = 0; s < samples; ++s)
      splitters.push_back(level[s * n / samples].name);
    std::sort(splitters.begin(), splitters.end());
    std::vector<std::string_view> picked;
    for (unsigned c = 1; c < threads; ++c)
      if (std::string_view cut = splitters[size_t(c) * samples / threads]; picked.empty() || picked.back() < cut)
        picked.push_back(cut);
    splitters = std::move(picked);
  }
  const unsigned ranges = unsigned(splitters.size()) + 1;
  auto rangeOf = [&](std::string_view name) { return unsigned(std::upper_bound(splitters.begin(), splitters.end(), name) - splitters.begin()); };
  // Each thread: the range of each item of its chunk of the level (chunk c is level[bounds[c], bounds[c + 1])), and its
  // emitter's requests by the range of the name.
  std::vector<size_t> bounds(threads + 1);
  for (unsigned c = 0; c <= threads; ++c)
    bounds[c] = size_t(c) * n / threads;
  std::vector<uint32_t> rangeOfItem(n);
  std::vector<std::vector<uint32_t>> counts(threads, std::vector<uint32_t>(ranges));
  std::vector<std::vector<std::vector<std::pair<std::string_view, const Request*>>>> found(threads, std::vector<std::vector<std::pair<std::string_view, const Request*>>>(ranges));
  auto classify = [&](unsigned c)
  {
    for (size_t i = bounds[c]; i < bounds[c + 1]; ++i)
      ++counts[c][rangeOfItem[i] = rangeOf(level[i].name)];
    for (auto& [name, r] : emitters[c]->levelRequests)
      found[c][rangeOf(name)].push_back({name, &r});
  };
  onThreads(threads, classify);
  // The items' places, by range and in a range by chunk: order[at[r], at[r + 1]) are range r's items' indices.
  std::vector<size_t> at(ranges + 1);
  std::vector<std::vector<size_t>> place(threads, std::vector<size_t>(ranges));
  for (unsigned r = 0; r < ranges; ++r)
  {
    at[r + 1] = at[r];
    for (unsigned c = 0; c < threads; ++c)
    {
      place[c][r] = at[r + 1];
      at[r + 1] += counts[c][r];
    }
  }
  std::vector<uint32_t> order(n);
  auto scatter = [&](unsigned c)
  {
    for (size_t i = bounds[c]; i < bounds[c + 1]; ++i)
      order[place[c][rangeOfItem[i]]++] = uint32_t(i);
  };
  onThreads(threads, scatter);
  // Each range: its items' first requesters by name (over the emitters in their order, as the serial way takes them:
  // of two equal ones, the first emitter's), then its items sorted by name. A name twice or an empty one: the serial
  // way, for all of the level (what a range gave its items is what that way gives them).
  std::atomic<bool> serial{false};
  std::atomic<unsigned> nextRange{0};
  auto byName = [&](uint32_t a, uint32_t b) { return level[a].name < level[b].name; };
  auto sortRanges = [&](unsigned)
  {
    for (unsigned r; (r = nextRange++) < ranges;)
    {
      NameViewKeyMap<uint32_t> index; // the range's names, each its item's place in the range (k - at[r])
      index.reserve(at[r + 1] - at[r]);
      for (size_t k = at[r]; k < at[r + 1]; ++k)
        if (level[order[k]].name.empty() || !index.emplace(level[order[k]].name, uint32_t(k - at[r])).second)
        {
          serial = true;
          return;
        }
      std::vector<const Request*> best(at[r + 1] - at[r], nullptr);
      for (unsigned e = 0; e < threads; ++e)
        for (auto [name, request] : found[e][r])
          if (auto it = index.find(name); it != index.end())
            if (const Request*& b = best[it->second]; !b || request->by < b->by)
              b = request;
      for (size_t k = at[r]; k < at[r + 1]; ++k)
        if (const Request* request = best[k - at[r]])
        {
          Instantiation& item = level[order[k]];
          item.requestedBy = request->by;
          item.requestedByContext = request->byContext;
          item.depth = request->depth;
          item.chain = requestStep(*request);
        }
      std::sort(order.begin() + at[r], order.begin() + at[r + 1], byName);
    }
  };
  onThreads(threads, sortRanges);
  if (serial)
    return false;
  // The items moved in that order, and the requests and what pointed into them freed, each on its emitter's thread.
  std::vector<Instantiation> sorted(n);
  nextRange = 0;
  auto moveRanges = [&](unsigned e)
  {
    emitters[e]->levelRequests.clear();
    std::vector<std::vector<std::pair<std::string_view, const Request*>>>().swap(found[e]);
    for (unsigned r; (r = nextRange++) < ranges;)
      for (size_t k = at[r]; k < at[r + 1]; ++k)
        sorted[k] = std::move(level[order[k]]);
  };
  onThreads(threads, moveRanges);
  level = std::move(sorted);
  return true;
}

// Every name the build's texts define so far, each with the line defining it (a global's) or empty
// (a function's): the functions defined (definedIn), and the globals the shared declarations, the
// shared definitions and each module's own declarations define (not `external` ones). For the
// barrier check (Shared::checkBarrier), at the barrier and at the end.
static NameKeyMap<std::string> definedNames(const Shared& sh)
{
  NameKeyMap<std::string> names;
  for (const auto& [name, module] : sh.definedIn)
    names.emplace(name, std::string());
  auto globalsIn = [&](std::string_view text)
  {
    for (size_t pos = 0; pos < text.size();)
    {
      size_t end = text.find('\n', pos);
      if (end == std::string_view::npos)
        end = text.size();
      std::string_view line = text.substr(pos, end - pos);
      pos = end + 1;
      size_t eq = line.find(" = ");
      if (line.empty() || line[0] != '@' || eq == std::string_view::npos || line.substr(eq + 3).starts_with("external "))
        continue;
      names.emplace(std::string(line.substr(0, eq)), std::string(line));
    }
  };
  for (const std::string& entry : sh.decls.entries)
    globalsIn(entry);
  for (const std::string& entry : sh.shared.entries)
    globalsIn(entry);
  for (const SharedText& own : sh.moduleDecls)
    for (const std::string& entry : own.entries)
      globalsIn(entry);
  for (const std::vector<Shared::OwnedEntry>& owned : sh.ownedEntries)
    for (const Shared::OwnedEntry& o : owned)
      globalsIn(o.text);
  return names;
}

// The functions made on demand that no text of the program reaches. One is made when code that is emitted names it for the
// first time (Emitter::claimInstantiation, Shared::requested: a function template's instance, a member function of a class
// template's instance, a defaulted function, a local class's member function, a C header's inline function) or takes a lambda's
// function (its thunk, Shared::thunkClosures; the call operator of one written outside any function, Shared::ownCallOperators),
// so a build from scratch has none: each of its is named by a text that is no such function's own (a program function's
// definition or its lambdas', a global's constructor, a helper, a module's own declarations or the shared ones, the startup
// list), or by the texts of one that is reached (its definition, its lambdas', its static locals'). A compile server's build has
// one once an edit took its last naming away (the edited function called it, and calls it no more): rebuildLLVM drops those,
// with what only they named, as a build from scratch never makes them (until 2026-11-25 they stayed, the program right and its
// code not a build from scratch's: kpp/server_instance_member_function_no_longer_called). moduleTexts: the modules' own
// declarations read as finished (a build from scratch); a kept session's, read after it emitted, are its kept entries, the new
// ones and the owned entries. Sorted by name.
// asked (a kept session's): polymorphic classes laid out whose layout a dropped text used. Whether a text still uses each is
// asked with the rest, and those no text does are given in unusedAsked. A class's vtables name their functions whatever uses
// the class (below); an asked one's only when a text of no function made on demand, or a reached one's, uses its layout (a
// definition's recorded layouts), names one of its tables (a constructor stores the vtable's address, a constant object
// holds it), or is the layout of a class that holds it (a base, a member). Otherwise the class's member functions and its
// tables would keep each other: the functions named by the tables, the layout used by the functions. A class without tables may be
// asked about too, where it holds such a one: its layout is a use of that only where a text uses it in turn.
// failed: the instances whose emission failed, each reached or not as the others; failedAsks: what each function whose emission failed
// asked for (Emitter::failedRequests), as its text would have named it: a use by the program, or by the instance of failed that it is;
// failedLayouts: and the class layouts it used.
static std::vector<std::string> unreachedOnDemand(Shared& sh, unsigned threads, bool moduleTexts, const std::vector<const Ty*>& asked = {},
                                                  std::vector<const Ty*>* unusedAsked = nullptr, const std::vector<std::string>& failed = {},
                                                  const std::vector<std::pair<std::string, std::string>>& failedAsks = {},
                                                  const std::vector<std::pair<std::string, const Ty*>>& failedLayouts = {})
{
  // Those that have a definition: each module's found on the threads (Shared::requested is asked of every definition's name,
  // the game's 265,000), each with its name's hash, then numbered in the modules' order.
  const unsigned workers = std::max(1u, std::min(threads, sh.moduleCount));
  struct Made
  {
    const std::string* name;
    uint64_t hash;
  };
  std::vector<std::vector<Made>> madeIn(sh.moduleCount);
  std::atomic<unsigned> nextMade{0};
  auto findMade = [&](unsigned)
  {
    for (unsigned k; (k = nextMade++) < sh.moduleCount;)
      for (const Shared::Definition& d : sh.definitions[k])
        if (!d.name.empty() && d.name == d.owner &&
            (sh.requested.contains(d.name) || sh.thunkClosures.count(d.name) || (d.closure && sh.ownCallOperators.count(d.closure))))
          madeIn[k].push_back({&d.name, NameHash::hash(d.name.data(), d.name.size())});
  };
  onThreads(workers, findMade);
  size_t made = failed.size();
  for (const std::vector<Made>& in : madeIn)
    made += in.size();
  if (!made)
    return {};
  made += sh.constantOperators.size();
  // Each one's name -> its number: an open table of the numbers, a name placed by the hash taken on the threads (the game has
  // 170,000 of them, and a std::unordered_map of their names took 0.039 s to fill here, on one thread, of the 0.09 s all of this
  // took: its nodes, and each name hashed where its bytes were in no cache).
  size_t tableSize = 16;
  while (tableSize < made * 2)
    tableSize *= 2;
  const uint64_t mask = tableSize - 1;
  std::vector<uint32_t> table(tableSize, 0); // a number + 1, 0 where it is free
  std::vector<const std::string*> names;
  std::vector<uint64_t> hashes;
  names.reserve(made);
  hashes.reserve(made);
  for (const std::vector<Made>& in : madeIn)
    for (const Made& m : in)
    {
      uint64_t at = m.hash & mask;
      while (table[at] && !(hashes[table[at] - 1] == m.hash && *names[table[at] - 1] == *m.name))
        at = (at + 1) & mask;
      if (table[at])
        continue; // (a name two modules define: numbered once)
      names.push_back(m.name);
      hashes.push_back(m.hash);
      table[at] = uint32_t(names.size());
    }
  // (and the instances whose emission failed that were asked about: no text of their own, each reached or not as the others)
  for (const std::string& name : failed)
  {
    const uint64_t hash = NameHash::hash(name.data(), name.size());
    uint64_t at = hash & mask;
    while (table[at] && !(hashes[table[at] - 1] == hash && *names[table[at] - 1] == name))
      at = (at + 1) & mask;
    if (table[at])
      continue;
    names.push_back(&name);
    hashes.push_back(hash);
    table[at] = uint32_t(names.size());
  }
  // The call operators whose lambda's function a constant holds (Shared::constantOperators): each a node too, never one of the
  // answer's, that uses the instance whose code emits it, so that a constant's thunk, which names the operator, reaches it.
  const size_t functions = names.size();
  std::vector<const std::string*> operatorWriters;
  for (const auto& [name, writer] : sh.constantOperators)
  {
    const uint64_t hash = NameHash::hash(name.data(), name.size());
    uint64_t at = hash & mask;
    while (table[at] && !(hashes[table[at] - 1] == hash && *names[table[at] - 1] == name))
      at = (at + 1) & mask;
    if (table[at])
      continue; // (one that is its own owner)
    names.push_back(&name);
    hashes.push_back(hash);
    operatorWriters.push_back(&writer);
    table[at] = uint32_t(names.size());
  }
  constexpr uint32_t none = UINT32_MAX; // (a text of no function made on demand; a name that is no such function's)
  auto numberOf = [&](std::string_view name)
  {
    const uint64_t hash = NameHash::hash(name.data(), name.size());
    for (uint64_t at = hash & mask; table[at]; at = (at + 1) & mask)
      if (uint32_t i = table[at] - 1; hashes[i] == hash && *names[i] == name)
        return i;
    return none;
  };
  // The layouts asked about: each a node after the functions', found by its layout and by its tables' names (the lines
  // `@name = ...` of its vtables' text: a vtable, its alias).
  std::vector<std::pair<const Ty*, const StructInfo*>> layouts;
  std::unordered_map<const StructInfo*, uint32_t> layoutNumber;
  NameViewKeyMap<uint32_t> tableNumber;
  for (const Ty* key : asked)
    if (auto it = sh.structs.find(key); it != sh.structs.end())
      if (uint32_t number = uint32_t(names.size() + layouts.size()); layoutNumber.emplace(&it->second, number).second)
      {
        layouts.push_back({key, &it->second});
        std::string_view text = it->second.vtableText;
        for (size_t from = 0; from < text.size();)
        {
          size_t end = text.find('\n', from);
          end = end == std::string_view::npos ? text.size() : end + 1;
          std::string_view line = text.substr(from, end - from);
          if (size_t is = line.find(" = "); line.starts_with("@") && is != std::string_view::npos)
            tableNumber.emplace(line.substr(0, is), number);
          from = end;
        }
      }
  auto layoutOf = [&](const Ty* t)
  {
    const StructInfo* info = nullptr;
    if (auto it = sh.structs.find(t); it != sh.structs.end())
      info = &it->second;
    else if (auto by = sh.structsByType.find(t); by != sh.structsByType.end())
      info = by->second;
    auto it = info ? layoutNumber.find(info) : layoutNumber.end();
    return it == layoutNumber.end() ? none : it->second;
  };
  struct Found
  {
    std::vector<uint32_t> named;                        // by such a text
    std::vector<std::pair<uint32_t, uint32_t>> namedBy; // the function made on demand whose text names it, and it
  };
  std::vector<Found> found(workers);
  auto use = [&](Found& into, uint32_t owner, uint32_t named)
  {
    if (named == none || named == owner)
      return; // (its own name, or its lambda's naming it: no other's use)
    if (owner == none)
      into.named.push_back(named);
    else
      into.namedBy.push_back({owner, named});
  };
  auto note = [&](Found& into, uint32_t owner, std::string_view name)
  {
    uint32_t named = numberOf(name);
    if (named == none && !tableNumber.empty())
      if (auto it = tableNumber.find(name); it != tableNumber.end())
        named = it->second;
    use(into, owner, named);
  };
  // (a text read line by line: a `declare` line names what it declares, no use of it, and the shared declarations are mostly
  // those)
  auto scan = [&](Found& into, uint32_t owner, std::string_view text)
  {
    for (size_t from = 0; from < text.size();)
    {
      size_t end = text.find('\n', from);
      end = end == std::string_view::npos ? text.size() : end + 1;
      std::string_view line = text.substr(from, end - from);
      if (!line.starts_with("declare "))
        irNamesIn(line, [&](size_t at, size_t length) { note(into, owner, line.substr(at, length)); });
      from = end;
    }
  };
  // The texts of no function beside the modules' own: the shared definitions and declarations, in pieces of whole lines for
  // the threads, and the vtables of the classes laid out. A class's layout asks for the functions its vtables' slots name when
  // it is made (Emitter::emitVtables: a destructor defaulted in the class, `virtual ~Written() = default;`, is defined then),
  // whether or not a module then carries the tables (a class the program lays out and never constructs:
  // std::isTriviallyDestructible of it, offsetof into it).
  std::vector<std::string_view> others;
  auto addOther = [&](std::string_view text)
  {
    constexpr size_t piece = size_t(1) << 18;
    while (text.size() > piece)
    {
      size_t end = text.find('\n', piece);
      if (end == std::string_view::npos)
        break;
      others.push_back(text.substr(0, end + 1));
      text.remove_prefix(end + 1);
    }
    if (!text.empty())
      others.push_back(text);
  };
  addOther(sh.shared.text);
  eachKeptDeclarations(sh, addOther);
  for (const SharedText* text : {&sh.shared, &sh.decls})
    for (const std::string& entry : text->entries)
      addOther(entry);
  for (const auto& [type, info] : sh.structs)
    if (!info.vtableText.empty() && !layoutNumber.count(&info))
      addOther(info.vtableText);
  // (an asked layout's tables in a module's own declarations are the layout's text, read for it below)
  auto tablesOfAsked = [&](const std::string& entry)
  {
    return std::any_of(layouts.begin(), layouts.end(), [&](const auto& layout) { return layout.second->vtableText == entry; });
  };
  std::atomic<unsigned> nextModule{0};
  std::atomic<size_t> nextOther{0};
  auto scanTexts = [&](unsigned t)
  {
    Found& into = found[t];
    for (unsigned k; (k = nextModule++) < sh.moduleCount;)
    {
      for (const Shared::Definition& d : sh.definitions[k])
      {
        uint32_t owner = numberOf(d.owner);
        for (auto [at, length] : d.names)
          note(into, owner, std::string_view(d.text).substr(at, length));
        if (!layouts.empty())
          for (const Ty* used : d.layouts)
            use(into, owner, layoutOf(used));
      }
      for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
        scan(into, numberOf(o.owner), o.text);
      if (moduleTexts)
        scan(into, none, sh.moduleDecls[k].text);
      else
        for (const std::vector<std::string>* entries : {&sh.keptModuleEntries[k], &sh.moduleDecls[k].entries})
          for (const std::string& entry : *entries)
            if (!tablesOfAsked(entry))
              scan(into, none, entry);
    }
    for (size_t i; (i = nextOther++) < others.size();)
      scan(into, none, others[i]);
  };
  onThreads(workers, scanTexts);
  for (const Shared::Startup& s : sh.startups)
    note(found[0], none, s.function);
  for (const auto& [by, name] : failedAsks)
    note(found[0], numberOf(by), name);
  if (!layouts.empty())
  {
    for (const auto& [by, t] : failedLayouts)
      use(found[0], numberOf(by), layoutOf(t));
    // An asked layout's own uses: the functions its vtables name; and what holds it, a class laid out (one asked about
    // itself only when it is reached: by a field, or as a union's member) or a closure.
    for (const auto& [key, info] : layouts)
      scan(found[0], layoutNumber[info], info->vtableText);
    auto held = [&](uint32_t holder, const Ty* field)
    {
      while (field && field->kind == TyKind::Array)
        field = field->inner;
      if (field)
        use(found[0], holder, layoutOf(field));
    };
    for (const auto& [key, info] : sh.structs)
    {
      auto self = layoutNumber.find(&info);
      for (const std::vector<const Ty*>* fields : {&info.fieldTypes, &info.memberTypes})
        for (const Ty* field : *fields)
          held(self == layoutNumber.end() ? none : self->second, field);
    }
    for (const auto& [type, closure] : sh.closures)
      for (const Ty* field : closure.fieldTypes)
        held(none, field);
    // (a constant global whose evaluation measured it: a build from scratch lays it out for that alone, its tables with it)
    for (const auto& [name, constant] : sh.constantGlobals)
      for (const Ty* measured : constant.layouts)
        use(found[0], none, layoutOf(measured));
  }
  // Reached: named by a text of no function made on demand, or by a reached one's.
  std::vector<std::vector<uint32_t>> uses(names.size() + layouts.size());
  for (const Found& f : found)
    for (auto [by, name] : f.namedBy)
      uses[by].push_back(name);
  for (size_t i = 0; i < operatorWriters.size(); ++i)
    if (uint32_t writer = numberOf(*operatorWriters[i]); writer != none)
      uses[functions + i].push_back(writer);
  std::vector<char> reached(names.size() + layouts.size(), 0);
  std::vector<uint32_t> work;
  auto reach = [&](uint32_t i)
  {
    if (!reached[i])
    {
      reached[i] = 1;
      work.push_back(i);
    }
  };
  for (const Found& f : found)
    for (uint32_t i : f.named)
      reach(i);
  while (!work.empty())
  {
    uint32_t i = work.back();
    work.pop_back();
    for (uint32_t used : uses[i])
      reach(used);
  }
  if (unusedAsked)
    for (size_t i = 0; i < layouts.size(); ++i)
      if (!reached[names.size() + i] && !layouts[i].second->vtableText.empty())
        unusedAsked->push_back(layouts[i].first);
  std::vector<std::string> unreached;
  for (size_t i = 0; i < functions; ++i)
    if (!reached[i])
      unreached.push_back(*names[i]);
  std::sort(unreached.begin(), unreached.end());
  return unreached;
}

// The hash of an owner's name (Shared::Definition::owner, Shared::OwnedEntry::owner), NameHash's, kept in hash once taken (hashed; an empty
// name, one not known yet, is hashed again).
static size_t ownerHash(const std::string& owner, size_t& hash, bool& hashed)
{
  if (!hashed)
  {
    hash = size_t(NameHash::hash(owner.data(), owner.size()));
    hashed = !owner.empty();
  }
  return hash;
}

// The same asked from the other end, by a kept session's build that took a naming away from a few functions made on demand
// (candidates, each defined) or a use from a few layouts (asked, as above; spelled: every type that leads to one of them): who
// names them, who names those, until a text of no function made on demand does. What none leads to is unreached, and what its
// own texts name is asked about next. Every other function made on demand is reached, as each build drops what it leaves
// unreached. Each step is a pass on the threads over the names of every definition, with the few looked for, and most calls
// taken out need one or two: the function is still called by one of the program's, or by a template's instance that one of the
// program's calls. (Until 2026-12-30 what reaches what was worked out over all of the game's 170,000 instead: 0.036 s in half
// of its small edits.) False where it takes many steps or functions, which is no faster. ownOperator(name): whether it is the call
// operator of a lambda written in no function (Shared::ownCallOperators).
template<typename F>
static bool unreachedFrom(Shared& sh, unsigned threads, const NameKeySet& candidates, const std::vector<const Ty*>& asked,
                          const std::unordered_map<const Ty*, const StructInfo*>& spelled, F&& ownOperator, std::vector<std::string>& unreached,
                          std::vector<const Ty*>& unusedAsked)
{
  auto onDemand = [&](const std::string& name)
  { return !sh.programOwned(name) && sh.definedIn.count(name) && (sh.requested.contains(name) || sh.thunkClosures.count(name) || ownOperator(name)); };
  constexpr uint32_t none = UINT32_MAX;
  constexpr size_t mostSteps = 16, mostNodes = 4096;
  struct Namer
  {
    const std::string* function;
    bool linked = false; // (among the nodes, with this one in its names)
  };
  struct Node
  {
    std::string name; // a function's; empty: a layout's
    const Ty* layout = nullptr;
    const StructInfo* info = nullptr;
    std::vector<const Shared::Definition*> definitions; // what its emission wrote: its own, its lambdas'
    std::vector<const Shared::OwnedEntry*> statics;
    std::vector<Namer> namers;                          // the functions whose texts name it
    std::vector<uint32_t> names;                        // the nodes that its texts name, as far as they were asked about
    bool made = false;                                  // it has a definition of its own (else its texts are no function's made on demand)
    bool queued = false;                                // (it is asked about in the next step)
    bool asked = false, askedOthers = false;            // who names it: the functions' texts, then the others
    bool reached = false;
  };
  std::vector<Node> nodes;
  NameKeyMap<uint32_t> numbers;
  std::unordered_map<const StructInfo*, uint32_t> layoutNumbers;
  std::vector<uint32_t> now, work;
  auto ask = [&](uint32_t n)
  {
    if (!nodes[n].asked && !nodes[n].reached && !std::exchange(nodes[n].queued, true))
      now.push_back(n);
  };
  auto functionNode = [&](const std::string& name)
  {
    const uint32_t n = uint32_t(nodes.size());
    numbers.emplace(name, n);
    nodes.push_back({name});
    ask(n);
    return n;
  };
  for (const std::string& name : candidates)
    functionNode(name);
  for (const Ty* key : asked)
    if (auto it = sh.structs.find(key); it != sh.structs.end() && !it->second.vtableText.empty() && layoutNumbers.emplace(&it->second, uint32_t(nodes.size())).second)
    {
      nodes.push_back({std::string(), key, &it->second});
      ask(uint32_t(nodes.size() - 1));
    }
  auto reach = [&](uint32_t n)
  {
    work.push_back(n);
    while (!work.empty())
    {
      Node& node = nodes[work.back()];
      work.pop_back();
      if (!std::exchange(node.reached, true))
        work.insert(work.end(), node.names.begin(), node.names.end());
    }
  };
  auto link = [&](uint32_t by, uint32_t named)
  {
    if (nodes[by].reached)
      reach(named);
    else if (by != named)
      nodes[by].names.push_back(named);
  };
  // The names of some nodes, each found by its length first, or by the hash that a definition keeps of it: most names of a text are of
  // another one, and are not read. (A layout's are its tables': the lines `@name = ...` of their text.)
  struct Index
  {
    explicit Index(size_t nodes) : like(nodes * 4) {}
    NameViewKeyMap<uint32_t> names;
    NameFilter like;
    uint64_t lengths[64] = {};
    void add(std::string_view name, uint32_t node)
    {
      names.emplace(name, node);
      like.add(name);
      const size_t length = std::min<size_t>(name.size(), 4095);
      lengths[length / 64] |= uint64_t(1) << (length % 64);
    }
    bool wants(size_t length) const { return length = std::min<size_t>(length, 4095), (lengths[length / 64] >> (length % 64) & 1) != 0; }
    uint32_t find(std::string_view name) const
    {
      if (!wants(name.size()))
        return none;
      auto it = names.find(name);
      return it == names.end() ? none : it->second;
    }
  };
  // (a text that names the call operator which a constant holds uses the instance that makes it, Shared::constantOperators)
  auto addTo = [&](Index& index, uint32_t n)
  {
    if (!nodes[n].layout)
    {
      index.add(nodes[n].name, n);
      for (const auto& [name, writer] : sh.constantOperators)
        if (writer == nodes[n].name)
          index.add(name, n);
      return;
    }
    const std::string_view text = nodes[n].info->vtableText;
    for (size_t from = 0; from < text.size();)
    {
      size_t end = text.find('\n', from);
      end = end == std::string_view::npos ? text.size() : end + 1;
      const std::string_view line = text.substr(from, end - from);
      if (size_t is = line.find(" = "); line.starts_with("@") && is != std::string_view::npos)
        index.add(line.substr(0, is), n);
      from = end;
    }
  };
  // (a text read line by line: a `declare` line names what it declares, no use of it)
  auto scan = [](std::string_view text, auto&& name)
  {
    for (size_t from = 0; from < text.size();)
    {
      size_t end = text.find('\n', from);
      end = end == std::string_view::npos ? text.size() : end + 1;
      const std::string_view line = text.substr(from, end - from);
      if (!line.starts_with("declare "))
        irNamesIn(line, [&](size_t at, size_t length) { name(line.substr(at, length)); });
      from = end;
    }
  };
  const unsigned workers = std::max(1u, std::min(threads, sh.moduleCount));
  // One step: the functions whose texts name one of these, or use one's layout, and each one's own texts.
  auto askFunctions = [&](const std::vector<uint32_t>& these)
  {
    struct Found
    {
      std::vector<std::pair<uint32_t, const std::string*>> namers;
      std::vector<std::pair<uint32_t, const Shared::Definition*>> definitions;
      std::vector<std::pair<uint32_t, const Shared::OwnedEntry*>> statics;
    };
    Index index(these.size());
    std::unordered_map<const Ty*, uint32_t> layouts;
    uint64_t layoutBits = 0;
    for (uint32_t n : these)
    {
      nodes[n].asked = true;
      addTo(index, n);
      if (nodes[n].layout)
        for (const auto& [type, info] : spelled)
          if (info == nodes[n].info)
          {
            layouts.emplace(type, n);
            layoutBits |= Shared::listBit(type);
          }
    }
    std::vector<Found> found(workers);
    std::atomic<unsigned> nextModule{0};
    auto pass = [&](unsigned t)
    {
      Found& into = found[t];
      for (unsigned k; (k = nextModule++) < sh.moduleCount;)
      {
        for (const Shared::Definition& d : sh.definitions[k])
        {
          const uint32_t own = index.like.mayHold(uint32_t(ownerHash(d.owner, d.asked.ownerHash, d.asked.ownerHashed))) ? index.find(d.owner) : none;
          if (own != none)
            into.definitions.push_back({own, &d});
          d.names.eachLike(index.like, [&](size_t at, size_t length)
          {
            if (uint32_t named = index.find(std::string_view(d.text).substr(at, length)); named != none && named != own)
              into.namers.push_back({named, &d.owner});
          });
          if (d.layoutBits & layoutBits)
            for (const Ty* used : d.layouts)
              if (auto it = layouts.find(used); it != layouts.end())
                into.namers.push_back({it->second, &d.owner});
        }
        for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
        {
          const uint32_t own = index.find(o.owner);
          if (own != none)
            into.statics.push_back({own, &o});
          scan(o.text, [&](std::string_view name)
          {
            if (uint32_t named = index.find(name); named != none && named != own)
              into.namers.push_back({named, &o.owner});
          });
        }
      }
    };
    onThreads(workers, pass);
    for (const Found& f : found)
    {
      for (auto [n, definition] : f.definitions)
      {
        nodes[n].definitions.push_back(definition);
        nodes[n].made = nodes[n].made || definition->name == definition->owner;
      }
      for (auto [n, entry] : f.statics)
        nodes[n].statics.push_back(entry);
      for (auto [n, function] : f.namers)
        if (nodes[n].namers.empty() || nodes[n].namers.back().function != function)
          nodes[n].namers.push_back({function});
    }
    for (uint32_t n : these)
      if (!nodes[n].layout && !nodes[n].made)
        reach(n);
  };
  // The texts of no function made on demand, as unreachedOnDemand reads them.
  auto askOthers = [&](const std::vector<uint32_t>& these)
  {
    Index index(these.size());
    bool layouts = false;
    for (uint32_t n : these)
    {
      nodes[n].askedOthers = true;
      addTo(index, n);
      layouts = layouts || nodes[n].layout;
    }
    std::vector<std::string_view> texts;
    auto addText = [&](std::string_view text)
    {
      constexpr size_t piece = size_t(1) << 18;
      while (text.size() > piece)
      {
        size_t end = text.find('\n', piece);
        if (end == std::string_view::npos)
          break;
        texts.push_back(text.substr(0, end + 1));
        text.remove_prefix(end + 1);
      }
      if (!text.empty())
        texts.push_back(text);
    };
    addText(sh.shared.text);
    eachKeptDeclarations(sh, addText);
    for (const SharedText* text : {&sh.shared, &sh.decls})
      for (const std::string& entry : text->entries)
        addText(entry);
    // (named, and the asked layout that names it: its tables, or a class that has one, are no use by the program)
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> found(workers);
    auto held = [&](std::vector<std::pair<uint32_t, uint32_t>>& into, uint32_t holder, const Ty* field)
    {
      while (field && field->kind == TyKind::Array)
        field = field->inner;
      if (auto it = field ? spelled.find(field) : spelled.end(); it != spelled.end())
        if (auto known = layoutNumbers.find(it->second); known != layoutNumbers.end() && known->second != holder)
          into.push_back({known->second, holder});
    };
    // (an asked layout's tables in a module's own declarations are the layout's text)
    auto tablesOfAsked = [&](const std::string& entry)
    {
      return std::any_of(layoutNumbers.begin(), layoutNumbers.end(), [&](const auto& layout) { return layout.first->vtableText == entry; });
    };
    const size_t buckets = sh.structs.bucket_count(), parts = buckets / 1024 + 1;
    std::atomic<unsigned> nextModule{0};
    std::atomic<size_t> nextText{0}, nextPart{0};
    auto pass = [&](unsigned t)
    {
      std::vector<std::pair<uint32_t, uint32_t>>& into = found[t];
      auto read = [&](std::string_view text, uint32_t holder)
      {
        scan(text, [&](std::string_view name)
        {
          if (uint32_t named = index.find(name); named != none && named != holder)
            into.push_back({named, holder});
        });
      };
      for (size_t i; (i = nextText++) < texts.size();)
        read(texts[i], none);
      for (unsigned k; (k = nextModule++) < sh.moduleCount;)
        for (const std::vector<std::string>* entries : {&sh.keptModuleEntries[k], &sh.moduleDecls[k].entries})
          for (const std::string& entry : *entries)
            if (!tablesOfAsked(entry))
              read(entry, none);
      for (size_t part; (part = nextPart++) < parts;)
        for (size_t b = buckets * part / parts; b < buckets * (part + 1) / parts; ++b)
          for (auto it = sh.structs.cbegin(b); it != sh.structs.cend(b); ++it)
          {
            const StructInfo& info = it->second;
            auto self = layoutNumbers.find(&info);
            const uint32_t holder = self == layoutNumbers.end() ? none : self->second;
            read(info.vtableText, holder);
            if (layouts)
              for (const std::vector<const Ty*>* fields : {&info.fieldTypes, &info.memberTypes})
                for (const Ty* field : *fields)
                  held(into, holder, field);
          }
    };
    onThreads(workers, pass);
    for (const Shared::Startup& s : sh.startups)
      if (uint32_t named = index.find(s.function); named != none)
        found[0].push_back({named, none});
    if (layouts)
    {
      for (const auto& [type, closure] : sh.closures)
        for (const Ty* field : closure.fieldTypes)
          held(found[0], none, field);
      for (const auto& [name, constant] : sh.constantGlobals)
        for (const Ty* measured : constant.layouts)
          held(found[0], none, measured);
    }
    for (const auto& pairs : found)
      for (auto [named, holder] : pairs)
        if (holder == none)
          reach(named);
        else
          link(holder, named);
  };
  for (size_t step = 0; !now.empty(); ++step)
  {
    if (step == mostSteps || nodes.size() > mostNodes)
      return false;
    askFunctions(std::exchange(now, {}));
    // A text of the program names it, or some that are asked about next: at first a few of those that name it, as nearly every
    // function is reached and one is enough.
    for (uint32_t n = 0, count = uint32_t(nodes.size()); n < count; ++n)
    {
      size_t few = step < 3 ? 4 : SIZE_MAX;
      for (size_t i = 0; !nodes[n].reached && nodes[n].asked && i < nodes[n].namers.size(); ++i)
      {
        const std::string& function = *nodes[n].namers[i].function;
        if (nodes[n].namers[i].linked)
          continue;
        auto known = numbers.find(function);
        if (known == numbers.end() && !onDemand(function))
          reach(n);
        else if (known != numbers.end() || few)
        {
          few -= known == numbers.end();
          nodes[n].namers[i].linked = true;
          const uint32_t by = known == numbers.end() ? functionNode(function) : known->second;
          link(by, n);
          ask(by);
        }
      }
    }
    // (not one that names only functions that are reached meanwhile)
    std::erase_if(now, [&](uint32_t n)
    {
      if (std::any_of(nodes[n].names.begin(), nodes[n].names.end(), [&](uint32_t named) { return !nodes[named].reached; }))
        return false;
      nodes[n].queued = false;
      return true;
    });
    if (!now.empty())
      continue;
    std::vector<uint32_t> left;
    for (uint32_t n = 0; n < nodes.size(); ++n)
      if (nodes[n].asked && !nodes[n].reached && !nodes[n].askedOthers)
        left.push_back(n);
    if (!left.empty())
      askOthers(left);
    // Those left are unreached, and what they name lost a naming too.
    for (uint32_t n : left)
      if (!nodes[n].reached)
      {
        auto named = [&](std::string_view view)
        {
          std::string name(view);
          if (auto writer = sh.constantOperators.find(name); writer != sh.constantOperators.end())
            name = writer->second;
          if (auto known = numbers.find(name); known != numbers.end())
            ask(known->second);
          else if (onDemand(name))
            functionNode(name);
        };
        const std::vector<const Shared::Definition*> definitions = nodes[n].definitions;
        const std::vector<const Shared::OwnedEntry*> statics = nodes[n].statics;
        for (const Shared::Definition* d : definitions)
          for (auto [at, length] : d->names)
            named(std::string_view(d->text).substr(at, length));
        for (const Shared::OwnedEntry* o : statics)
          scan(o->text, named);
        if (nodes[n].layout)
          scan(nodes[n].info->vtableText, named);
      }
  }
  for (const Node& node : nodes)
    if (node.askedOthers && !node.reached)
    {
      if (node.layout)
        unusedAsked.push_back(node.layout);
      else
        unreached.push_back(node.name);
    }
  std::sort(unreached.begin(), unreached.end());
  return true;
}

// The function an entry of the shared definitions defines, when that is all it holds (its comdat
// line, then one linkonce_odr definition: a destructor helper `@kpp.dtor.<class>`, a runtime
// function such as `@kpp_throw`), with its header; an empty name for any other entry.
static std::string sharedFunctionIn(const std::string& entry, std::string& header)
{
  size_t at = entry.starts_with("define ") ? 0 : entry.find("\ndefine ");
  if (at == std::string::npos)
    return {};
  at += entry[at] == '\n';
  if (at != 0 && !(entry[0] == '$' && entry.find('\n') + 1 == at))
    return {}; // (something before the definition besides its comdat line)
  if (!std::string_view(entry).substr(at).starts_with("define linkonce_odr ") || entry.find("\ndefine ", at) != std::string::npos ||
      entry.find("\n@", at) != std::string::npos)
    return {};
  header = entry.substr(at, entry.find('\n', at) - at);
  size_t name = header.find(" @");
  if (name == std::string::npos)
    return {};
  size_t nameEnd = header[name + 2] == '"' ? header.find('"', name + 3) + 1 : header.find('(', name);
  return nameEnd == std::string::npos ? std::string() : header.substr(name + 1, nameEnd - name - 1);
}

// Takes the `declare` lines of the functions that the program defines out of the shared declarations (Shared::declaredFirst): a
// module that calls one declares it as the definition has it, as every module does where the definition is emitted before the
// first such call. Until 2026-12-29 the line was there or not by which of the two came first, so the texts of a program that
// defines its own malloc could differ from build to build.
static void leaveOutDefined(Shared& sh)
{
  if (sh.declaredFirst.empty())
    return;
  const NameKeySet defined(sh.declaredFirst.begin(), sh.declaredFirst.end());
  std::erase_if(sh.decls.entries, [&](const std::string& entry) { return entry.starts_with("declare ") && defined.count(Emitter::declaredFunction(entry)); });
  sh.declaredFirst.clear();
}

// The program functions the emitters emitted since they were last gathered (Shared::programFunctions): each emitter's by their
// shards, then each shard filled. (At level 0's barrier every emitter and the back end wait for this: a program's 80,000 names
// took 20 ms on two threads.)
static void gatherProgramFunctions(Shared& sh, std::vector<std::unique_ptr<Emitter>>& emitters, unsigned threads)
{
  using Functions = Shared::ProgramFunctions;
  size_t count = 0;
  for (auto& em : emitters)
    count += em->programFunctionsNow.size();
  if (count == 0)
    return;
  if (count < 4096)
    threads = 1;
  std::vector<std::array<std::vector<uint32_t>, Functions::shardCount>> sorted(emitters.size()); // (places in programFunctionsNow)
  forEachOnThreads(threads, emitters.size(), [&](size_t i)
  {
    const auto& emitted = emitters[i]->programFunctionsNow;
    for (size_t f = 0; f < emitted.size(); ++f)
      sorted[i][Functions::shardOf(emitted[f].first)].push_back(uint32_t(f));
  });
  forEachOnThreads(threads, Functions::shardCount, [&](size_t s)
  {
    NameKeyMap<const ParsedFile*>& shard = sh.programFunctions.shards[s];
    size_t added = 0;
    for (const auto& shards : sorted)
      added += shards[s].size();
    shard.reserve(shard.size() + added);
    for (size_t i = 0; i < emitters.size(); ++i)
      for (uint32_t f : sorted[i][s])
      {
        auto& [name, file] = emitters[i]->programFunctionsNow[f];
        shard[std::move(name)] = file;
      }
  });
  for (auto& em : emitters)
    em->programFunctionsNow.clear();
}

// Module k's owned entries for its declarations (a program function's go in its program piece), each
// text once: a shared static local's definition is an entry of every function naming it
// (Emitter::addSharedStatic).
static void appendOwnedEntries(const Shared& sh, unsigned k, std::vector<std::string>& entries)
{
  NameViewKeySet seen;
  for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
    if (!sh.programOwned(o.owner) && seen.insert(o.text).second)
      entries.push_back(o.text);
}

// What program pieces are assembled from besides their module's own texts (programPieceText): the
// units (a line, or a definition with its body: Emitter::forEachLine) of the shared declarations and
// of the shared definitions every module carries, by the name each defines or declares, and the type
// lines by type name. At level 0's barrier from the entries written so far, less the shared functions
// the end homes in one module (pieces declare those); at the end from the finished texts, the type
// lines then those of Shared::typeLines. A unit is one text in both.
struct PieceSources
{
  // (one table of both: a name a piece takes is looked up once)
  struct Units
  {
    std::vector<std::string_view> shared, decls;
  };
  // (the table in shards by the names' hashes, each filled on one thread)
  static constexpr size_t shardCount = 32;
  std::array<NameViewKeyMap<Units>, shardCount> units;
  NameViewKeyMap<std::string_view> types; // (at the barrier alone)
  bool atBarrier = false;

  static size_t shardOf(std::string_view name) { return NameHash::hash(name.data(), name.size()) % shardCount; }
  const Units* unitsOf(std::string_view name) const
  {
    const NameViewKeyMap<Units>& shard = this->units[shardOf(name)];
    auto it = shard.find(name);
    return it != shard.end() ? &it->second : nullptr;
  }
  std::string_view typeLine(const Shared& sh, std::string_view name) const // (empty: none)
  {
    if (this->atBarrier)
    {
      auto it = this->types.find(name);
      return it != this->types.end() ? it->second : std::string_view();
    }
    auto it = sh.typeIndex.find(name);
    return it != sh.typeIndex.end() ? sh.typeLines[it->second].line : std::string_view();
  }
};

// The units of the parts of some texts, found on the threads: a part's by the shards of the names they define or declare
// (PieceSources::shardOf), its type lines apart.
struct FoundUnits
{
  using Named = std::vector<std::pair<std::string_view, std::string_view>>; // (names, units)
  std::array<Named, PieceSources::shardCount> shards;
  Named types;

  void add(std::string_view text)
  {
    Emitter::forEachLine(text, [&](std::string_view unit)
    {
      if (Emitter::isTypeLine(unit))
        this->types.push_back({unit.substr(0, unit.find(" = type ")), unit});
      else if (std::string_view name = Emitter::definedBy(unit); !name.empty())
        this->shards[PieceSources::shardOf(name)].push_back({name, unit});
    });
  }
};

// Each shard of the sources' units filled from the parts, in their order: the first declsParts are the shared declarations'.
static void fillShard(PieceSources& sources, const std::vector<FoundUnits>& found, size_t declsParts, size_t s)
{
  NameViewKeyMap<PieceSources::Units>& units = sources.units[s];
  size_t count = 0;
  for (const FoundUnits& part : found)
    count += part.shards[s].size();
  units.reserve(count);
  for (size_t p = 0; p < found.size(); ++p)
    for (auto [name, unit] : found[p].shards[s])
      (p < declsParts ? units[name].decls : units[name].shared).push_back(unit);
}

static PieceSources pieceSourcesAtBarrier(const Shared& sh, unsigned threads)
{
  PieceSources sources;
  sources.atBarrier = true;
  // (every emitter and the back end wait for this: on one thread 15 ms for a program of 80,000 functions)
  constexpr size_t entries = 1024;
  auto partsOf = [](const std::vector<std::string>& all) { return (all.size() + entries - 1) / entries; };
  const size_t declsParts = partsOf(sh.decls.entries);
  std::vector<FoundUnits> found(declsParts + partsOf(sh.shared.entries));
  forEachOnThreads(threads, found.size(), [&](size_t p)
  {
    const bool ofDecls = p < declsParts;
    const std::vector<std::string>& all = ofDecls ? sh.decls.entries : sh.shared.entries;
    const size_t from = (ofDecls ? p : p - declsParts) * entries, to = std::min(from + entries, all.size());
    for (size_t i = from; i < to; ++i)
      if (std::string header; ofDecls || sharedFunctionIn(all[i], header).empty())
        found[p].add(all[i]);
  });
  forEachOnThreads(threads, PieceSources::shardCount + 1, [&](size_t s)
  {
    if (s < PieceSources::shardCount)
      return fillShard(sources, found, declsParts, s);
    for (const FoundUnits& part : found)
      sources.types.insert(part.types.begin(), part.types.end());
  });
  return sources;
}

// A text cut into parts of about so many bytes, each of whole units (Emitter::forEachLine): before a line that begins with a
// global's, a comdat's or a type's sigil or that is a declare line, or after a definition's last one. (No line of a definition's
// body begins so.)
static void cutIntoParts(std::string_view text, size_t bytes, std::vector<std::string_view>& parts)
{
  for (size_t from = 0; from < text.size();)
  {
    size_t to = from + bytes < text.size() ? text.find('\n', from + bytes) : std::string_view::npos;
    while (to != std::string_view::npos && to + 1 < text.size() && text[to + 1] != '@' && text[to + 1] != '$' && text[to + 1] != '%' &&
           !text.substr(to + 1).starts_with("declare ") && !text.substr(0, to).ends_with("\n}"))
      to = text.find('\n', to + 1);
    to = to == std::string_view::npos ? text.size() : to + 1;
    parts.push_back(text.substr(from, to - from));
    from = to;
  }
}

static PieceSources pieceSourcesAtEnd(const Shared& sh, unsigned threads)
{
  PieceSources sources;
  constexpr size_t bytes = 256 * 1024;
  std::vector<std::string_view> parts;
  cutIntoParts(sh.decls.text, bytes, parts);
  const size_t declsParts = parts.size();
  cutIntoParts(sh.shared.text, bytes, parts);
  std::vector<FoundUnits> found(parts.size());
  forEachOnThreads(threads, parts.size(), [&](size_t p) { found[p].add(parts[p]); });
  forEachOnThreads(threads, PieceSources::shardCount, [&](size_t s) { fillShard(sources, found, declsParts, s); });
  return sources;
}

// What the modules assembled next are assembled with, besides their own texts: the program pieces' sources, where the build is
// in pieces, and for the modules the emitters assemble (Emitter::modulePieces), so many, Shared::HeadNames, from definedIn,
// placedIn, declareLines, the homed globals, sharedDeclared, folded and the shared texts as they are now. Each number's facts are
// asked here, once, on the threads, where most of the program's modules are assembled.
static std::optional<PieceSources> prepareAssembly(Shared& sh, unsigned threads, size_t modules)
{
  std::optional<PieceSources> sources;
  if (sh.splitPieces)
    sources = pieceSourcesAtEnd(sh, threads);
  using HeadNames = Shared::HeadNames;
  HeadNames& names = sh.headNames;
  names = HeadNames();
  if (!modules)
    return sources;
  names.defined = sh.definedIn.size();
  for (const auto& [name, module] : sh.placedIn)
    if (!sh.definedIn.count(name))
      names.extra.emplace(std::string_view(name), uint32_t(names.defined + names.extra.size()));
  if (modules * 2 > sh.moduleCount)
  {
    std::vector<HeadNames::Facts> facts(names.count());
    constexpr size_t chunk = 4096;
    std::atomic<size_t> next{0};
    auto ask = [&](unsigned)
    {
      for (size_t from; (from = next.fetch_add(chunk)) < facts.size();)
        for (size_t n = from, end = std::min(facts.size(), from + chunk); n < end; ++n)
        {
          facts[n] = names.ask(sh, uint32_t(n));
          facts[n].declareLine = names.declareLineOf(sh, uint32_t(n));
        }
    };
    onThreads(std::max(1u, threads), ask);
    names.facts = std::move(facts);
  }
  // (the shared definitions' names, in parts on the threads: on this one alone they were 3 of the 130 ms that an edit of one function's body
  // took in a program of 4,600 files, until 2026-12-30)
  std::vector<std::string_view> parts;
  cutIntoParts(sh.shared.text, 64 * 1024, parts);
  std::vector<std::vector<HeadNames::Use>> uses(parts.size());
  forEachOnThreads(std::max(1u, threads), parts.size(), [&](size_t p)
  {
    const std::string_view shared = parts[p];
    irNamesIn(shared, [&](size_t at, size_t length)
    {
      HeadNames::Use use;
      use.name = shared.substr(at, length);
      use.number = names.numberOf(sh, use.name);
      use.homed = use.number != HeadNames::none && !names.facts.empty() ? names.facts[use.number].homed : names.homedOf(sh, use.name);
      use.foldedAddress = (at + length >= shared.size() || shared[at + length] != '(') && sh.folded.count(use.name);
      uses[p].push_back(use);
    });
  });
  for (const std::vector<HeadNames::Use>& used : uses)
    names.sharedUses.insert(names.sharedUses.end(), used.begin(), used.end());
  for (std::string_view name : sh.namedByShared)
    names.namedByShared.push_back({name, names.numberOf(sh, name)});
  for (const std::string& name : sh.sharedReferences)
    if (uint32_t n = names.numberOf(sh, name); n != HeadNames::none)
      names.sharedReferences.push_back(n);
  // Where globals are homed, the functions the lines every module copies name, and those a homed global's initializer names
  // for the module that defines it: the others declare the global and hold no text that names them. (Every instance piece
  // declared every one: 2,385 in each of the game's 128, a third of the undefined symbols its link looked up.)
  auto functionsOf = [&](const std::vector<std::string_view>& used, std::vector<uint32_t>& functions)
  {
    for (std::string_view name : used)
      if (uint32_t n = names.numberOf(sh, name); n < names.defined && !sh.sharedDeclared.count(name))
        functions.push_back(n);
  };
  functionsOf(sh.namedByShared, names.sharedReferences);
  names.homeReferences.resize(sh.homeNames.size());
  for (size_t k = 0; k < sh.homeNames.size(); ++k)
    functionsOf(sh.homeNames[k], names.homeReferences[k]);
  names.made = true;
  return sources;
}

// Module k's program piece (Shared::splitPieces): the definitions its program functions own and their
// owned entries (with sources.atBarrier, those written before level 0's barrier), and what they name,
// closed over what that names in turn, each from a text that does not change once written:
// - a string literal: a copy of its definition from its contents, whether the module or the shared
//   declarations define it (a module's literal goes to those at the end when another module uses it);
// - a unit of the module's own declarations, of the shared definitions or of the shared declarations:
//   copied (a vtable and its thunks, a type descriptor, a declare, an internal constant, `@kpp.dyncast`),
//   except a global the shared declarations home in one module (an instance piece), declared external;
// - a function defined in another text (another module, its instance piece, a later level, a shared
//   function homed at the end) or the runtime's global: its declaration as its definition gives it
//   (declareLines) or its first request did (requestDeclarations), the same by the barrier check.
// Then the type lines all of it names, closed over theirs. Each part sorted: one text at the barrier,
// at the end and in a server's build. A name none of these has is left alone (an '@' inside a string
// names nothing; LLVM reports a real one). errors gets a name private to the instance piece (one of its
// static locals) that the piece names; complete is false when a type it names has no line in sources
// (at the barrier: one laid out only later, Shared::latePieces).
// edit: an edit piece's (Shared::editFiles), its file's program functions' alone (k their module); -1, the module's program
// piece, without the edit pieces' functions. trace: what it takes by name or key (Shared::PieceTrace).
static ModulePieces programPieces(const Shared& sh, unsigned k, const std::string& prefix, const PieceSources& sources, std::string* errors,
                                  bool* complete = nullptr, int edit = -1, Shared::PieceTrace* trace = nullptr)
{
  const bool atBarrier = sources.atBarrier;
  if (trace)
  {
    *trace = {};
    trace->complete = true;
    trace->requests = true;
  }
  // (an edit piece's file's program functions own definitions in other modules too, a generic lambda's operator instances:
  // those stay in their modules' program pieces)
  auto takes = [&](const std::string& owner)
  {
    if (!sh.programOwned(owner))
      return false;
    int piece = sh.editPieceOf(owner);
    if (piece >= 0 && sh.editModule(unsigned(piece)) != k)
      piece = -1;
    return piece == edit;
  };
  std::vector<const Shared::Definition*> definitions;
  const std::vector<Shared::Definition>& all = sh.definitions[k];
  for (size_t i = 0, n = atBarrier ? sh.barrierCounts[k] : all.size(); i < n; ++i)
    if (takes(all[i].owner))
      definitions.push_back(&all[i]);
  std::sort(definitions.begin(), definitions.end(), [](const Shared::Definition* a, const Shared::Definition* b) { return a->text < b->text; });
  std::vector<std::string_view> owned;
  const std::vector<Shared::OwnedEntry>& entries = sh.ownedEntries[k];
  for (size_t i = 0, n = atBarrier ? sh.barrierOwned[k] : entries.size(); i < n; ++i)
    if (takes(entries[i].owner))
      owned.push_back(entries[i].text);
  std::sort(owned.begin(), owned.end());
  owned.erase(std::unique(owned.begin(), owned.end()), owned.end()); // (a shared static local's, one per function naming it)
  // What the piece defines (by name, without the sigil), and the module's own declarations by name.
  NameViewKeySet defined;
  for (const Shared::Definition* d : definitions)
    if (!d->name.empty())
      defined.insert(std::string_view(d->name).substr(1));
  for (std::string_view entry : owned)
    Emitter::forEachLine(entry, [&](std::string_view unit)
    {
      if (std::string_view name = Emitter::definedBy(unit); !name.empty())
        defined.insert(name);
    });
  NameViewKeyMap<std::vector<std::string_view>> own;
  auto addOwn = [&](std::string_view text)
  {
    Emitter::forEachLine(text, [&](std::string_view unit)
    {
      if (std::string_view name = Emitter::definedBy(unit); !name.empty())
        own[name].push_back(unit);
    });
  };
  if (atBarrier)
    for (const std::string& entry : sh.moduleDecls[k].entries)
      addOwn(entry);
  else
    addOwn(sh.moduleDecls[k].text);
  std::vector<std::string_view> work, typeWork, lines, declarations;
  std::deque<std::string> made; // the texts written here (literals, external declarations)
  auto uses = [&](std::string_view text)
  {
    irNamesIn(text, [&](size_t at, size_t length) { work.push_back(text.substr(at, length)); });
    Emitter::typeNamesIn(text, [&](std::string_view name) { typeWork.push_back(name); });
  };
  for (const Shared::Definition* d : definitions)
  {
    for (auto [at, length] : d->names)
      work.push_back(std::string_view(d->text).substr(at, length));
    for (auto [at, length] : d->types)
      typeWork.push_back(std::string_view(d->text).substr(at, length));
  }
  for (std::string_view entry : owned)
    uses(entry);
  NameViewKeySet seen;
  while (!work.empty())
  {
    std::string_view name = work.back(); // `@name` or `@"name"`
    work.pop_back();
    if (name.size() < 2 || !seen.insert(name).second || defined.count(name.substr(1)))
      continue;
    // (a literal's name begins with `@.`, as each of Emitter::constantName's prefixes does)
    if (name.starts_with("@."))
    {
      std::string key(name);
      const Shared::LiteralShard& literals = sh.literalShard(key);
      if (auto literal = literals.contents.find(key); literal != literals.contents.end())
      {
        std::string_view text = made.emplace_back(Emitter::literalDefinition(key, literal->second));
        lines.push_back(text.substr(0, text.size() - 1)); // (its comdat and its definition)
        uses(literal->second);                            // (a constant array's pointers and types)
        continue;
      }
    }
    std::string_view bare = name.substr(1);
    const std::vector<std::string_view>* units = nullptr;
    bool fromOwn = false, fromDecls = false;
    if (auto it = own.find(bare); it != own.end())
    {
      units = &it->second;
      fromOwn = true;
    }
    else if (const PieceSources::Units* found = sources.unitsOf(bare))
    {
      fromDecls = found->shared.empty();
      units = fromDecls ? &found->decls : &found->shared;
    }
    if (units)
    {
      // a homed global of the shared declarations: at the end, its declaration made once (prepareModuleTexts)
      std::string_view external;
      if (fromDecls && !atBarrier && sh.homeGlobals)
      {
        if (auto homed = sh.homedGlobals.find(name); homed != sh.homedGlobals.end())
          external = homed->second.declaration;
      }
      else if (fromDecls)
        for (std::string_view unit : *units)
          if (std::string_view ignored; external.empty())
            if (std::string declaration = Emitter::externalDeclarationOf(unit, ignored); !declaration.empty())
              external = made.emplace_back(std::move(declaration));
      if (!external.empty())
      {
        declarations.push_back(external);
        Emitter::typeNamesIn(external, [&](std::string_view type) { typeWork.push_back(type); });
        continue;
      }
      for (std::string_view unit : *units)
      {
        // (a private vtable in a comdat named after its MSVC symbol, Layout.cpp, is a copy: the linker keeps one)
        if (fromOwn && errors && Emitter::localLine(unit) && unit.find(", comdat($\"??_7") == std::string_view::npos)
          *errors += "codegen: module " + std::to_string(k) + "'s program piece names " + std::string(name) + ", private to its instance piece (step 4's pieces)\n";
        lines.push_back(unit);
        uses(unit);
      }
      continue;
    }
    const std::string* declaration = nullptr;
    if (auto it = sh.declareLines.find(name); it != sh.declareLines.end())
      declaration = &it->second;
    else if (auto it = sh.requestDeclarations.find(name); it != sh.requestDeclarations.end())
      declaration = &it->second;
    if (trace)
      trace->declarations.push_back({std::string(name), declaration ? takenTextHash(*declaration) : 0});
    if (declaration)
    {
      declarations.push_back(*declaration);
      Emitter::typeNamesIn(*declaration, [&](std::string_view type) { typeWork.push_back(type); });
    }
  }
  std::vector<std::string_view> types;
  NameViewKeySet typeSeen;
  while (!typeWork.empty())
  {
    std::string_view name = typeWork.back();
    typeWork.pop_back();
    if (!typeSeen.insert(name).second)
      continue;
    const std::string_view line = sources.typeLine(sh, name);
    if (line.empty())
    {
      if (complete)
        *complete = false;
      if (trace)
        trace->complete = false; // (assembled again by each build)
      continue;
    }
    types.push_back(line);
    if (trace) // (traced at the end alone: the line is typeLines')
    {
      const uint32_t t = sh.typeIndex.find(name)->second;
      trace->types.push_back({t, takenTypeLineHash(sh, t)});
    }
    Emitter::typeNamesIn(line.substr(line.find(" = type ")), [&](std::string_view type) { typeWork.push_back(type); });
  }
  for (std::vector<std::string_view>* part : {&types, &lines, &declarations})
  {
    std::sort(part->begin(), part->end());
    part->erase(std::unique(part->begin(), part->end()), part->end());
  }
  size_t size = prefix.size() + 1;
  for (const std::vector<std::string_view>* part : {&types, &lines, &owned, &declarations})
    for (std::string_view text : *part)
      size += text.size() + 1;
  for (const Shared::Definition* d : definitions)
    size += d->text.size();
  std::string out;
  out.reserve(size + debugMetadataRoom(sh, size));
  out += prefix;
  for (const std::vector<std::string_view>* part : {&types, &lines})
    for (std::string_view text : *part)
    {
      out += text;
      out += '\n';
    }
  for (std::string_view text : owned)
    out += text;
  for (std::string_view text : declarations)
  {
    out += text;
    out += '\n';
  }
  out += '\n';
  std::vector<KeptText> texts;
  texts.reserve(definitions.size());
  for (const Shared::Definition* d : definitions)
    texts.push_back(d->text);
  return modulePiecesOf(sh, std::move(out), std::move(texts), std::string(), nullptr, trace);
}

// A text's FNV-1a hash: step 4's P2 checks that a program piece handed to the stream is the end's text (a module handed
// over as pieces: their identity, ModulePieces::identity).
static uint64_t textHash(std::string_view text)
{
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : text)
    h = (h ^ c) * 1099511628211ull;
  return h;
}

// Output module i of a build (Shared::outputModules): module i's text, or with pieces, the program piece
// of module i (i < M) or the instance piece of module i - M; trace, a piece's (Shared::PieceTrace).
static ModulePieces outputPieces(Emitter& em, unsigned i, const std::string& prefix, const PieceSources* sources, std::string* errors,
                                 Shared::PieceTrace* trace = nullptr)
{
  Shared& sh = em.sh;
  if (!sh.splitPieces)
    return em.modulePieces(i, prefix);
  if (i < sh.moduleCount)
    return programPieces(sh, i, prefix, *sources, errors, nullptr, -1, trace);
  if (i >= 2 * sh.moduleCount) // (an edit piece)
    return programPieces(sh, sh.editModule(i - 2 * sh.moduleCount), prefix, *sources, errors, nullptr, int(i - 2 * sh.moduleCount), trace);
  return em.modulePieces(i - sh.moduleCount, prefix, true, errors, trace);
}
static std::string outputText(Emitter& em, unsigned i, const std::string& prefix, const PieceSources* sources, std::string* errors,
                              Shared::PieceTrace* trace = nullptr)
{
  return outputPieces(em, i, prefix, sources, errors, trace).text();
}

// Output module i as Shared::form asks: its text into text, its pieces into pieces, or both. A build with errors has its
// text alone (the end declares what failed in it).
static void outputModule(Emitter& em, unsigned i, const std::string& prefix, const PieceSources* sources, std::string* errors,
                         Shared::PieceTrace* trace, bool failed, std::string& text, ModulePieces* pieces)
{
  ModulePieces made = outputPieces(em, i, prefix, sources, errors, trace);
  if (em.sh.form == ModuleForm::Text || failed || !pieces)
  {
    text = std::move(made).text();
    return;
  }
  text.clear();
  if (em.sh.form == ModuleForm::Both)
    text = made.text();
  *pieces = std::move(made);
}

// A module handed over (its text, or its pieces where it has them): its size and its hash, as step 4's P2 compares the
// barrier's with the end's and KPP_CHECK_PIECES a rebuild's with the last.
static size_t handedSize(const std::string& text, const ModulePieces* pieces)
{
  return pieces && !pieces->head.empty() ? pieces->size() : text.size();
}
static uint64_t handedHash(const std::string& text, const ModulePieces* pieces)
{
  return pieces && !pieces->head.empty() ? pieces->identity() : textHash(text);
}

// The classes laid out, for the language server's hover of sizeof and alignof (GlobalScope::classLayouts): its builds are checks,
// and a build that writes its modules has none.
static void publishClassLayouts(Shared& sh, GlobalScope& global, bool check)
{
  std::unordered_map<const Ty*, std::pair<uint64_t, uint64_t>> layouts;
  if (check)
  {
    layouts.reserve(sh.structs.size());
    for (const auto& [t, info] : sh.structs)
      if (info.complete && info.align)
        layouts.emplace(t, std::pair{info.size, info.align});
  }
  global.setClassLayouts(std::move(layouts));
}

static CodegenResult generate(std::vector<std::unique_ptr<ParsedFile>>& files, GlobalScope& global, const SymbolTable& symbols,
                              const CodegenOptions& options, CodegenSessionPtr* keep, PieceStream* stream)
{
  KeptThreadsScope keptThreadsScope;
  bool debug = options.debug, despiteErrors = options.despiteErrors, stubMissing = options.stubMissing;
  bool inlineTrivial = options.inlineTrivial, debugInfo = options.debugInfo, optimize = options.optimize;
  unsigned moduleCount = options.moduleCount, threads = options.threads;
  const Target* target = options.target;
  // The build's state lives in a session (Shared refers to its result), kept for the next build
  // when asked (keep) or freed.
  CodegenSessionPtr session(new CodegenSession);
  CodegenResult& result = session->result;
  auto shared = std::make_unique<Shared>(result);
  Shared& sh = *shared;
  sh.debug = debug;
  sh.stubMissing = despiteErrors && stubMissing;
  sh.despiteErrors = despiteErrors;
  if (target)
    sh.target = *target;
  sh.sanitizeUndefined = options.sanitizeUndefined;
  sh.sanitizeOverflow = options.sanitizeOverflow;
  sh.sanitizeThread = options.sanitizeThread;
  sh.sanitizeAddress = options.sanitizeAddress;
  sh.coverage = options.coverage;
  if (sh.coverage)
  {
    // Module 0 defines the runner's kpp_coverage_entries (Emitter::coverageTableText): its declaration
    // is left out there.
    sh.definedIn["@kpp_coverage_entries"] = 0;
    sh.declareLines["@kpp_coverage_entries"] = "declare ptr @kpp_coverage_entries(ptr)";
  }
  sh.inlineTrivial = inlineTrivial;
  sh.debugInfo = debugInfo;
  sh.generatedSources = options.generatedSources;
  sh.fullDebugInfo = debugInfo && !optimize; // (an optimized build keeps its line tables alone)
  sh.setModules(moduleCount);
  // A release build (ThinLTO) puts its short definitions in modules of their own (Emitter::placeShortDefinitions).
  if (!debug && sh.moduleCount >= 2)
    sh.importableModules = std::max(1u, sh.moduleCount / 4);
  // (a release build's placement reads whole texts: placeShortDefinitions)
  sh.definitionTexts = options.assemble || !keep || sh.moduleCount <= 1 || sh.importableModules != 0;
  sh.patchableLines = !optimize && sh.target.windows() && !sh.importableModules;
  // A debug build of several modules, not optimized, has each in two pieces (Shared::splitPieces).
  sh.splitPieces = codegenOutputModules(sh.moduleCount, debug, optimize) != sh.moduleCount;
  // (KPP_CHECK_REBUILD compares the texts it assembles again with the build's: a build in pieces has both under it)
  sh.form = options.form == ModuleForm::Pieces && getenv("KPP_CHECK_REBUILD") ? ModuleForm::Both : options.form;
  // (a debug build of several modules not optimized, and a release build, which ThinLTO would otherwise optimize every
  // instance of: an optimized debug build's instances are each optimized on their own, a build of one module writes each
  // definition straight into its text (addDefinition), and coverage's probes are each function's own)
  sh.foldInstances = options.foldInstances && (!debug || !optimize) && sh.moduleCount > 1 && !sh.coverage;
  // Every module's first lines, with the attribute group its calls name (#0: the post-invoke nop's,
  // Emitter::emitCall).
  std::string prefix = "; kpp v0: generated by kpp\n"
                       "target datalayout = \"" + sh.target.dataLayout + "\"\n"
                       "target triple = \"" + sh.target.triple + "\"\n"
                       "attributes #0 = { memory(inaccessiblemem: readwrite) }\n\n";
  // The files are in the order of their paths, and a module takes as many as follow one another as another module: those of a
  // directory name one another's functions and types most. (A compile server's: as it divided them before, FileModules.)
  FileModules* division = options.fileModules;
  std::vector<unsigned> divided;
  if (division && !division->moduleOf.empty())
    divided = modulesOfFiles(files, *division);
  else if (division)
    division->files = files.size();
  for (size_t i = 0; i < files.size(); ++i)
  {
    const unsigned module = !divided.empty() ? divided[i] : sh.importableModules + unsigned(i * (sh.moduleCount - sh.importableModules) / files.size());
    sh.fileModule[files[i].get()] = module;
    if (division && divided.empty())
      division->moduleOf[files[i]->path] = module;
  }
  if (sh.splitPieces)
    for (const std::string& path : options.editPieces)
    {
      auto file = std::find_if(files.begin(), files.end(), [&](const std::unique_ptr<ParsedFile>& f) { return f->path == path && !sh.editPieceOfFile.count(f.get()); });
      if (file != files.end())
        sh.editPieceOfFile[file->get()] = unsigned(sh.editFiles.size());
      sh.editFiles.push_back(file != files.end() ? file->get() : nullptr); // (none: a file that left the program, its piece empty)
    }
  // One emitter per thread; the first one also finishes the runtime and assembles the modules.
  threads = std::max(1u, threads);
  std::vector<std::unique_ptr<Emitter>> emitters;
  for (unsigned i = 0; i < threads; ++i)
    emitters.push_back(std::make_unique<Emitter>(global, symbols, sh));
  session->threads = threads;
  // (Each emitter where it is for as long as sh is: a kept session keeps both, and a build frees
  // the emitters before sh.)
  std::vector<Emitter*> each;
  for (const std::unique_ptr<Emitter>& em : emitters)
    each.push_back(em.get());
  sh.onEmitters = [each](const std::function<void(Emitter&)>& work)
  {
    auto run = [&](unsigned i)
    {
      Emitter::NotesReads noted(*each[i]);
      work(*each[i]);
    };
    onThreads(unsigned(each.size()), run);
  };
  // The emitters' and the shared state are freed on a thread of their own once the result is
  // returned (about 3 s for the game, on the build's critical path before): a build in its own
  // process exits without waiting for it, the compile server answers meanwhile. Their destructors
  // touch nothing but their own containers (not the result, not the program they point into).
  // A session kept for the next build takes them instead.
  struct FreeLater
  {
    ~FreeLater()
    {
      if (keep && session->usable)
      {
        for (const std::unique_ptr<Emitter>& em : emitters)
          em->forgetDebugAsks();
        session->shared = std::move(shared);
        session->emitters = std::move(emitters);
        *keep = std::move(session);
        return;
      }
      std::thread([shared = std::move(shared), emitters = std::move(emitters), session = std::move(session)]() mutable
      {
        emitters.clear();
        shared.reset();
        session.reset();
      }).detach();
    }

    std::unique_ptr<Shared>& shared;
    std::vector<std::unique_ptr<Emitter>>& emitters;
    CodegenSessionPtr& session;
    CodegenSessionPtr* keep;
  } freeLater{shared, emitters, session, keep};
  Emitter& e = *emitters[0];
  Emitter::NotesReads notedHere(e);
  // What the files define, each file's on one of the threads, then all in the files' order. Of the functions the long ones apart:
  // level 0 begins with them, the longest first, so that its end waits for none. (Until 2026-12-29 each had its file's place, and
  // the last 30 ms of the level in the game's debug build were two functions', on two of 32 threads.)
  struct Defined
  {
    std::vector<FunctionDecl*> functions;
    std::vector<FunctionDecl*> longer;
    std::vector<VariableDecl*> startupGlobals;
    std::vector<GlobalScope::ExplicitInstantiation> instantiations;
  };
  std::vector<Defined> defined(files.size());
  auto lengthOf = [](const FunctionDecl* f) { return f->endToken - f->token; };
  forEachOnThreads(unsigned(std::min<size_t>(threads, files.size() / 16 + 1)), files.size(), [&](size_t i, unsigned thread)
  {
    Emitter& em = *emitters[thread];
    Emitter::NotesReads noted(em);
    Defined& in = defined[i];
    em.collectFunctions(files[i]->decls, in.functions);
    std::erase_if(in.functions, [&](FunctionDecl* f)
    {
      if (lengthOf(f) < 512)
        return false;
      in.longer.push_back(f);
      return true;
    });
    if (files[i]->isImported)
      return;
    em.collectStartupGlobals(files[i]->decls, in.startupGlobals);
    in.instantiations = global.explicitInstantiationsOf(*files[i]);
  });
  std::vector<FunctionDecl*> functions;
  for (const Defined& in : defined)
    functions.insert(functions.end(), in.longer.begin(), in.longer.end());
  std::stable_sort(functions.begin(), functions.end(), [&](const FunctionDecl* a, const FunctionDecl* b) { return lengthOf(a) > lengthOf(b); });
  std::vector<VariableDecl*> startupGlobals;
  for (const Defined& in : defined)
  {
    functions.insert(functions.end(), in.functions.begin(), in.functions.end());
    startupGlobals.insert(startupGlobals.end(), in.startupGlobals.begin(), in.startupGlobals.end());
  }
  // `template struct Registry<int>;`: the instance's static data members too (the Lua bindings'
  // LuaStruct<T> register their metamethods so), built where the explicit instantiation is
  // written, in their definitions' order, whichever function or global defines one first (Shared::instanceStartupPlaces).
  std::vector<std::pair<VariableDecl*, const Ty*>> instanceStartupGlobals;
  sh.instanceStartupPlaces.clear();
  for (size_t i = 0; i < files.size(); ++i)
    for (const GlobalScope::ExplicitInstantiation& written : defined[i].instantiations)
    {
      size_t from = instanceStartupGlobals.size();
      if (written.member)
        e.considerInstanceStartupGlobal(written.member, written.cls, instanceStartupGlobals);
      else
        e.collectInstanceStartupGlobals(written.cls, instanceStartupGlobals);
      for (size_t j = from; j < instanceStartupGlobals.size(); ++j)
      {
        auto [v, instance] = instanceStartupGlobals[j];
        sh.instanceStartupPlaces.emplace("@\"" + e.irString(instance) + "::" + e.sym(v->name.last().symbol) + "\"",
                                         Shared::Startup{files[i].get(), written.decl, nullptr, ""});
      }
    }
  // The static data members specialized for an instance, `template <> i32 Registry<i64>::loaded = first();`: globals of
  // their own, as any other. (Until 2026-12-22 one that nothing named was never built, silently.)
  for (const auto& [member, cls] : global.specializedStaticMembers())
    e.considerInstanceStartupGlobal(member, cls, instanceStartupGlobals, true);
  // Every global built at startup is defined and built, read or not (C++ initialises them all);
  // what their initializers ask for joins the next level's requests. They are the first items of
  // level 0's queue, on all threads with the program's functions: one thread took 4.5 s of the
  // game's 9 s of codegen defining them before any function, nearly all of it evaluating
  // initializers (a few take a second each). The order they run in at startup is ctorsText's (where
  // each is defined), not the order they are defined in here.
  size_t startupCount = startupGlobals.size() + instanceStartupGlobals.size();
  // (by their keys as globalFor takes them, for the evaluation of those a global's value names: Emitter::preEvaluateNamed)
  sh.startupKeys.reserve(startupCount);
  for (VariableDecl* v : startupGlobals)
    sh.startupKeys.insert({(v->flags & DF_Extern) ? e.variableDefinition(v) : v, nullptr});
  for (auto& [v, cls] : instanceStartupGlobals)
    sh.startupKeys.insert({v, cls});
  auto emitStartup = [&](Emitter& em, size_t k)
  {
    if (k < startupGlobals.size())
      em.emitStartupGlobal(startupGlobals[k]);
    else
    {
      size_t j = k - startupGlobals.size();
      em.emitStartupGlobal(instanceStartupGlobals[j].first, instanceStartupGlobals[j].second);
    }
  };
  // Level 0: the functions the program writes (no list of items: one of 100,000 took one thread 15 ms to make). Each later
  // level: the instantiations the previous one asked for. The functions of a level are emitted on all threads at once.
  size_t ownCount = functions.size(); // (0 once they are emitted)
  std::vector<Instantiation> level;
  // definedIn and declareLines get every definition's name, and requestDeclarations level 0's requests, under
  // definitionsMutex (Emitter::addDefinition): a rehash of one stopped every emitter that added a definition
  // meanwhile, 156.5 ms in the game's level 12 as the maps passed 262,144 names.
  // Reserved for what the program will define: its own functions and startup globals and the function instances
  // the resolver made, twice over (their lambdas' operators, thunks, constructors: the game's 162,165 make 266,292
  // names, in the 524,288 buckets reserved for 324,330), at most 2 million names. A program past the estimate
  // rehashes as before.
  {
    size_t own = ownCount + startupCount;
    size_t expected = std::min<size_t>(2 * (own + global.instantiationStats().functions), size_t(1) << 21);
    sh.definedIn.reserve(expected);
    sh.declareLines.reserve(expected);
    sh.requestDeclarations.reserve(std::min<size_t>(own, size_t(1) << 21));
  }
  auto emitOne = [&](Emitter& em, const Instantiation& item) { emitInstantiation(em, item); };
  auto nextLevel = [&]() { collectNextLevel(emitters, level); };
  std::atomic<bool> outOfMemory{false};
  size_t emitted = 0;
  std::set<std::vector<const void*>> layoutAssertsChecked; // (LayoutStaticAssert::key)
  size_t assertRounds = 0;
  // Emits `level` and every level it asks for, on all threads (also what an incremental build
  // emits again: KPP_CHECK_REBUILD below).
  auto emitLevels = [&]()
  {
    while (!outOfMemory)
    {
      if (level.empty() && ownCount == 0 && startupCount == 0)
      {
        // Everything is emitted: the static_asserts on a class's size or alignment, which the
        // checker leaves to the layouts; those of class template instances once the functions
        // that name the instances are emitted (and one in an instance's function if that is
        // emitted). A layout they build can ask for functions (its vtable's), which go on.
        // (Of the class instances only those that something has looked into since.)
        result.instanceAssertsChecked = global.checkInstanceStaticAsserts(result.instanceAssertsChecked, assertRounds++);
        bool checked = false;
        for (const GlobalScope::LayoutStaticAssert& a : global.layoutStaticAsserts())
          if (layoutAssertsChecked.insert(a.key).second)
          {
            e.checkLayoutAssert(a);
            checked = true;
          }
        // (and the call operators that code calls and no code's emission made)
        if (!checked && !emitUnmadeOperators(sh, emitters))
          break;
        nextLevel();
        continue;
      }
      std::atomic<size_t> next{0};
      // The startup globals, then the program's functions, each once: level 0. (Its level is empty, and theirs none.)
      const size_t startups = std::exchange(startupCount, 0), own = std::exchange(ownCount, 0), count = startups + own + level.size();
      auto orOutOfMemory = [&](const auto& part)
      {
        try
        {
          part();
        }
        catch (const std::bad_alloc&)
        {
          outOfMemory = true;
        }
      };
      // (the others help where a level's functions ask for many instances)
      const unsigned used = threadsForLevel(count, threads);
      std::atomic<bool> forOthers{false};
      auto work = [&](unsigned i)
      {
        orOutOfMemory([&]
        {
          Emitter::NotesReads noted(*emitters[i]);
          for (size_t k; !outOfMemory && (k = next++) < count;)
            if (k < startups)
              emitStartup(*emitters[i], k);
            else if (k < startups + own)
              emitOne(*emitters[i], programFunction(sh, functions[k - startups]));
            else
              emitOne(*emitters[i], level[k - startups - own]);
        });
        orOutOfMemory([&]
        {
          if (!global.typeQueuedInstances(used < threads ? 16 : SIZE_MAX))
            forOthers = true;
        });
      };
      auto help = [&](unsigned) { orOutOfMemory([&] { global.typeQueuedInstances(); }); };
      global.queueInstances(used);
      onThreads(used, work);
      if (forOthers)
      {
        global.queueInstances(threads);
        onThreads(threads, help);
      }
      global.queueInstances(0);
      emitted += count - startups;
      nextLevel();
      if (!sh.barrierTaken && sh.moduleCount > 1 && sh.importableModules == 0 && !outOfMemory)
      {
        // Level 0's barrier (Shared::requestDeclarations): what is defined at it, by name and per
        // module (the definitions are only appended to until the end sorts them).
        sh.barrierTaken = true;
        sh.barrierCounts.resize(sh.moduleCount);
        sh.barrierOwned.resize(sh.moduleCount);
        for (unsigned k = 0; k < sh.moduleCount; ++k)
        {
          sh.barrierCounts[k] = sh.definitions[k].size();
          sh.barrierOwned[k] = sh.ownedEntries[k].size();
        }
        leaveOutDefined(sh);
        // The program pieces as the barrier has them: each one it has whole handed to the stream as soon
        // as it is assembled (step 4's P2), when no error came before (an error's --keep-going
        // declarations come at the end); and kept under KPP_CHECK_BARRIER for the check at the end that
        // each is the end's.
        bool streaming = stream && sh.splitPieces &&
                         std::all_of(emitters.begin(), emitters.end(), [](const std::unique_ptr<Emitter>& em) { return em->errors.empty() && em->hiddenErrors == 0; });
        const bool assemble = ((sh.checkBarrier && sh.definitionTexts) || streaming) && sh.splitPieces;
        gatherProgramFunctions(sh, emitters, threads);
        // The shared definitions written so far (destructor helpers, the runtimes' functions): a
        // program piece declares them, never takes their text (homed later, among the instance
        // pieces), by the declarations of their own headers.
        for (const std::string& entry : sh.shared.entries)
          for (size_t at = entry.starts_with("define ") ? 0 : entry.find("\ndefine "); at != std::string::npos; at = entry.find("\ndefine ", at + 1))
          {
            size_t start = entry[at] == '\n' ? at + 1 : at;
            std::string name, declaration = Emitter::sharedDeclarationOf(entry.substr(start, entry.find('\n', start) - start), &name);
            sh.requestDeclarations.emplace(name, std::move(declaration));
          }
        // The runtime's functions and global written after the levels, from the headers and the
        // line they are written from.
        for (const std::string& header : Emitter::runtimeHeaders())
        {
          std::string name, declaration = Emitter::sharedDeclarationOf(header, &name);
          sh.requestDeclarations.emplace(name, std::move(declaration));
        }
        {
          std::string_view name;
          std::string declaration = Emitter::externalDeclarationOf(Emitter::kppEhCurrentLine, name);
          sh.requestDeclarations.emplace(std::string(name), std::move(declaration));
        }
        if (sh.checkBarrier)
          for (const auto& [name, line] : definedNames(sh))
            sh.barrierDefined.insert(name);
        if (assemble)
        {
          const PieceSources sources = pieceSourcesAtBarrier(sh, threads);
          if (sh.checkBarrier)
            sh.barrierPieces.assign(sh.moduleCount, {});
          if (streaming)
            sh.streamedPieces.assign(sh.moduleCount, {});
          // The largest pieces first, as the stream compiles them (BackEndPool): by the text of the
          // definitions each module has at the barrier, nearly all of them the program functions'.
          std::vector<unsigned> order(sh.moduleCount);
          std::iota(order.begin(), order.end(), 0u);
          std::vector<size_t> written(sh.moduleCount);
          forEachOnThreads(threads, sh.moduleCount, [&](size_t k)
          {
            for (const Shared::Definition& d : sh.definitions[k])
              written[k] += d.text.size();
          });
          std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) { return written[a] > written[b]; });
          std::atomic<unsigned> nextPiece{0};
          auto assemblePieces = [&](unsigned)
          {
            for (unsigned i; (i = nextPiece++) < sh.moduleCount;)
            {
              unsigned k = order[i];
              bool complete = true;
              std::string errors; // (the end assembles the piece again and reports them)
              ModulePieces made = programPieces(sh, k, prefix, sources, &errors, &complete);
              const bool pieces = sh.form != ModuleForm::Text;
              std::string text = sh.form == ModuleForm::Both || sh.checkBarrier ? made.text() : pieces ? std::string() : std::move(made).text();
              sh.latePieces[k] = !complete;
              if (sh.checkBarrier)
                sh.barrierPieces[k] = text;
              if (streaming && complete && errors.empty())
              {
                sh.streamedPieces[k] = {true, handedHash(text, pieces ? &made : nullptr), handedSize(text, pieces ? &made : nullptr)};
                stream->piece(k, sh.form == ModuleForm::Pieces ? std::string() : std::move(text), pieces ? &made : nullptr);
              }
            }
          };
          onThreads(threads, assemblePieces);
        }
      }
    }
  };
  emitLevels();
  sh.startupKeys.clear();
  e.checkFrontLayouts(); // (the layouts the front end's constants took, against those emitted: before the runtime's)
  publishClassLayouts(sh, global, !options.assemble);
  e.finishAssertRuntime();
  e.finishThreadExitRuntime();
  e.finishProgramExitRuntime();
  e.finishExceptionRuntime();
  if (sh.stubMissing)
  {
    // --stub-missing: what each stub says, the function and where it is (a failed function's own
    // line, a function used without a definition its declaration's).
    for (auto& em : emitters)
      for (auto& [name, where] : em->failedAt)
        sh.stubMessages.emplace(name, where);
    for (auto& [name, f] : sh.undefinedUses)
      if (!sh.definedIn.count(name))
        sh.stubMessages.emplace(name, e.writtenName(f) + " at " + e.programLocationOf(f, f->file) + " (used, but no definition of it was found)");
    e.finishStubRuntime();
  }
  // A closure that functions name but whose lambda was never laid out: the function it is written
  // in failed before it (an error), and so did those functions, but with --keep-going the modules
  // have to parse, so the type gets a placeholder. Without any error it is a closure nobody built.
  bool placeholders = false;
  {
    bool anyErrors = false;
    for (auto& em : emitters)
      anyErrors = anyErrors || !em->errors.empty() || em->hiddenErrors;
    for (auto& [t, info] : sh.closures)
      if (!info.laidOut && !info.structName.empty())
      {
        if (!anyErrors)
        {
          e.currentFile = t->decl->file;
          e.error(t->decl, "the closure of " + e.irString(t) + " is used, but its lambda was never emitted");
        }
        append(sh.decls, info.structName, " = type { i8 } ; left out by codegen errors\n");
        placeholders = true;
      }
  }
  // Functions of the program used where no definition of theirs was found (an out-of-line member
  // the resolver did not attach to its declaration, a template whose definition it did not find):
  // each an error at its declaration, never only a name the link misses.
  for (auto& [name, f] : sh.undefinedUses)
    if (!sh.definedIn.count(name))
    {
      e.currentFile = f->file;
      e.error(f, e.writtenName(f) + " is used, but no definition of it was found (" + name + ")");
    }
  // A lambda's call operator is emitted with the function the lambda is written in; one called
  // that never was is reported, unless that function failed (its own error says why).
  {
    NameKeySet failed;
    bool errors = false;
    for (auto& em : emitters)
    {
      failed.insert(em->failedFunctions.begin(), em->failedFunctions.end());
      failed.insert(em->failedStartups.begin(), em->failedStartups.end());
      errors = errors || !em->errors.empty() || em->hiddenErrors;
    }
    std::map<std::string, const Ty*> open; // (those that an error leaves without one, which a compile server's next build asks about again)
    for (auto& [name, lambda] : sh.closureCalls)
      if (!sh.definedIn.count(name))
      {
        open.emplace(name, lambda);
        std::string writer;
        if (auto recorded = sh.closureWriters.find(lambda); recorded != sh.closureWriters.end())
          writer = recorded->second.writtenIn;
        // (made nowhere: by an instance that an error kept from it, or it waits until there is no error, emitUnmadeOperators)
        if (writer.empty() ? errors : failed.count(writer) != 0)
          continue;
        e.currentFile = lambda->decl->file;
        e.error(lambda->decl, "the call operator of a lambda written in " + (writer.empty() ? std::string("a function never emitted") : writer) +
                                  " is used, but it was never emitted (" + name + ")");
      }
    if (keep)
      sh.closureCalls = std::move(open);
  }
  // The errors, in the same order in every run.
  for (auto& em : emitters)
  {
    result.errors.insert(result.errors.end(), em->errors.begin(), em->errors.end());
    result.failedFunctions.insert(result.failedFunctions.end(), em->failedFunctions.begin(), em->failedFunctions.end());
    result.hiddenErrors += em->hiddenErrors;
  }
  sortDiagnostics(result.errors);
  std::sort(result.failedFunctions.begin(), result.failedFunctions.end());
  if (outOfMemory)
    result.errors.push_back("codegen: out of memory after " + std::to_string(emitted) + " functions");
  // Whether anything failed, shown or not: what an error left out is left out either way.
  const bool failed = result.failed();
  result.functions = sh.functions;
  // Each shared function (a destructor helper, a runtime function) is defined in one home module,
  // hash(name) % moduleCount like a function, and declared by the modules that use it (moduleText's
  // declares): in every module, the destructor helpers were 843 of the game's 1,760 MB of IR. The
  // home depends only on the function's name and the module count, so it does not move when other
  // code changes. (Streaming's program pieces declare them, never define them: docs/compile-speed.md, "Codegen".)
  if (sh.moduleCount > 1)
  {
    // Each entry's own part on the emitters' threads: the function it holds, its declaration, its home, and its
    // definition, whose text is scanned for the names and types it uses. An entry reads its own text alone. The
    // entries then go where they belong in their order, as one thread put them: on one thread this was 0.3 s of
    // the game's codegen, with every other core and LLVM's threads idle.
    struct Homed
    {
      std::string name, declaration; // (no name: an entry every module keeps)
      unsigned home = 0;
      Shared::Definition definition;
    };
    std::vector<std::string>& entries = sh.shared.entries;
    std::vector<Homed> homed(entries.size());
    std::atomic<size_t> nextEntry{0};
    std::atomic<bool> homeOutOfMemory{false};
    auto homeEntries = [&](unsigned)
    {
      try
      {
        for (size_t from; (from = nextEntry.fetch_add(64)) < entries.size();)
          for (size_t i = from; i < std::min(from + 64, entries.size()); ++i)
          {
            std::string& entry = entries[i];
            std::string header;
            std::string name = sharedFunctionIn(entry, header);
            // (A release build's ThinLTO has every other shared function in every module, as before.)
            if (name.empty() || (sh.importableModules != 0 && !name.starts_with("@kpp.dtor.")))
              continue;
            Homed& h = homed[i];
            h.home = sh.emissionModule(std::hash<std::string>()(name));
            h.declaration = Emitter::sharedDeclarationOf(header);
            // weak_odr, not linkonce_odr: the home module's copy is the only one, and a release build's
            // optimizer drops a linkonce_odr definition its own module does not call (the link then
            // missed the helpers the other modules declare).
            if (size_t at = entry.find("define linkonce_odr "); at != std::string::npos)
              entry.replace(at, std::string_view("define linkonce_odr").size(), "define weak_odr");
            h.definition = Shared::definitionOf(std::move(entry));
            h.name = std::move(name);
          }
      }
      catch (const std::bad_alloc&)
      {
        homeOutOfMemory = true; // (thrown again below, on this thread, as the loop on one thread threw it)
      }
    };
    onThreads(entries.size() < 256 ? 1 : threads, homeEntries);
    if (homeOutOfMemory)
      throw std::bad_alloc();
    // Where each goes, in the entries' order: the two maps of names and the modules' definitions are three tables
    // that share nothing, so each map is filled on a thread of its own while this one places the definitions (the
    // maps' insertions of the long names were most of what the loop took).
    std::atomic<bool> tableOutOfMemory{false};
    auto filling = [&](auto&& fill)
    {
      return std::thread([&tableOutOfMemory, fill]
      {
        try
        {
          fill();
        }
        catch (const std::bad_alloc&)
        {
          tableOutOfMemory = true;
        }
      });
    };
    std::thread defined = filling([&]
    {
      for (const Homed& h : homed)
        if (!h.name.empty())
          sh.definedIn[h.name] = h.home;
    });
    std::thread declared = filling([&]
    {
      for (Homed& h : homed)
        if (!h.name.empty())
          sh.declareLines[h.name] = std::move(h.declaration);
    });
    std::vector<std::string> everywhere;
    try
    {
      for (size_t i = 0; i < entries.size(); ++i)
        if (Homed& h = homed[i]; h.name.empty())
          everywhere.push_back(std::move(entries[i]));
        else
          sh.definitions[h.home].push_back(std::move(h.definition));
    }
    catch (const std::bad_alloc&)
    {
      tableOutOfMemory = true;
    }
    defined.join();
    declared.join();
    if (tableOutOfMemory)
      throw std::bad_alloc();
    sh.shared.entries = std::move(everywhere);
  }
  // Streaming's barrier check (Shared::checkBarrier), every text written (the shared functions homed
  // just above): each name a level-0 definition uses that only a text written after level 0
  // defines (an instance, a destructor helper, the runtime's functions and global) has a barrier
  // declaration, and each barrier declaration is its definition's (a function's declare line, a
  // global's external declaration). A difference is kpp's error, never a program piece assembled from it.
  if (sh.barrierTaken && sh.checkBarrier && result.errors.empty())
  {
    NameKeyMap<std::string> defined = definedNames(sh);
    std::map<std::string, std::string> unknown; // a name -> the first level-0 definition naming it
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      for (size_t i = 0; i < sh.barrierCounts[k] && i < sh.definitions[k].size(); ++i)
      {
        const Shared::Definition& d = sh.definitions[k][i];
        for (auto [at, length] : d.names)
        {
          std::string name = d.text.substr(at, length);
          if (defined.count(name) && !sh.barrierDefined.count(name) && !sh.requestDeclarations.count(name))
            unknown.emplace(name, d.name);
        }
      }
    for (auto& [name, by] : unknown)
      result.errors.push_back("codegen: " + name + " is named in level 0 (by " + by + ") and defined after it, but has no declaration from the barrier (step 4's barrier)");
    std::vector<std::string> different;
    for (auto& [name, declaration] : sh.requestDeclarations)
    {
      auto it = defined.find(name);
      if (it == defined.end())
        continue; // (never defined: a function left out by its failure, reported where it failed)
      std::string_view ignored;
      std::string actual;
      if (!it->second.empty())
        actual = Emitter::externalDeclarationOf(it->second, ignored);
      else if (auto line = sh.declareLines.find(name); line != sh.declareLines.end())
        actual = line->second;
      if (actual != declaration)
        different.push_back("codegen: the barrier's declaration of " + name + ", `" + declaration + "`, is not its definition's, `" + actual + "` (step 4's barrier)");
    }
    std::sort(different.begin(), different.end());
    result.errors.insert(result.errors.end(), different.begin(), different.end());
  }
  leaveOutDefined(sh); // (where there was no barrier: one module, a release build)
  // The three shared texts finished at once, each sorting and joining its own entries, the shared declarations' on the
  // emitters' threads (finishOnThreads).
  {
    std::atomic<bool> textsOutOfMemory{false};
    auto finishing = [&](SharedText& text)
    {
      try
      {
        text.finish();
      }
      catch (const std::bad_alloc&)
      {
        textsOutOfMemory = true; // (thrown again below, on this thread, as the calls one after another threw it)
      }
    };
    std::thread shared([&] { finishing(sh.shared); });
    std::thread body([&] { finishing(sh.body); });
    try
    {
      finishOnThreads(sh.decls, threads); // (the largest of the three by far)
    }
    catch (const std::bad_alloc&)
    {
      textsOutOfMemory = true;
    }
    shared.join();
    body.join();
    if (textsOutOfMemory)
      throw std::bad_alloc();
  }
  // KPP_CHECK_REBUILD=n, a check of the incremental path (docs/compile-speed.md, "Codegen's kept session"): every
  // n-th function of the program is emitted again in the kept state, as an edit of its body would
  // be, and the modules assembled again must be byte for byte the ones just built.
  const char* checkRebuild = getenv("KPP_CHECK_REBUILD");
  // A compile server's session is kept across errors when each came from a program function's own
  // emission (Emitter::error): the next build emits those functions again, as it does edited ones,
  // and assembles the modules once it has no errors. Not when a failure is remembered for every use
  // (a layout's, a closure's, a global's), a lambda got a placeholder, or the IR is assembled
  // despite the errors (--keep-going).
  bool keptAcrossErrors = keep && failed && !despiteErrors && !outOfMemory && !placeholders && sh.failuresRemembered == 0 &&
                          std::none_of(emitters.begin(), emitters.end(), [](const std::unique_ptr<Emitter>& em) { return em->unattributedErrors; });
  if (keptAcrossErrors)
  {
    for (auto& em : emitters)
    {
      sh.erroring.insert(em->erroring.begin(), em->erroring.end());
      sh.erroringInstances.insert(em->erroringInstances.begin(), em->erroringInstances.end());
      sh.layoutErrors.insert(em->layoutErrors.begin(), em->layoutErrors.end());
      sh.erroredGlobals.insert(em->erroredGlobals.begin(), em->erroredGlobals.end());
    }
    forgetFailures(sh, emitters, session->heldByFailed);
  }
  bool keepTexts = ((checkRebuild && !failed) || (keep && (!failed || keptAcrossErrors))) && sh.moduleCount > 1;
  gatherProgramFunctions(sh, emitters, threads);
  // Each module's own texts finished, on the emitters' threads: a module's step touches only its own data, and
  // reads the program's functions and the shared literals. On one thread this was 130 ms of the game's codegen,
  // on the threads 12 ms.
  std::atomic<unsigned> nextFinished{0};
  std::atomic<bool> finishOutOfMemory{false};
  std::vector<size_t> written(sh.moduleCount); // per module, how long its definitions' texts are: the assembly's order below
  // A module written with all of its own declarations (not a debug build's pieces, which carry what their texts reach): the
  // literals none of its texts names dropped, as a compile server's build drops them (dropUnusedLiterals), their keys in the
  // emitters' constant caches taken out once the threads are done (a cache has no lock: the thread emitting with it uses it).
  bool literalsReached = sh.moduleCount > 1 && !sh.splitPieces;
  std::vector<std::vector<std::string>> literalsDropped(literalsReached ? sh.moduleCount : 0);
  auto finishModules = [&](unsigned)
  {
    try
    {
      for (unsigned k; (k = nextFinished++) < sh.moduleCount;)
      {
        // A program piece the barrier does not have whole (Shared::latePieces).
        if (sh.splitPieces && sh.barrierTaken)
        {
          bool late = false;
          for (size_t i = sh.barrierCounts[k]; i < sh.definitions[k].size() && !late; ++i)
            late = sh.programOwned(sh.definitions[k][i].owner);
          for (size_t i = sh.barrierOwned[k]; i < sh.ownedEntries[k].size() && !late; ++i)
            late = sh.programOwned(sh.ownedEntries[k][i].owner);
          sh.latePieces[k] = sh.latePieces[k] || late;
        }
        // (those not written by addDefinition: the shared functions homed here)
        if (!sh.definitionTexts)
          for (Shared::Definition& d : sh.definitions[k])
            Shared::outlineText(d, sh.fullDebugInfo);
        sortByText(sh.definitions[k]);
        for (const Shared::Definition& d : sh.definitions[k])
          written[k] += d.text.size();
        dropSharedLiterals(sh, k, sh.moduleDecls[k].entries);
        if (literalsReached)
          literalsDropped[k] = dropUnusedLiterals(sh, k, sh.moduleDecls[k].entries);
        if (keepTexts)
          sh.keptModuleEntries[k] = sh.moduleDecls[k].entries;
        appendOwnedEntries(sh, k, sh.moduleDecls[k].entries);
        sh.moduleDecls[k].finish();
      }
    }
    catch (const std::bad_alloc&)
    {
      finishOutOfMemory = true; // (thrown again below, on this thread, as the loop on one thread threw it)
    }
  };
  onThreads(std::max(1u, std::min(unsigned(emitters.size()), sh.moduleCount)), finishModules);
  if (finishOutOfMemory)
    throw std::bad_alloc();
  for (const std::vector<std::string>& keys : literalsDropped)
    forgetConstants(emitters, keys);
  // With the barrier check (Shared::checkBarrier: the specification's runs): every function this build made on demand is reached
  // by its texts. A compile server's build drops one that an edit left unreached (unreachedOnDemand), so one that a build from
  // scratch makes and no text names (a use that left no name) would go from the server's builds, or stay out of them: kpp's error.
  if (sh.checkBarrier && sh.moduleCount > 1 && !failed && result.errors.empty())
    for (const std::string& name : unreachedOnDemand(sh, threads, true))
      result.errors.push_back("codegen: " + name + " is made on demand and no text of the build reaches it (unreachedOnDemand: a compile server's build would drop it)");
  // Skip IR assembly when there are errors: the IR would be invalid anyway, and assembling
  // gigabytes of text just to discard it wastes memory and time. With despiteErrors the IR is
  // assembled from what was emitted, and what an error left out is declared (declareUndefined).
  // A check (options.assemble false) whose session is kept the same: prepared as for assembly, no module assembled.
  // (Without a kept session it assembles them as before: what it reports is a build's, the assembly's own checks too.)
  if ((failed && !despiteErrors) || (!options.assemble && keepTexts))
  {
    if (keepTexts)
    {
      // Kept across the errors, or a build that writes nothing (a check): placed and prepared as for assembly,
      // and no module assembled (the first build without errors that writes them assembles them all).
      e.placeShortDefinitions(threads);
      e.prepareModuleTexts();
      session->prefix = prefix;
      sh.unassembled.assign(sh.moduleCount, true);
      session->usable = !checkRebuild;
    }
    return std::move(result);
  }
  if (e.moduleCount <= 1)
  {
    // Pre-compute pieces and reserve to avoid temporary-string OOM on large programs.
    std::string decls = e.declsFor(0);
    std::string ctors = e.ctorsText(0);
    size_t total = prefix.size() + decls.size() + e.moduleDecls[0].text.size() + ctors.size() + 1 + e.shared.text.size() + e.body.text.size();
    result.ir.reserve(total);
    result.ir.append(prefix);
    result.ir.append(decls);
    result.ir.append(e.moduleDecls[0].text);
    result.ir.append(ctors);
    result.ir.push_back('\n');
    uint32_t nextDebugId = debugFirstId;
    // (the generated destructors among the shared definitions number their metadata from 0 too)
    size_t sharedAt = result.ir.size();
    result.ir.append(e.shared.text);
    if (sh.debugInfo && !sh.describedDestructors.empty())
      for (size_t at = sharedAt; at < result.ir.size();)
      {
        size_t next = result.ir.find("\ndefine ", at);
        next = next == std::string::npos ? result.ir.size() : next + 1;
        nextDebugId += renumberDebugIds(result.ir.data() + at, next - at, nextDebugId);
        at = next;
      }
    if (sh.debugInfo)
    {
      // One definition after another, each numbering its metadata from 0 (Emitter::debugLines).
      std::string& body = e.body.text;
      for (size_t at = 0; at < body.size();)
      {
        size_t next = body.find("\ndefine ", at);
        next = next == std::string::npos ? body.size() : next + 1;
        nextDebugId += renumberDebugIds(body.data() + at, next - at, nextDebugId);
        at = next;
      }
    }
    size_t bodyAt = result.ir.size();
    if (sh.fullDebugInfo)
      e.homeDebugClasses(); // (one module: every class is defined in it)
    result.ir.append(std::move(e.body.text));
    DebugLists lists;
    if (sh.fullDebugInfo)
      lists = appendDebugTypes(sh, result.ir, bodyAt, nextDebugId, &sh.debugHomes[0]);
    if (sh.debugInfo)
      result.ir += debugModuleTailFor(sh.target, sh.fullDebugInfo, lists);
    if (failed)
    {
      NameKeySet stubbed;
      result.ir += declareUndefined(result.ir, sh.stubMissing ? &sh.stubMessages : nullptr, &stubbed);
      result.stubs = stubbed.size() + countUndefinedStubs(sh);
    }
    return std::move(result);
  }
  // The modules are independent once the texts are finished: assembled on all the emitters'
  // threads at once (on one thread this was 4.5 s of the game's codegen), each module's own texts
  // freed as soon as it is assembled. A release build's definitions are placed once folded: placement takes no instance left
  // out, and a call of one for a call of the one kept, which defines it (Emitter::placeShortDefinitions).
  e.prepareModuleTexts();
  if (sh.foldInstances)
  {
    auto foldStart = std::chrono::steady_clock::now();
    foldInstances(sh, threads);
    result.folded = sh.folded.size();
    result.foldSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - foldStart).count();
  }
  e.placeShortDefinitions(threads);
  const unsigned outputs = sh.outputModules();
  result.modules.resize(outputs);
  if (sh.form != ModuleForm::Text)
    result.pieces.resize(outputs);
  std::vector<NameKeySet> stubbedIn(outputs);
  std::vector<std::string> pieceErrors(e.moduleCount);
  std::optional<PieceSources> sources = prepareAssembly(sh, unsigned(emitters.size()), sh.moduleCount);
  // The modules with the most text first, as at level 0's barrier: in their own order, one of the game's debug build that takes
  // 0.1 s was begun when most of the others were done, and the threads waited for it.
  std::vector<unsigned> order(e.moduleCount);
  std::iota(order.begin(), order.end(), 0u);
  std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) { return written[a] > written[b]; });
  std::atomic<unsigned> nextModule{0};
  // (A module's definitions may be placed in another (placeShortDefinitions): they are freed once
  // every module is assembled; its own declarations as soon as it is, both its pieces with it.)
  bool placed = sh.importableModules != 0;
  std::vector<char> asStreamed(e.moduleCount); // (step 4's P2: a program piece's text is the one the stream has)
  // (a compile server's debug build in pieces: what each piece takes by name or key, kept with its inputs below)
  const bool tracing = keep && keepTexts && sh.splitPieces && !sh.importableModules && !sh.reachShared;
  if (tracing)
  {
    hashTakenTexts(sh, unsigned(emitters.size()));
    sh.pieceTraces.assign(outputs, {});
  }
  auto assemble = [&](unsigned thread)
  {
    Emitter& em = *emitters[thread];
    if (thread == 0)
      global.countUses(); // (what the driver asks next, for the errors and the warnings: 14 ms of the game's debug build on one thread)
    for (unsigned place; (place = nextModule++) < em.moduleCount;)
    {
      const unsigned k = order[place];
      std::vector<unsigned> pieces{k, k + em.moduleCount};
      if (sh.splitPieces)
        for (unsigned i : editPiecesOf(sh, k))
          pieces.push_back(i);
      for (unsigned i : pieces)
        if (i < outputs)
          outputModule(em, i, prefix, sources ? &*sources : nullptr, &pieceErrors[k], tracing ? &sh.pieceTraces[i] : nullptr, failed, result.modules[i],
                       result.pieces.empty() ? nullptr : &result.pieces[i]);
      if (!keepTexts)
      {
        if (!placed)
          std::vector<Shared::Definition>().swap(sh.definitions[k]);
        std::string().swap(sh.moduleDecls[k].text);
      }
      if (failed)
        for (unsigned i : pieces)
          if (i < outputs)
            result.modules[i] += declareUndefined(result.modules[i], sh.stubMissing ? &sh.stubMessages : nullptr, &stubbedIn[i]);
      if (k < sh.streamedPieces.size() && sh.streamedPieces[k].handed)
      {
        const ModulePieces* pieces = result.pieces.empty() ? nullptr : &result.pieces[k];
        asStreamed[k] = handedSize(result.modules[k], pieces) == sh.streamedPieces[k].size && handedHash(result.modules[k], pieces) == sh.streamedPieces[k].hash;
      }
    }
  };
  onThreads(unsigned(emitters.size()), assemble);
  sh.headNames = {};
  // KPP_CHECK_BARRIER: each program piece's text at the end, for the checks below (of a piece handed over as its pieces,
  // written out of them).
  const bool checkingBarrier = sh.splitPieces && !sh.barrierPieces.empty() && !failed;
  std::vector<std::string> endTexts(checkingBarrier && !result.pieces.empty() ? e.moduleCount : 0);
  for (unsigned k = 0; k < endTexts.size(); ++k)
    if (!sh.latePieces[k] && result.modules[k].empty() && !result.pieces[k].head.empty())
      endTexts[k] = result.pieces[k].text();
  auto endText = [&](unsigned k) -> const std::string& { return k < endTexts.size() && !endTexts[k].empty() ? endTexts[k] : result.modules[k]; };
  // Step 4's P2: the build links the stream's object of a program piece handed over at the barrier when
  // its text is the end's (CodegenResult::streamed; of a piece handed over as its pieces, its identity). Otherwise the
  // driver compiles the end's: as it may differ (--keep-going's declarations of what failed, a program function's
  // lambda emitted at a later level), or, in a build without errors, as kpp's error, never silently
  // (KPP_CHECK_BARRIER shows the first difference, and that the identities differ where the texts do and only there).
  if (!sh.streamedPieces.empty())
  {
    result.streamed.assign(outputs, false);
    for (unsigned k = 0; k < e.moduleCount; ++k)
    {
      result.streamed[k] = asStreamed[k] != 0;
      if (sh.streamedPieces[k].handed && !asStreamed[k] && !failed && !sh.latePieces[k] && sh.barrierPieces.empty())
        pieceErrors[k] += "codegen: module " + std::to_string(k) + "'s program piece handed to the back end at level 0's barrier is not the end's "
                          "(step 4's pieces; KPP_CHECK_BARRIER=1 shows the first difference)\n";
      if (checkingBarrier && sh.streamedPieces[k].handed && !sh.latePieces[k] && (sh.barrierPieces[k] == endText(k)) != (asStreamed[k] != 0))
        pieceErrors[k] += "codegen: module " + std::to_string(k) + "'s program piece at level 0's barrier and at the end has " +
                          (asStreamed[k] ? "one identity and two texts" : "two identities and one text") + " (ModulePieces::identity)\n";
    }
    sh.streamedPieces.clear();
  }
  // KPP_CHECK_BARRIER: each program piece is the one level 0's barrier assembled, unless it is late.
  if (checkingBarrier)
    for (unsigned k = 0; k < e.moduleCount; ++k)
      if (!sh.latePieces[k] && sh.barrierPieces[k] != endText(k))
      {
        const std::string& early = sh.barrierPieces[k];
        const std::string& end = endText(k);
        size_t at = std::mismatch(early.begin(), early.end(), end.begin(), end.end()).first - early.begin();
        auto lineAt = [&](const std::string& text)
        {
          size_t start = text.rfind('\n', at);
          start = start == std::string::npos ? 0 : start + 1;
          return text.substr(start, std::min(text.find('\n', start), start + 160) - start);
        };
        pieceErrors[k] += "codegen: module " + std::to_string(k) + "'s program piece at level 0's barrier is not the end's (step 4's pieces): `" + lineAt(early) +
                          "` at the barrier, `" + lineAt(end) + "` at the end\n";
        if (const char* dump = getenv("KPP_CHECK_BARRIER_DUMP")) // a directory: each such piece as the barrier and the end assembled it
          for (auto [what, text] : {std::pair<const char*, const std::string*>{"barrier", &early}, {"end", &end}})
            if (FILE* out = fopen((std::string(dump) + "/" + what + "-" + std::to_string(k) + ".ll").c_str(), "wb"))
            {
              fwrite(text->data(), 1, text->size(), out);
              fclose(out);
            }
      }
  sh.barrierPieces.clear();
  for (const std::string& errors : pieceErrors)
    for (size_t at = 0; at < errors.size();)
    {
      size_t end = errors.find('\n', at);
      result.errors.push_back(errors.substr(at, end - at));
      at = end + 1;
    }
  // A compile server's debug build in pieces: what each piece was just assembled from (pieceInputsOf), as an edit's build keeps
  // it, so that the first edit assembles only the pieces whose inputs it changed. (Until 2026-12-07 the first edit assembled
  // every piece of each module it changed, as their inputs were not known: the game's first edit of Util::remove's body
  // assembled 33 pieces, 14 of them to the text they had.) KPP_CHECK_PIECES: each piece's text, for the edit's check.
  if (keep && keepTexts && !failed && sh.splitPieces && !sh.importableModules && !sh.reachShared &&
      std::all_of(pieceErrors.begin(), pieceErrors.end(), [](const std::string& errors) { return errors.empty(); }))
  {
    const uint64_t sharedInputs = pieceSharedInputs(sh, unsigned(emitters.size()));
    sh.pieceInputs.assign(outputs, 0);
    std::atomic<unsigned> nextInputs{0};
    auto take = [&](unsigned thread)
    {
      for (unsigned k; (k = nextInputs++) < e.moduleCount;)
        pieceInputsOf(*emitters[thread], sh, k, sharedInputs, sh.pieceInputs);
    };
    onThreads(unsigned(emitters.size()), take);
    if (getenv("KPP_CHECK_PIECES"))
    {
      sh.pieceTexts.assign(outputs, 0);
      for (unsigned i = 0; i < outputs; ++i)
        sh.pieceTexts[i] = handedHash(result.modules[i], result.pieces.empty() ? nullptr : &result.pieces[i]);
    }
  }
  if (placed && !keepTexts)
    for (unsigned k = 0; k < e.moduleCount; ++k)
      std::vector<Shared::Definition>().swap(sh.definitions[k]);
  NameKeySet stubbed;
  for (const NameKeySet& names : stubbedIn)
    stubbed.insert(names.begin(), names.end());
  if (sh.stubMissing)
    result.stubs = stubbed.size() + countUndefinedStubs(sh);
  session->prefix = prefix;
  if (keepTexts && checkRebuild)
  {
    // Every n-th function of the program emitted again through rebuildLLVM, as the compile server
    // will after an edit of their bodies; the modules it assembles again must be the ones just built.
    size_t every = std::max<size_t>(1, strtoul(checkRebuild, nullptr, 10));
    std::vector<FunctionDecl*> picked;
    for (size_t i = 0; i < functions.size(); i += every)
      picked.push_back(functions[i]);
    session->shared = std::move(shared);
    session->emitters = std::move(emitters);
    session->usable = true;
    auto start = std::chrono::steady_clock::now();
    bool rebuilt = false;
    CodegenResult again = rebuildLLVM(*session, picked, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, rebuilt);
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    shared = std::move(session->shared);
    emitters = std::move(session->emitters);
    session->usable = false;
    // The modules it assembled (none, when every function came out the same), then all the others
    // assembled from the state it left: each must be the build's.
    std::vector<std::string> texts(rebuilt ? again.changedModules.size() : 0);
    std::optional<PieceSources> sourcesNow = prepareAssembly(sh, unsigned(emitters.size()), sh.moduleCount);
    std::atomic<unsigned> nextCheck{0};
    auto assembleAll = [&](unsigned t)
    {
      for (unsigned k; (k = nextCheck++) < texts.size();)
        texts[k] = again.changedModules[k] ? std::move(again.modules[k]) : outputText(*emitters[t], k, prefix, sourcesNow ? &*sourcesNow : nullptr, nullptr);
    };
    onThreads(unsigned(emitters.size()), assembleAll);
    sh.headNames = {};
    size_t changed = 0, differ = 0;
    std::string first;
    for (size_t k = 0; k < texts.size(); ++k)
    {
      changed += again.changedModules[k];
      if (texts[k] != result.modules[k])
      {
        ++differ;
        if (first.empty())
        {
          size_t at = std::mismatch(texts[k].begin(), texts[k].end(), result.modules[k].begin(), result.modules[k].end()).first - texts[k].begin();
          size_t line = texts[k].rfind('\n', at);
          first = "module " + std::to_string(k) + ": " + texts[k].substr(line == std::string::npos ? 0 : line + 1, 160);
        }
        if (const char* dump = getenv("KPP_CHECK_REBUILD_DUMP")) // a directory: each such module as built and as assembled again
          for (auto [what, text] : {std::pair<const char*, const std::string*>{"built", &result.modules[k]}, {"rebuilt", &texts[k]}})
            if (FILE* out = fopen((std::string(dump) + "/" + what + "-" + std::to_string(k) + ".ll").c_str(), "wb"))
            {
              fwrite(text->data(), 1, text->size(), out);
              fclose(out);
            }
      }
    }
    fprintf(stderr,
            "rebuild check: %zu functions given to rebuildLLVM, %zu emitted again in %.3f s (%s), %zu modules assembled again; of all %zu "
            "from its state %zu differ, %zu functions (the build's %zu)%s%s\n",
            picked.size(), again.emittedAgain, seconds, rebuilt ? "rebuilt" : "declined", changed, texts.size(), differ, again.functions,
            result.functions, first.empty() ? "" : "; first: ", first.c_str());
  }
  session->usable = keep && keepTexts && !checkRebuild && result.errors.empty();
  return std::move(result);
}

// IR text with the numbers of its debug metadata's lines left out (`line: 12`, `scopeLine: 12` give
// `line: `, `scopeLine: `), to tell texts that differ in their lines alone.
static std::string withoutLines(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  size_t from = 0;
  for (size_t at = text.find("ine: "); at != std::string_view::npos; at = text.find("ine: ", at + 5))
  {
    if (at == 0 || (text[at - 1] != 'l' && text[at - 1] != 'L'))
      continue;
    size_t digits = at + 5;
    while (digits < text.size() && isdigit((unsigned char)text[digits]))
      ++digits;
    out.append(text.substr(from, at + 5 - from));
    from = digits;
  }
  out.append(text.substr(from));
  // An assert's line constant (Emitter::lineOperand: `@"f.line.0" = private constant i32 42, section ".kpplin$..."`), whose
  // value the patch rewrites as it does the line tables.
  static constexpr std::string_view slot = "private constant i32 ", section = ", section \".kpplin$";
  if (out.find(section) == std::string::npos)
    return out;
  std::string result;
  result.reserve(out.size());
  from = 0;
  for (size_t at = out.find(slot); at != std::string::npos; at = out.find(slot, at + slot.size()))
  {
    size_t digits = at + slot.size(), end = digits;
    while (end < out.size() && isdigit((unsigned char)out[end]))
      ++end;
    if (end == digits || out.compare(end, section.size(), section) != 0)
      continue;
    result.append(out, from, digits - from);
    from = end;
  }
  result.append(out, from, std::string::npos);
  return result;
}

// Whether two lists of texts (each sorted) are the same but for their debug lines: their texts with the
// lines left out, sorted again, equal.
template<class It> static bool sameButLines(const std::vector<std::string>& before, It from, It to)
{
  std::vector<std::string> a, b;
  for (const std::string& t : before)
    a.push_back(withoutLines(t));
  for (; from != to; ++from)
  {
    if constexpr (std::is_same_v<std::decay_t<decltype(*from)>, std::string>)
      b.push_back(withoutLines(*from));
    else
      b.push_back(withoutLines(from->text));
  }
  if (a.size() != b.size())
    return false;
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  return a == b;
}

static bool sameButLines(const std::vector<std::string>& before, const std::vector<std::string>& after)
{
  return sameButLines(before, after.begin(), after.end());
}

// Whether two values the evaluator gave are the same value (a part, an element, what an address names, each alike).
static bool sameConstValue(const ConstValue& a, const ConstValue& b)
{
  if (a.kind != b.kind || a.type != b.type || a.i != b.i || std::memcmp(&a.f, &b.f, sizeof a.f) != 0 || !a.parts != !b.parts || !a.target != !b.target)
    return false;
  if (a.parts && a.parts != b.parts)
  {
    if (a.parts->size() != b.parts->size())
      return false;
    for (size_t i = 0; i < a.parts->size(); ++i)
      if (!sameConstValue((*a.parts)[i], (*b.parts)[i]))
        return false;
  }
  return !a.target || a.target == b.target || *a.target == *b.target;
}

// A constant global whose initializer read an edited function or constant, or was edited (no constructor to emit again). One
// codegen never defined: its value reached the code only through folds, each of which ran its initializer, the edited function
// too, and recorded what it ran and read (the interpreter's `ran` and `read` hooks, Shared::Definition::inlined): those
// functions are emitted again, and the global has nothing of its own. One it defined is constant data in the shared
// declarations, which its home module defines: its value made again with the new bodies and initializers (globalForOnce, what
// it appends then taken back), the same definition as the kept one changes nothing, and one that differs in its value alone
// (naming the globals and types the kept one names) goes to madeAgain, by the kept line, to take its place (the modules
// assembled again with it, as a build from scratch defines it). A definition with more beside it, or none (it fails, or wants a
// constructor now: a startup or exit function it had not, Shared::globalInits, no line of the shared declarations), and a
// template's member (one global per instance), are codegen in full, as before 2026-11-10 every one was (Util/Vector.kpp's
// constructor read by CargoPod::processionSpawnOffset, stdlib Vector's by UtilityConstants::colorFilters), and until 2026-12-12
// one whose value changed. Until 2026-12-13 one that wanted a constructor now took `@"ch" = linkonce_odr global i32
// zeroinitializer` as its new value's line, and its constructor stayed with the definitions: emitted a second time where the
// rebuild emitted it again for the edited function it calls (clang: `invalid redefinition of function 'kpp.init.ch'`), and kept
// beside the constant data after a build with an error had made a constexpr global no constant and the next build fixed it,
// storing into the data at startup (the program crashed: kpp/server_constant_global_that_stops_being_a_constant). Constant data
// destroyed at the program's end has a function for that (`kpp.atexit.X`): one that it needs and has not, its class given a
// destructor, or that it has and needs no more, goes to exits, by its name (with none: it goes). Until 2026-12-22 the function
// it has was emitted a second time where only the value changed (kpp/server_constant_data_destroyed_at_exit_gets_another_value).
// One whose value cannot take the kept one's place but that has one (it names another function, constant or type now, or wants a constructor)
// is told of (goes), for the caller to make it anew: what its evaluation defined beside it (a string, another constant) stays then.
using ExitFunctions = std::map<std::string, std::optional<Shared::GlobalInit>>;
static bool keptConstantGlobal(Shared& sh, Emitter& e, const Decl* g, std::map<std::string, std::string>& madeAgain, ExitFunctions& exits,
                               bool* goes = nullptr)
{
  if (g->kind != NodeKind::VariableDecl)
    return false;
  auto* v = const_cast<VariableDecl*>(static_cast<const VariableDecl*>(g));
  if (e.global.isTemplateContext(v))
    return false;
  if (Decl* owner = e.global.owningClass(v); owner && (!owner->templateParams.empty() || e.global.isTemplateContext(owner)))
    return false;
  // (the map's key is the declaration a use named: a static member's in its class, whose definition the
  // reader is)
  auto named = sh.globals.find(v);
  for (auto it = sh.globals.begin(); named == sh.globals.end() && it != sh.globals.end(); ++it)
    if (it->first->kind == NodeKind::VariableDecl && e.variableDefinition(static_cast<VariableDecl*>(it->first)) == v)
      named = it;
  if (named == sh.globals.end())
    return true;
  v = static_cast<VariableDecl*>(named->first);
  const std::string name = named->second;
  // The kept definition: `$name = comdat any` and `name = linkonce_odr ...`, one line each.
  std::string_view text = sh.decls.text;
  auto lineOf = [&](const std::string& head) -> std::string_view
  {
    for (size_t at = text.find(head); at != std::string_view::npos; at = text.find(head, at + 1))
      if (at == 0 || text[at - 1] == '\n')
        return text.substr(at, text.find('\n', at) - at + 1);
    return {};
  };
  std::string_view comdat = lineOf("$" + name.substr(1) + " = comdat any\n");
  std::string_view kept = lineOf(name + " = linkonce_odr ");
  if (comdat.empty() || kept.empty())
    return false;
  auto lock = e.sharedLock();
  size_t entriesBefore = sh.decls.entries.size(), inlinedBefore = e.inlinedNow.size();
  const Emitter::ErrorsSoFar before = e.errorsSoFar();
  std::vector<Shared::GlobalInit> wanted;
  Restore<std::vector<Shared::GlobalInit>*> wantedRestore(e.constructorsWanted);
  e.constructorsWanted = &wanted;
  bool same = false, failed = false;
  std::string another; // (its definition now, where its value alone changed)
  std::vector<std::string> beside;
  sh.globals.erase(named);
  // What the new evaluation runs and reads, and the layouts it measures: its record anew (Shared::constantGlobals).
  std::vector<const void*> ran;
  std::vector<const Ty*> measured;
  Restore<std::vector<const void*>*> ranRestore(e.globalRan);
  Restore<std::vector<const Ty*>*> measuredRestore(e.globalLayouts);
  e.globalRan = &ran;
  e.globalLayouts = &measured;
  auto namesIn = [](std::string_view line)
  {
    std::vector<std::string_view> names;
    irNamesIn(line, [&](size_t at, size_t length) { names.push_back(line.substr(at, length)); });
    Emitter::typeNamesIn(line, [&](std::string_view type) { names.push_back(type); });
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
  };
  try
  {
    std::string again = e.globalForOnce(v, v, nullptr);
    // (its comdat line and its definition, in two entries or one: a reference's are one. The type of a class that the evaluation is the first
    // to lay out, `Low = i32(sizeof(Item))` in the data of `Kind::values` once Item has another member, is a line of its own, and stays)
    std::vector<std::string_view> lines;
    for (size_t i = entriesBefore; i < sh.decls.entries.size(); ++i)
    {
      if (sh.decls.entries[i].starts_with("%"))
      {
        beside.push_back(sh.decls.entries[i]);
        continue;
      }
      for (std::string_view rest = sh.decls.entries[i]; !rest.empty();)
      {
        size_t end = rest.find('\n');
        end = end == std::string_view::npos ? rest.size() : end + 1;
        lines.push_back(rest.substr(0, end));
        rest.remove_prefix(end);
      }
    }
    if (again == name && lines.size() == 2 && e.errors.size() == before.errors && e.hiddenErrors == before.hidden &&
        (wanted.empty() || (wanted.size() == 1 && wanted[0].build == Shared::GlobalBuild::ExitOnly)))
    {
      size_t definition = lines[0] == comdat ? 1 : lines[1] == comdat ? 0 : SIZE_MAX;
      if (definition != SIZE_MAX)
      {
        std::string_view now = lines[definition];
        same = now == kept;
        if (!same && now.starts_with(name + " = linkonce_odr ") && now.ends_with('\n') && namesIn(now) == namesIn(kept))
          another = now;
      }
    }
    failed = again != name;
  }
  catch (Emitter::Unsupported&)
  {
    failed = true;
    for (size_t i = entriesBefore; i < sh.decls.entries.size(); ++i)
      if (sh.decls.entries[i].starts_with("%"))
        beside.push_back(sh.decls.entries[i]);
  }
  // (One with an error now too, `static const i32 SIZE = value();` where value got one: Shared::erroredGlobals. Until 2026-12-30 codegen in
  // full.)
  if (goes && !same && another.empty() && (!failed || e.errors.size() != before.errors || e.hiddenErrors != before.hidden) &&
      std::all_of(wanted.begin(), wanted.end(), [&](const Shared::GlobalInit& init) { return init.v == v; }))
  {
    *goes = true;
    for (size_t i = entriesBefore; i < sh.decls.entries.size(); ++i)
      if (!sh.decls.entries[i].starts_with("%") && globalOfEntry(sh.decls.entries[i]) != name)
        beside.push_back(std::move(sh.decls.entries[i]));
  }
  sh.decls.entries.resize(std::min(sh.decls.entries.size(), entriesBefore));
  for (std::string& entry : beside)
    sh.decls.entries.push_back(std::move(entry));
  e.takeErrorsBack(before);
  if (e.inlinedNow.size() > inlinedBefore)
    e.inlinedNow.resize(inlinedBefore);
  sh.globals[v] = name;
  if (same || !another.empty())
  {
    const std::string function = "@\"kpp.atexit." + name.substr(2, name.size() - 3) + "\"";
    exits.erase(function);
    if ((sh.globalInits.count(function) != 0) != !wanted.empty())
      exits.emplace(function, wanted.empty() ? std::nullopt : std::optional(wanted[0]));
  }
  if (!same && !another.empty())
  {
    madeAgain[std::string(kept)] = std::move(another);
    return true;
  }
  if (same)
    madeAgain.erase(std::string(kept)); // (checked again with the layouts made again: the value it had after all)
  return same;
}

static CodegenResult rebuildModules(CodegenSession& session, const std::vector<FunctionDecl*>& changedBodies, const std::vector<FunctionDecl*>& movedLines,
                                    const std::vector<MovedPositions>& movedPositions, const std::vector<FunctionDecl*>& replaced,
                                    const std::vector<const Decl*>& replacedLambdas,
                                    const std::vector<FunctionDecl*>& added, const std::vector<FunctionDecl*>& removed,
                                    const std::vector<const Decl*>& changedLayouts, const std::vector<const Ty*>& readingLayouts,
                                    const std::vector<const Decl*>& instancesOf, const std::vector<const Decl*>& changedGlobals,
                                    const std::vector<const Decl*>& removedGlobals, const std::vector<const Decl*>& addedGlobals,
                                    const std::vector<const Decl*>& changedEnums, const std::vector<const Ty*>& droppedClasses, bool& rebuilt, bool assembleModules,
                                    const std::vector<std::string>& unreached, std::vector<std::string>& unreachedNow,
                                    const std::vector<const Ty*>& unusedBefore, std::vector<const Ty*>& unusedNow);

// Which of these functions and globals a text that the session keeps names, otherwise than in a declaration: a definition or a static
// local that stays, a module's own declarations, the shared ones, a class's table (onParts(n, part) calls part(0) ... part(n - 1) on the
// threads). going: the globals that go, whose definition lines name nothing.
template<typename F>
static NameKeySet namedByKept(const Shared& sh, const NameKeySet& asked, const std::set<std::string, std::less<>>& going, F&& onParts)
{
  size_t shortest = SIZE_MAX, longest = 0;
  for (const std::string& name : asked)
  {
    shortest = std::min(shortest, name.size());
    longest = std::max(longest, name.size());
  }
  std::vector<std::string_view> shared;
  auto addShared = [&](std::string_view text)
  {
    constexpr size_t together = size_t(256) << 10;
    while (!text.empty())
    {
      const size_t end = text.size() > together ? text.find('\n', together) : std::string_view::npos;
      shared.push_back(text.substr(0, end == std::string_view::npos ? end : end + 1));
      text.remove_prefix(shared.back().size());
    }
  };
  addShared(sh.shared.text);
  eachKeptDeclarations(sh, addShared);
  for (const SharedText* text : {&sh.shared, &sh.decls})
    for (const std::string& entry : text->entries)
      addShared(entry);
  for (const auto& [key, info] : sh.structs)
    addShared(info.vtableText);
  std::vector<std::vector<std::string_view>> found(sh.moduleCount + shared.size());
  onParts(found.size(), [&](size_t part)
  {
    auto look = [&](std::string_view name)
    {
      if (name.size() >= shortest && name.size() <= longest && asked.count(name))
        found[part].push_back(name);
    };
    auto scan = [&](std::string_view text)
    {
      for (size_t from = 0; from < text.size();)
      {
        size_t end = text.find('\n', from);
        end = end == std::string_view::npos ? text.size() : end + 1;
        std::string_view line = text.substr(from, end - from);
        const size_t is = line.starts_with("@") ? line.find(" = ") : std::string_view::npos;
        if (!line.starts_with("declare ") && (is == std::string_view::npos || going.find(line.substr(0, is)) == going.end()))
          irNamesIn(line, [&](size_t at, size_t length) { look(line.substr(at, length)); });
        from = end;
      }
    };
    if (part >= sh.moduleCount)
      return scan(shared[part - sh.moduleCount]);
    for (const Shared::Definition& d : sh.definitions[part])
      for (auto [at, length] : d.names)
        look(std::string_view(d.text).substr(at, length));
    for (const Shared::OwnedEntry& entry : sh.ownedEntries[part])
      scan(entry.text);
    for (const std::vector<std::string>* entries : {&sh.keptModuleEntries[part], &sh.moduleDecls[part].entries})
      for (const std::string& entry : *entries)
        scan(entry);
  });
  NameKeySet named;
  for (const std::vector<std::string_view>& names : found)
    for (std::string_view name : names)
      if (!named.count(name))
        named.insert(std::string(name));
  return named;
}

// The copies of template instances' code by which an error or a warning counts (GlobalScope::countingUses) that nothing the
// program is made of uses now: no definition, no constant global's data, no function whose emission failed.
// unreached: the functions made on demand that no text reaches in a build with errors, whose definitions stay until the first build
// without: what they use counts for nothing.
static std::vector<const void*> usesGone(Shared& sh, const std::vector<std::unique_ptr<Emitter>>& emitters, const NameKeySet& unreached)
{
  Emitter& e = *emitters[0];
  std::vector<const FunctionDecl*> functions;
  std::vector<const void*> uses = e.global.countingUses(functions);
  std::unordered_set<const void*> wanted(uses.begin(), uses.end());
  for (const FunctionDecl* f : functions)
    if (!sh.definedIn.count(e.functionName(const_cast<FunctionDecl*>(f), {}, nullptr)))
      wanted.insert(f);
  // (code that an edit left as it was names the copies that its instances had when it was emitted)
  const std::unordered_map<const void*, const void*> older = e.global.olderCopies(wanted);
  auto found = [&](const std::vector<const void*>& used)
  {
    for (const void* copy : used)
    {
      wanted.erase(copy);
      if (auto now = older.find(copy); now != older.end())
        wanted.erase(now->second);
    }
  };
  for (const auto& em : emitters)
    for (const auto& [name, used] : em->failedUses)
      if (!unreached.count(name))
        found(used);
  for (const auto& [name, global] : sh.constantGlobals)
    if (!wanted.empty())
      found(global.ran);
  uint64_t bits = Shared::listBits(wanted);
  for (const auto& [copy, now] : older)
    bits |= Shared::listBit(copy);
  for (unsigned k = 0; k < sh.moduleCount && !wanted.empty(); ++k)
    for (const Shared::Definition& d : sh.definitions[k])
      if (d.inlinedBits & bits && !unreached.count(d.owner))
        found(d.inlined);
  return {wanted.begin(), wanted.end()};
}

// Whether an error or a warning in an instance's code counts by a function made on demand that no program function asked for in this
// build (asked): it may be one that no text reaches now.
static bool countsOnDemand(Shared& sh, const std::vector<std::unique_ptr<Emitter>>& emitters, const NameKeySet& asked)
{
  std::vector<const FunctionDecl*> functions;
  const std::vector<const void*> uses = emitters[0]->global.countingUses(functions);
  std::unordered_set<const void*> counting(uses.begin(), uses.end());
  for (const auto& [copy, now] : emitters[0]->global.olderCopies(counting))
    counting.insert(copy);
  const uint64_t bits = Shared::listBits(counting);
  for (unsigned k = 0; k < sh.moduleCount && !counting.empty(); ++k)
    for (const Shared::Definition& d : sh.definitions[k])
      if (d.inlinedBits & bits && !sh.programOwned(d.owner) && !asked.count(d.owner) &&
          std::any_of(d.inlined.begin(), d.inlined.end(), [&](const void* copy) { return counting.count(copy) != 0; }))
        return true;
  return false;
}

// Whether a global built at startup, whose constructor a rebuild emits again (Shared::globalInits), is constant data now in a
// build from scratch: its initializer evaluated as globalFor evaluates it before the shared lock (preEvaluateGlobal), what that
// noted taken back, and taken as globalForOnce takes it, a fold to a number, a bool or a floating value of the global's scalar
// type, an object of numbers alone (pureData: its text made from the value), a null or a string literal for a pointer. An
// object naming other globals, functions or strings is not asked for (its text is made under the shared lock, claiming what it
// names), nor is a thread_local that needs destroying (built by each thread, constant or not), an object built first for its vtable
// pointers, a member of a class template's instance, or constant data's destruction alone (GlobalBuild::ExitOnly). A variable
// template's object is one where its value has any. (Until 2026-12-23 nor was any thread_local: `thread_local Item kept;` was still
// built at its first use after an edit took Item's constructor out.)
static bool constantNow(Emitter& e, const Shared::GlobalInit& g)
{
  if (g.build == Shared::GlobalBuild::ExitOnly || g.startupAt || !g.t || g.t->isReference())
    return false;
  VariableDecl* v = g.v;
  const bool instance = !g.args.empty(); // (a variable template's object)
  if (!instance && e.global.isTemplateContext(v))
    return false;
  if (Decl* owner = e.global.owningClass(v); !instance && owner && (!owner->templateParams.empty() || e.global.isTemplateContext(owner)))
    return false;
  Emitter::PreEvaluated pre;
  bool constant = false;
  size_t inlinedBefore = e.inlinedNow.size();
  const Emitter::ErrorsSoFar before = e.errorsSoFar();
  try
  {
    const bool eachThread = g.perThread && e.needsDestruction(g.t, g.at);
    bool layoutFailed = false;
    if (instance && !eachThread)
      constant = e.global.variableTemplateValueFor(v, g.args, e.foldHooks(g.at, layoutFailed)).has_value();
    else if (!eachThread)
      e.preEvaluateGlobal(v, g.at, nullptr, pre);
  }
  catch (Emitter::Unsupported&)
  {
    pre = Emitter::PreEvaluated{};
  }
  e.takeErrorsBack(before);
  if (e.inlinedNow.size() > inlinedBefore)
    e.inlinedNow.resize(inlinedBefore);
  if (instance)
    return constant;
  const Ty* st = e.types.stripRef(g.t);
  if (pre.folded && pre.scalar &&
      (((st->kind == TyKind::Int || st->kind == TyKind::Char || st->kind == TyKind::Enum) && !pre.scalar->isFloat()) || st->kind == TyKind::Float ||
       st->kind == TyKind::Bool))
    return true;
  if (pre.evaluated && pre.data && pre.text)
    return true;
  const Expr* value = pre.value;
  return value && st->kind == TyKind::Pointer && value->kind == NodeKind::LiteralExpr &&
         (static_cast<const LiteralExpr*>(value)->keyword == Kw::nullptr_ || static_cast<const LiteralExpr*>(value)->literalKind == TokenKind::String);
}

CodegenResult rebuildLLVM(CodegenSession& session, const std::vector<FunctionDecl*>& changedBodies, const std::vector<FunctionDecl*>& movedLines,
                          const std::vector<MovedPositions>& movedPositions, const std::vector<FunctionDecl*>& replaced,
                          const std::vector<const Decl*>& replacedLambdas,
                          const std::vector<FunctionDecl*>& added, const std::vector<FunctionDecl*>& removed,
                          const std::vector<const Decl*>& changedLayouts, const std::vector<const Ty*>& readingLayouts,
                          const std::vector<const Decl*>& instancesOf, const std::vector<const Decl*>& changedGlobals,
                          const std::vector<const Decl*>& removedGlobals, const std::vector<const Decl*>& addedGlobals,
                          const std::vector<const Decl*>& changedEnums, const std::vector<const Ty*>& droppedClasses, bool& rebuilt, bool assembleModules,
                          ModuleForm form)
{
  KeptThreadsScope keptThreadsScope; // (over the rounds below and what follows them)
  session.shared->form = form;
  session.droppedInstances.clear();
  session.takenOver.clear();
  session.takenOverAll.clear();
  if (!session.emitters.empty())
    session.emitters[0]->global.countSetAside();
  session.oldNames.clear();
  session.wentWithInstance.clear();
  std::vector<std::string> unreached;
  std::vector<const Ty*> unused;
  CodegenResult out = rebuildModules(session, changedBodies, movedLines, movedPositions, replaced, replacedLambdas, added, removed, changedLayouts, readingLayouts,
                                     instancesOf, changedGlobals, removedGlobals, addedGlobals, changedEnums, droppedClasses, rebuilt,
                                     assembleModules, {}, unreached, {}, unused);
  // The functions made on demand that no text reaches once the edit's functions are emitted again (unreachedOnDemand; rebuildModules
  // found some and assembled no module): dropped by a rebuild of their own, as a removed function is, each with its lambdas, its
  // static locals and the instances made for its closures, and its name released, so that a later use makes it anew. That rebuild
  // assembles the modules both changed; what it leaves unreached in turn, the next one drops. With the member functions of a
  // polymorphic class's instance that no text uses any more goes its layout, with its tables (unused).
  size_t dropped = 0;
  for (int round = 0; rebuilt && (!unreached.empty() || !unused.empty()) && round < 16; ++round)
  {
    const std::vector<std::string> unreachedBefore = std::move(unreached);
    const std::vector<const Ty*> unusedBefore = std::move(unused);
    unreached.clear();
    unused.clear();
    const size_t emittedAgain = out.emittedAgain;
    const double asked = out.unreachedAsked;
    dropped += unreachedBefore.size() - session.takenOver.size();
    out = rebuildModules(session, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, rebuilt, assembleModules, unreachedBefore, unreached,
                         unusedBefore, unused);
    out.emittedAgain += emittedAgain;
    out.unreachedAsked += asked;
  }
  if (rebuilt && (!unreached.empty() || !unused.empty()))
  {
    // (never seen: sixteen rounds each left functions unreached; no module was assembled)
    rebuilt = false;
    session.usable = false;
    out = CodegenResult();
    out.declined = "the functions made on demand that no text reaches did not end" + (unreached.empty() ? std::string() : " (" + unreached.front() + ")");
  }
  // A function that went with its class's instance and that a text that stays names all the same: a later build that reaches this text
  // would find no such function.
  erase_if(session.wentWithInstance, [&](const std::string& name) { return session.shared->requested.contains(name); });
  if (rebuilt && !session.wentWithInstance.empty())
  {
    auto onParts = [&](size_t parts, const auto& work) { forEachOnThreads(std::min(session.threads, 16u), parts, work); };
    if (const NameKeySet named = namedByKept(*session.shared, session.wentWithInstance, {}, onParts); !named.empty())
    {
      rebuilt = false;
      session.usable = false;
      out = CodegenResult();
      out.declined = "a text that stays names " + *std::min_element(named.begin(), named.end()) + ", which went with its class's instance";
    }
  }
  out.droppedUnreached = dropped;
  if (rebuilt && !session.emitters.empty())
  {
    // (the instances that no text asks for now: what codegen typed for them goes with their definitions)
    std::vector<GlobalScope::TypedInstance> gone;
    for (auto& [name, instance] : session.droppedInstances)
      if (auto taken = session.takenOverAll.find(name);
          !session.shared->requested.contains(name) || (taken != session.takenOverAll.end() && taken->second.f != instance.f))
        gone.push_back(std::move(instance));
    session.emitters[0]->global.dropTypedInstances(gone);
  }
  for (const std::unique_ptr<Emitter>& em : session.emitters)
    em->forgetDebugAsks();
  // The classes every module defines (the session's, made again by homeDebugClasses when this
  // build named a class), whatever path the rebuild took: one place, so that no return of it
  // gives the natvis an empty list. (A build from scratch's homeDebugClasses fills its result.)
  if (rebuilt && session.shared)
  {
    if (!session.emitters.empty())
    {
      publishClassLayouts(*session.shared, session.emitters[0]->global, !assembleModules);
      // The classes whose debugValue() the driver checks (debugValueErrors), as the layouts are now: a class an edit took out
      // and made again (its head edited) is the new one, as a build from scratch has it. Until 2026-12-15 a rebuild that rewrote
      // no type line kept the list as the last build that did made it, and the old class's debugValue was checked, its literal
      // read at a token of the new text: "a string literal with a prefix or an escape" failed the build where a build from
      // scratch builds (found by the edit fuzzer, seed 159, `final` added to a class with a debugValue;
      // kpp/server_debug_value_of_a_class_whose_head_an_edit_changed_is_its_own).
      if (!session.emitters[0]->findDebugValueClasses())
        out.errors.push_back("codegen: the classes with a debugValue are others now, though no declaration and no layout changed (findDebugValueClasses)");
    }
    out.debugClasses = session.shared->debugClasses;
    out.debugValueClasses = session.shared->debugValueClasses;
    out.folded = session.shared->folded.size(); // (the program's, the modules kept from before included)
  }
  return out;
}

std::vector<FunctionDecl*> renamedFunctions(CodegenSession& session, const std::vector<const Decl*>& functions)
{
  const std::unordered_set<const Decl*> asked(functions.begin(), functions.end());
  for (Shared::SignatureMarkShard& shard : session.shared->signatureMarkShards)
    shard.marks.clear(); // (an edit may have added a template beside one of them, GlobalScope::signatureMark, or taken it out)
  std::vector<std::vector<std::pair<FunctionDecl*, std::string>>> found(session.emitters.size()); // (by emitter)
  auto namesOf = [&](size_t i)
  {
    auto& em = session.emitters[i];
    // A conversion operator's own name holds the type it converts to (`operator Held<Bytes<4>>`), and each emitter keeps the names it
    // worked out (Emitter::qualifiedNames). Until 2026-12-23 the kept one was compared, so a constant in that type edited left every name
    // as it was: an emitter that had named the operator before wrote it, and called it, by the old name, one that had not by the new
    // one, and its old code stayed (spec kpp/server_conversion_operator_is_named_by_the_type_an_edit_gave_it).
    for (const Decl* f : functions)
      em->qualifiedNames.erase(const_cast<Decl*>(f));
    std::vector<const Emitter::NameKey*> known; // (computeFunctionName asks for other names)
    for (const auto& [key, name] : em->functionNames)
      if (asked.count(key.f))
        known.push_back(&key);
    for (const Emitter::NameKey* key : known)
    {
      TemplateArgs args;
      args.pairs = key->args;
      std::string now = em->computeFunctionName(key->f, args, key->classTy);
      auto it = em->functionNames.find(*key);
      if (now == it->second.name)
        continue;
      const bool plain = key->args.empty() && (!key->classTy || key->classTy->args.empty());
      found[i].push_back({key->f, plain ? it->second.name : std::string()});
      em->retiredNames.push_back(em->functionNames.extract(it)); // (kept: the emitter's answers point to the names)
    }
  };
  std::atomic<size_t> next{0};
  auto work = [&](unsigned)
  {
    for (size_t i; (i = next++) < session.emitters.size();)
      namesOf(i);
  };
  onThreads(std::max(1u, std::min(session.threads, unsigned(session.emitters.size()))), work);
  std::unordered_map<const Decl*, std::string> was;
  for (const auto& names : found)
    for (const auto& [f, name] : names)
      if (auto [it, isNew] = was.try_emplace(f, name); !isNew && it->second.empty())
        it->second = name;
  session.renamed.clear();
  std::vector<FunctionDecl*> out;
  for (const Decl* f : functions)
    if (auto it = was.find(f); it != was.end())
    {
      out.push_back(static_cast<FunctionDecl*>(const_cast<Decl*>(f)));
      session.renamed.push_back({out.back(), std::move(it->second)});
      was.erase(it);
    }
  return out;
}

bool specialisationStands(CodegenSession& session, const ClassDecl* spec)
{
  Shared& sh = *session.shared;
  const auto it = sh.specialisations.find(spec);
  return it == sh.specialisations.end() || session.emitters.empty() ||
         session.emitters.front()->spelledSpecialisationArgs(const_cast<ClassDecl*>(spec)) == it->second;
}

void describeAgain(CodegenSession& session, const Decl* cls)
{
  if (session.shared && session.shared->fullDebugInfo)
    session.shared->classesDescribedAgain.insert(cls);
}

void unassembledAgain(CodegenSession& session, const std::vector<bool>& changedModules)
{
  if (!session.shared)
    return;
  Shared& sh = *session.shared;
  sh.unassembled.resize(sh.moduleCount);
  for (unsigned k = 0; k < sh.moduleCount; ++k)
    if (changedModules.empty())
      sh.unassembled[k] = true;
    else if (changedModules[k] || (sh.splitPieces && k + sh.moduleCount < changedModules.size() && changedModules[k + sh.moduleCount]))
      sh.unassembled[k] = true;
  for (unsigned e = 0; e < sh.editFiles.size() && !changedModules.empty(); ++e) // (an edit piece's module)
    if (2 * sh.moduleCount + e < changedModules.size() && changedModules[2 * sh.moduleCount + e])
      sh.unassembled[sh.editModule(e)] = true;
}

namespace
{
  // A set of names with each one's hash (rebuildModules' owners): the passes over every definition test the hash a definition
  // keeps for its owner (Shared::Definition::Asked) before the name, which they hashed for each definition at every edit
  // (kovarex, 2026-11-18: 0.12 s of a language server's check of the game).
  struct HashedNames
  {
    std::pair<NameKeySet::iterator, bool> insert(const std::string& name)
    {
      auto inserted = names.insert(name);
      if (inserted.second)
      {
        const size_t hash = size_t(NameHash::hash(name.data(), name.size()));
        hashes.insert(hash);
        bits |= uint64_t(1) << (hash & 63);
      }
      return inserted;
    }
    size_t count(const std::string& name) const { return names.count(name); }
    // Whether it holds name, whose hash is hash.
    bool holds(const std::string& name, size_t hash) const { return (bits >> (hash & 63) & 1) != 0 && hashes.count(hash) != 0 && names.count(name) != 0; }
    bool holdsOwnerOf(const Shared::Definition& d) const { return !names.empty() && holds(d.owner, ownerHash(d.owner, d.asked.ownerHash, d.asked.ownerHashed)); }
    bool holdsOwnerOf(const Shared::OwnedEntry& o) const { return !names.empty() && holds(o.owner, ownerHash(o.owner, o.ownerHash, o.ownerHashed)); }

    NameKeySet names;
    std::unordered_set<size_t> hashes;
    uint64_t bits = 0; // (a bit for each hash: after a small edit most definitions' owners have none of them)
  };
}

static CodegenResult rebuildModules(CodegenSession& session, const std::vector<FunctionDecl*>& changedBodies, const std::vector<FunctionDecl*>& movedLines,
                                    const std::vector<MovedPositions>& movedPositions, const std::vector<FunctionDecl*>& replaced,
                                    const std::vector<const Decl*>& replacedLambdas,
                                    const std::vector<FunctionDecl*>& added, const std::vector<FunctionDecl*>& removed,
                                    const std::vector<const Decl*>& changedLayouts, const std::vector<const Ty*>& readingLayouts,
                                    const std::vector<const Decl*>& instancesOf, const std::vector<const Decl*>& changedGlobals,
                                    const std::vector<const Decl*>& removedGlobals, const std::vector<const Decl*>& addedGlobals,
                                    const std::vector<const Decl*>& changedEnums, const std::vector<const Ty*>& droppedClasses, bool& rebuilt, bool assembleModules,
                                    const std::vector<std::string>& unreached, std::vector<std::string>& unreachedNow,
                                    const std::vector<const Ty*>& unusedBefore, std::vector<const Ty*>& unusedNow)
{
  KeptThreadsScope keptThreadsScope;
  rebuilt = false;
  unreachedNow.clear();
  unusedNow.clear();
  CodegenResult out;
  if (!session.usable || !session.shared || session.emitters.empty())
  {
    out.declined = "no session kept from the last build";
    return out;
  }
  if (session.shared->coverage)
  {
    // (a function emitted again would change its probes, and module 0's table lists every function's)
    out.declined = "--coverage generates the program in full";
    return out;
  }
  if (assembleModules && !session.shared->definitionTexts)
  {
    out.declined = "the session is a check's, which keeps no definition's text";
    return out;
  }
  session.usable = false; // until this rebuild is done: one that fails leaves the session to a build from scratch
  Shared& sh = *session.shared;
  Restore<bool> rebuildingRestore(sh.rebuilding);
  sh.rebuilding = true;
  sh.laidOutNow.clear();
  sh.closureOfOther.clear();
  sh.objectsOfOthers.clear();
  std::erase_if(sh.closureCalls, [&](const auto& call) { return sh.definedIn.count(call.first) != 0; }); // (settled: generateLLVM's)
  const std::map<std::string, Instantiation> takenOver = std::exchange(session.takenOver, {}); // (among unreached: dropped, and made of these)
  ++sh.debugGeneration; // (--debug-info's types are made again as this build names them)
  sh.debugGlobalsRemade.clear();
  std::vector<std::unique_ptr<Emitter>>& emitters = session.emitters;
  Emitter& e = *emitters[0];
  Emitter::NotesReads notedHere(e);
  // Work on each emitter's own answers, the emitters on threads (one pass over the game's 32 on one thread was 0.23 s of an
  // edit of ElectricNetworkValues::computeUsage, whose old local struct's member functions are released).
  auto onEachEmitter = [&](const auto& fn)
  {
    std::atomic<size_t> next{0};
    auto work = [&](unsigned)
    {
      for (size_t i; (i = next++) < emitters.size();)
      {
        Emitter::NotesReads noted(*emitters[i]);
        fn(*emitters[i]);
      }
    };
    onThreads(std::max(1u, std::min(session.threads, unsigned(emitters.size()))), work);
  };
  // (after a build from scratch they hold the whole program's: on this thread alone 0.06 s of the first edit of 4,600 files)
  onEachEmitter([](Emitter& em)
  {
    em.forgetLines();              // the edited files' lines moved
    em.forgetDeclarationAnswers(); // and the classes' declarations may have changed
  });
  auto debugClassKey = [&](const Ty* t) // (an enumeration's too)
  {
    uint64_t key = 14695981039346656037ull; // (Emitter::debugType's)
    for (unsigned char c : e.irString(t))
      key = (key ^ c) * 1099511628211ull;
    return key;
  };
  // --debug-info: an enumeration that goes, one that a replaced body declares, has another of its name in its place, whose type this
  // build makes: where it is another then, the modules that hold it are assembled again too, for the code in them that is written as
  // it was (`std::println("", mode)`'s instances, whose texts name the type alone). Its type as it was, noted before this build makes
  // any: a constant global of its type, made again before the functions, asks for the new one.
  std::vector<std::pair<uint64_t, std::string>> enumDebugBefore;
  if (sh.fullDebugInfo)
    for (const Ty* t : droppedClasses)
      if (t && t->kind == TyKind::Enum)
        if (const Shared::DebugTypeText* held = sh.findDebugType(debugClassKey(t)))
          enumDebugBefore.push_back({debugClassKey(t), held->text});
  sh.lineStarts.clear();
  // What a pass over everything the program has looks at first: work(part) for each part in [0, parts), on threads (a module's
  // definitions, a range of a table's buckets), reading what the pass goes by and changing nothing but each entry's own kept
  // answers, or the part's module alone. The pass itself then goes over what they found, in order, on this thread. (Each pass
  // looked on this thread: half of the 0.1 s codegen took of a small edit of the game.)
  auto onParts = [&](size_t parts, const auto& work) { forEachOnThreads(std::min(session.threads, 16u), parts, work); };
  // The places of the definitions that wanted holds of, by module.
  auto definitionsWhere = [&](const auto& wanted)
  {
    std::vector<std::vector<uint32_t>> found(sh.moduleCount);
    onParts(sh.moduleCount, [&](size_t k)
    {
      for (uint32_t i = 0; i < sh.definitions[k].size(); ++i)
        if (wanted(sh.definitions[k][i]))
          found[k].push_back(i);
    });
    return found;
  };
  // The entries of a hash table that wanted holds of.
  auto entriesWhere = [&](auto& table, const auto& wanted)
  {
    using Entry = std::remove_reference_t<decltype(*table.begin())>;
    const size_t buckets = table.bucket_count(), parts = std::min<size_t>(64, buckets / 512 + 1);
    std::vector<std::vector<Entry*>> found(parts);
    onParts(parts, [&](size_t part)
    {
      for (size_t b = buckets * part / parts; b < buckets * (part + 1) / parts; ++b)
        for (auto it = table.begin(b); it != table.end(b); ++it)
          if (wanted(*it))
            found[part].push_back(&*it);
    });
    std::vector<Entry*> all;
    for (const std::vector<Entry*>& entries : found)
      all.insert(all.end(), entries.begin(), entries.end());
    return all;
  };
  // The layouts in gone go from the types that lead to them (their classes' spellings).
  auto forgetSpellings = [&](const std::unordered_set<const StructInfo*>& gone)
  {
    std::vector<const Ty*> spellings;
    for (auto* entry : entriesWhere(sh.structsByType, [&](auto& entry) { return gone.count(entry.second) != 0; }))
      spellings.push_back(entry->first);
    for (const Ty* t : spellings)
      sh.structsByType.erase(t);
  };
  // The functions that the edit gave another name (renamedFunctions), each with the one it had. One of the program goes under that name as
  // one taken out does, with its lambdas' operators and its static locals, and is emitted under its new one: the closures of its lambdas
  // are the types they were, written now by the function of the new name. The instances of the others go as a removed template's
  // (removedTemplates, below), and their first use makes them under their new names.
  const std::vector<std::pair<FunctionDecl*, std::string>> renamed = std::exchange(session.renamed, {});
  std::vector<std::pair<FunctionDecl*, std::string>> renamedProgram;
  {
    NameKeyMap<std::string> newNames; // (by the old ones)
    for (const auto& [f, was] : renamed)
      if (!was.empty() && e.isProgramFunction(f))
      {
        renamedProgram.push_back({f, was});
        newNames.emplace(was, e.functionName(f, {}, nullptr));
        session.oldNames.push_back(was);
      }
    for (const auto& [f, was] : renamedProgram)
      if (const std::string& now = e.functionName(f, {}, nullptr); sh.definedIn.count(now) || newNames.count(now))
      {
        out.declined = "the function " + was + " has the name now that another function had, " + now;
        return out;
      }
    if (!newNames.empty())
    {
      for (auto* entry : entriesWhere(sh.closureWriters, [&](auto& entry)
           { return newNames.count(entry.second.writtenIn) != 0 || newNames.count(entry.second.owner) != 0; }))
        for (std::string* name : {&entry->second.writtenIn, &entry->second.owner})
          if (auto now = newNames.find(*name); now != newNames.end())
          {
            *name = now->second;
            entry->second.ownerHashed = false;
          }
      // (a static local that the function's lambdas or local classes name: the function's name is in its own)
      std::vector<std::string> statics;
      for (const auto& [name, text] : sh.sharedStatics)
        for (const auto& [f, was] : renamedProgram)
          if (name.size() > was.size() + 1 && name.compare(0, was.size() - 1, was, 0, was.size() - 1) == 0 && name.compare(was.size() - 1, 2, "::") == 0)
            statics.push_back(name);
      for (const std::string& name : statics)
        sh.sharedStatics.erase(name);
      session.oldNames.insert(session.oldNames.end(), statics.begin(), statics.end());
    }
  }
  // What the changed and removed functions' emissions added goes (their definitions, their
  // lambdas' operators, their static locals); the changed and the added ones are emitted again,
  // each in its file's module as a program function is. A template's function (or a local class's)
  // among them, a caller the server passes, is no program function: what it is in the program are
  // its instances, emitted again below when they hold a changed body.
  HashedNames owners;
  std::vector<Instantiation> level;
  for (FunctionDecl* f : changedBodies)
    if (e.isProgramFunction(f))
    {
      owners.insert(e.functionName(f, {}, nullptr));
      level.push_back(programFunction(sh, f));
    }
  // A function run at startup (a test's registration, added, removed or renamed) changes module 0's list of the
  // startup functions (ctorsText): an added one's emission puts it in, a removed one goes here.
  bool startupsChanged = false;
  // The functions taken out that an instance's code names through a template argument's value (Shared::functionArguments): the
  // instance asked for with the function added again has the same name, and the one kept (or emitted again from its record)
  // names the old function, with its old signature. So those instances go as those made of a class taken out do (goneClasses,
  // below). Until 2026-12-12 a member function given as `&Obj::b` whose result became an i64 was called as the i32 it had been
  // (the program printed 705032706 for 5000000002), and until 2026-12-22 codegen ran in full.
  std::vector<const Decl*> goneArguments;
  for (FunctionDecl* f : removed)
    if (sh.functionArguments.erase(f))
      goneArguments.push_back(f);
  for (const auto& [f, was] : renamed)
    if (sh.functionArguments.erase(f))
      goneArguments.push_back(f);
  auto programFunctionGoes = [&](FunctionDecl* f, const std::string& name)
  {
    owners.insert(name);
    sh.programFunctions.erase(name); // (an added one's name comes back with its emission)
    if (f->runsAtStartup() && sh.startupFunctions.erase(name))
    {
      std::erase_if(sh.startups, [&](const Shared::Startup& s) { return s.function == name; });
      startupsChanged = true;
    }
  };
  for (FunctionDecl* f : removed)
    if (e.isProgramFunction(f))
      programFunctionGoes(f, e.functionName(f, {}, nullptr));
  for (const auto& [f, was] : renamedProgram)
  {
    programFunctionGoes(f, was);
    if (owners.insert(e.functionName(f, {}, nullptr)).second)
      level.push_back(programFunction(sh, f));
  }
  // The functions made on demand that the rebuild before this one left unreached (rebuildLLVM, unreachedOnDemand): each goes as a
  // removed function does, with what its emission added, and none is emitted again (its name is released below). So does an instance
  // whose emission failed, which has no definition.
  for (const std::string& name : unreached)
  {
    owners.insert(name);
    if (auto failed = sh.erroringInstances.find(name); failed != sh.erroringInstances.end() && !failed->second.args.empty())
      session.droppedInstances.push_back({name, {failed->second.f, failed->second.args, failed->second.classTy}});
  }
  bool mainAdded = false; // (main or wmain: the program's entry is written again, below)
  for (FunctionDecl* f : added)
    if (e.isProgramFunction(f))
    {
      level.push_back(programFunction(sh, f));
      startupsChanged |= f->runsAtStartup();
      std::string name = e.functionName(f, {}, nullptr);
      mainAdded = mainAdded || name == "@kpp.main" || name == "@kpp.wmain";
    }
  // Kept functions whose lines moved (--debug-info): emitted again for their line tables; their callers stay.
  for (FunctionDecl* f : movedLines)
    if (e.isProgramFunction(f) && owners.insert(e.functionName(f, {}, nullptr)).second)
      level.push_back(programFunction(sh, f));
  // The program functions emitted again with the bodies they had (readers of an edited name, moved lines) and the global
  // constructors below: their lambdas' closures are the types they were, so what was made for those stays (until 2026-11-10 it
  // went as an old closure's, and a polymorphic local class of a template's instance made for one lost its virtual functions,
  // its vtable kept: thread F's game did not link after an edit of Entity::getDump, which EntityWithOwner's constructor reads).
  NameKeySet sameClosures;
  const std::unordered_set<const FunctionDecl*> replacedSet(replaced.begin(), replaced.end());
  {
    for (const std::vector<FunctionDecl*>* list : {&changedBodies, &movedLines})
      for (FunctionDecl* f : *list)
        if (!replacedSet.count(f) && e.isProgramFunction(f))
          sameClosures.insert(e.functionName(f, {}, nullptr));
    for (const auto& [f, was] : renamedProgram)
      if (!replacedSet.count(f))
        sameClosures.insert(e.functionName(f, {}, nullptr));
  }
  // An instance whose template was checked again, or taken out to be made anew by its first use here (below): a class template's
  // static member too, whose initializer is copied and typed anew for the instance, its lambdas' closures new types. Until
  // 2026-12-22 its constructor was taken for one emitted again from the initializer it had: a new closure took a name after the
  // old one's (`%closure.<hash>.2`), where a build from scratch has none (--verify-incremental: "what it wrote differs"; spec
  // kpp/server_error_in_a_lambda_that_only_codegen_typed).
  std::unordered_set<const Decl*> rechecked(instancesOf.begin(), instancesOf.end());
  auto sameInitializer = [&](const Shared::GlobalInit& g) { return rechecked.count(g.v) == 0; };
  // Of the functions emitted again with the bodies they had, those that write a closure of another type all the same. A closure's type
  // holds its call operator's parameters and result (TypeTable::lambda), which the walk done again may have typed otherwise: of
  // `[](i32 x) { return x + Item::make(); }`, once make gives an i64. And a lambda in a default initializer of a class template's member,
  // or in a generic lambda, is another copy's once that was typed again for the instance. What was made for the closures of such a
  // function goes, as for one with a new body. Until 2026-12-23 it stayed, under the names of what the new ones need: a template given the
  // lambda went on with its old result, SILENT, or nothing defined its new call operator (specs
  // kpp/server_lambda_given_another_result_type_by_an_edit_is_followed, kpp/server_lambda_given_another_parameter_type_by_an_edit_is_
  // followed, kpp/server_lambda_in_a_member_s_initializer_of_a_class_template_is_followed).
  NameKeySet newClosures;
  {
    for (const auto* entry : entriesWhere(sh.closures, [&](auto& entry)
         {
           const Ty* t = entry.first;
           const LambdaExpr* l = Emitter::lambdaOf(t);
           const Ty* now = l && Emitter::isLambda(l->ty) ? e.types.unqualified(l->ty) : nullptr;
           return now && now != t && now->decl == t->decl && now->value == t->value && now->count == t->count;
         }))
    {
      if (sh.ownCallOperators.count(entry->first))
      {
        out.declined = "the closure of a constant's lambda, " + e.irString(entry->first) + ", which has another type now";
        return out;
      }
      if (auto writer = sh.closureWriters.find(entry->first); writer != sh.closureWriters.end() && !writer->second.ownedBy().empty())
        newClosures.insert(writer->second.ownedBy());
    }
    auto holdsLambda = [](Node* root)
    {
      bool found = false;
      if (root)
        forEachNode(root, [&](Node* n) { found = found || n->kind == NodeKind::LambdaExpr; });
      return found;
    };
    std::unordered_set<const Decl*> copied;
    for (const Decl* d : rechecked)
      if (d->kind == NodeKind::VariableDecl ? holdsLambda(static_cast<const VariableDecl*>(d)->init)
                                            : d->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d)->lambda && holdsLambda(static_cast<const ClassDecl*>(d)->lambda->body))
        copied.insert(d);
    if (!copied.empty())
    {
      const uint64_t bits = Shared::listBits(copied);
      const std::vector<std::vector<uint32_t>> holders = definitionsWhere([&](const Shared::Definition& d)
      {
        return (d.inlinedBits & bits) != 0 && std::any_of(d.inlined.begin(), d.inlined.end(), [&](const void* i) { return copied.count(static_cast<const Decl*>(i)) != 0; });
      });
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (uint32_t i : holders[k])
          newClosures.insert(sh.definitions[k][i].owner);
    }
    for (const std::string& name : newClosures)
      sameClosures.erase(name);
  }
  // The functions whose emission raised the last build's errors (a session kept across them): emitted
  // again, so that each error is given again at its place now, or goes. Those emitted again for that
  // alone must fail again (an error that goes without a change is one that a mark of something
  // emitted once hid: codegen in full).
  // (Not one whose error was a layout that could not be made: that layout went with that build, forgetFailures, and is made anew.)
  std::vector<std::string> erroredBefore;
  const NameKeySet layoutErrorsBefore = std::exchange(sh.layoutErrors, {});
  // What the program's functions emitted now ask for (level 0, below): an instance whose emission fails may be one that no text
  // reaches now, unless one of them asks for it (the failed instances asked about with the functions made on demand, below).
  NameKeySet askedByProgram;
  const bool hadErrors = !sh.erroring.empty() || !sh.erroringInstances.empty();
  // The instances (below, once the level items are gathered: their emission is a level's item, as it was).
  std::map<std::string, Instantiation> erroredInstances(sh.erroringInstances.begin(), sh.erroringInstances.end());
  struct ErroredHeld
  {
    const std::string* name;
    const Instantiation* instance;
    const char* refused; // why it cannot be emitted again
    bool failsAgain;     // nothing of it changed
  };
  std::vector<ErroredHeld> erroredHeld;
  sh.erroringInstances.clear();
  {
    std::unordered_set<const FunctionDecl*> gone(removed.begin(), removed.end());
    std::map<std::string, FunctionDecl*> byName(sh.erroring.begin(), sh.erroring.end());
    for (auto& [name, f] : byName)
      if (!gone.count(f) && owners.insert(name).second)
      {
        if (!e.isProgramFunction(f))
        {
          out.declined = "the function with an error " + name + " is no program function now";
          return out;
        }
        level.push_back(programFunction(sh, f));
        if (!layoutErrorsBefore.count(name))
          erroredBefore.push_back(name);
      }
    sh.erroring.clear();
  }
  // The globals whose initializers read an edited function or were edited: their constructors (with their lambdas and static
  // InitializerList arrays) go and are emitted again, as their first use emitted them. One with no constructor (a constant:
  // folded, or in the shared declarations) stays when its value is the one it had, or takes its new value's line in the shared
  // declarations (keptConstantGlobal, constantLines: below, with the layouts), else codegen is in full.
  // The variable templates' values the code took (Shared::variableValues), each looked up where the resolver keeps it, before
  // this build's code generator asks any: one that is not kept now (the resolver forgot it, as an edit of a name its computation
  // looked up, of a class's member list or a layout it read, or of a body it ran forgets it) or is another (computed again by a
  // walk) is held by code no walk found reading what changed, as a walk of code naming `isSmall<Holder>` takes its type alone.
  // That code is emitted again (edited, below), as code that read an edited constant's initializer is (its definition noted the
  // variable template with the bodies it inlined, a constant global's record with what it ran), taking the value anew, and an
  // object of one is made again below (variableObjects). Until 2026-12-12 they kept the value they had: `@"isSmall<Holder>"`
  // and a fold of `fromList<Holder, i32, i32&>` the one Holder had before a data member was taken out, silently
  // (kpp/server_variable_template_value_follows_an_edit).
  std::map<std::vector<const void*>, Shared::VariableValue> valuesChanged;
  auto lookUpValues = [&]
  {
    for (auto it = sh.variableValues.begin(); it != sh.variableValues.end();)
    {
      std::optional<ConstValue> kept = e.global.keptVariableTemplateValue(it->second.source, it->second.args);
      if (kept && sameConstValue(*kept, it->second.value))
      {
        ++it;
        continue;
      }
      valuesChanged.insert(*it);
      it = sh.variableValues.erase(it); // (taken again where the code holding it is emitted again)
    }
  };
  lookUpValues();
  // So are the built-in traits' values the code took (Shared::traitValues): one the resolver keeps no more, or keeps another of,
  // is held by code that is emitted again, noted by the classes its arguments name (edited, below). Until 2026-12-13 they kept
  // the value they had: `std::println(std::isNothrowDefaultConstructible<After>)` printed true after an edit made Numbers's
  // `f64 xs[2];` `f64 xs[3];`, so that After's `Numbers numbers = { 1.0, 2.0, 3.0 };` builds its Part member with Part's
  // default constructor, which may throw, where a build from scratch printed false, silently
  // (kpp/server_trait_value_follows_an_edit).
  std::vector<const Decl*> traitSourcesChanged;
  {
    std::vector<decltype(sh.traitValues)::iterator> taken;
    taken.reserve(sh.traitValues.size());
    for (auto it = sh.traitValues.begin(); it != sh.traitValues.end(); ++it)
      taken.push_back(it);
    std::vector<char> stands(taken.size());
    constexpr size_t together = 256;
    onParts((taken.size() + together - 1) / together, [&](size_t part)
    {
      for (size_t i = part * together; i < std::min(taken.size(), (part + 1) * together); ++i)
      {
        std::optional<bool> kept = e.global.keptTraitValue(taken[i]->first.first, taken[i]->first.second);
        stands[i] = kept && *kept == taken[i]->second.value;
      }
    });
    for (size_t i = 0; i < taken.size(); ++i)
      if (!stands[i])
      {
        const std::vector<const Decl*>& sources = taken[i]->second.sources;
        traitSourcesChanged.insert(traitSourcesChanged.end(), sources.begin(), sources.end());
        sh.traitValues.erase(taken[i]); // (taken again where the code holding it is emitted again)
      }
  }
  // So are the names qualifiednameof wrote (Shared::namesWritten): one written otherwise now, an instance in it given another
  // alias or none (GlobalScope::aliasNameOf, made again after such an edit), is held by code that is emitted again, noted by
  // those instances (edited, below). Until 2026-12-13 it kept the name it had: after `constexpr u32 MAXIMUM = 7;` became 9,
  // `qualifiednameof(Limited<7>)` wrote `Label`, which `using Label = Limited<MAXIMUM>;` names no more, where a build from
  // scratch wrote `Limited<7>`, silently (kpp/server_alias_of_an_edited_constant_names_its_new_instance).
  std::vector<const Decl*> nameSourcesChanged;
  for (auto it = sh.namesWritten.begin(); it != sh.namesWritten.end();)
  {
    std::string why;
    if (e.types.sourceName(it->first, e.symbols, why, [&](const Ty* t) { return e.global.aliasNameOf(t); }) == it->second.text && why.empty())
    {
      ++it;
      continue;
    }
    nameSourcesChanged.insert(nameSourcesChanged.end(), it->second.sources.begin(), it->second.sources.end());
    it = sh.namesWritten.erase(it); // (written again where the code holding it is emitted again)
  }
  std::map<std::string, std::string> constantLines;
  ExitFunctions exitsChanged; // (the constant data's that is destroyed at the program's end, now or no more)
  std::vector<Shared::GlobalInit> globalsAgain;
  // The program's variables whose definitions go (globalsGone), by their names: those the edit took out (removedGlobals), and
  // those whose initializers it edited, which are made anew as a build from scratch makes them, by the first use or, one built
  // at startup or not named by a literal alone, whether or not code names it (startupGlobals): what names one is emitted again
  // with it. Until 2026-12-23 an edited one had its value or its constructor made again in its place: one naming another string
  // (`const char* VERSION = "1.2";`), and one that was constant data and is built at startup now, or the reverse, was codegen in
  // full, and one that no code names and that had a literal was not built at startup, silently (spec
  // kpp/server_global_takes_an_edited_initializer_of_another_kind).
  std::set<std::string, std::less<>> globalsGoing;
  std::vector<VariableDecl*> globalsAnew, startupGlobals;
  auto memberName = [&](const VariableDecl* v, const Ty* classTy) { return "@\"" + e.irString(classTy) + "::" + e.sym(v->name.last().symbol) + "\""; };
  for (const Decl* d : removedGlobals)
    if (auto named = sh.globals.find(const_cast<Decl*>(d)); named != sh.globals.end())
      globalsGoing.insert(named->second);
  // And `values` and `count` of an enumeration that goes, a class's static members with it: those that a replaced body declares.
  for (const Ty* t : droppedClasses)
    if (const Decl* d = t && t->args.empty() ? t->decl : nullptr; d && (d->kind == NodeKind::EnumDecl || d->kind == NodeKind::ClassDecl))
      for (Decl* m : d->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(d)->members : static_cast<const ClassDecl*>(d)->members)
        if (m && m->kind == NodeKind::VariableDecl)
          if (auto named = sh.globals.find(m); named != sh.globals.end())
            globalsGoing.insert(named->second);
  for (const Decl* d : addedGlobals)
    if (d->kind == NodeKind::VariableDecl)
      e.considerStartupGlobal(static_cast<VariableDecl*>(const_cast<Decl*>(d)), startupGlobals);
  // And the globals whose definitions had an error in the last build (Shared::erroredGlobals): made again by the list of the globals
  // built at startup where they are on it, else by their first use, or at once where a text that stays names one (below).
  std::vector<Shared::ErroredGlobal> globalsErrored;
  {
    const std::unordered_set<const Decl*> taken(removedGlobals.begin(), removedGlobals.end());
    for (const Shared::ErroredGlobal& g : std::exchange(sh.erroredGlobals, {}))
    {
      if (!g.name.empty())
        globalsGoing.insert(g.name);
      if (!taken.count(g.v) && !Emitter::isStaticLocal(g.v))
        globalsErrored.push_back(g);
    }
    sh.failedGlobals.clear();
    std::sort(globalsErrored.begin(), globalsErrored.end(), [](const Shared::ErroredGlobal& a, const Shared::ErroredGlobal& b)
    { return std::tie(a.name, a.v->token) < std::tie(b.name, b.v->token); });
    for (const Shared::ErroredGlobal& g : globalsErrored)
      if (!g.classTy)
        e.considerStartupGlobal(g.v, startupGlobals);
  }
  // Whether it is one of those: a variable of the program defined with another initializer than it has now. One defined nowhere,
  // its value folded into the code or named by none, is only asked whether it is built now.
  auto madeAnew = [&](const Decl* g)
  {
    if (g->kind != NodeKind::VariableDecl)
      return false; // (nor a variable template's own, whose objects are made again below)
    auto* v = const_cast<VariableDecl*>(static_cast<const VariableDecl*>(g));
    if (const VariableDecl* member = e.global.memberDefinedBy(v))
      v = const_cast<VariableDecl*>(member); // (what its uses name)
    // (nor a data member's default, which its constructors read, nor a variable template's specialization: its object's value is asked
    // for again below, valuesChanged)
    Decl* owner = e.global.owningClass(v);
    if (Emitter::isStaticLocal(v) || Emitter::specializesVariableTemplate(v) || e.global.isTemplateContext(v) ||
        (owner && (!(v->flags & DF_Static) || !owner->templateParams.empty() || e.global.isTemplateContext(owner))))
      return false;
    const auto named = sh.globals.find(v);
    if (named == sh.globals.end())
    {
      e.considerStartupGlobal(v, startupGlobals);
      return true;
    }
    const Expr* now = e.variableDefinition(v)->init;
    // (one that the edit left and whose declared type read a change, which removedGlobals names too: its definition is another. Until
    // 2026-12-30 a build from scratch; spec kpp/server_data_member_of_an_enumeration_given_another_underlying_type_is_incremental)
    bool another = globalsGoing.count(named->second) != 0;
    if (const auto constant = sh.constantGlobals.find(named->second); constant != sh.constantGlobals.end())
      another = another || constant->second.init != now;
    else if (const auto built = sh.globalInitsOf.find(v); built != sh.globalInitsOf.end())
      another = another || std::any_of(built->second.begin(), built->second.end(), [&](const std::string& f) { return sh.globalInits.at(f).init != now; });
    if (another && (globalsGoing.insert(named->second).second || std::find(globalsAnew.begin(), globalsAnew.end(), v) == globalsAnew.end()))
      globalsAnew.push_back(v);
    return another;
  };
  // (a constant's made again with the layouts the code is emitted with: here, or where an edit changed class layouts once the
  // changed ones are dropped below, as the constant globals that ran an edited function are, remakeRanEdited)
  std::vector<const Decl*> changedConstants;
  std::unordered_set<const Decl*> changedMembers; // (a class template's static ones: each instance's is made anew, memberGoes below)
  for (const Decl* g : changedGlobals)
  {
    // (a parameter, whose default argument read a change: edited, below)
    if (g->kind == NodeKind::ParamDecl)
      continue;
    if (madeAnew(g))
      continue;
    if (g->kind == NodeKind::VariableDecl)
    {
      const auto* v = static_cast<const VariableDecl*>(g);
      const VariableDecl* member = e.global.memberDefinedBy(v);
      auto* declared = const_cast<VariableDecl*>(member ? member : v);
      if (Decl* owner = e.global.owningClass(declared); owner && (declared->flags & DF_Static) && !Emitter::isStaticLocal(declared) &&
                                                        (!owner->templateParams.empty() || e.global.isTemplateContext(owner)))
      {
        changedMembers.insert({v, declared});
        continue;
      }
    }
    auto it = sh.globalInitsOf.find(g);
    if (it == sh.globalInitsOf.end())
    {
      // (not a variable template's values, which the code took from the resolver: each looked up again below, valuesChanged)
      if (g->kind != NodeKind::VariableDecl || g->templateParams.empty())
        changedConstants.push_back(g);
      continue;
    }
    for (const std::string& fnName : it->second)
      if (owners.insert(fnName).second)
      {
        globalsAgain.push_back(sh.globalInits.at(fnName));
        if (sameInitializer(globalsAgain.back()) && !newClosures.count(fnName))
          sameClosures.insert(fnName); // (its initializer is the one it had)
      }
  }
  // A constant of the program whose definition cannot take the kept one's place, as its data names another function, constant or type now
  // (`constexpr Handler HANDLERS[1] = {&counted};`, with a parameter of counted of another type), goes (globalsGoing) and is made anew once
  // the code is emitted (constantsAnew). Until 2026-12-30 codegen in full: spec
  // kpp/server_function_whose_parameter_s_type_another_file_changes_is_incremental.
  std::vector<std::pair<VariableDecl*, std::string>> constantsAnew;
  auto constantStands = [&](const Decl* g)
  {
    bool goes = false;
    if (keptConstantGlobal(sh, e, g, constantLines, exitsChanged, &goes))
      return true;
    auto* v = const_cast<VariableDecl*>(static_cast<const VariableDecl*>(g));
    if (goes)
      if (const VariableDecl* member = e.global.memberDefinedBy(v))
        v = const_cast<VariableDecl*>(member); // (what its uses name)
    const auto named = goes && !Emitter::isStaticLocal(v) ? sh.globals.find(v) : sh.globals.end();
    if (named == sh.globals.end())
      return false;
    const std::string name = named->second;
    if (globalsGoing.insert(name).second)
      constantsAnew.push_back({v, name});
    std::erase_if(constantLines, [&](const auto& line) { return line.first.starts_with(name + " = "); });
    exitsChanged.erase("@\"kpp.atexit." + name.substr(2, name.size() - 3) + "\"");
    return true;
  };
  auto remakeChangedConstants = [&]
  {
    for (const Decl* g : changedConstants)
      if (!constantStands(g))
      {
        out.declined = "the global " + e.global.writtenName(const_cast<Decl*>(g)) +
                       " read an edited function or has an edited initializer, and it has no constructor to emit again";
        return false;
      }
    return true;
  };
  // The closures that are laid out anew though their lambdas stay: those that hold a changed layout by value (`[place] { ... }`), found with
  // the layouts below, and first those of a function walked again with the body it had, where a local that one copies or refers to is of
  // another type now (`auto level = made(); return [level] { ... };`, of an enumeration given another underlying type). What holds such a
  // closure is laid out again too, as with a class's layout, and the code that uses one emitted again. (Until 2026-12-30 codegen in full:
  // specs kpp/server_class_held_by_a_lambda_given_a_member_is_incremental,
  // kpp/server_data_member_of_an_enumeration_given_another_underlying_type_is_incremental.) So is one that no function writes, laid out for
  // its size or its traits alone, as the evaluator ran the initializer or the default argument that its lambda stands in: nothing emitted
  // again says that what it holds is of another type now, or that it holds something else (`[=] { if constexpr (sizeof(level) > 4) ... }`;
  // until 2026-12-30 it kept its layout, and a constant made anew the size of the old one, SILENT: spec
  // kpp/server_template_that_measured_a_lambda_follows_what_it_holds).
  std::unordered_set<const Ty*> droppedCaptures;
  std::unordered_set<const Ty*> goneTypes(droppedClasses.begin(), droppedClasses.end());
  for (auto* closure : entriesWhere(sh.closures, [&](const auto& closure)
       {
         if (!closure.second.laidOut)
           return false;
         auto writer = sh.closureWriters.find(closure.first);
         if (writer == sh.closureWriters.end())
           return !closure.second.fieldTypes.empty() && !goneTypes.count(closure.first);
         return owners.count(writer->second.ownedBy()) != 0 && sameClosures.count(writer->second.ownedBy()) != 0;
       }))
    if (!e.closureFieldsStand(closure->first, closure->second))
      droppedCaptures.insert(closure->first);
  // (What the evaluator measured of them for the code generator, `sizeof(F)` in a constant of a template, is measured again; what it
  // measured of a class whose members changed, it forgot with the walks.)
  if (!droppedCaptures.empty())
  {
    e.global.forgetMeasuredAnswers();
    lookUpValues();
  }
  // The shared definitions' entries that a build keeps, before any of this one's: a dropped helper made again for a class that is
  // laid out before the functions are emitted, for a constant that measured it, is one of this build's, and so is what the data of a
  // constant that is made anew names first, the destructor in a class's table. (Those of the shared
  // declarations are all taken below, also a type line that a step after the last build's check laid out again: homeDebugClasses, for
  // a class's debug definition.)
  const size_t sharedEntriesBefore = sh.shared.entries.size();
  const bool layoutsChange = !changedLayouts.empty() || !readingLayouts.empty() || !droppedCaptures.empty();
  if (!layoutsChange && !remakeChangedConstants())
    return out;
  // The functions whose emission inlined a changed or removed body, or ran it in a constant fold
  // (Shared::Definition::inlined), hold it: emitted again too, each as it was emitted (an instance
  // in the module that asked for it). So do those whose folds read a changed constant's value: one
  // whose initializer was edited or read an edited function (the evaluator's read hook; no walk
  // of theirs need have named it: `*pointer` of a pointer to it, or another constant made of it).
  // A global built by a constructor is no constant a fold reads: its constructor is emitted again
  // (globalsAgain, above), which the definitions it wrote are, not edited ones.
  std::unordered_set<const Decl*> edited(changedBodies.begin(), changedBodies.end());
  edited.insert(removed.begin(), removed.end());
  for (const Decl* g : changedGlobals)
    if (g->kind == NodeKind::ParamDecl || (g->kind == NodeKind::VariableDecl && !sh.globalInitsOf.count(g)))
      edited.insert(g);
  // (and the functions of the lambdas in its initializer or default argument, LambdaExpr::ownFunction: the member functions of a class
  // that such a lambda's body declares are emitted by themselves, instanceOfEdited, and others may hold them, Emitter::functionAround)
  for (const Decl* g : changedGlobals)
    if (Expr* written = g->kind == NodeKind::VariableDecl ? static_cast<const VariableDecl*>(g)->init
                        : g->kind == NodeKind::ParamDecl  ? static_cast<const ParamDecl*>(g)->defaultValue
                                                          : nullptr)
      forEachNode(written, [&](Node* n)
      {
        if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
          edited.insert(static_cast<LambdaExpr*>(n)->ownFunction);
      });
  // (and the parameters of a template one of whose instances read a change, whose default arguments its calls hold: Emitter::noteDefault;
  // and the enumerators of a class template whose written values read one, typed for an instance: Emitter::enumeratorValue)
  for (const Decl* d : instancesOf)
    if (d->kind == NodeKind::FunctionDecl)
    {
      for (const Decl* p : static_cast<const FunctionDecl*>(d)->params)
        if (p->kind == NodeKind::ParamDecl && static_cast<const ParamDecl*>(p)->defaultValue)
          edited.insert(p);
    }
    else if (d->kind == NodeKind::EnumeratorDecl)
      edited.insert(d);
  for (const auto& [key, taken] : valuesChanged)
    edited.insert(taken.source);
  edited.insert(traitSourcesChanged.begin(), traitSourcesChanged.end());
  edited.insert(nameSourcesChanged.begin(), nameSourcesChanged.end());
  // A constant taken out, as an edited one: what read its value is made again (the constant globals whose evaluation read it,
  // remakeRanEdited); the walks that named it, the resolver walks again. Until 2026-12-15 an evaluation that read it through a
  // template's instance kept its value: Yes::size taken out, `Total<Yes, No>::value`, whose class template's member is
  // `(0 + ... + B::size)`, kept 7 where a build from scratch has the error that it is no constant, and the server's build
  // gave none (found by the edit fuzzer, seed 167; kpp/server_constant_read_through_an_instance_taken_out_is_an_error).
  edited.insert(removedGlobals.begin(), removedGlobals.end());
  // An instance whose template's body (the definition it is emitted from, as written: an
  // out-of-line one, an explicit specialisation) changed is emitted again too, from the copy the
  // resolver checked again.
  // So is every instance of a template one of whose instances read a change (instancesOf: the
  // resolver checked it again, or took it out to be made anew by its first use here), and a
  // function that inlined one (its body as written is the template's): rechecked, above.
  std::unordered_set<const FunctionDecl*> linesMoved(movedLines.begin(), movedLines.end()); // (a template's: its instances again, for their lines)
  // (and by their places: a class declared in a function template's body is the instance's copy's, whose function is a copy too)
  std::set<std::pair<const ParsedFile*, uint32_t>> linesMovedAt;
  for (const FunctionDecl* f : movedLines)
    linesMovedAt.insert({f->file, f->token});
  // (the three in one: an instance's written function and its own are each looked up once)
  std::unordered_set<const Decl*> editedOrRechecked(rechecked.begin(), rechecked.end());
  editedOrRechecked.insert(edited.begin(), edited.end());
  if (std::any_of(sh.enumeratorsHeld.begin(), sh.enumeratorsHeld.end(), [&](const void* d) { return editedOrRechecked.count(static_cast<const Decl*>(d)) != 0; }))
  {
    out.declined = "an enumeration of a class template's instance whose values read a change, which its str() or its debug type holds";
    return out;
  }
  editedOrRechecked.insert(linesMoved.begin(), linesMoved.end());
  // What the passes over every definition ask of one, taken once and kept on it (Shared::Definition::Asked): whether it is its
  // own owner, the function an instance is emitted from as written (an out-of-line definition, an explicit specialisation; its
  // own otherwise; taken again once an edit indexed declarations anew, GlobalScope::indexVersion), whether its own function is
  // declared in a function's body.
  auto ownsItself = [](const Shared::Definition& d)
  {
    if (d.asked.ownsItself < 0)
      d.asked.ownsItself = d.name == d.owner;
    return d.asked.ownsItself != 0;
  };
  // (A static member function of a class declared in a function is one too, though it has neither arguments nor a class: until
  // 2026-12-22 its lines stayed when lines were added above the function, silently: with --debug-info the debugger showed them
  // where they had been; spec kpp/server_static_function_of_a_local_class_has_its_debug_lines_after_lines_added_above.)
  auto isInstance = [](const Shared::Definition& d)
  {
    if (d.asked.isInstance < 0)
    {
      d.asked.isInstance = !d.emitted->args.empty() || d.emitted->classTy || Emitter::declaredInFunction(d.emitted->f);
      d.asked.function = d.emitted->f;
    }
    return d.asked.isInstance != 0;
  };
  const uint32_t indexNow = uint32_t(e.global.indexVersion() + 1);
  auto writtenOf = [&](const Shared::Definition& d)
  {
    if (d.asked.writtenAt != indexNow)
    {
      Decl* defined = e.global.definitionOf(d.emitted->f, d.emitted->args);
      d.asked.written = defined && defined->kind == NodeKind::FunctionDecl ? static_cast<const FunctionDecl*>(defined) : d.emitted->f;
      d.asked.writtenAt = indexNow;
    }
    return d.asked.written;
  };
  auto inFunction = [](const Shared::Definition& d)
  {
    if (d.asked.inFunction < 0)
      d.asked.inFunction = Emitter::declaredInFunction(d.emitted->f);
    return d.asked.inFunction != 0;
  };
  auto instanceOfEdited = [&](const Shared::Definition& d)
  {
    if (!isInstance(d) || !ownsItself(d))
      return false;
    if (!editedOrRechecked.empty() && (editedOrRechecked.count(writtenOf(d)) != 0 || editedOrRechecked.count(d.asked.function) != 0))
      return true;
    // A member function of a class declared in a function: its walk is that function's (the server names the function when the
    // member read an edited name: one that became trivial is inlined now), and its lines are in that function's. In a function
    // template's instance the class is the instance's copy's, and the function around it a copy at the template's place: until
    // 2026-12-14 its lines moved and the member functions of each instance's class kept the lines they had, with --debug-info
    // (`Inner(F&& g)` and `run()` of a class in makeHelper<F>, after a function was added above it in its file: spec
    // kpp/server_local_class_of_a_function_template_has_its_debug_lines_after_lines_added_above).
    if (inFunction(d))
      for (const Decl* p = d.emitted->f->parent; p; p = p->parent)
        if (p->kind == NodeKind::FunctionDecl &&
            (edited.count(static_cast<const FunctionDecl*>(p)) != 0 || linesMoved.count(static_cast<const FunctionDecl*>(p)) != 0 ||
             linesMovedAt.count({p->file, p->token}) != 0))
          return true;
    return false;
  };
  // Whether the body an instance is emitted from is another one now than it was emitted from last, whose lambdas' closures are new
  // types: the resolver checked it again or took it out, which copies its template's anew, or its own was edited. Not so an instance
  // emitted again for another reason: its lines moved (--debug-info), or it calls a function whose body was edited. Until 2026-12-23
  // these too counted as new ones: what another function had made for one of its closures went (apply<closure>, of
  // `apply(makeAdder(1))`, where makeAdder is a template that returns a lambda), and nothing asked for it again: the program did not
  // link, "undefined symbol: apply<...>", from the edit of a function that the lambda calls until the next build from scratch (spec
  // kpp/server_lambda_that_a_template_returns_stays_when_what_it_calls_is_edited).
  auto copiedAnew = [&](const Instantiation& inst)
  {
    if (!inst.args.empty())
      return !inst.body || inst.body != e.global.madeInstanceBody({inst.f, inst.args, inst.classTy});
    Decl* defined = e.global.definitionOf(inst.f, inst.args);
    return replacedSet.count(inst.f) != 0 || (defined && defined->kind == NodeKind::FunctionDecl && replacedSet.count(static_cast<FunctionDecl*>(defined)) != 0);
  };
  // Code holding a source position an edit moved (Shared::Definition::positions: an assert's line and column, a check's, a test
  // call's, a caller location's, in its own body or an inlined callee's or a default argument's) is emitted again with the body it
  // had, in every build: its text is then a build from scratch's, and where only its lines changed its object is patched, not
  // compiled (Shared::patchableLines). A position is moved when its line is another now, or none (its tokens on two lines now), or
  // a token of its line has another column. Until 2026-11-11 a kept function's assert said the line it had before the edit unless
  // --debug-info emitted the function again for its line tables (the sanitizer thread's report: `--verify-incremental: ... what it
  // wrote differs`), and with it a trivial callee's position in its caller's kept code.
  auto positionMoved = [&](const std::pair<const ParsedFile*, uint32_t>& p)
  {
    for (const MovedPositions& m : movedPositions)
    {
      if (m.file != p.first)
        continue;
      if (m.all)
        return true;
      auto it = std::lower_bound(m.lines.begin(), m.lines.end(), std::pair<uint32_t, uint32_t>{p.second, 0});
      if (it == m.lines.end() || it->first != p.second || it->second != p.second ||
          std::binary_search(m.columnsMoved.begin(), m.columnsMoved.end(), p.second))
        return true;
    }
    return false;
  };
  HashedNames positionsMovedIn; // (the owners emitted again for their positions alone: by the definitions' pass)
  if (!movedPositions.empty())
  {
    const std::vector<std::vector<uint32_t>> moved = definitionsWhere([&](const Shared::Definition& d)
    {
      return !d.positions.empty() && std::any_of(d.positions.begin(), d.positions.end(), positionMoved);
    });
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      for (uint32_t i : moved[k])
      {
        const Shared::Definition& d = sh.definitions[k][i];
        if (owners.holdsOwnerOf(d) || positionsMovedIn.holdsOwnerOf(d))
          continue;
        bool same = !d.emitted || !instanceOfEdited(d) || !copiedAnew(*d.emitted); // (its lambdas' closures are the types they were: below)
        if (d.emitted)
          positionsMovedIn.insert(d.owner);
        else if (auto g = sh.globalInits.find(d.name); g != sh.globalInits.end() && d.owner == d.name)
        {
          owners.insert(d.name);
          globalsAgain.push_back(g->second);
          same = sameInitializer(g->second);
        }
        else if (d.closure && d.owner == d.name && sh.ownCallOperators.count(d.closure))
          owners.insert(d.name); // (a call operator a constant made: emitted again on its own, as the definitions go below)
        else
        {
          out.declined = d.name + " holds a source position an edit moved, and nothing emits it again on its own";
          return out;
        }
        // (the body it had: its lambdas' closures are the types they were. Not an instance whose template's body was edited or
        // checked again: emitted again from its new copy, whose lambdas' closures are new types, as the definitions' pass has it.
        // Until 2026-12-14 such an instance holding a moved position kept the closures its copy before had, and its new copy's
        // closure took a name after them (`%closure.<hash>.2`) where a build from scratch has none: after a checker error in a
        // template's instance was fixed, --verify-incremental "what it wrote differs", found by the edit fuzzer (seed 109); spec
        // kpp/server_lambda_of_an_instance_fixed_after_an_error_keeps_its_closure_name)
        if (same && !newClosures.count(d.owner))
          sameClosures.insert(d.owner);
      }
  }
  // Each emitter's verdicts on which callees are trivial (inlined) were taken on the old bodies:
  // taken again. (A changed body that is trivial now is inlined by callers that only called it
  // before, which codegen does not know: the server passes an edited function's callers too.)
  for (auto& em : emitters)
  {
    em->trivialDefinitions.clear();
    em->copiesUsed.clear(); // (told again: the end of a build takes back those that no code has, GlobalScope::forgetUses)
  }
  // The constant globals whose evaluation ran a changed or removed body: their data made again, kept
  // when it is the same (keptConstantGlobal), else codegen in full. No walk records that a global's
  // initializer read a constructor, so the readers above miss them: until 2026-11-10 a constant `const V
  // scale = V(1.5, 2)` kept the value of the constructor before its edit, silently (`3 5` where a build
  // from scratch printed `4 6`, kpp/server_constant_global_reads_an_edited_constructor).
  // Made again here, or where an edit changed class layouts below, once the changed ones are dropped: made here, the evaluation
  // would measure the old ones, and the resolver keep what it computed from them (a variable template's value, a static
  // member's) for the evaluations made after the drop, which then take it. Until 2026-12-12 `constexpr usize measured =
  // usize(helper()) + sz<Holder>;` kept the size Holder had before a data member was added in the build that edited helper,
  // which made it again here, and so did the code's `sz<Holder>` (kpp/server_variable_template_value_follows_an_edit).
  // A static member of a class template's instance goes instead (globalsGoing) and is made anew under its name, as is one whose
  // initializer the resolver copied and typed again for the instance (rechecked: it read a change), constant data or built at
  // startup. Until 2026-12-23 the first was codegen in full, and the second kept its value, silently: `static inline i32 size =
  // sizeof(T::Count);` after an edit of T's Count (spec kpp/server_static_member_of_an_instance_that_reads_a_change_is_made_again).
  std::vector<std::pair<VariableDecl*, const Ty*>> membersAnew;
  // (one of an explicit instantiation or of an explicit specialization is built whether anything names it or not)
  for (const Shared::ErroredGlobal& g : globalsErrored)
    if (g.classTy && (sh.instanceStartupPlaces.count(memberName(g.v, g.classTy)) || (e.variableDefinition(g.v, g.classTy)->flags & DF_Specialization)))
      membersAnew.push_back({g.v, g.classTy});
  auto memberGoes = [&](const std::string& name, VariableDecl* v, const Ty* classTy)
  {
    if (globalsGoing.insert(name).second)
      membersAnew.push_back({v, classTy});
  };
  auto typedAgain = [&](VariableDecl* v, const Ty* classTy)
  { return !rechecked.empty() && (rechecked.count(v) || rechecked.count(e.variableDefinition(v)) || rechecked.count(e.variableDefinition(v, classTy))); };
  // (And one whose initializer read or ran what was edited where the front end evaluates it for the template. Until 2026-12-30 codegen
  // in full: `static inline i32 total = sumOf(4);` when sumOf got an error, `static constexpr i32 LIMIT = BASE * 2;` when BASE changed.)
  if (!changedMembers.empty())
    for (const auto& [name, member] : sh.instanceGlobalMembers)
      if (changedMembers.count(member.first) || changedMembers.count(e.variableDefinition(member.first)) ||
          changedMembers.count(e.variableDefinition(member.first, member.second)))
        memberGoes(name, member.first, member.second);
  std::vector<std::string> ranEdited;
  for (const auto& [name, c] : sh.constantGlobals)
    if (!globalsGoing.count(name))
    {
      // (or read a class template's constant whose copy typed for an instance read a change. Until 2026-12-23 only what was edited was
      // asked for, SILENT: `bool kept = Traits<Item>::VALUE;`, with `static constexpr bool VALUE = requires (const T& t) { t.hidden(); };`,
      // kept its value: spec kpp/server_value_that_a_kept_constant_took_follows_an_edit)
      const bool ran = std::any_of(c.ran.begin(), c.ran.end(), [&](const void* f)
      { return edited.count(static_cast<const Decl*>(f)) != 0 || rechecked.count(static_cast<const Decl*>(f)) != 0; });
      if (c.classTy && (ran || typedAgain(c.v, c.classTy)))
        memberGoes(name, c.v, c.classTy);
      else if (ran)
        ranEdited.push_back(name);
    }
  for (const auto& [function, g] : sh.globalInits)
    if (g.classTy && typedAgain(g.v, g.classTy))
      memberGoes(g.name, g.v, g.classTy);
  std::sort(ranEdited.begin(), ranEdited.end());
  auto remakeRanEdited = [&](const std::set<std::string>& madeAgainAlready)
  {
    for (const std::string& name : ranEdited)
    {
      if (madeAgainAlready.count(name) || globalsGoing.count(name))
        continue;
      if (!constantStands(sh.constantGlobals.at(name).v))
      {
        out.declined = "the constant global " + name + " ran an edited function or read an edited constant, and its value is not the one kept";
        return false;
      }
    }
    return true;
  };
  if (!layoutsChange && !remakeRanEdited({}))
    return out;
  // Changed class layouts (the resolver's changedLayouts: data members of non-template classes
  // added, removed or changed): those layouts, and every one holding one of them by value or as a
  // base (transitively), are dropped and laid out again by their first use; every function whose
  // emission used one of them (Shared::Definition::layouts) is emitted again. A polymorphic one's tables
  // stay in the modules that stored them (keptTables, below); the destructor helper of one is written
  // again (droppedHelpers); a global of its type has its definition made again (globalsNaming, below). Declined (codegen in
  // full): one that another text names (a C function's declaration, a variable template's object).
  std::unordered_set<const StructInfo*> droppedLayouts;
  std::vector<const Ty*> droppedKeys;
  std::map<std::string, std::vector<const Ty*>> globalsNaming; // a global whose definition names dropped layouts -> their keys
  std::vector<std::vector<uint32_t>> ownedNaming; // per module, its functions' own declarations (Shared::ownedEntries) that name one
  // What the dropped layouts held as they were (their fields' types, a union's members'): one that the layouts laid out again
  // hold no more goes when nothing else holds or uses it (unusedLayouts, below).
  std::vector<const Ty*> heldBefore = std::exchange(session.heldByFailed, {});
  // A dropped layout's vtables (with their thunks and its deallocation) and its descriptor, each an entry of the declarations of
  // the modules that stored them (Emitter::useVtable, useDescriptor): their text names the class's layout through constant
  // expressions (subobjectAtNull, ptrtoint of a getelementptr: the offsets are the new layout's), and so stays where it is. Laid
  // out again, the class makes them again (emitVtables, descriptorFor); a module's entry of a text that is another now (a
  // class-specific deallocation given the class's size in bytes) takes the new one. (Until 2026-12-07 any polymorphic class's
  // changed layout was codegen in full: a data member added to OpenTTD's Vehicle.) So are those of a class that the last build,
  // one with errors, could not lay out (tablesOfFailed).
  std::vector<KeptTables> keptTables = std::exchange(session.tablesOfFailed, {});
  // A dropped layout's destructor helper (`@kpp.dtor.X`): its code is the layout's (the members it destroys), so it goes
  // (dropDestructorHelper, below) and the functions emitted again, or the class's vtables made again, write it again, homed
  // where a build from scratch homes it (by its name). One that kept code names and nothing wrote again: codegen in full.
  std::vector<std::string> droppedHelpers = std::exchange(session.helpersOfFailed, {});
  const size_t helpersBefore = droppedHelpers.size(); // (the last build's, which it took out)
  auto forgetHelper = [&](const std::string& helper) // (its name can be claimed again)
  {
    sh.declareLines.erase(helper);
    sh.emittedShared.erase(helper);
    sh.describedDestructors.erase(helper);
    sh.layoutThunks.erase(helper);
  };
  std::unordered_map<const Ty*, const StructInfo*> layoutOf; // a noted type -> its layout (memo)
  auto laidOutType = [&](const Ty* t) // (what a reference is to, what an array has elements of)
  {
    t = e.types.stripRef(t);
    while (t && t->kind == TyKind::Array)
      t = t->inner;
    return t;
  };
  auto layoutFor = [&](const Ty* t) -> const StructInfo*
  {
    t = laidOutType(t);
    if (!e.isClass(t))
      return nullptr;
    auto [it, isNew] = layoutOf.emplace(t, nullptr);
    if (!isNew)
      return it->second;
    if (auto known = sh.structsByType.find(t); known != sh.structsByType.end())
      return it->second = known->second;
    try
    {
      if (auto own = sh.structs.find(e.canonicalClass(t, nullptr)); own != sh.structs.end())
        it->second = &own->second;
    }
    catch (Emitter::Unsupported&)
    {
    }
    return it->second;
  };
  // Whether t's layout is a dropped one, or perhaps is (a class that sh.structsByType does not list: layoutFor tells), on any
  // thread: layoutFor and its memo are this one's.
  auto mayBeDropped = [&](const Ty* t)
  {
    t = laidOutType(t);
    if (Emitter::isLambda(t))
      return droppedCaptures.count(e.types.unqualified(t)) != 0;
    if (!e.isClass(t))
      return false;
    auto known = sh.structsByType.find(t);
    return known == sh.structsByType.end() || droppedLayouts.count(known->second) != 0;
  };
  auto isDropped = [&](const Ty* t)
  {
    t = laidOutType(t);
    return Emitter::isLambda(t) ? droppedCaptures.count(e.types.unqualified(t)) != 0 : droppedLayouts.count(layoutFor(t)) != 0;
  };
  // The class a noted type's layout is kept under (sh.structs' key, its canonical class): a definition notes a class as its
  // code spells it (Shared::Definition::layouts), `const Entry` where it reads an element of a constant array, and the layouts
  // the dropped definitions used are looked for by their keys (lostLayouts, unusedLayouts, below). Until 2026-12-08 they were
  // looked for as spelled: `const Entry` used no `Entry`
  // (kpp/server_class_held_by_a_constant_array_stays_laid_out_after_an_edit_of_its_first_reader).
  auto layoutKey = [&](const Ty* t) -> const Ty*
  {
    const Ty* u = e.types.unqualified(t);
    if (u == t || sh.structs.count(t))
      return t;
    if (sh.structs.count(u) || !e.isClass(u))
      return u;
    try
    {
      if (const Ty* key = e.canonicalClass(u, nullptr); sh.structs.count(key))
        return key;
    }
    catch (Emitter::Unsupported&)
    {
    }
    return u;
  };
  if (layoutsChange)
  {
    std::unordered_set<const Decl*> changedClasses(changedLayouts.begin(), changedLayouts.end());
    for (const Ty* key : readingLayouts)
      if (auto layout = sh.structs.find(key); layout != sh.structs.end())
        droppedLayouts.insert(&layout->second);
    for (auto* layout : entriesWhere(sh.structs, [&](auto& layout) { return layout.first->decl && changedClasses.count(layout.first->decl) != 0; }))
      droppedLayouts.insert(&layout->second);
    // (and the layouts that hold one: a class with such a field, a union with such a member, whose storage is its largest
    // member's size: until 2026-12-12 a union kept its old storage, 8 bytes where its member's class grew to 24 and a build
    // from scratch gives 24, and its objects were written past)
    auto holdsDropped = [&](const std::vector<const Ty*>& fields)
    {
      return std::any_of(fields.begin(), fields.end(), [&](const Ty* ft) { return ft && !ft->isReference() && isDropped(ft); });
    };
    // (and the layouts that measured one, or measured a type codegen has not laid out that is one or holds one, as the front
    // end's layout tells: `Bytes<sizeof(T)> storage;` of a Storage<Big>, whose member's type is another once a data member is
    // added to Big, which it does not hold. Until 2026-12-13 such a layout was kept, Storage<Big> 12 bytes where a build from
    // scratch has 24, and a Holder holding one with it: `sizeof(Holder)` 68 for 136, silently;
    // kpp/server_class_whose_member_measured_a_changed_class_is_laid_out_again)
    std::unordered_map<const Ty*, bool> measuredHolds; // a measured type codegen has not laid out -> the front end's answer
    std::vector<const Decl*> changedOrReading = changedLayouts; // (which knows declarations alone)
    for (const Ty* key : readingLayouts)
      changedOrReading.push_back(key->decl);
    auto measuredDropped = [&](const std::vector<const Ty*>& measured)
    {
      for (const Ty* t : measured)
      {
        if (const StructInfo* l = layoutFor(t))
        {
          if (droppedLayouts.count(l))
            return true;
          continue;
        }
        auto [it, isNew] = measuredHolds.emplace(t, false);
        if (isNew)
          it->second = e.global.layoutHoldsAny(t, changedOrReading);
        if (it->second)
          return true;
      }
      return false;
    };
    // (those that may, found on the threads, are asked here: holdsDropped and measuredDropped have memos)
    auto mayHoldDropped = [&](auto& layout)
    {
      const StructInfo& info = layout.second;
      auto held = [&](const Ty* t) { return t && !t->isReference() && mayBeDropped(t); };
      auto measured = [&](const Ty* t) { return !e.isClass(laidOutType(t)) || mayBeDropped(t); };
      return !droppedLayouts.count(&info) && (std::any_of(info.fieldTypes.begin(), info.fieldTypes.end(), held) ||
                                              std::any_of(info.memberTypes.begin(), info.memberTypes.end(), held) ||
                                              std::any_of(info.measured.begin(), info.measured.end(), measured));
    };
    auto captures = [&](const ClosureInfo& closure, const auto& wanted) // (a part held by value: `this` is a pointer)
    {
      for (size_t i = 0; closure.laidOut && i < closure.fieldTypes.size(); ++i)
        if (!closure.byRef[i] && closure.captured[i] && wanted(closure.fieldTypes[i]))
          return true;
      return false;
    };
    const auto capturing = entriesWhere(sh.closures, [&](auto& closure)
    {
      return captures(closure.second, [&](const Ty* t) { return e.isClass(laidOutType(t)) || Emitter::isLambda(laidOutType(t)); });
    });
    for (bool grew = true; grew;)
    {
      grew = false;
      for (auto* layout : entriesWhere(sh.structs, mayHoldDropped))
        if (const StructInfo& info = layout->second; holdsDropped(info.fieldTypes) || holdsDropped(info.memberTypes) || measuredDropped(info.measured))
        {
          droppedLayouts.insert(&info);
          grew = true;
        }
      for (auto* closure : capturing)
        if (!droppedCaptures.count(closure->first) && captures(closure->second, isDropped))
        {
          droppedCaptures.insert(closure->first);
          grew = true;
        }
    }
    for (auto* layout : entriesWhere(sh.structs, [&](auto& layout) { return droppedLayouts.count(&layout.second) != 0; }))
      droppedKeys.push_back(layout->first);
    auto decline = [&](const std::string& why)
    {
      out.declined = why;
      return out;
    };
    std::unordered_map<std::string_view, const Ty*> keyNamed; // by the layout's name, "%struct." and it, or the closure's
    for (const Ty* key : droppedKeys)
    {
      const StructInfo& info = sh.structs[key];
      if (!info.vtableText.empty() || !info.descriptorText.empty())
        keptTables.push_back({key, info.vtableText, info.descriptorText, info.vtableName, info.typeInfoName});
      keyNamed.emplace(info.name, key);
    }
    for (const Ty* t : droppedCaptures)
      keyNamed.emplace(sh.closures[t].structName, t);
    // The places of a text that name one of them, each with its key, until found says that is enough; whether it said so.
    auto eachNamed = [&](std::string_view text, const auto& found)
    {
      for (std::string_view prefix : {"%struct.", "%closure."})
        for (size_t at = prefix == "%closure." && droppedCaptures.empty() ? std::string_view::npos : text.find(prefix); at != std::string_view::npos;
             at = text.find(prefix, at + 1))
        {
          size_t end = at + prefix.size();
          while (end < text.size() && (std::isalnum((unsigned char)text[end]) || text[end] == '.' || text[end] == '_'))
            ++end;
          if (auto named = keyNamed.find(text.substr(at, end - at)); named != keyNamed.end() && found(at, named->second))
            return true;
        }
      return false;
    };
    auto namesOne = [&](std::string_view text)
    {
      std::string name;
      eachNamed(text, [&](size_t at, const Ty*)
      {
        name = text.substr(at, std::min(text.find_first_of(" ,()[]{}<>*\n", at), text.size()) - at);
        return true;
      });
      return name;
    };
    // (The class's own helpers go with its layout, and the code emitted again writes them anew. Until 2026-12-22 one that copies
    // or assigns an object was codegen in full: a data member put into a class that a `union Held { Small small; Big big; None none; }`
    // holds, whose copies are such a function's; spec kpp/server_class_of_a_typed_unions_alternative_given_a_member_is_incremental.)
    NameKeySet ownHelpers;
    for (const Ty* key : droppedKeys)
      for (std::string& helper : classHelpers(sh.structs[key]))
        ownHelpers.insert(std::move(helper));
    for (auto& [name, done] : sh.emittedShared)
      for (const auto& [dropped, key] : keyNamed)
        if (name.find(dropped.substr(8)) != std::string::npos)
        {
          if (!ownHelpers.count(name))
            return decline("a changed layout that " + name + " was made for");
          if (done)
            droppedHelpers.push_back(name);
        }
    // A pointer to a virtual member function's thunk reads a slot of a table laid out again here, which may have moved (a
    // virtual function added before it, an override of another base's function given a slot of its own in the class's
    // table): it goes as a dropped layout's destructor helper does, and the code emitted again that takes the function's
    // address (slotOf noted the layout) writes it anew. (Until 2026-12-15 it stayed with its old slot, silently: `&Both::more`
    // called Both's `own`, the function before it, once an override of Second's `twice` was added to Both before them;
    // kpp/server_pointer_to_a_virtual_member_function_follows_its_slot.)
    // So does the function that destroys an array of static storage, named by the array's type. (Until 2026-12-23 it stayed, SILENT:
    // `static Item kept[2];` was destroyed at the offsets that Item's members had before the edit; spec
    // kpp/server_array_of_static_storage_is_destroyed_by_its_elements_new_layout.)
    for (auto& [name, laidOut] : sh.layoutThunks)
      if (auto it = sh.structs.find(laidOut); it != sh.structs.end() && droppedLayouts.count(&it->second))
        if (auto done = sh.emittedShared.find(name); done != sh.emittedShared.end() && done->second)
          droppedHelpers.push_back(name);
    // The shared declarations' lines that name one. (Until 2026-12-22 a global of a changed class, or of one that holds it, was
    // codegen in full: specs kpp/server_constructor_added_and_changed_is_incremental,
    // kpp/server_data_member_of_a_globals_class_added_is_incremental.)
    {
      std::unordered_map<std::string_view, const Shared::GlobalInit*> builtAtStartup;
      for (const auto& [function, g] : sh.globalInits)
        if (!g.classTy && g.build != Shared::GlobalBuild::ExitOnly)
          builtAtStartup.emplace(g.name, &g);
      const std::string_view text = sh.decls.text;
      std::string other; // a line that names one and is no such global's
      eachNamed(text, [&](size_t at, const Ty* key)
      {
        size_t lineStart = text.rfind('\n', at);
        lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
        std::string_view line = text.substr(lineStart, text.find('\n', at) - lineStart);
        if ((line.starts_with("%struct.") || line.starts_with("%closure.")) && line.find(" = type ") != std::string_view::npos)
          return false; // a type line (the layouts and the closures holding it are dropped too)
        const size_t is = line.find(" = linkonce_odr ");
        const std::string name(line.substr(0, line.starts_with("@") && is != std::string_view::npos ? is : 0));
        auto constant = sh.constantGlobals.find(name);
        if (name.empty() || Emitter::isLambda(key) || (constant == sh.constantGlobals.end() ? !builtAtStartup.count(name) : constant->second.classTy != nullptr))
        {
          other = line.substr(0, 160);
          return true;
        }
        globalsNaming[name].push_back(key);
        return false;
      });
      if (!other.empty())
        return decline("a changed layout that the shared declarations name: " + other);
    }
    if (std::string named = namesOne(sh.shared.text); !named.empty())
      return decline("a changed layout that a shared definition names: " + named);
    // A module's declarations: its own but the kept tables, each an entry there, and its functions' own, which go with the
    // function that is emitted again (ownedNaming). (Until 2026-12-22 those too were codegen in full:
    // `static constexpr Money VALUE = Money();` in a function and any edit of Money's layout; spec
    // kpp/server_constants_follow_a_constructor_put_in_or_taken_out.)
    std::unordered_set<std::string_view> tableTexts;
    for (const KeptTables& t : keptTables)
      for (const std::string* table : {&t.vtableText, &t.descriptorText})
        tableTexts.insert(*table);
    std::vector<std::string> namedIn(sh.moduleCount);
    ownedNaming.resize(sh.moduleCount);
    onParts(sh.moduleCount, [&](size_t k)
    {
      for (const std::string& entry : sh.keptModuleEntries[k])
        if (namedIn[k].empty() && !tableTexts.count(entry))
          namedIn[k] = namesOne(entry);
      for (uint32_t i = 0; i < sh.ownedEntries[k].size(); ++i)
        if (eachNamed(sh.ownedEntries[k][i].text, [](size_t, const Ty*) { return true; }))
          ownedNaming[k].push_back(i);
    });
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      if (!namedIn[k].empty())
        return decline("a changed layout that module " + std::to_string(k) + "'s declarations name: " + namedIn[k]);
  }
  std::map<unsigned, std::vector<Instantiation>> holding; // by depth
  auto usesDropped = [&](const Shared::Definition& d)
  {
    return std::any_of(d.layouts.begin(), d.layouts.end(), isDropped);
  };
  const bool layoutsGo = !droppedLayouts.empty() || !droppedCaptures.empty(); // (else none does)
  // What a replaced or removed body declared (a local class or enumeration, a lambda's closure, and what those declare) no
  // code names now: a new body's are new declarations, whose functions and instances are made by their first use.
  std::unordered_set<const Decl*> goneBodies(replaced.begin(), replaced.end());
  goneBodies.insert(removed.begin(), removed.end());
  // (and the lambdas written in no function that the edit replaced, in the initializer of a variable, a data member's default or an
  // alias's type, or took out with what they are written in, a variable, a data member, a signature, a default argument: their closures,
  // and the functions that what their bodies declare belongs to, LambdaExpr::ownFunction; specs
  // kpp/server_lambda_that_is_a_default_edited_is_incremental, kpp/server_lambda_that_only_its_type_makes_follows_its_edits)
  bool lambdasGo = false;
  auto lambdaGoes = [&](const Decl* own) { lambdasGo = (own && goneBodies.insert(own).second) || lambdasGo; };
  auto lambdasOf = [&](Node* n)
  {
    if (n->kind != NodeKind::LambdaExpr)
      return;
    lambdaGoes(static_cast<LambdaExpr*>(n)->closure);
    lambdaGoes(static_cast<LambdaExpr*>(n)->ownFunction);
  };
  for (const Decl* own : replacedLambdas)
    lambdaGoes(own);
  for (const FunctionDecl* f : removed)
    for (Decl* p : f->params)
      forEachNode(p, lambdasOf);
  {
    const std::unordered_set<const Decl*> stay(changedGlobals.begin(), changedGlobals.end()); // (one of another type now, its lambdas the same)
    for (const Decl* d : removedGlobals)
      if (!stay.count(d))
        forEachNode(const_cast<Decl*>(d), lambdasOf);
  }
  auto isClosure = [](const Decl* d) { return d && d->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d)->lambda != nullptr; };
  auto goneLambda = [&](const Ty* closure) // (asked on the threads)
  {
    for (const Decl* p = lambdasGo && closure ? closure->decl : nullptr; p; p = p->parent)
      if (goneBodies.count(p))
        return true;
    return false;
  };
  bool oldCopies = false;
  // The local classes of an overload whose place another one takes (takenOver), or of its last emission, which failed, go too:
  // whatever named it asks for the other one now, and one emitted anew after a later edit is a new copy, whose classes are new.
  if (!takenOver.empty())
  {
    auto typesOf = [&](const Instantiation& i)
    {
      if (const FunctionDecl* body = e.global.madeInstanceBody({i.f, i.args, i.classTy}); body && body->declaresTypes)
      {
        goneBodies.insert(body);
        oldCopies = true;
      }
    };
    std::vector<char> homes(sh.moduleCount, 0);
    for (const auto& [name, item] : takenOver)
    {
      if (auto failed = erroredInstances.find(name); failed != erroredInstances.end())
        typesOf(failed->second);
      if (auto home = sh.definedIn.find(name); home != sh.definedIn.end() && home->second < sh.moduleCount)
        homes[home->second] = 1;
    }
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      if (homes[k])
        for (const Shared::Definition& d : sh.definitions[k])
          if (d.emitted && takenOver.count(d.name))
            typesOf(*d.emitted);
  }
  using GoneDecls = std::unordered_map<const Decl*, bool>; // (each declaration's verdict, once taken)
  auto goneDeclOf = [&](const Decl* d, GoneDecls& known)
  {
    if (!d || goneBodies.empty())
      return false;
    auto [it, isNew] = known.emplace(d, false);
    if (isNew)
      for (const Decl* p = isClosure(d) ? d : d->parent; p; p = p->parent)
        if (goneBodies.count(p))
        {
          it->second = true;
          break;
        }
    return it->second;
  };
  GoneDecls goneDeclIn;
  auto goneDecl = [&](const Decl* d) { return goneDeclOf(d, goneDeclIn); };
  // (and those in a body replaced whose call operators that function's emission did not make, Shared::OwnOperator::unmade: the new body's
  // has its own, mostly of the same name)
  for (const auto& [closure, own] : sh.ownCallOperators)
    lambdasGo = lambdasGo || (own.unmade && goneDecl(closure->decl));
  // An instance made for the closure of a lambda whose writer is emitted again with a new body (`applyTo<closure>`):
  // the old lambda's, which no one calls now; dropped, not emitted again (the new lambda's instance is
  // made by its first use). Not a writer emitted again with the body it had (sameClosures).
  // So is a member function of a class the old body declared, and an instance made for one of its types (`Vector<Category>`):
  // emitted again from the old declarations, they kept their names from the new ones', whose first use found them emitted (until
  // 2026-11-10 a body declaring a class was not incremental; on the way, an edit of a local struct's member function with a line
  // added before it printed what the old member gave, kpp/server_local_struct_member_edited_with_a_line_added).
  // (Every type the instance is made of, each once: the types form a DAG, a lambda nested in holders
  // to any depth; none is cut off, which would keep an instance for a closure that no longer exists.)
  // A lambda written in another one goes with the function that one is written in, whose texts both are among
  // (ClosureWriter::ownedBy). Until 2026-12-23 the writer of the inner one was the outer one's call operator, which is no owner:
  // what was made for the inner closure stayed, in an instance of a template that wraps the lambda it is given (`return [&] {
  // return [callable] { … }; }();`, held by a std::Function), and ran the old lambda once an edit had changed the one given,
  // silently, or codegen was in full for a global made for the old closure (spec
  // kpp/server_lambda_in_a_lambda_of_a_template_follows_the_lambda_given_to_it).
  NameKeySet erroredWriters; // (the errored instances emitted again whose lambdas' closures are new ones: below)
  using OldClosures = std::unordered_map<const Ty*, bool>; // (each type's verdict, once taken)
  std::function<bool(const Ty*, OldClosures&, GoneDecls&)> oldClosureOf = [&](const Ty* t, OldClosures& known, GoneDecls& gone)
  {
    if (!t)
      return false;
    if (auto it = known.find(t); it != known.end())
      return it->second;
    known[t] = false; // (a cycle, if any, holds no old closure through itself)
    bool found = false;
    if (e.isLambda(t))
      if (auto writer = sh.closureWriters.find(e.types.unqualified(t));
          writer != sh.closureWriters.end() && (owners.count(writer->second.ownedBy()) || erroredWriters.count(writer->second.ownedBy())) &&
          !sameClosures.count(writer->second.ownedBy()))
        found = true;
    found = found || goneDeclOf(t->decl, gone) || oldClosureOf(t->inner, known, gone);
    for (const Ty* a : t->args)
      found = found || oldClosureOf(a, known, gone);
    return known[t] = found;
  };
  OldClosures oldClosureIn;
  auto oldClosure = [&](const Ty* t) { return oldClosureOf(t, oldClosureIn, goneDeclIn); };
  // Its name released: the new closure's instance has it, and is asked for by its first use (every
  // emitter's answers forget it too, all at once below: one pass over each emitter's answers, not one
  // per name, which an edit of the game's fmain made 7 s).
  NameKeySet releasedNames;
  auto releaseName = [&](const std::string& name)
  {
    sh.requested.release(name);
    releasedNames.insert(name);
  };
  for (const std::string& name : unreached)
    releaseName(name); // (a later use makes it anew)
  // A program function taken out: its name's claim of a define line goes (Shared::declaredNames), and what each emitter's answers
  // say of it (Emitter::usedFunctions), so that a use of its declaration that stays, emitted now or later, finds no definition,
  // declares it and notes it (Shared::undefinedUses, asked below), as a build from scratch does. (Its definition added again
  // claims the name again with its emission.)
  for (FunctionDecl* f : removed)
    if (e.isProgramFunction(f))
    {
      std::string name = e.functionName(f, {}, nullptr);
      sh.declaredNames.release(name);
      releasedNames.insert(std::move(name));
    }
  for (const auto& [f, was] : renamedProgram)
  {
    sh.declaredNames.release(was);
    releasedNames.insert(was);
  }
  // An instance of a function template the edit took out (BodyGraft's plainFunctionTemplate; the resolver took its instances out of
  // its table): a build from scratch has none, and what called it is walked again and emitted again, asking for what it finds now.
  // It goes as one made for an old closure does, never emitted again from how it was emitted.
  std::unordered_set<const Decl*> removedTemplates;
  for (FunctionDecl* f : removed)
    if (!f->templateParams.empty())
      removedTemplates.insert(f);
  // (and those of one that has another name now: `template<typename T> void put(T value, Level level)`)
  std::unordered_set<const Decl*> renamedTemplates;
  for (const auto& [f, was] : renamed)
    if (was.empty() || !e.isProgramFunction(f))
      renamedTemplates.insert(f);
  removedTemplates.insert(renamedTemplates.begin(), renamedTemplates.end());
  auto ofRemovedTemplate = [&](const Instantiation& inst) { return !removedTemplates.empty() && removedTemplates.count(inst.f) != 0; };
  auto forOldClosure = [&](const Instantiation& inst)
  {
    if (goneDecl(inst.f) || oldClosure(inst.classTy))
      return true;
    for (const auto& pair : inst.args.pairs)
      if (oldClosure(pair.second))
        return true;
    return false;
  };
  // An instance made of a class an edit took out, or of a member of one (what droppedClasses holds that is no instance, nor a
  // replaced body's local type, which goneDecl finds: a class removed, or one moved past the code around it and so taken out
  // and put in again as a new declaration, BodyGraft's removedClasses): a build from scratch has none, and the instance of its
  // name is the new class's, made by its first use (what named the class is walked again and emitted again). So it goes as one
  // made for an old closure does: its definition dropped and its name released, never emitted again from how it was emitted,
  // whose types are the old class's and whose nodes have no places in the new text (graftFunctions remaps the kept ones), and
  // an edit that takes out no class asks nothing more of the definitions (goneClasses empty). Until 2026-12-12
  // `std::Optional<SetupData>(p)`'s constructor, once the struct moved below main, was emitted again for the old constructor of
  // SetupData it had inlined (a removed function, so an edited one), which read its member initializer's literal at a token of
  // the new text, SILENT: the 9 of `k = 9` for the 2 of `p.size * 2`
  // (kpp/server_instance_of_a_struct_moved_below_its_use_is_made_for_the_new_one).
  std::unordered_set<const Decl*> goneClasses(goneArguments.begin(), goneArguments.end());
  for (const Ty* t : droppedClasses)
    if (t && t->decl && t->args.empty() && !goneDecl(t->decl))
      goneClasses.insert(t->decl);
  auto inGoneClass = [&](const Decl* d)
  {
    for (; d; d = d->parent)
      if (goneClasses.count(d))
        return true;
    return false;
  };
  using GoneClassVerdicts = std::unordered_map<const Ty*, bool>; // (each type's, once taken)
  std::function<bool(const Ty*, GoneClassVerdicts&)> madeOfGoneClass = [&](const Ty* t, GoneClassVerdicts& known)
  {
    if (!t)
      return false;
    if (auto it = known.find(t); it != known.end())
      return it->second;
    known[t] = false;
    bool found = inGoneClass(t->decl) || madeOfGoneClass(t->inner, known);
    for (const Ty* a : t->args)
      found = found || madeOfGoneClass(a, known);
    return known[t] = found;
  };
  auto forGoneClassKnown = [&](const Instantiation& inst, GoneClassVerdicts& known)
  {
    if (goneClasses.empty())
      return false;
    if (inGoneClass(inst.f) || madeOfGoneClass(inst.classTy, known))
      return true;
    for (const auto& pair : inst.args.pairs)
      if (madeOfGoneClass(pair.second, known))
        return true;
    return false;
  };
  GoneClassVerdicts goneClassIn;
  auto forGoneClass = [&](const Instantiation& inst) { return forGoneClassKnown(inst, goneClassIn); };
  // A function of a class instance the resolver took out, or one made of such an instance (droppedClasses' instances:
  // `Reader<&A::w>` once an edit of A made `&A::w` a member of the new A, and so `Reader<&A::w>` a new instance of the same
  // name), that would be emitted again (a layout it used changed, a body it inlined was edited, its template's): a build from
  // scratch has none, and a function of the new instance, of the same name, is made by its first use. So it goes as one of a
  // class an edit took out does, its name released, never emitted again from how it was emitted, whose types are the old
  // instance's. One that is not emitted again stays, as a build with errors keeps what was made for the instances it took out
  // (below). Until 2026-12-14 it was emitted again, and in a build with errors (main failed, so it named the new instance
  // nowhere) it named the old instance's type again once its name had gone: the next build named the new instance's type
  // with `.2` after it (--verify-incremental: "what it wrote differs"; found by the edit fuzzer, seed 117; spec
  // kpp/server_instance_of_a_member_pointer_argument_keeps_its_name_after_a_build_with_errors).
  std::unordered_set<const Ty*> goneInstances;
  for (const Ty* t : droppedClasses)
    if (t && !t->args.empty())
      goneInstances.insert(e.types.unqualified(t));
  std::unordered_map<const Ty*, bool> goneInstanceIn;
  std::function<bool(const Ty*)> madeOfGoneInstance = [&](const Ty* t)
  {
    if (!t)
      return false;
    if (auto known = goneInstanceIn.find(t); known != goneInstanceIn.end())
      return known->second;
    goneInstanceIn[t] = false;
    bool found = goneInstances.count(e.types.unqualified(t)) || madeOfGoneInstance(t->inner);
    for (const Ty* a : t->args)
      found = found || madeOfGoneInstance(a);
    return goneInstanceIn[t] = found;
  };
  auto forGoneInstance = [&](const Instantiation& inst)
  {
    if (goneInstances.empty())
      return false;
    if (madeOfGoneInstance(inst.classTy))
      return true;
    for (const auto& pair : inst.args.pairs)
      if (madeOfGoneInstance(pair.second))
        return true;
    return false;
  };
  // But in a build with errors the texts that stay name it, those of the functions made for these instances and the instances' tables, and
  // the instance is asked for again once the function that asked for it is right. So there it is emitted again, as any other function
  // made on demand that such a build keeps, where each declaration that it is made of is one of the program's now: the instance asked for
  // then is the same one. (One made of a declaration that is no more, `&A::w` above, goes; rebuildLLVM asks whether a text that stays
  // names it.) Until 2026-12-30 it went here too, and nothing made it again: `using Prodction = Item;`, a mistyped name, in the same
  // edit as another value of a constant that `Row<Item>::width` reads gave a program that did not link once the name was right
  // ("undefined symbol: Row<Item>::width() const", named by the kept Table<Item>::size, or by the table of a class with virtual
  // functions), or whose module LLVM refused ("use of undefined value"), until the next edit of what names it; spec
  // kpp/server_instance_of_a_function_with_an_error_follows_the_edits_of_that_time.
  const bool failedChecks = !goneInstances.empty() && e.global.hasCheckerErrors();
  auto declaredNow = [](const Decl* d)
  {
    auto among = [&](const Span<Decl*>& list) { return std::find(list.data, list.data + list.count, d) != list.data + list.count; };
    for (; d; d = d->parent)
    {
      const Decl* in = d->parent;
      if (in ? in->kind == NodeKind::FunctionDecl : d->kind == NodeKind::TemplateParamDecl)
        return true; // (a function's local: goneDecl and goneClasses find those that go)
      if (!in ? !d->file || !among(d->file->decls)
              : in->kind == NodeKind::ClassDecl       ? !among(static_cast<const ClassDecl*>(in)->members)
                : in->kind == NodeKind::NamespaceDecl ? !among(static_cast<const NamespaceDecl*>(in)->decls)
                                                      : in->kind != NodeKind::EnumDecl || (!among(static_cast<const EnumDecl*>(in)->members) &&
                                                                                           !among(static_cast<const EnumDecl*>(in)->enumerators)))
        return false;
    }
    return true;
  };
  std::unordered_map<const Ty*, bool> standsIn;
  std::function<bool(const Ty*)> typeStands = [&](const Ty* t)
  {
    if (!t)
      return true;
    if (auto known = standsIn.find(t); known != standsIn.end())
      return known->second;
    standsIn[t] = true;
    bool stands = (e.isLambda(t) || declaredNow(t->decl)) && typeStands(t->inner);
    for (const Ty* a : t->args)
      stands = stands && typeStands(a);
    return standsIn[t] = stands;
  };
  auto goesWithInstance = [&](const Instantiation& inst)
  {
    if (!forGoneInstance(inst))
      return false;
    if (!failedChecks || !typeStands(inst.classTy))
      return true;
    for (const auto& pair : inst.args.pairs)
      if (!typeStands(pair.second))
        return true;
    return false;
  };
  // An instance made for the closure of a lambda whose writer is emitted again for its moved lines alone (the same closure,
  // sameClosures): it owns the instances of the lambda's generic call operator it asked for (`f::__lambda_..._0::operator()<int32>`,
  // asked for by `applyAll<closure>`'s calls), whose lines are the writer's: emitted again with them, as their owner's emission
  // asks for them again (until 2026-11-10 they kept the lines of the build before: a line added above SegmentedUnitAI::isValidEnemy
  // left the debugger at the old line of its lambda's operator()<UniquePtr<SpiderLegSpecification>>).
  // (the lambda by its declaration, written in a function emitted for its moved lines, in a lambda's body there too: the generic
  // lambda SegmentedUnitAI::isValidEnemy's canTargetAnyLeg passes to Util::anyOf)
  // (and by a copy of such a function, at its place: a function whose return type is deduced takes it from its one instance's
  // body, Walker::returnTypeOfCall, which declares the closure of a lambda in its return statement. Until 2026-12-13 only the
  // function's own declaration was looked for: a comment added in `auto lineByLine()` left its transform view's lambda's
  // operator()<int32> at the lines of the build before, --verify-incremental with --debug-info: "what it wrote differs"; spec
  // kpp/server_generic_lambda_in_a_function_of_a_deduced_return_type_has_its_lines_after_an_edit_in_it)
  std::unordered_set<const Decl*> movedBodies;
  std::set<std::pair<const ParsedFile*, uint32_t>> movedPlaces;
  for (FunctionDecl* f : movedLines)
    if (!goneBodies.count(f))
    {
      movedBodies.insert(f);
      movedPlaces.insert({f->file, f->token});
    }
  std::unordered_map<const Decl*, bool> movedDeclIn;
  auto movedDecl = [&](const Decl* d)
  {
    if (!d || movedBodies.empty())
      return false;
    auto [it, isNew] = movedDeclIn.emplace(d, false);
    if (isNew)
      for (const Decl* p = d->parent; p; p = p->parent)
        if (movedBodies.count(p) || (p->kind == NodeKind::FunctionDecl && movedPlaces.count({p->file, p->token})))
        {
          it->second = true;
          break;
        }
    return it->second;
  };
  std::unordered_map<const Ty*, bool> movedClosureIn;
  std::function<bool(const Ty*)> movedClosure = [&](const Ty* t)
  {
    if (!t || movedBodies.empty())
      return false;
    if (auto known = movedClosureIn.find(t); known != movedClosureIn.end())
      return known->second;
    movedClosureIn[t] = false;
    bool found = e.isLambda(t) && movedDecl(t->decl);
    found = found || movedClosure(t->inner);
    for (const Ty* a : t->args)
      found = found || movedClosure(a);
    return movedClosureIn[t] = found;
  };
  auto forMovedClosure = [&](const Instantiation& inst)
  {
    if (movedBodies.empty())
      return false;
    if (movedClosure(inst.classTy))
      return true;
    for (const auto& pair : inst.args.pairs)
      if (movedClosure(pair.second))
        return true;
    return false;
  };
  // What a definition's instance is made of that a function's body declares (a lambda's closure, a local class or enumeration, a
  // function of one: the functions whose bodies declare them, and whether one is a lambda's closure), kept on it
  // (Shared::Definition::Asked): only such an instance can be one made for an old closure or a moved one (forOldClosure,
  // forMovedClosure), and an old closure's only once one of those functions is a gone body or a lambda's writer is emitted again
  // (oldWriters, below). (Every type the instance is made of, each once, as oldClosure walks them.)
  auto madeOfLocals = [&](const Shared::Definition& d)
  {
    if (d.asked.madeOfLocals < 0)
    {
      const Instantiation& inst = *d.emitted;
      std::vector<const Decl*>& scopes = d.localScopes;
      auto scopesOf = [&](const Decl* decl)
      {
        const size_t before = scopes.size();
        for (const Decl* p = decl ? decl->parent : nullptr; p; p = p->parent)
          if (p->kind == NodeKind::FunctionDecl)
            scopes.push_back(p);
        if (scopes.size() == before && isClosure(decl))
          scopes.push_back(decl); // (a lambda written in no function goes with what it is the default of, lambdasGo)
      };
      std::vector<const Ty*> seen, stack{inst.classTy};
      std::unordered_set<const Ty*> seenMany; // (past 32 types: a linear search before)
      auto first = [&](const Ty* t)
      {
        if (seen.size() == 32)
          return seenMany.insert(t).second;
        if (std::find(seen.begin(), seen.end(), t) != seen.end())
          return false;
        seen.push_back(t);
        if (seen.size() == 32)
          seenMany.insert(seen.begin(), seen.end());
        return true;
      };
      for (const auto& pair : inst.args.pairs)
        stack.push_back(pair.second);
      while (!stack.empty())
      {
        const Ty* t = stack.back();
        stack.pop_back();
        if (!t || !first(t))
          continue;
        d.asked.hasLambda = d.asked.hasLambda || Emitter::isLambda(t);
        scopesOf(t->decl);
        stack.push_back(t->inner);
        stack.insert(stack.end(), t->args.begin(), t->args.end());
      }
      scopesOf(inst.f);
      std::sort(scopes.begin(), scopes.end());
      scopes.erase(std::unique(scopes.begin(), scopes.end()), scopes.end());
      scopes.shrink_to_fit();
      d.asked.madeOfLocals = d.asked.hasLambda || !scopes.empty();
    }
    return d.asked.madeOfLocals != 0;
  };
  auto goneIn = [&](const Shared::Definition& d)
  {
    for (const Decl* s : d.localScopes)
      if (goneBodies.count(s))
        return true;
    return false;
  };
  // Whether a lambda's writer is among the owners (its texts go, its body is emitted again; not one emitted again with the body it
  // had, sameClosures): until one is, no instance made for a lambda's closure is made for an old one (forOldClosure). The writers
  // by their names' hashes (ClosureWriter::ownerHash); each owner the definitions' pass adds is tested against them.
  std::vector<size_t> writerHashes;
  for (const auto* entry : entriesWhere(sh.closureWriters, [](auto& entry)
       {
         ClosureWriter& writer = entry.second;
         if (!writer.ownerHashed && !writer.ownedBy().empty())
         {
           writer.ownerHash = std::hash<std::string>()(writer.ownedBy());
           writer.ownerHashed = true;
         }
         return !writer.ownedBy().empty();
       }))
    writerHashes.push_back(entry->second.ownerHash);
  size_t writersAsked = 0; // (sorted once an edit asks often: a small one asks of a few)
  auto writesLambdas = [&](const std::string& name)
  {
    if (sameClosures.count(name))
      return false;
    const size_t hash = std::hash<std::string>()(name);
    if (++writersAsked == 64)
      std::sort(writerHashes.begin(), writerHashes.end());
    return writersAsked >= 64 ? std::binary_search(writerHashes.begin(), writerHashes.end(), hash)
                              : std::find(writerHashes.begin(), writerHashes.end(), hash) != writerHashes.end();
  };
  bool oldWriters = std::any_of(owners.names.begin(), owners.names.end(), writesLambdas);
  // The classes of the members dropped for an old closure whose layouts are polymorphic: a vtable, in the modules that used it,
  // names those members (checked below: a layout kept is a vtable no one asks for its members again). Only a member that can be
  // a slot: collectVtables (Layout.cpp) makes none of a static member function, a constructor or a member function template's
  // instance, so no vtable names one, and it goes as any other class's member does. Until 2026-12-19 an instance of a member
  // template made for a closure declined: every edit of a game test that passes a lambda to TestScenario::updateUntil
  // generated the program in full, about 2.5 s on 32 threads in each check the language server ran while one typed (issue
  // #523; spec kpp/server_function_passing_its_lambda_to_a_member_template_of_a_polymorphic_class_edited_is_incremental).
  std::vector<std::pair<const Ty*, std::string>> polymorphicDropped;
  auto mayBeSlot = [](const FunctionDecl* f) { return !f || (!(f->flags & (DF_Static | DF_Constructor)) && f->templateParams.empty()); };
  // An instance whose own body is the edited one (its template's): emitted again below, or gone when its body is trivial now
  // (madeTrivial).
  std::vector<const Shared::Definition*> editedInstances;
  bool aged = false; // (a writer whose lambdas' closures are new ones added to the owners: see below)
  std::unordered_set<const void*> editedCode(edited.begin(), edited.end());
  editedCode.insert(rechecked.begin(), rechecked.end());
  const uint64_t editedBits = Shared::listBits(editedCode);
  // The edited functions that a build from scratch places into their callers now (trivialDefinition), by their names: what calls
  // one, itself or in a lambda it writes, is emitted again, to hold its body (placedIn). (The server passes the program functions
  // that read an edited function's name. Until 2026-12-24 an instance of a template, a constant's call operator and a global's
  // constructor kept their calls: the program the same, its code not a build from scratch's; spec
  // kpp/server_function_made_trivial_is_placed_into_the_instances_that_call_it. Constructors and conversion functions, whose
  // readers name them nowhere: madeTrivial, below.)
  std::vector<std::string> placedNow;
  for (const std::vector<FunctionDecl*>* list : {&replaced, &changedBodies})
    for (FunctionDecl* f : *list)
    {
      if ((f->flags & (DF_Constructor | DF_Destructor)) || f->name.empty() || f->name.last().special == 3 || !e.isProgramFunction(f))
        continue;
      try
      {
        // (one that takes and gives scalars alone, which asks for no class's layout: those that changed go only below)
        const Ty* type = e.declType(f);
        Decl* cls = e.global.owningClass(f);
        if (type && type->kind == TyKind::Function && type->inner && (type->inner->kind == TyKind::Void || e.inlineScalar(type->inner)) &&
            std::all_of(type->args.begin(), type->args.end(), [&](const Ty* t) { return e.inlineScalar(t); }) &&
            e.trivialDefinition(f, {}, cls && cls->kind == NodeKind::ClassDecl ? e.canonicalClass(e.types.classType(cls, {}), f) : nullptr))
          placedNow.push_back(e.functionName(f, {}, nullptr));
      }
      catch (Emitter::Unsupported&)
      {
        // (an error of its own, which its emission reports)
      }
    }
  auto definitionsNaming = [&](const std::vector<std::string>& functions) // (their places by module)
  {
    NameViewKeySet names;
    NameFilter like(functions.size());
    for (const std::string& name : functions)
    {
      names.insert(name);
      like.add(name);
    }
    return definitionsWhere([&](const Shared::Definition& d)
    {
      bool found = false;
      d.names.eachLike(like, [&](size_t at, size_t length) { found = found || names.count(std::string_view(d.text).substr(at, length)) != 0; });
      return found;
    });
  };
  HashedNames placedIn;
  if (!placedNow.empty())
  {
    const std::vector<std::vector<uint32_t>> calling = definitionsNaming(placedNow);
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      for (uint32_t i : calling[k])
        placedIn.insert(sh.definitions[k][i].owner);
  }
  auto holdsEdited = [&](const Shared::Definition& d)
  {
    return placedIn.holdsOwnerOf(d) ||
           ((d.inlinedBits & editedBits) != 0 && std::any_of(d.inlined.begin(), d.inlined.end(), [&](const void* body) { return editedCode.count(body) != 0; }));
  };
  // The places by module of the definitions, none of an owner's, that the pass may emit again or drop whatever owners it adds
  // (asked), and of those made of a lambda's closure (ofLambdas), which it asks about from where a writer of lambdas is among the
  // owners (oldWriters).
  // And those with no record of their emission that may use a dropped layout (unrecorded: asked once the pass is through).
  std::vector<std::vector<uint32_t>> asked(sh.moduleCount), ofLambdas(sh.moduleCount), unrecorded(sh.moduleCount);
  onParts(sh.moduleCount, [&](size_t k)
  {
    GoneClassVerdicts goneClassKnown;
    for (uint32_t i = 0; i < sh.definitions[k].size(); ++i)
    {
      const Shared::Definition& d = sh.definitions[k][i];
      if (owners.holdsOwnerOf(d))
        continue;
      const bool local = d.emitted && madeOfLocals(d);
      const bool laidOut = layoutsGo && std::any_of(d.layouts.begin(), d.layouts.end(), mayBeDropped); // (usesDropped, or perhaps)
      if (!d.emitted && laidOut)
        unrecorded[k].push_back(i);
      if (!d.emitted ? ((d.closure || d.owner == d.name) && (laidOut || holdsEdited(d))) || goneLambda(d.closure)
                     : laidOut || holdsEdited(d) || instanceOfEdited(d) || forGoneClassKnown(*d.emitted, goneClassKnown) || ofRemovedTemplate(*d.emitted) || (local && goneIn(d)) ||
                         (local && d.asked.hasLambda && !movedBodies.empty()) || positionsMovedIn.holdsOwnerOf(d))
        asked[k].push_back(i);
      if (local && d.asked.hasLambda)
        ofLambdas[k].push_back(i);
    }
  });
  auto firstFrom = [](const std::vector<uint32_t>& places, size_t from)
  {
    auto it = std::lower_bound(places.begin(), places.end(), from);
    return it == places.end() ? SIZE_MAX : size_t(*it);
  };
  // A call operator a constant made (Emitter::emitOwnCallOperator) and a global's constructor (Shared::globalInits, the
  // owner of the lambdas its initializer writes), each its own owner with no record of an emission: emitted again on its
  // own (the operator as the definitions go below, the constructor with the globals emitted again, its lambdas' closures the
  // types they were).
  auto alone = [&](const Shared::Definition& d)
  {
    if (d.closure && sh.ownCallOperators.count(d.closure))
    {
      owners.insert(d.owner);
      if (!newClosures.count(d.owner))
        sameClosures.insert(d.owner);
      else
        oldWriters = aged = true;
    }
    else if (auto g = sh.globalInits.find(d.name); g != sh.globalInits.end() && d.owner == d.name)
    {
      owners.insert(d.name);
      // (A static member of a class template's instance is made anew, as one of constant data is above: it may be constant data now.
      // Until 2026-12-30 it stayed built at the program's start once the error of a function that its initializer calls was
      // corrected, where a build from scratch computes it: `static inline i32 total = sumOf(4);`, spec
      // kpp/server_static_member_of_an_instance_is_constant_again_once_an_error_is_corrected.)
      if (g->second.classTy && !g->second.perThread && !usesDropped(d) && !writesLambdas(d.name))
      {
        memberGoes(g->second.name, g->second.v, g->second.classTy);
        return;
      }
      globalsAgain.push_back(g->second);
      if (sameInitializer(g->second) && !newClosures.count(d.name))
        sameClosures.insert(d.name);
      else if (writesLambdas(d.name))
        oldWriters = aged = true;
    }
  };
  for (unsigned k = 0; k < sh.moduleCount; ++k)
    for (size_t i = 0; (i = std::min(firstFrom(asked[k], i), oldWriters ? firstFrom(ofLambdas[k], i) : SIZE_MAX)) != SIZE_MAX; ++i)
    {
      const Shared::Definition& d = sh.definitions[k][i];
      if (!d.emitted)
      {
        // (when a layout it used changed or a body it inlined was edited; a call operator that a constant made goes with its lambda)
        if (goneLambda(d.closure) && sh.ownCallOperators.count(d.closure))
          owners.insert(d.owner);
        else if (!owners.holdsOwnerOf(d) && ((layoutsGo && usesDropped(d)) || holdsEdited(d)))
          alone(d);
        continue;
      }
      if (owners.holdsOwnerOf(d))
        continue;
      bool local = madeOfLocals(d);
      bool forOld = (local && ((oldWriters && d.asked.hasLambda) || goneIn(d)) && forOldClosure(*d.emitted)) || forGoneClass(*d.emitted) ||
                    ofRemovedTemplate(*d.emitted);
      bool inlinesEdited = holdsEdited(d);
      bool layoutDropped = layoutsGo && usesDropped(d);
      bool again = forOld || inlinesEdited || instanceOfEdited(d) || layoutDropped || (local && d.asked.hasLambda && forMovedClosure(*d.emitted)) ||
                   positionsMovedIn.holdsOwnerOf(d);
      forOld = forOld || (again && goesWithInstance(*d.emitted)); // (dropped, not emitted again: see forGoneInstance)
      if (again)
      {
        // Its own definition, emitted again with the body it had (a layout it used changed, a body it inlined was edited, a
        // position it holds moved, an instance made for a moved closure): its lambdas' closures are the types they were, as a reader
        // of an edited name's (sameClosures), so what was made for them stays. Until 2026-12-07 such a writer turned them old in the
        // middle of this pass: the instances made for them that the pass had gone by stayed, those after it went with the layouts
        // made of them, and a kept one called one that nothing made again (clang: `use of undefined value`) or used a layout that
        // nothing laid out again (OpenTTD's UpdateCompanyRatingAndValue, which reads Vehicle: its kept `std::ranges::minmax` over a
        // TransformView of its lambda, a debug type declared only).
        if (owners.insert(d.owner).second)
        {
          if (d.owner == d.name && !forOld && (!instanceOfEdited(d) || !copiedAnew(*d.emitted)) && !newClosures.count(d.owner))
            sameClosures.insert(d.owner);
          else if (writesLambdas(d.owner))
            oldWriters = aged = true;
        }
        bool ownBodyEdited = false;
        if (!forOld && !inlinesEdited && !layoutDropped && ownsItself(d) && (!d.emitted->args.empty() || d.emitted->classTy))
        {
          const FunctionDecl* written = writtenOf(d);
          ownBodyEdited = edited.count(written) != 0 || edited.count(d.emitted->f) != 0;
        }
        if (ownBodyEdited)
          editedInstances.push_back(&d);
        else if (!forOld)
          holding[d.emitted->depth].push_back(*d.emitted);
        else
        {
          releaseName(d.name);
          if (goesWithInstance(*d.emitted))
            session.wentWithInstance.insert(d.name);
          if (const StructInfo* info = d.emitted->classTy ? layoutFor(d.emitted->classTy) : nullptr; info && info->polymorphic && mayBeSlot(d.emitted->f))
            polymorphicDropped.push_back({e.types.unqualified(d.emitted->classTy), d.name});
        }
      }
    }
  // A writer whose lambdas' closures are new ones (an owner not emitted with the body it had) makes old the closures of the
  // instances the pass went by before it was an owner: their verdict (forOldClosure, kept per type in oldClosureIn) is taken
  // again with the owners the pass ended with, and those made for an old closure go as the pass's own do, until no such
  // writer is added: the same verdict for each instance, whatever the order of the definitions. (Only an instance made of a
  // lambda's closure can be one: madeOfLocals, taken by the pass.)
  auto ofAgedWriters = [&]
  {
    while (aged)
    {
      aged = false;
      oldClosureIn.clear();
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (const Shared::Definition& d : sh.definitions[k])
        {
          if (!d.emitted || d.asked.madeOfLocals <= 0 || !d.asked.hasLambda || owners.holdsOwnerOf(d) || !forOldClosure(*d.emitted))
            continue;
          if (owners.insert(d.owner).second && writesLambdas(d.owner))
            aged = true;
          releaseName(d.name);
          if (const StructInfo* info = d.emitted->classTy ? layoutFor(d.emitted->classTy) : nullptr; info && info->polymorphic && mayBeSlot(d.emitted->f))
            polymorphicDropped.push_back({e.types.unqualified(d.emitted->classTy), d.name});
        }
    }
  };
  ofAgedWriters();
  std::set<std::string> madeForLayouts; // (the constant globals made again with the new layouts)
  if (layoutsGo)
  {
    // A function that used a dropped layout without a record of how it was emitted cannot be emitted
    // again: declined.
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      for (uint32_t i : unrecorded[k])
        if (const Shared::Definition& d = sh.definitions[k][i]; !owners.holdsOwnerOf(d) && usesDropped(d))
        {
          out.declined = "a changed layout that " + d.name + " used, with no record of its emission";
          return out;
        }
    // The constant globals whose evaluation measured one of them (a size, an alignment, a member's offset:
    // Shared::ConstantGlobal::layouts), with the dropped layouts each measured, by their keys: found while the layouts are there.
    std::map<std::string, std::vector<const Ty*>> measuredDropped;
    {
      std::unordered_map<const StructInfo*, const Ty*> keyOf;
      for (const Ty* key : droppedKeys)
        keyOf.emplace(&sh.structs[key], key);
      for (const auto& [name, c] : sh.constantGlobals)
        for (const Ty* t : c.layouts)
          if (auto it = keyOf.find(layoutFor(t)); it != keyOf.end())
            measuredDropped[name].push_back(it->second);
          else if (Emitter::isLambda(laidOutType(t)) && isDropped(t))
            measuredDropped[name].push_back(laidOutType(t));
      for (const auto& [name, keys] : globalsNaming)
        if (sh.constantGlobals.count(name))
          measuredDropped[name].insert(measuredDropped[name].end(), keys.begin(), keys.end());
    }
    // The layouts go, with every answer computed from them (each emitter's and the published ones).
    forgetSpellings(droppedLayouts);
    for (const Ty* key : droppedKeys)
    {
      const StructInfo& info = sh.structs[key];
      heldBefore.insert(heldBefore.end(), info.fieldTypes.begin(), info.fieldTypes.end());
      heldBefore.insert(heldBefore.end(), info.memberTypes.begin(), info.memberTypes.end());
      if (info.complete)
        --sh.result.structs; // (counted again when laid out again: the count is a build from scratch's)
      sh.typeLinesGone.insert(info.name); // (till its new line takes the old one's place, below or in the build that corrects an error)
      sh.takeOutLayout(key);
    }
    // Their helpers are made again for who asks from here on: a class laid out for a global below or for trivialNow asks for the
    // destructor its table names. The old texts go with the definitions (dropDestructorHelper). (Until 2026-12-23 the names were
    // released there, so that such a class got none: "which nothing made again", codegen in full.)
    for (size_t i = helpersBefore; i < droppedHelpers.size(); ++i)
      if (sh.definedIn.count(droppedHelpers[i]))
        forgetHelper(droppedHelpers[i]);
    // So do those of the closures (droppedCaptures), laid out again by who asks from here on. (Their writers' records stay: the lambdas
    // are the ones they were. Those of an edited function's lambdas go below, droppedClosures.)
    onEachEmitter([&](Emitter& em)
    {
      em.forgetLayoutAnswers();
      for (const Ty* t : droppedCaptures)
        em.forgetClosure(t);
    });
    for (const Ty* t : droppedCaptures)
    {
      sh.finalClosures.erase(t);
      if (auto kept = sh.closures.find(t); kept != sh.closures.end())
      {
        sh.typeLinesGone.insert(kept->second.structName); // (what it holds may be of another type: its new line takes the old one's place)
        sh.closures.erase(kept);
      }
    }
    sh.finalLayouts.clear();
    sh.finalSizes.clear();
    sh.finalDestruction.clear();
    // Those globals' data made again with the new layouts (each laid out first, its type line one of this build's, as below):
    // kept when it is the same, the definition whose value alone changed taking the kept one's place (constantLines), else
    // codegen in full. Until 2026-12-12 they kept the layouts they had measured before: `constexpr usize holderSize =
    // sizeof(Holder);` the size Holder had before a data member was added, silently
    // (kpp/server_constant_global_of_a_class_size_follows_its_layout).
    for (const auto& [name, keys] : measuredDropped)
    {
      if (const Shared::ConstantGlobal& c = sh.constantGlobals.at(name); c.classTy)
        memberGoes(name, c.v, c.classTy);
      if (globalsGoing.count(name))
        continue;
      for (const Ty* key : keys)
        if (!Emitter::isLambda(key) && !sh.structs.count(key))
          try
          {
            e.structFor(key, key->decl);
          }
          catch (Emitter::Unsupported&)
          {
          }
      if (!constantStands(sh.constantGlobals.at(name).v))
      {
        out.declined = "the constant global " + name + " measured a changed layout, and its value is not the one kept";
        return out;
      }
      madeForLayouts.insert(name);
    }
    // The other globals of their types are built at startup: the constructor used the layout and is emitted again, and the
    // definition, zeros until it runs, stays when the class has the zeros and the alignment it had. (One that is constant data
    // now is codegen in full where the constructor is emitted: constantNow.) So does that of one whose own alignment, written
    // `alignas(sizeof(Item))`, may have measured one of them; a static member of an instance is made anew then.
    for (const auto& [function, g] : sh.globalInits)
      if (g.classTy && ((g.v && g.v->alignment) || (g.definition && g.definition->alignment)))
        memberGoes(g.name, g.v, g.classTy);
      else if (auto naming = globalsNaming.find(g.name);
          (naming != globalsNaming.end() || (g.v && g.v->alignment) || (g.definition && g.definition->alignment)) &&
          !sh.constantGlobals.count(g.name) && !g.classTy && !globalsGoing.count(g.name))
      {
        bool stands = false;
        try
        {
          if (naming != globalsNaming.end())
            for (const Ty* key : naming->second)
              if (!sh.structs.count(key))
                e.structFor(key, key->decl);
          const Ty* st = e.types.stripRef(g.t);
          VariableDecl* def = g.definition ? g.definition : e.variableDefinition(g.v);
          const std::string line = g.name + " = linkonce_odr " + (g.perThread ? "thread_local " : "") + "global " + e.llType(st, g.at) + " " +
                                   e.zeroImage(st, g.at) + ", comdat" + e.alignSuffix(st, e.variableAlignment(def, st, def, g.at), g.at);
          for (size_t at = sh.decls.text.find(line); at != std::string::npos && !stands; at = sh.decls.text.find(line, at + 1))
          {
            std::string_view after = std::string_view(sh.decls.text).substr(at + line.size(), 7);
            stands = (at == 0 || sh.decls.text[at - 1] == '\n') && (after.starts_with("\n") || after.starts_with(", !dbg ") || after.starts_with(" !dbg "));
          }
        }
        catch (Emitter::Unsupported&)
        {
        }
        if (!stands)
        {
          out.declined = "the global " + g.name + ", of a changed layout, has another definition now";
          return out;
        }
      }
  }
  if (layoutsChange && (!remakeChangedConstants() || !remakeRanEdited(madeForLayouts)))
    return out;
  // (the classes that the last build could not lay out are laid out again with the changed ones, for their tables)
  for (const KeptTables& t : keptTables)
    if (std::find(droppedKeys.begin(), droppedKeys.end(), t.key) == droppedKeys.end())
      droppedKeys.push_back(t.key);
  // An edited function that a build from scratch inlines into every caller now (trivialDefinition, trivialConstructor): the kept
  // code that calls it is emitted again, to inline it (a constructor's callers name its class, not it, so its walk's readers are
  // not they; one that inlined it before does not name it), and an instance of an edited template goes, its name released, unless
  // code that cannot be emitted again names it (a caller's emission asks for it again where the caller still calls it, an address
  // taken). Until 2026-11-10 identity gaps: a kept caller still called a constructor made trivial, and a template's instance made
  // trivial stayed defined beside the calls that inlined it (the program the same, its code not a build from scratch's). (Until
  // 2026-12-22 also where a constant's evaluation had run the constructor before, which is noted as an inlined body is; spec
  // kpp/server_constants_follow_a_constructor_put_in_or_taken_out.)
  {
    struct MadeTrivial
    {
      std::string name;
      const Shared::Definition* instance; // (null: a program function, which is defined in any case)
      bool kept = false;                  // named where it cannot be emitted again: emitted again itself, as before
    };
    std::vector<MadeTrivial> madeTrivial;
    auto trivialNow = [&](FunctionDecl* f, const TemplateArgs& args, const Ty* classTy)
    {
      try
      {
        if (f->flags & DF_Constructor)
          return classTy && e.trivialConstructor(f, args, classTy, f) != nullptr;
        return e.trivialDefinition(f, args, classTy) != nullptr;
      }
      catch (Emitter::Unsupported&)
      {
        return false;
      }
    };
    // (the ones whose walk read a change too, and conversion functions, which no name calls either. Until 2026-12-23 only edited
    // constructors: a call stayed where a build from scratch has the body, once a conversion function's was short, or the error of a
    // name that a constructor reads was corrected.)
    std::vector<FunctionDecl*> calledByNoName;
    for (const std::vector<FunctionDecl*>* list : {&replaced, &changedBodies})
      for (FunctionDecl* f : *list)
        if (((f->flags & DF_Constructor) || (!f->name.empty() && f->name.last().special == 3)) && e.isProgramFunction(f))
          calledByNoName.push_back(f);
    std::sort(calledByNoName.begin(), calledByNoName.end());
    calledByNoName.erase(std::unique(calledByNoName.begin(), calledByNoName.end()), calledByNoName.end());
    for (FunctionDecl* f : calledByNoName)
      if (Decl* cls = e.global.owningClass(f); cls && cls->kind == NodeKind::ClassDecl && cls->templateParams.empty())
        if (const Ty* classTy = e.canonicalClass(e.types.classType(cls, {}), f); trivialNow(f, {}, classTy))
          madeTrivial.push_back({e.functionName(f, {}, nullptr), nullptr});
    // The instances whose emission raised the last build's errors (an error typed into a template's body, kovarex 2026-11-20:
    // the game's LuaHelper::pushContainer): no definition of theirs is kept to emit again, so each that a text which stays names is
    // emitted from how it was emitted then, at its depth (erroredHeld, once the texts that stay are known). One for an old lambda's
    // closure goes (its writer's new body makes what it needs).
    auto editedAgain = [&](const Instantiation& inst) // (its template, or its own walk done again)
    {
      Decl* defined = e.global.definitionOf(inst.f, inst.args);
      return editedOrRechecked.count(defined && defined->kind == NodeKind::FunctionDecl ? defined : inst.f) != 0 || editedOrRechecked.count(inst.f) != 0;
    };
    // (The closures of the lambdas in one emitted again with the body it had are the types they were, as those of the functions of the
    // definitions' pass are, whatever the names' order. Until 2026-12-23 they counted as an old lambda's: an instance made for one that
    // had failed too was released, and nothing asked for it again where a kept text named it, "use of undefined value", until the next
    // edit; spec kpp/server_instance_for_a_lambda_failed_with_its_writer_is_made_again.)
    for (const auto& [name, inst] : erroredInstances)
      if ((editedAgain(inst) && copiedAnew(inst)) || newClosures.count(name))
        erroredWriters.insert(name);
      else if (!owners.count(name))
        sameClosures.insert(name);
    oldClosureIn.clear();
    for (auto& [name, inst] : erroredInstances)
    {
      const bool templateGone = std::find(removed.begin(), removed.end(), inst.f) != removed.end() || renamedTemplates.count(inst.f) || goneDecl(inst.f);
      if (!templateGone && (forGoneClass(inst) || goesWithInstance(inst) || forOldClosure(inst)))
      {
        releaseName(name); // (made for the new class, or the new lambda, by its first use)
        if (goesWithInstance(inst))
          session.wentWithInstance.insert(name);
        continue;
      }
      if (!owners.insert(name).second)
        continue;
      const char* refused = templateGone                                                                             ? "of a template removed (or declared in a replaced body)"
                            : !(inst.f->flags & DF_Virtual) && trivialNow(inst.f, inst.args, inst.classTy) ? "trivial now"
                                                                                                                      : nullptr;
      erroredHeld.push_back({&name, &inst, refused, !templateGone && !editedAgain(inst) && !layoutErrorsBefore.count(name)});
    }
    for (const Shared::Definition* d : editedInstances)
      if (!(d->emitted->f->flags & DF_Virtual) && trivialNow(d->emitted->f, d->emitted->args, d->emitted->classTy))
        madeTrivial.push_back({d->name, d});
      else
        holding[d->emitted->depth].push_back(*d->emitted);
    if (!madeTrivial.empty())
    {
      NameViewKeyMap<size_t> byName;
      std::vector<std::string> names;
      for (size_t i = 0; i < madeTrivial.size(); ++i)
      {
        byName.emplace(madeTrivial[i].name, i);
        names.push_back(madeTrivial[i].name);
      }
      const std::vector<std::vector<uint32_t>> naming = definitionsNaming(names);
      HashedNames callers;
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (uint32_t i : naming[k])
          if (const Shared::Definition& d = sh.definitions[k][i]; !owners.holdsOwnerOf(d))
            callers.insert(d.owner);
      // What calls one, itself or in a lambda it writes, is emitted again whole with the body it had, its lambdas' closures the types
      // they were, as in the definitions' pass. Until 2026-12-24 the closures counted as an old lambda's: what was made for one went,
      // and a kept text that named it was refused ("use of undefined value"); and a call in a lambda, in a constant's call operator or
      // in a global's constructor stayed: the program the same, its code not a build from scratch's. Spec
      // kpp/server_constructor_or_conversion_made_trivial_is_placed_into_lambdas_too.
      const std::vector<std::vector<uint32_t>> calling =
        definitionsWhere([&](const Shared::Definition& d) { return callers.holdsOwnerOf(d) && (d.emitted || d.closure || d.owner == d.name); });
      for (const bool own : {true, false}) // (the function's own definition says how it was emitted; without a record, its lambda's)
        for (unsigned k = 0; k < sh.moduleCount; ++k)
          for (uint32_t i : calling[k])
          {
            const Shared::Definition& d = sh.definitions[k][i];
            if ((d.owner == d.name) != own || owners.holdsOwnerOf(d))
              continue;
            if (!d.emitted)
            {
              alone(d);
              continue;
            }
            owners.insert(d.owner);
            if (!newClosures.count(d.owner))
              sameClosures.insert(d.owner);
            else if (writesLambdas(d.owner))
              oldWriters = aged = true;
            holding[d.emitted->depth].push_back(*d.emitted);
          }
      ofAgedWriters();
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (uint32_t i : naming[k])
          if (const Shared::Definition& d = sh.definitions[k][i]; !owners.holdsOwnerOf(d))
            for (auto [at, length] : d.names)
              if (auto it = byName.find(std::string_view(d.text).substr(at, length)); it != byName.end())
                madeTrivial[it->second].kept = true;
      // (a text that is no function's names it otherwise than in a declaration: a vtable, a static local's or a global's
      // initializer)
      auto namedIn = [](std::string_view text, std::string_view name)
      {
        for (size_t at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1))
        {
          size_t line = text.rfind('\n', at);
          line = line == std::string_view::npos ? 0 : line + 1;
          if (text.substr(line, 8) != "declare ")
            return true;
        }
        return false;
      };
      for (MadeTrivial& m : madeTrivial)
        if (m.instance && !m.kept)
        {
          m.kept = namedIn(sh.shared.text, m.name) || namedIn(sh.decls.text, m.name);
          for (unsigned k = 0; !m.kept && k < sh.moduleCount; ++k)
          {
            m.kept = namedIn(sh.moduleDecls[k].text, m.name);
            for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
              m.kept = m.kept || namedIn(o.text, m.name);
          }
        }
      for (const MadeTrivial& m : madeTrivial)
        if (m.instance && m.kept)
          holding[m.instance->emitted->depth].push_back(*m.instance->emitted);
        else if (m.instance)
          releaseName(m.name);
    }
  }
  // Per module, the texts dropped (sorted) and how many definitions and owned entries stayed: the
  // ones emitted now follow those, and a module whose new texts are the dropped ones again (an
  // edited function's callers, emitted again for what they inline, mostly are) is not assembled again.
  struct Dropped
  {
    std::vector<std::string> definitions, owned;
    size_t keptDefinitions = 0, keptOwned = 0;
  };
  std::vector<Dropped> dropped(sh.moduleCount);
  HashedNames droppedNames;
  std::vector<const Ty*> droppedUses; // the layouts the dropped definitions used (unusedLayouts, below)
  std::vector<const Ty*> usesLost;    // (those that a definition of none of the class's own member functions used: lostLayouts, below)
  std::vector<uint64_t> droppedDebugTypes; // --debug-info: the debug types they named, by key (debugNamed, below)
  size_t droppedFunctions = 0;
  // The call operators emitted on demand whose writer is emitted again: emitted again on their own
  // (the writer may never make their closure itself).
  NameKeySet removedNames;
  for (FunctionDecl* f : removed)
    removedNames.insert(e.functionName(f, {}, nullptr));
  for (const auto& [f, was] : renamedProgram)
    removedNames.insert(was); // (emitted again under its new name, with them)
  removedNames.insert(unreached.begin(), unreached.end()); // (gone for good too: their lambdas' operators with them)
  struct Operator
  {
    std::string name;
    const Ty* closure;
    const Ty* callType;
  };
  std::vector<Operator> operators;
  // The call operators a constant made (Shared::ownCallOperators) whose definitions go: emitted again on their own, as they were
  // made, their closures the types they were.
  std::vector<const Ty*> ownOperators;
  std::unordered_set<const Ty*> ownOperatorClosures;
  // The functions the dropped texts name that are defined and no program function: one of them made on demand may have lost its
  // last naming (a call the edit took out), which the texts emitted now say (unreachedOnDemand, once they are).
  NameKeySet lost;
  // And the global constants made on demand that they name, a static member of a class template's instance, a variable
  // template's object or a constant of the program: asked about as those are (globalsUnchecked, below).
  std::set<std::string, std::less<>> lostGlobals;
  std::optional<NameKeyMap<const Ty*>> ownOperatorNames; // (those operators' closures by the operators' names, once one is asked for)
  auto ownOperatorOf = [&](std::string_view name) -> const Ty*
  {
    if (sh.ownCallOperators.empty() || name.find("operator()") == std::string_view::npos)
      return nullptr;
    if (!ownOperatorNames)
    {
      ownOperatorNames.emplace();
      for (const auto& [closure, instance] : sh.ownCallOperators)
        if (auto info = sh.closures.find(closure); info != sh.closures.end())
          ownOperatorNames->emplace(info->second.functionName, closure);
    }
    auto it = ownOperatorNames->find(name);
    return it == ownOperatorNames->end() ? nullptr : it->second;
  };
  auto onDemand = [&](std::string_view name)
  {
    const auto constant = sh.constantGlobals.find(name);
    return (constant != sh.constantGlobals.end() && constant->second.onDemand) || sh.builtOnDemand.find(name) != sh.builtOnDemand.end();
  };
  auto noteLost = [&](std::string_view name, const std::string& own)
  {
    if (name == own || sh.programOwned(name))
      return;
    if (sh.definedIn.count(name))
    {
      if (!lost.count(name))
        lost.insert(std::string(name));
      // (the operator of an instance's lambda that a constant held: that constant alone may have asked for the instance)
      if (auto writer = sh.constantOperators.find(name); writer != sh.constantOperators.end())
        lost.insert(writer->second);
    }
    else if (name.starts_with("@\"") &&
             (sh.instanceGlobals.count(name) || sh.variableObjects.find(name) != sh.variableObjects.end() || onDemand(name)))
      lostGlobals.insert(std::string(name));
  };
  // (the rebuild that drops what the one before it left unreached: whether it drops more than those and what they own)
  NameKeySet unreachedNames(unreached.begin(), unreached.end());
  for (const auto& [name, item] : takenOver)
    unreachedNames.erase(name); // (its text was reached, and what that named may be named no more)
  bool droppedBeyond = false;
  oldClosureIn.clear(); // (the verdicts with the owners as they are now: the made-trivial callers' above too)
  // The functions that build and destroy a static member of a class template's instance made for an old closure, for a
  // class an edit took out or for an instance the resolver took out (a build with errors leaves that one to the first without:
  // Shared::globalsUnchecked), and those that alone still named their member (the rebuild before this one: startupsUnnamed):
  // each its own owner, with no record of an emission. The member itself goes below (globalsGone), and a first use of it makes
  // it anew, with its functions. Until 2026-12-22 a member that the program names no more was built at its start and destroyed
  // at its end all the same, silently (spec kpp/server_static_member_with_a_destructor_goes_with_its_last_use). And those of a
  // variable of the program that goes (globalsGoing).
  {
    const bool instancesGo = !goneInstances.empty() && !e.global.hasCheckerErrors();
    auto goes = [&](const Ty* t) { return oldClosure(t) || madeOfGoneClass(t, goneClassIn) || (instancesGo && madeOfGoneInstance(t)); };
    // (a variable template's object: by the types its name holds)
    auto objectGoes = [&](const std::string& name)
    {
      auto object = sh.variableObjects.find(name);
      return object != sh.variableObjects.end() && std::any_of(object->second.named.begin(), object->second.named.end(), goes);
    };
    std::erase_if(membersAnew, [&](const auto& member) { return goes(member.second); });
    std::vector<std::string> old;
    for (const auto& [function, g] : sh.globalInits)
      if ((g.classTy && goes(g.classTy)) || objectGoes(g.name) || (!unreachedNames.empty() && unreachedNames.count(function)) || globalsGoing.count(g.name))
        old.push_back(function);
    // (and those of constant data that its class destroys no more; one that it destroys now has its first)
    for (const auto& [function, now] : exitsChanged)
      if (!now)
        old.push_back(function);
      else
        globalsAgain.push_back(*now);
    for (const std::string& function : old)
    {
      droppedBeyond = true; // (what their texts named was reached until now, whatever the rebuild before this one found)
      const Shared::GlobalInit g = sh.globalInits.at(function);
      for (VariableDecl* v : {g.v, g.definition, e.variableDefinition(g.v, g.classTy)})
        if (auto of = sh.globalInitsOf.find(v); of != sh.globalInitsOf.end())
        {
          std::erase(of->second, function);
          if (of->second.empty())
            sh.globalInitsOf.erase(of);
        }
      std::erase_if(globalsAgain, [&](const Shared::GlobalInit& again) { return again.name == g.name; });
      sh.threadLocalInits.erase(g.name);
      sh.globalInits.erase(function);
      owners.insert(function);
      if (sh.startupFunctions.erase(function))
      {
        std::erase_if(sh.startups, [&](const Shared::Startup& s) { return s.function == function; });
        startupsChanged = true;
      }
    }
    if (!old.empty())
      oldClosureIn.clear(); // (they are owners now: the lambdas they write are old ones, below too)
  }
  // The thunks of old closures (Shared::thunkClosures): each its own owner, made once by the first use that converts its closure
  // to a pointer to function, goes with the old closure's call operator, which it calls, as the instances made for the closure do;
  // a new closure's is made by its first such use (the name released with the definition: lambdaInstances). Until 2026-12-14 one
  // stayed, calling an operator that went with its writer: `i32 local()` made `i64 local()`, whose lambda a pointer held, did not
  // link ("undefined symbol: local::__lambda_8d40fd33_0::operator()()"; found by the edit fuzzer, seed 127; spec
  // kpp/server_lambda_as_a_pointer_to_function_goes_with_its_function_made_again).
  {
    constexpr size_t together = 512;
    std::vector<std::vector<std::string>> old((sh.thunkClosures.size() + together - 1) / together);
    onParts(old.size(), [&](size_t part)
    {
      OldClosures known;
      GoneDecls gone;
      for (size_t i = part * together; i < std::min(sh.thunkClosures.size(), (part + 1) * together); ++i)
        if (const auto& thunk = sh.thunkClosures.begin()[i]; oldClosureOf(thunk.second, known, gone))
          old[part].push_back(thunk.first);
    });
    for (const std::vector<std::string>& names : old)
      for (const std::string& name : names)
      {
        owners.insert(name);
        sh.thunkClosures.erase(name);
      }
  }
  // So does one that no text reaches any more, and the call operator of a lambda written outside any function (the rebuild before
  // this one, unreachedOnDemand), which a constant that is no more alone held. What an instance's lambda gave a constant is
  // forgotten with the instance. Until 2026-12-23 they stayed, with the instance that wrote the lambda (--verify-incremental:
  // "what it wrote differs"; spec kpp/server_constant_with_the_function_of_an_instances_lambda).
  for (const std::string& name : unreached)
  {
    sh.thunkClosures.erase(name);
    if (const Ty* closure = ownOperatorOf(name))
    {
      sh.ownCallOperators.erase(closure);
      ownOperatorNames.reset();
    }
  }
  if (!unreachedNames.empty())
    erase_if(sh.constantOperators, [&](const auto& held) { return unreachedNames.count(held.second) != 0; });
  // The owners' texts, found on the threads, by module.
  const std::vector<std::vector<uint32_t>> goneDefinitions = definitionsWhere([&](const Shared::Definition& d) { return owners.holdsOwnerOf(d); });
  std::vector<std::vector<uint32_t>> goneOwned(sh.moduleCount);
  onParts(sh.moduleCount, [&](size_t k)
  {
    for (uint32_t i = 0; i < sh.ownedEntries[k].size(); ++i)
      if (owners.holdsOwnerOf(sh.ownedEntries[k][i]))
        goneOwned[k].push_back(i);
  });
  for (size_t k = 0; k < ownedNaming.size(); ++k)
    for (uint32_t i : ownedNaming[k])
      if (const Shared::OwnedEntry& entry = sh.ownedEntries[k][i]; !owners.holdsOwnerOf(entry))
      {
        out.declined = "a changed layout that a declaration of " + entry.owner + " names, which is not emitted again";
        return out;
      }
  for (unsigned k = 0; k < sh.moduleCount; ++k)
  {
    Dropped& was = dropped[k];
    std::vector<uint64_t> droppedOwners; // the owners of the module's dropped texts, by their names' hashes (Shared::tableUsers)
    for (uint32_t i : goneDefinitions[k])
    {
      Shared::Definition& d = sh.definitions[k][i];
      droppedOwners.push_back(NameHash::hash(d.owner.data(), d.owner.size()));
      for (auto [at, length] : d.names)
        noteLost(std::string_view(d.text).substr(at, length), d.name);
      droppedBeyond = droppedBeyond || !unreachedNames.count(d.owner);
      droppedNames.insert(d.name);
      // (what was made for a lambda that stays, which goes with the function that asked for it first: another may use it, below)
      const Ty* closure = d.closure;
      if (!closure)
        if (auto made = sh.lambdaInstances.find(d.name); made != sh.lambdaInstances.end())
          closure = made->second;
      if (closure ? !goneDecl(closure->decl) : d.emitted && madeOfLocals(d) && d.asked.hasLambda && !goneIn(d))
        if (!unreachedNames.count(d.name))
          sh.lambdaCodeUnchecked.insert(d.name);
      droppedUses.insert(droppedUses.end(), d.layouts.begin(), d.layouts.end());
      const Ty* memberOf = d.emitted && d.emitted->classTy ? layoutKey(d.emitted->classTy) : nullptr;
      std::copy_if(d.layouts.begin(), d.layouts.end(), std::back_inserter(usesLost), [&](const Ty* used) { return !memberOf || layoutKey(used) != memberOf; });
      if (sh.fullDebugInfo)
        droppedDebugTypes.insert(droppedDebugTypes.end(), d.text.typeKeys(), d.text.typeKeys() + d.text.typeKeyCount());
      droppedFunctions += d.counted;
      if (goneLambda(d.closure) || (d.emitted && (forOldClosure(*d.emitted) || forGoneClass(*d.emitted) || ofRemovedTemplate(*d.emitted))))
        releaseName(d.name); // (an instance for the old lambda's closure, of a class taken out, or of a template taken out; its call operator)
      const bool anotherName = d.emitted && !renamedTemplates.empty() && renamedTemplates.count(d.emitted->f);
      if (anotherName)
        session.oldNames.push_back(d.name);
      if (d.emitted && !d.emitted->args.empty())
        session.droppedInstances.push_back({anotherName ? e.functionName(d.emitted->f, d.emitted->args, d.emitted->classTy) : d.name,
                                            {d.emitted->f, d.emitted->args, d.emitted->classTy}});
      const bool operatorGoes = d.closure && (removedNames.count(d.owner) || goneLambda(d.closure));
      if (operatorGoes && sh.ownCallOperators.erase(d.closure))
        sh.closuresEmitted.erase(d.closure); // (one that no text names now: its next use makes it anew)
      if (d.closure && !operatorGoes)
      {
        // (not the old lambda's of a writer emitted again: the new lambda's operator is emitted by its first use)
        auto writer = sh.closureWriters.find(d.closure);
        if (sh.ownCallOperators.count(d.closure))
        {
          if (ownOperatorClosures.insert(d.closure).second)
            ownOperators.push_back(d.closure);
        }
        // Nor one whose lambda an edit replaced, which no code made (oldClosure: written in a body replaced): a static local's
        // lambda as a pointer to function, whose operator the constant's data asked for (the writer's emission asks for the new
        // lambda's, under the same name). Until 2026-12-15 the old one was emitted again beside it, and clang refused the
        // module ("invalid redefinition of function 'local::__lambda_8d40fd33_0::operator()()'") where a build from scratch
        // builds (found by the edit fuzzer, seed 159; kpp/server_lambda_of_a_static_local_as_a_pointer_to_function_edited_is_
        // defined_once).
        else if ((writer == sh.closureWriters.end() || !owners.count(writer->second.ownedBy())) && !oldClosure(d.closure))
          operators.push_back({d.name, d.closure, d.callType});
      }
      was.definitions.push_back(std::move(d.text));
    }
    for (uint32_t i : goneOwned[k])
    {
      Shared::OwnedEntry& entry = sh.ownedEntries[k][i];
      droppedOwners.push_back(NameHash::hash(entry.owner.data(), entry.owner.size()));
      irNamesIn(entry.text, [&](size_t at, size_t length) { noteLost(std::string_view(entry.text).substr(at, length), entry.owner); });
      was.owned.push_back(std::move(entry.text));
    }
    // What a dropped text asked the module for, a vtable its constructor's code stores, a descriptor a cast names, it asks for
    // no more (one emitted again asks again: Emitter::noteTableUser); a table left with no asker goes when the module is
    // assembled (dropUnusedTables).
    if (!droppedOwners.empty() && !sh.tableUsers[k].empty())
    {
      std::sort(droppedOwners.begin(), droppedOwners.end());
      for (auto& [table, users] : sh.tableUsers[k])
        std::erase_if(users, [&](uint64_t user) { return std::binary_search(droppedOwners.begin(), droppedOwners.end(), user); });
    }
  }
  onParts(sh.moduleCount, [&](size_t k)
  {
    Dropped& was = dropped[k];
    takeOutAt(sh.definitions[k], goneDefinitions[k]); // (the kept ones still in order)
    takeOutAt(sh.ownedEntries[k], goneOwned[k]);
    was.keptDefinitions = sh.definitions[k].size();
    was.keptOwned = sh.ownedEntries[k].size();
    std::sort(was.definitions.begin(), was.definitions.end());
    std::sort(was.owned.begin(), was.owned.end());
  });
  // What the functions whose emission failed in the last build had asked for until then: they left no text that names it, so it is asked
  // about as what a dropped text named. Until 2026-12-30 it stayed once the function was corrected and asked for it no more: an instance
  // that nothing calls, a constant that nothing reads (--verify-incremental: "what it wrote differs"; spec
  // kpp/server_what_a_function_with_an_error_asked_for_goes_with_its_correction).
  for (auto& em : emitters)
  {
    for (const auto& [by, name] : em->failedRequests)
      noteLost(name, by);
    for (const auto& [by, t] : em->failedLayouts)
    {
      droppedUses.push_back(t);
      usesLost.push_back(t);
    }
  }
  // The instances that failed in the last build. One that a text which stays names is emitted again; any other's name is released: what is
  // emitted now asks for it as for any function, or nothing does, and its error is gone. Emitted again only for its error (its template not
  // changed), one must fail again (erroredBefore). One that is trivial now a build from scratch inlines, and may define nowhere: codegen in
  // full. Until 2026-12-30 each was emitted again whatever asked for it, and codegen ran in full where nothing did: `helper(wrong)`, whose
  // error is in the template, made `helper(right)` (2.2 s in a program of 4,600 files); and the resolver kept the instance that codegen had
  // made, with its error, so that the same mistake made again was a build from scratch (3.3 s; spec
  // kpp/server_error_in_an_instance_goes_when_its_call_is_corrected).
  if (!erroredHeld.empty() || !globalsErrored.empty())
  {
    NameKeySet asked;
    for (const ErroredHeld& held : erroredHeld)
      asked.insert(*held.name);
    for (const Shared::ErroredGlobal& g : globalsErrored)
      if (!g.name.empty())
        asked.insert(g.name);
    const NameKeySet named = namedByKept(sh, asked, globalsGoing, onParts);
    for (const Shared::ErroredGlobal& g : globalsErrored)
      if (named.count(g.name))
      {
        if (g.v->isTemplate) // (a variable template's object, which a text of the program names although its definition failed)
        {
          out.declined = "the variable template's object with an error " + g.name + " is named by a text that stays";
          return out;
        }
        if (g.classTy)
          membersAnew.push_back({g.v, g.classTy});
        else
          constantsAnew.push_back({g.v, g.name});
      }
    for (const ErroredHeld& held : erroredHeld)
    {
      if (!held.instance->args.empty())
        session.droppedInstances.push_back({*held.name, {held.instance->f, held.instance->args, held.instance->classTy}});
      if (!named.count(*held.name))
      {
        releaseName(*held.name);
        continue;
      }
      if (held.refused)
      {
        out.declined = "the instance with an error " + *held.name + " is " + held.refused;
        return out;
      }
      if (held.failsAgain)
        erroredBefore.push_back(*held.name);
      holding[held.instance->depth].push_back(*held.instance);
    }
  }
  auto forgetReleased = [&](const NameKeySet& names)
  {
    onEachEmitter([&](Emitter& em)
    {
      erase_if(em.usedFunctions, [&](const auto& used) { return names.count(used.first) || names.count(used.second.name(used.first)); });
    });
  };
  if (!releasedNames.empty())
    forgetReleased(releasedNames);
  // An instance the definitions pass put among those emitted again as they were (its lines moved, a body it inlined was
  // edited) is made for an old closure once a writer of the closures it is made of is emitted again with new ones, which the
  // pass may learn after it went by the instance (the drop pass above, which goes over the final writers, released its name):
  // its writer's first use makes it anew, and it is not emitted again as it was too, which defined it twice.
  if (!releasedNames.empty())
    for (auto& [depth, items] : holding)
      std::erase_if(items, [&](const Instantiation& item)
      {
        return releasedNames.count(item.name.empty() ? e.functionName(item.f, item.args, item.classTy) : item.name) != 0;
      });
  for (const auto& [name, item] : takenOver)
    if (sh.requested.claim(name))
      holding[item.depth].push_back(item);
  // --debug-info: a class whose layout goes below (one that nothing uses any more, or made for an old closure) has no definition
  // in a build from scratch, where homeDebugClasses defines the classes that are laid out: its debug definition goes with the
  // layout, and its home module is assembled again without it. Until 2026-11-25 it stayed: a class that an edit stopped using
  // kept its definition in the server's build (--verify-incremental: "what it wrote differs" with --debug-info;
  // kpp/server_class_no_longer_used). One laid out again by this build's emissions (an edited function's lambda held in a class
  // instance: the same name) is defined again below, its home assembled again only when its definition changed; one laid out
  // again by a later build's use is defined by that build, as one it names first is (firstNamed, below).
  std::vector<uint64_t> debugClassesDropped; // their keys (Emitter::debugType's: the IR spelling's hash)
  auto dropDebugClass = [&](const Ty* t)
  {
    if (!sh.fullDebugInfo || !t)
      return;
    uint64_t key = 14695981039346656037ull;
    for (unsigned char c : e.irString(e.types.unqualified(t)))
      key = (key ^ c) * 1099511628211ull;
    if (!sh.defineDebugClass(key, false))
      return;
    debugClassesDropped.push_back(key);
    const std::vector<uint64_t>& names = sh.findDebugType(key)->definition.typeKeys(); // (which nothing else may name)
    droppedDebugTypes.insert(droppedDebugTypes.end(), names.begin(), names.end());
  };
  // A closure of a function emitted again: its name goes to the closure the function's new walk makes
  // (the same lambda: irTypeName would give it `.2`), whose type line, when its layout is the same, is
  // already in the shared declarations (below).
  // So do the types made from such a closure (`Holder<closure>`, a std::function's implementation).
  // (A writer emitted again with the body it had keeps its closures' types and what was made of them: its call operators alone
  // go, emitted again by its emission.)
  // A class's destructor helper (`@kpp.dtor.X`, homed in one module: destructorThunk's, the vtable's destructor of a class that
  // declares none) goes with its layout, below (a class taken out whole, an instance no one asks for now): a build from scratch
  // has none, and a later use writes it again (Shared::emittedShared). Its home module is assembled again without it. False when
  // it is in every module's shared definitions (a build of one module: codegen in full). So does a pointer to a virtual member
  // function's thunk whose slot's table is laid out again (Shared::layoutThunks), and an edited enumeration's generated function
  // (changedEnums, below; its text dropped goes to droppedText). (forgotten: its name was released before, and may be taken again.)
  auto dropDestructorHelper = [&](const std::string& helper, std::string* droppedText = nullptr, bool forgotten = false)
  {
    auto home = sh.definedIn.find(helper);
    if (home == sh.definedIn.end())
    {
      auto emitted = sh.emittedShared.find(helper);
      return emitted == sh.emittedShared.end() || !emitted->second;
    }
    unsigned k = home->second;
    std::vector<Shared::Definition>& defs = sh.definitions[k];
    Dropped& was = dropped[k];
    for (size_t i = 0; i < was.keptDefinitions && i < defs.size(); ++i)
    {
      std::string_view text = defs[i].text;
      size_t at = text.starts_with("define ") ? 0 : text.find("\ndefine ");
      if (!defs[i].name.empty() || at == std::string_view::npos)
        continue;
      std::string_view header = text.substr(at, text.find('\n', at + 1) - at);
      if (header.find(" " + helper + "(") == std::string_view::npos)
        continue;
      if (droppedText)
        *droppedText = defs[i].text;
      irNamesIn(text, [&](size_t from, size_t length) { noteLost(text.substr(from, length), helper); });
      was.definitions.insert(std::upper_bound(was.definitions.begin(), was.definitions.end(), defs[i].text), defs[i].text);
      defs.erase(defs.begin() + ptrdiff_t(i));
      --was.keptDefinitions;
      break;
    }
    sh.definedIn.erase(home);
    if (!forgotten)
      forgetHelper(helper);
    return true;
  };
  for (size_t i = helpersBefore; i < droppedHelpers.size(); ++i)
    if (!dropDestructorHelper(droppedHelpers[i], nullptr, true))
    {
      out.declined = "a changed layout's helper " + droppedHelpers[i] + ", which is in every module's shared definitions";
      return out;
    }
  // What was written for an enumeration that goes (Shared::enumFunctions), one that a replaced body or the old copy of a template's body
  // declares: the new one of its name is another, and its first use writes them from its enumerators. Until 2026-12-23 they stayed, and
  // an edit of the enumerators left the names as they had been, silently: `Mode(1).str()` was "On" once the edit had made it Dim (spec
  // kpp/server_local_enumeration_edited_gives_its_own_names).
  bool sharedReplaced = false; // (the shared definitions that every module carries have one less, or another text of one: changedEnums, below)
  NameKeySet writtenForGone;
  for (const Ty* t : droppedClasses)
  {
    const auto written = t && t->kind == TyKind::Enum ? sh.enumFunctions.find(e.types.unqualified(t)) : sh.enumFunctions.end();
    if (written == sh.enumFunctions.end())
      continue;
    for (const std::string& name : written->second)
    {
      std::string text;
      if (sh.definedIn.count(name))
        dropDestructorHelper(name, &text);
      else if (text = sharedEntryOf(sh.shared.text, name); !text.empty())
      {
        sh.shared.text.erase(sh.shared.text.starts_with(text) ? 0 : sh.shared.text.find("\n" + text) + 1, text.size());
        sharedReplaced = true;
      }
      // (a string that they alone named goes too: asked below)
      irNamesIn(text, [&](size_t at, size_t length)
      {
        if (const std::string_view named = std::string_view(text).substr(at, length); named.starts_with("@.str."))
          sh.globalsUnchecked.insert(std::string(named));
      });
      sh.declaredNames.release(name);
      writtenForGone.insert(name);
    }
    sh.enumFunctions.erase(written);
  }
  if (!writtenForGone.empty())
    forgetReleased(writtenForGone);
  // A global constant of the shared declarations made on demand goes (Shared::globalsGone): one made for a type that is no more,
  // or one that no text names any more. What its definition named may have lost its last naming: a function made on demand
  // (noteLost), another such constant, a string (one is among the shared declarations while a text of theirs names it).
  NameKeySet globalsForgotten;          // (out of the emitters' answers all at once: forgetGlobals)
  std::vector<std::string> literalsForgotten;
  auto namedNoMore = [&](std::string_view definition, const std::string& name)
  {
    irNamesIn(definition, [&](size_t at, size_t length)
    {
      const std::string_view named = definition.substr(at, length);
      if (named != name && named.starts_with("@."))
        sh.globalsUnchecked.insert(std::string(named));
      else
        noteLost(named, name);
    });
  };
  auto dropGlobal = [&](const std::string& name)
  {
    const KeptGlobal kept = keptGlobal(sh, name);
    namedNoMore(kept.definition, name);
    if (name.starts_with("@."))
    {
      Shared::LiteralShard& shard = sh.literalShard(name);
      shard.shared.erase(name);
      if (auto it = shard.contents.find(name); it != shard.contents.end())
      {
        // (a module's use of it noted that it is defined there)
        const std::string key = "|" + name.substr(0, name.find('.', 2) + 1) + "|" + it->second;
        literalsForgotten.push_back("*" + key);
        for (unsigned k = 0; k < sh.moduleCount; ++k)
          literalsForgotten.push_back(std::to_string(k) + key);
      }
    }
    else
    {
      sh.instanceGlobals.erase(name);
      sh.instanceGlobalMembers.erase(name);
      if (const auto constant = sh.constantGlobals.find(name); constant != sh.constantGlobals.end())
      {
        if (constant->second.onDemand)
          sh.globals.erase(constant->second.v);
        // (the layouts that its evaluation measured lose this use)
        for (std::vector<const Ty*>* uses : {&droppedUses, &usesLost})
          uses->insert(uses->end(), constant->second.layouts.begin(), constant->second.layouts.end());
        sh.constantGlobals.erase(name);
      }
      if (const auto built = sh.builtOnDemand.find(name); built != sh.builtOnDemand.end())
      {
        sh.globals.erase(built->second);
        sh.builtOnDemand.erase(name);
      }
      if (sh.variableObjects.erase(name))
        sh.declaredNames.release(name);
      globalsForgotten.insert(name);
      if (const auto metadata = sh.debugGlobals.find(debugGlobalKey(name)); metadata != sh.debugGlobals.end())
      {
        const std::string& text = metadata->second;
        for (size_t at = text.find("!T"); at != std::string::npos; at = text.find("!T", at + 2))
          if (const std::optional<uint64_t> key = debugTypeKeyAt(text, at))
            droppedDebugTypes.push_back(*key);
        sh.debugGlobalsRemade.push_back({name, std::move(metadata->second)});
        sh.debugGlobals.erase(metadata);
      }
      // (a thread_local one's guard with it: Emitter::emitGlobalConstructor)
      if (const std::string guard = name.substr(0, name.size() - 1) + ".tlsguard\""; !keptGlobal(sh, guard).definition.empty())
      {
        sh.declaredNames.release(guard);
        sh.globalsGone.insert(guard);
      }
    }
    if (!kept.definition.empty())
      sh.globalsGone.insert(name);
  };
  auto forgetGlobals = [&]
  {
    forgetConstants(emitters, literalsForgotten);
    literalsForgotten.clear();
    if (globalsForgotten.empty())
      return;
    onEachEmitter([&](Emitter& em)
    {
      std::erase_if(em.globalCache, [&](const auto& mine) { return globalsForgotten.count(mine.second) != 0; });
      for (const std::string& name : globalsForgotten)
        em.threadLocalCache.erase(name);
    });
    sh.finalGlobals.clear();
    globalsForgotten.clear();
  };
  // The functions that build or destroy global `name` (Emitter::emitGlobalConstructor).
  auto functionsOf = [&](const std::string& name)
  {
    std::vector<std::string> functions;
    if (name.starts_with("@\""))
      for (const char* function : {"@\"kpp.init.", "@\"kpp.atexit.", "@\"kpp.tlsinit."})
        if (sh.globalInits.count(function + name.substr(2)))
          functions.push_back(function + name.substr(2));
    return functions;
  };
  auto builtAtStartup = [&](const std::string& name) { return !functionsOf(name).empty(); };
  // Those of the variables that go (globalsGoing): what named them is emitted again. Another put in under the name of one taken out
  // (`constexpr i32 LIMIT = 3;` made a `const u8`) is made by its first use, or its start where it is built there, as one with
  // another initializer is. Until 2026-12-23 a constant taken out left its data in the module that had it, and one put in for it
  // with another value or type was codegen in full (spec kpp/server_variable_of_a_namespace_added_and_taken_out_is_incremental).
  if (!globalsGoing.empty())
  {
    std::erase_if(sh.globals, [&](const auto& global) { return globalsGoing.count(global.second) != 0; });
    for (const std::string& name : globalsGoing)
      dropGlobal(name);
    forgetGlobals();
    for (VariableDecl* v : globalsAnew)
      e.considerStartupGlobal(v, startupGlobals);
  }
  // The destructor helpers that went with the layouts of the types below (goneKeys) and were defined: whether one that nothing
  // made again is named by kept code is asked once the modules are assembled (below).
  std::vector<std::string> goneHelpers;
  std::unordered_set<const Ty*> droppedTypes;
  // The layouts that go with them (goneKeys, below), those of the changed layouts' among them (droppedKeys): not laid out again
  // where a changed layout's are, nor their tables made again. One that held a changed layout (a local class of an instance
  // checked again as it read a class that a data member was added to: the instance's new copy declares another class, of the
  // same name) was laid out again after the emission, the new class having its name: `.2` after it (spec
  // kpp/server_local_class_of_an_instance_checked_again_keeps_its_name).
  std::unordered_set<const Ty*> layoutsGone;
  // Per module: the tables of those layouts (their vtables, their descriptors) taken out of it before the emission (below), by
  // their names.
  std::vector<std::vector<std::string>> tablesTakenOut(sh.moduleCount);
  auto takeTableOut = [&](const std::string& name, const std::string& text)
  {
    if (name.empty() || text.empty())
      return;
    for (unsigned k = 0; k < sh.moduleCount; ++k)
    {
      if (!sh.vtablesIn[k].count(name))
        continue;
      std::vector<std::string>& entries = sh.keptModuleEntries[k];
      auto at = std::find(entries.begin(), entries.end(), text);
      if (at == entries.end())
        continue;
      entries.erase(at);
      sh.vtablesIn[k].erase(name);
      sh.tableUsers[k].erase(name);
      tablesTakenOut[k].push_back(name);
    }
  };
  // A shared function or constant (Shared::emittedShared) made for a class laid out under key, its helpers aside (classHelpers), which
  // go with its layout; empty when there is none. (Named by its layout's name, or by the class's own where it is a pointer's:
  // `@"kpp.ti.Boom*"`.)
  auto sharedMadeFor = [&](const Ty* key) -> std::string
  {
    auto names = [](const std::string& name, const std::string& what)
    {
      auto part = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
      for (size_t at = what.empty() ? std::string::npos : name.find(what); at != std::string::npos; at = name.find(what, at + 1))
        if ((at == 0 || (!part(name[at - 1]) && name[at - 1] != ':')) && (at + what.size() == name.size() || !part(name[at + what.size()])))
          return true;
      return false;
    };
    const std::string& structName = sh.structs[key].name;
    const std::string own = structName.substr(std::min<size_t>(8, structName.size())), shown = e.types.toString(key, &e.symbols);
    const std::vector<std::string> helpers = classHelpers(sh.structs[key]);
    std::string made;
    for (const auto& [name, done] : sh.emittedShared)
      if (done && (made.empty() || name < made) && (names(name, own) || names(name, shown)) &&
          std::find(helpers.begin(), helpers.end(), name) == helpers.end())
        made = name;
    return made;
  };
  auto ofDropped = [&](const auto& closure) // (a generic lambda's operators are instances: by its writer)
  {
    if (droppedNames.count(closure.second.functionName) || goneLambda(closure.first))
      return true;
    auto writer = sh.closureWriters.find(closure.first);
    return writer != sh.closureWriters.end() && owners.count(writer->second.ownedBy()) != 0;
  };
  std::vector<const Ty*> droppedClosures;
  for (auto* closure : entriesWhere(sh.closures, ofDropped))
  {
    auto& [t, info] = *closure;
    auto writer = sh.closureWriters.find(t);
    sh.closuresEmitted.erase(t);
    if (goneLambda(t) || (!ownOperatorClosures.count(t) && (writer == sh.closureWriters.end() || !sameClosures.count(writer->second.ownedBy()))))
    {
      droppedTypes.insert(t);
      droppedClosures.push_back(t);
      sh.typeLinesGone.insert(info.structName);
    }
    // A closure kept as it was laid out (its writer emitted again with the body it had, a constant's call operator): what a
    // capture copies or refers to may have another type now, that body's walk done again having typed it anew
    // (`[v = this.reading]` once the member is an i64, `auto r = this.reading;` and `[r]`), where the lambda's type is the one
    // it was (its parameters' and its result's). Codegen in full, which lays the closure out anew, as a build from scratch
    // does. Until 2026-12-13 the closure stayed as it was: the call operator emitted again read an i64 from the field of the
    // i32 it had held, silently, and copying a String into the field of the Vector it had held did not build (spec
    // kpp/server_closure_copying_a_member_whose_type_changed_holds_the_new_type).
    else if (info.laidOut && !droppedCaptures.count(t) && !e.closureFieldsStand(t, info))
    {
      out.declined = "the closure of " + e.irString(t) + ", kept as it was laid out, holds another type now";
      return out;
    }
  }
  // (and those whose layouts went above, which nothing has laid out again yet)
  for (const Ty* t : droppedCaptures)
    if (auto writer = sh.closureWriters.find(t);
        !sh.closures.count(t) && (ownOperatorClosures.count(t) || (writer != sh.closureWriters.end() && owners.count(writer->second.ownedBy()))))
    {
      sh.closuresEmitted.erase(t);
      if (!ownOperatorClosures.count(t) && !sameClosures.count(writer->second.ownedBy()))
      {
        droppedTypes.insert(t);
        droppedClosures.push_back(t);
      }
    }
  // (Their records too: a closure's type is one for its lambda, parameters and result, so a function emitted again with the body it had
  // can make a closure of the type it was, now or once a later edit gives it its result back, named and laid out anew.)
  if (!droppedClosures.empty())
  {
    onEachEmitter([&](Emitter& em)
    {
      for (const Ty* t : droppedClosures)
        em.forgetClosure(t);
    });
    // (Where a constant's lambda is written stays known: a caller of a generic one may ask for its instance before the constant is made again,
    // and an error in it names the place. Until 2026-12-30 "in a lambda, line 36" and "in a lambda in the initializer of told, line 36" from
    // one build to the next.)
    std::vector<std::pair<const Ty*, std::string>> written;
    for (const Ty* t : droppedClosures)
      if (auto writer = sh.closureWriters.find(t); writer != sh.closureWriters.end() && !goneLambda(t) && writer->second.writtenIn.starts_with("@\"kpp.init."))
        written.push_back({t, std::move(writer->second.writtenInContext)});
    forgetClosures(sh, droppedClosures);
    for (auto& [t, context] : written)
      sh.closureWriters[t].writtenInContext = std::move(context);
  }
  // So do the class instances the resolver took out (no one asks for them now: `Boxed<int>` after an
  // edit made it `Boxed<long long>`): their layouts and names go (a build from scratch has neither).
  for (const Ty* t : droppedClasses)
  {
    droppedTypes.insert(t);
    droppedTypes.insert(e.types.unqualified(t));
  }
  if (!droppedTypes.empty() || oldCopies)
  {
    // (each type once, to any depth: a type that keeps a name it should give back gets `.2` beside it)
    std::unordered_map<const Ty*, bool> mentionsIn;
    std::function<bool(const Ty*)> mentions = [&](const Ty* t)
    {
      if (!t)
        return false;
      if (auto known = mentionsIn.find(t); known != mentionsIn.end())
        return known->second;
      mentionsIn[t] = false;
      // (inGoneClass: of an instance of a class template taken out that only codegen has, laid out for its size, nothing else says so)
      bool found = droppedTypes.count(t) || droppedTypes.count(e.types.unqualified(t)) || goneDecl(t->decl) || (!t->args.empty() && inGoneClass(t->decl)) ||
                   mentions(t->inner);
      for (const Ty* a : t->args)
        found = found || mentions(a);
      return mentionsIn[t] = found;
    };
    // A member of a polymorphic class dropped for an old closure whose layout stays (a local class of the instance made for it:
    // its type names no closure): the class's vtable names the member and nothing asks for it again: codegen in full.
    for (auto& [cls, name] : polymorphicDropped)
      if (!mentions(cls))
      {
        out.declined = "a member function of a polymorphic class made for an edited function's lambda, which its kept vtable names (" + name + ")";
        return out;
      }
    // In a build whose checker found errors, the class instances the resolver took out (droppedClasses' instances:
    // `std::Vector<std::String>` once main declares none) whose layouts a definition that stays still uses, with what those
    // layouts hold: functions made on demand for them, which a build with errors keeps (its texts lack those of the functions
    // that failed: which ones no text reaches is asked by the first build without errors, Shared::onDemandUnchecked). Their
    // layouts, names and debug definitions stay with the code that uses them: that build drops the functions no text reaches
    // then, and the layouts with them (unusedLayouts, below), or keeps both when the program uses them again (the edit undone),
    // as a build from scratch lays them out and defines them for that code. Until 2026-12-13 a build with errors dropped them,
    // and once its edit was undone the kept `Vector<String>(InitializerList<String>)` named a debug class that no emission
    // named again, which no module defined (--verify-incremental with --debug-info: "what it wrote differs"; spec
    // kpp/server_class_instance_of_a_build_with_errors_is_defined_after_the_edit_is_undone). A build without errors drops them
    // here (what was made for them, a static member's exit function, goes as the layouts do, or codegen runs in full), but for
    // one whose size the program still takes, which asks the resolver for no instance: the constant data that measured it, a
    // function that did, no member of such an instance itself, or a layout that holds or measured it. Until 2026-12-22 those
    // went too, and the next edit of a class it holds, a data member added, found no layout to follow, SILENT:
    // `SIZES[] = {sizeof(Boxed<Point>), 1}` and `return 2 * sizeof(Boxed<T>);` kept the size of the old Point, once the last
    // function with a Boxed<Point> was edited (specs
    // kpp/server_class_instance_that_only_a_constant_measures_follows_its_member_s_class,
    // kpp/server_class_instance_that_only_a_size_names_follows_its_member_s_class).
    // (A member of an instance that stays uses what it uses, whatever that instance is made of: the clear() of a hash table that its class
    // holds, whose std::Pair<i32, Order> nothing else asks for since the table's last use was taken out.)
    std::unordered_set<const Ty*> instances, keptInstances;
    auto ofGoneInstance = [&](const Ty* classTy) { return classTy && goneInstances.count(e.types.unqualified(classTy)) != 0; };
    std::unordered_map<const Ty*, const Ty*> keyOf; // (a noted type, an array's elements, -> its layout's key: memo)
    auto layoutOfHeld = [&](const Ty* t)
    {
      while (t && t->kind == TyKind::Array)
        t = t->inner;
      if (!t)
        return t;
      auto [it, isNew] = keyOf.emplace(t, nullptr);
      if (isNew)
        it->second = layoutKey(t);
      return it->second;
    };
    {
      // (an instance's own: not one made of a closure, of a class an edit took out, or of a replaced body's declaration)
      std::unordered_map<const Ty*, bool> otherIn;
      std::function<bool(const Ty*)> other = [&](const Ty* t)
      {
        if (!t)
          return false;
        if (auto known = otherIn.find(t); known != otherIn.end())
          return known->second;
        otherIn[t] = false;
        bool found = t->kind == TyKind::Lambda || goneDecl(t->decl) || other(t->inner) ||
                     (t->args.empty() && (droppedTypes.count(t) || droppedTypes.count(e.types.unqualified(t))));
        for (const Ty* a : t->args)
          found = found || other(a);
        return otherIn[t] = found;
      };
      const bool failed = e.global.hasCheckerErrors();
      for (auto& [key, info] : sh.structs)
        if (!key->args.empty() && mentions(key) && !other(key) && (failed || !madeOfGoneClass(key, goneClassIn)))
          instances.insert(key);
      std::vector<const Ty*> pending;
      auto keep = [&](const Ty* t)
      {
        if (const Ty* key = layoutOfHeld(t); key && instances.count(key) && keptInstances.insert(key).second)
          pending.push_back(key);
      };
      if (!instances.empty() && failed)
        for (unsigned k = 0; k < sh.moduleCount; ++k)
          for (const Shared::Definition& d : sh.definitions[k])
            for (const Ty* t : d.layouts)
              keep(t);
      else if (!instances.empty())
      {
        const uint64_t bits = Shared::listBits(instances);
        const std::vector<std::vector<uint32_t>> users = definitionsWhere([&](const Shared::Definition& d) { return (d.layoutBits & bits) != 0; });
        for (unsigned k = 0; k < sh.moduleCount; ++k)
          for (uint32_t i : users[k])
            if (const Shared::Definition& d = sh.definitions[k][i]; !d.emitted || !ofGoneInstance(d.emitted->classTy))
              for (const Ty* t : d.layouts)
                keep(t);
        for (const auto& [name, c] : sh.constantGlobals)
          if (!ofGoneInstance(c.classTy))
            for (const Ty* t : c.layouts)
              keep(t);
        for (auto& [key, info] : sh.structs)
          if (!mentions(key))
            for (const std::vector<const Ty*>* held : {&info.fieldTypes, &info.memberTypes, &info.measured})
              for (const Ty* t : *held)
                if (mentions(t))
                  keep(t);
      }
      while (!pending.empty())
      {
        const StructInfo& info = sh.structs[pending.back()];
        pending.pop_back();
        for (const std::vector<const Ty*>* held : {&info.fieldTypes, &info.memberTypes, &info.measured})
          for (const Ty* t : *held)
            keep(t);
      }
    }
    // (what goes: a type made of one taken out that does not stay; `Node<X>*` in a kept `Node<X>` stays with it. An instance laid out
    // stays or goes as itself, whatever its arguments are: until 2026-12-23 the edit that took out the last use of a std::Map<i32, Order>
    // whose class stays took out the instance std::Pair<i32, Order> with it, which the map's tree, held by the class, names, and codegen
    // ran in full; spec kpp/server_last_use_of_a_member_that_stays_taken_out_is_incremental)
    std::unordered_map<const Ty*, bool> goneIn;
    std::function<bool(const Ty*)> gone = [&](const Ty* t)
    {
      if (keptInstances.empty() || !t)
        return mentions(t);
      if (auto known = goneIn.find(t); known != goneIn.end())
        return known->second;
      goneIn[t] = false;
      const Ty* u = e.types.unqualified(t);
      if (const Ty* key = u->kind == TyKind::Class && !u->args.empty() ? layoutOfHeld(u) : nullptr; key && instances.count(key))
        return goneIn[t] = !keptInstances.count(key);
      bool found = droppedTypes.count(t) || droppedTypes.count(u) || goneDecl(t->decl) || gone(t->inner);
      for (const Ty* a : t->args)
        found = found || gone(a);
      return goneIn[t] = found;
    };
    erase_if(sh.irTypeNames, [&](const auto& named) { return gone(named.second); });
    // (a changed layout's, which went with it above, and its debug definition with it: a class renamed (Holder to Kept) as a
    // data member was added to its base, whose old class was dropped as it held the base and is not laid out again, kept its
    // definition in its home module until 2026-12-13, where a build from scratch has none (--verify-incremental: "what it
    // wrote differs" with --debug-info;
    // kpp/server_class_renamed_as_a_member_is_added_to_its_base_takes_its_debug_definition_with_it))
    for (const Ty* key : droppedKeys)
      if (gone(key))
      {
        layoutsGone.insert(key);
        dropDebugClass(key);
      }
    // Their layouts go too (`Hold<closure>`, laid out for the old closure): a build from scratch never
    // lays them out, nor counts them; every answer computed from them with them.
    std::unordered_set<const StructInfo*> goneLayouts;
    std::vector<const Ty*> goneKeys;
    for (auto& [key, info] : sh.structs)
      if (gone(key))
      {
        goneLayouts.insert(&info);
        goneKeys.push_back(key);
      }
    // A layout that stays and holds one of them (a base or a member of that type, an array of it), or measured one: a class
    // whose base names a class an edit took out through a template's argument (`class Field : public Buffer<View>` once View
    // moved below a template in its file, which takes it out and puts it in again as a new declaration: BodyGraft's
    // removedClasses), which no walk reads again (the lookups through Field's bases ask for their instances anew). Laid out
    // again from what it holds, the old class's layout would be made again, and its member initializers read at tokens of the
    // new text: codegen in full, which lays it out from the new class, as a build from scratch. Until 2026-12-13 Field kept
    // `Buffer<View>` of the old View, whose `v = 3` was read at the token of the template's `5` that took its place, SILENT:
    // `f.v` printed 5 where a build from scratch printed 3; at another token, the error "codegen does not support this
    // literal yet" (kpp/server_class_whose_base_names_a_struct_moved_below_a_template_is_laid_out_again).
    for (auto& [key, info] : sh.structs)
      if (!goneLayouts.count(&info))
        for (const std::vector<const Ty*>* held : {&info.fieldTypes, &info.memberTypes, &info.measured})
          for (const Ty* t : *held)
            if (gone(t))
            {
              out.declined = "the layout of " + e.types.toString(key, &e.symbols) + " holds " + e.types.toString(t, &e.symbols) +
                             ", made of a class an edit took out";
              return out;
            }
    if (!goneKeys.empty())
    {
      // What the emitters write once for the program and made for one of them, under its name (Shared::emittedShared): the
      // exception runtime's type information of a class thrown or caught, or of a pointer to it (Emitter::typeinfoFor,
      // handlerTypeinfo), in the shared definitions, listing the class's public bases. A class made again under the name (a
      // base made private, a base renamed) finds it made, and the handlers' search reads the old class's bases: codegen in
      // full, as for a changed layout's (its destructor helper goes below: dropDestructorHelper). Until 2026-12-15 it stayed,
      // SILENT: a Boom whose base std::Exception was made private was still caught by `catch (std::Exception&)`, and a
      // pointer to it by `catch (std::Exception*)` (found by the edit fuzzer, seed 159;
      // kpp/server_thrown_class_whose_base_is_made_private_is_caught_as_from_scratch).
      for (const Ty* key : goneKeys)
        if (const std::string made = sharedMadeFor(key); !made.empty())
        {
          out.declined = "the class " + e.types.toString(key, &e.symbols) + ", which an edit took out, has " + made + " made for it";
          return out;
        }
      // Their tables go from the modules that stored them, with each module's record of them (Shared::vtablesIn, tableUsers):
      // what stored a vtable or named a descriptor named the class, and is emitted again or went, so that a class of the same
      // name gives a module its own tables where its code asks for them, as a build from scratch does: a class whose head an
      // edit changed (a base made private, a base renamed), which the graft takes out and puts in again, or a class a function
      // template declares, made again with the instance's edited body. Until 2026-12-15 they stayed, and the module's record
      // of their names kept the new class's out, SILENT: dynamic_cast<Named*> of a Both whose base Named was made private
      // went on finding it, and a call through the base of the template's class given an override ran the base's function
      // (found by the edit fuzzer, seed 149; kpp/server_dynamic_cast_follows_a_class_whose_base_is_made_private_or_renamed,
      // kpp/server_override_added_to_a_class_a_function_template_declares_is_called).
      // The member functions that the tables of a class template's instance name (`Square<int64>`, which main constructs no more)
      // were made on demand for them: each has lost that naming (noteLost), and goes in the next rebuild unless another text
      // reaches it, its name released, so that the instance used again makes its own. What the class held goes with it when
      // nothing else holds or uses it (heldBefore). Until 2026-12-22 codegen ran in full for such an instance: 1.9 s of an edit
      // of the game, not 0.04, for each function that hands a lambda to a polymorphic class template (`Hook<F>`), whose
      // instance is another one after an edit of that function (specs
      // kpp/server_lambda_handed_to_a_polymorphic_class_template_edited_is_incremental,
      // kpp/server_polymorphic_class_instance_called_by_name_no_longer_used).
      for (const Ty* key : goneKeys)
      {
        const StructInfo& info = sh.structs[key];
        takeTableOut(info.vtableName, info.vtableText);
        takeTableOut(info.typeInfoName, info.descriptorText);
        irNamesIn(info.vtableText, [&](size_t at, size_t length) { noteLost(std::string_view(info.vtableText).substr(at, length), std::string()); });
        heldBefore.insert(heldBefore.end(), info.fieldTypes.begin(), info.fieldTypes.end());
        heldBefore.insert(heldBefore.end(), info.memberTypes.begin(), info.memberTypes.end());
      }
      forgetSpellings(goneLayouts);
      for (const Ty* key : goneKeys)
      {
        for (const std::string& helper : classHelpers(sh.structs[key]))
        {
          if (sh.definedIn.count(helper))
            goneHelpers.push_back(helper);
          if (!dropDestructorHelper(helper))
          {
            out.declined = "the helper " + helper + " of " + e.types.toString(key, &e.symbols) + ", which nothing uses now, is in every module's shared definitions";
            return out;
          }
        }
        if (sh.structs[key].complete)
          --sh.result.structs;
        sh.typeLinesGone.insert(sh.structs[key].name);
        sh.takeOutLayout(key);
        dropDebugClass(key);
        layoutsGone.insert(key);
      }
      onEachEmitter([](Emitter& em) { em.forgetLayoutAnswers(); });
      sh.finalLayouts.clear();
      sh.finalSizes.clear();
      sh.finalDestruction.clear();
    }
    // The global constants made for one of those types go with it: a static member of a class instance made for a lambda's
    // closure (`std::FunctionOnHeap<closure>::operations`, which names the functions made for the closure), a variable
    // template's object for one. The new closure's has the name, and its first use makes it. Until 2026-12-22 the old one
    // stayed, taken for the new one's: the functions it names went with the old closure and nothing asked for the new one's (a
    // function that hands a std::Function a lambda of more than 48 bytes, edited, did not link), and one whose value the
    // closure's type gives (`template<typename F> constexpr usize resultSize = sizeof(decltype(declval<F>()()));`) kept the old
    // value, silently (specs kpp/server_lambda_held_on_a_function_heap_edited_links,
    // kpp/server_static_member_made_for_a_lambda_follows_its_edit,
    // kpp/server_variable_template_s_object_for_a_lambda_follows_its_edit). One whose functions stay (above) stays with them.
    std::vector<std::string> goneGlobals;
    for (const auto& [name, member] : sh.instanceGlobalMembers)
      if (gone(member.second) && !builtAtStartup(name))
        goneGlobals.push_back(name);
    for (const auto& [name, object] : sh.variableObjects)
      if (std::any_of(object.named.begin(), object.named.end(), [&](const Ty* t) { return gone(t); }) && !builtAtStartup(name))
        goneGlobals.push_back(name);
    // (and a static member of a class that a replaced body declares: `struct Sizes { static constexpr i32 all[] = {1, 2}; };`, and
    // a constant that it declares and a lambda in it reads without capturing it, Emitter::localName: until 2026-12-25 one edited had
    // the whole program generated again, and one that a line was added above kept its line for a debugger)
    std::vector<const Decl*> goneMembers;
    for (const auto& [decl, name] : sh.globals)
      if (decl->parent && (decl->parent->kind == NodeKind::ClassDecl || Emitter::isAutomaticLocal(decl)) && goneDecl(decl) &&
          !builtAtStartup(name) && !keptGlobal(sh, name).definition.empty())
      {
        goneMembers.push_back(decl);
        goneGlobals.push_back(name);
      }
    for (const Decl* decl : goneMembers)
      sh.globals.erase(const_cast<Decl*>(decl));
    for (const std::string& name : goneGlobals)
      dropGlobal(name);
    forgetGlobals();
  }
  // So do those of a changed layout's class made again under its name (dropped, its layout held as it was by keptTables, and
  // gone: a local class of an instance checked again as it read the changed class), whose new class's table differs (a
  // function its base overrides now, a slot its base adds). Until 2026-12-15 they stayed, the module's record of their names
  // keeping the new class's out, SILENT: a function template's local class went on calling its base's base's function through
  // its table once an override of it was added to its base (kpp/server_local_class_of_an_instance_follows_its_base_s_table).
  // What such a table alone named goes with it, as above: until 2026-12-23 a class that lost its base in the edit that gave the
  // base a data member left the base's functions (spec kpp/server_class_losing_its_base_as_that_gets_a_member_leaves_no_code).
  for (const KeptTables& kept : keptTables)
    if (layoutsGone.count(kept.key))
    {
      irNamesIn(kept.vtableText, [&](size_t at, size_t length) { noteLost(std::string_view(kept.vtableText).substr(at, length), std::string()); });
      takeTableOut(kept.vtableName, kept.vtableText);
      takeTableOut(kept.typeInfoName, kept.descriptorText);
    }
  // And of a polymorphic class instance that the rebuild before this one found used by no text, whose layout goes below: until
  // 2026-12-23 the destructor that does nothing, which its table alone had named (@kpp.nodtor), stayed (spec
  // kpp/server_class_instance_taken_out_takes_the_destructor_its_table_named).
  for (const Ty* t : unusedBefore)
    if (auto it = sh.structs.find(t); it != sh.structs.end())
    {
      const StructInfo& info = it->second;
      irNamesIn(info.vtableText, [&](size_t at, size_t length) { noteLost(std::string_view(info.vtableText).substr(at, length), std::string()); });
      takeTableOut(info.vtableName, info.vtableText);
      takeTableOut(info.typeInfoName, info.descriptorText);
    }
  // How each function that goes was declared: one emitted again may be declared otherwise. (With those that builds before took out
  // which wrote no module, as the texts still declare them so: `i16 twice(i32 x)`, taken out with a variable that holds its address by
  // an edit that leaves an error, may be put back with it as an i64 function; spec
  // kpp/server_function_put_back_with_another_type_after_an_error_is_declared_anew.)
  NameKeyMap<std::string> declaredBefore = std::exchange(sh.declaredInTexts, {});
  for (const std::string& name : droppedNames.names)
  {
    sh.lambdaInstances.erase(name);
    sh.thunkClosures.erase(name);
    sh.definedIn.erase(name);
    if (auto it = sh.declareLines.find(name); it != sh.declareLines.end())
      declaredBefore.emplace(name, std::move(it->second));
    sh.declareLines.erase(name);
  }
  // After errors, a lambda's operator that failed is marked emitted without a definition: emitted
  // again by its writer (a function with an error, emitted again above).
  if (hadErrors)
  {
    for (auto& [t, info] : sh.closures)
      if (!sh.definedIn.count(info.functionName))
        sh.closuresEmitted.erase(t);
    erase_if(sh.lambdaInstances, [&](const auto& made) { return !sh.definedIn.count(made.first); });
  }
  sh.functions -= std::min<size_t>(sh.functions, droppedFunctions);
  // (the exception runtime is written once, after a build from scratch emitted every function
  // (finishExceptionRuntime): a first throw, or on Windows a first noexcept function whose catchpad
  // names kpp.eh.filter.noexcept, needs it written again, which a rebuild does not do)
  // (So are the functions that a failed assert calls and those that register the destructor of a static object or a thread_local:
  // finishAssertRuntime, finishProgramExitRuntime, finishThreadExitRuntime. Until 2026-12-29 a program without the standard library, which
  // has a use of each, did not link after its first one, "undefined symbol: kpp_assert_failed": spec
  // kpp/server_first_assert_and_first_static_object_with_a_destructor_have_their_runtime.)
  bool exceptionsBefore = sh.usesExceptions, noexceptFilterBefore = sh.usesNoexceptFilter;
  const bool assertBefore = sh.usesAssert, programExitBefore = sh.usesProgramExit, threadExitBefore = sh.usesThreadExit;
  for (auto& em : emitters)
  {
    em->errors.clear();
    em->failedFunctions.clear();
    em->failedStartups.clear();
    em->failedUses.clear();
    em->failedAt.clear();
    em->failedRequests.clear();
    em->failedLayouts.clear();
    em->erroring.clear();
    em->erroringInstances.clear();
    em->shownInstances.clear();
    em->layoutErrors.clear();
    em->erroredGlobals.clear();
    em->unattributedErrors = false;
    em->judged = {};
    em->hiddenErrors = 0;
    em->notePlaceLost = false;
  }
  // An enumeration whose enumerators an edit changed (changedEnums): what codegen generated for it is made again as a build from
  // scratch makes it from its enumerators now. The functions that switch on its values, str(), isValid(), enumeratorName() and
  // the enum-name intrinsic's `kpp.enumName.E`, are written once for the program and homed in one module (in a debug build of
  // several modules: the one this rebuild takes): each one written goes from its home and is written again here, a first use
  // of this build, homed below as those are, in the module its name hashes to. A string of an enumerator's name that they name
  // first goes into the shared declarations with them (below); one they named and name no more would stay there, where a build
  // from scratch has none: codegen in full (an enumerator taken out or renamed). Its values and its count, where code took their
  // addresses (`@"E::values" = linkonce_odr constant [3 x i8] [...], comdat`), are constant data as a constant's whose value
  // changed: their new definitions take the kept ones' places (constantLines). With --debug-info its debug
  // type lists its enumerators, in each module piece that holds it (Shared::PieceTrace): made again for this build, and those
  // modules assembled again (enumDebugModules). What read its list or its enumerators the resolver walked again, emitted again
  // here (changedBodies, instancesOf).
  std::vector<unsigned> enumDebugModules;
  // (a piece with no trace, or one not complete, may hold it: its module assembled again too; a piece given to an edited
  // file now has none, its module assembled again anyway)
  auto holdersAgain = [&](std::vector<uint64_t> keys)
  {
    std::sort(keys.begin(), keys.end());
    std::vector<char> holds(keys.empty() ? 0 : sh.outputModules(), 0);
    onParts(holds.size(), [&](size_t piece)
    {
      holds[piece] = piece >= sh.pieceTraces.size() || !sh.pieceTraces[piece].complete ||
                     std::any_of(sh.pieceTraces[piece].debugTypes.begin(), sh.pieceTraces[piece].debugTypes.end(),
                                 [&](const Shared::TakenDebugType& taken) { return std::binary_search(keys.begin(), keys.end(), taken.key); });
    });
    for (unsigned piece = 0; piece < holds.size(); ++piece)
      if (holds[piece])
        enumDebugModules.push_back(piece < 2 * sh.moduleCount ? piece % sh.moduleCount : sh.editModule(piece - 2 * sh.moduleCount));
  };
  if (!changedEnums.empty())
  {
    auto stringsIn = [](std::string_view text)
    {
      std::set<std::string> names;
      irNamesIn(text, [&](size_t at, size_t length)
      {
        if (text.substr(at, length).starts_with("@.str."))
          names.insert(std::string(text.substr(at, length)));
      });
      return names;
    };
    for (const Decl* d : changedEnums)
    {
      auto* en = static_cast<EnumDecl*>(const_cast<Decl*>(d));
      const Ty* t = e.types.enumType(en);
      // (one never written is written by its first use, if any)
      auto writtenAgain = [&](const std::string& name, const std::function<void()>& write)
      {
        if (!sh.declaredNames.contains(name))
          return true;
        std::string before;
        size_t keptAt = 0;
        const bool homed = sh.definedIn.count(name) != 0;
        if (homed && (!dropDestructorHelper(name, &before) || before.empty()))
        {
          out.declined = "the function " + name + " of an edited enumeration, which its home module does not define";
          return false;
        }
        if (!homed)
        {
          // (in the shared definitions every module carries: `$name = comdat any` and its definition, one entry of them)
          before = sharedEntryOf(sh.shared.text, name);
          keptAt = sh.shared.text.starts_with(before) ? 0 : sh.shared.text.find("\n" + before) + 1;
          if (before.empty())
          {
            out.declined = "the function " + name + " of an edited enumeration, which the shared definitions do not have";
            return false;
          }
        }
        sh.declaredNames.release(name);
        const size_t from = sh.shared.entries.size();
        try
        {
          write();
        }
        catch (Emitter::Unsupported&)
        {
          // (an enumerator whose value the edit mistyped, or whose evaluation fails now: until 2026-12-24 nothing caught this, and the
          // compile server ended in the middle of the build; spec kpp/server_enumerator_s_value_that_is_wrong_for_a_while)
          out.declined = "the function " + name + " of an edited enumeration, a value of which cannot be computed now";
          return false;
        }
        std::set<std::string> now;
        for (size_t i = from; i < sh.shared.entries.size(); ++i)
          for (const std::string& s : stringsIn(sh.shared.entries[i]))
            now.insert(s);
        if (!homed)
        {
          // (its definition now takes the kept one's place, where it sorts the same: its first two lines are the kept one's. At
          // once: what asks below which texts name a string or a function reads the shared definitions as they are now)
          const std::string head = before.substr(0, before.find('\n', before.find('\n') + 1) + 1);
          if (sh.shared.entries.size() != from + 1 || !sh.shared.entries[from].starts_with(head))
          {
            out.declined = "the function " + name + " of an edited enumeration, which is written again otherwise";
            return false;
          }
          if (sh.shared.entries[from] != before)
          {
            sh.shared.text.replace(keptAt, before.size(), sh.shared.entries[from]);
            sharedReplaced = true;
          }
          sh.shared.entries.resize(from);
        }
        for (const std::string& s : stringsIn(before))
          if (!now.count(s))
            sh.globalsUnchecked.insert(s);
        return true;
      };
      for (Decl* m : en->members)
        if (m->kind == NodeKind::FunctionDecl &&
            (m->builtin == BUILTIN_EnumStr || m->builtin == BUILTIN_EnumEnumeratorName || m->builtin == BUILTIN_EnumIsValid))
        {
          auto* f = static_cast<FunctionDecl*>(m);
          const std::string name = e.functionName(f, {}, nullptr);
          if (!writtenAgain(name, [&] { if (sh.declaredNames.claim(name)) e.emitEnumStr(f, name, nullptr); }))
            return out;
        }
      if (!writtenAgain(e.enumNameFunctionName(en, t), [&] { e.enumNameFunction(en, t, en); }))
        return out;
      // (where no code took its address its reads are folded, emitted again with their readers)
      for (Decl* m : en->members)
        if (m->kind == NodeKind::VariableDecl && (m->builtin == BUILTIN_EnumValues || m->builtin == BUILTIN_EnumCount) && sh.globals.count(m) &&
            !keptConstantGlobal(sh, e, m, constantLines, exitsChanged))
        {
          out.declined = "the constant data " + sh.globals.at(m) + " of an edited enumeration, which cannot be made again";
          return out;
        }
      if (sh.fullDebugInfo)
      {
        try
        {
          (void)e.debugType(t); // (made again with this build's generation: Emitter::debugType)
        }
        catch (Emitter::Unsupported&)
        {
          // (as with the functions above, where no code asks for one of them: until 2026-12-30 nothing caught this, and the compile server
          // ended in the middle of the build; spec kpp/server_enumerator_s_value_that_is_wrong_for_a_while_is_described_again)
          out.declined = "the description of " + e.types.toString(t, &e.symbols) + ", an edited enumeration, a value of which cannot be computed now";
          return out;
        }
        holdersAgain({debugClassKey(t)});
      }
    }
  }
  std::erase_if(sh.closureCalls, [&](const auto& call) { return goneLambda(call.second) || oldClosure(call.second); });
  // Level by level as the build emitted them: the functions of depth d with the first uses those of
  // depth d - 1 asked for, after all of those (a closure's call operator goes to the function that
  // uses it first, as the build decided it level by level).
  std::set<std::vector<const void*>> assertsChecked; // (LayoutStaticAssert::key)
  size_t assertRounds = 0;
  const size_t startupsKept = sh.startups.size();
  for (unsigned depth = 0;; ++depth)
  {
    if (auto it = holding.find(depth); it != holding.end())
    {
      for (Instantiation& item : it->second)
        level.push_back(std::move(item));
      holding.erase(it);
    }
    // (depth 0 runs for the globals' constructors and the closures' operators alone: until 2026-12-12 constructors with no
    // function to emit again went unemitted, their globals undefined at the link)
    if (level.empty() &&
        (depth > 0 || (operators.empty() && ownOperators.empty() && globalsAgain.empty() && startupGlobals.empty() && membersAnew.empty() &&
                       constantsAnew.empty())))
    {
      if (!holding.empty())
      {
        depth = holding.begin()->first - 1; // nothing asked for in between
        continue;
      }
      // Everything is emitted again: the static_asserts on a class's size or alignment, which the checker leaves to the layouts,
      // checked as a build from scratch checks them once everything is emitted (generateLLVM), every one: a layout may have
      // changed, and a walk done again may have met a new one. Until 2026-12-12 no rebuild checked them, and a body edit or a
      // data member added that made one fail built, silently (kpp/server_static_assert_on_a_class_size_is_checked_again). A
      // layout one builds can ask for functions, which go on; a failed one is an error of no function's (codegen in full).
      // So are the class instances' (those that the edit's own checks have not looked at yet: forgetInstanceChecks), whose
      // checks leave theirs to the layouts, before the layouts are asked, as a build from scratch checks them (until 2026-12-15
      // after codegen, by the driver's report of the checker's errors: an instance's assert that an edit made fail was left
      // to no layout but the one an earlier build left, kpp/server_class_instance_s_static_assert_follows_its_argument_s_new_base).
      out.instanceAssertsChecked = e.global.checkInstanceStaticAsserts(out.instanceAssertsChecked, assertRounds++);
      bool checked = false;
      for (const GlobalScope::LayoutStaticAssert& a : e.global.layoutStaticAsserts())
        if (assertsChecked.insert(a.key).second)
        {
          e.checkLayoutAssert(a);
          checked = true;
        }
      // And the call operators that code emitted now calls and no code's emission made, as in a build from scratch. Until 2026-12-30 the
      // first call of an `F()(n)`, F = decltype([](i32 n) { ... }), put in by an edit did not build ("clang rejected module"; spec
      // kpp/server_first_call_of_a_lambda_that_only_its_type_makes).
      const size_t unmade = checked ? 0 : emitUnmadeOperators(sh, emitters);
      out.emittedAgain += unmade;
      if (!checked && !unmade)
        break;
      collectNextLevel(emitters, level);
      continue;
    }
    out.emittedAgain += level.size();
    std::atomic<size_t> next{0};
    auto work = [&](unsigned i)
    {
      Emitter::NotesReads noted(*emitters[i]);
      for (size_t k; (k = next++) < level.size();)
        emitInstantiation(*emitters[i], level[k]);
    };
    onThreads(threadsForLevel(level.size(), session.threads), work);
    if (depth == 0)
      for (auto& em : emitters)
        for (const auto& [name, request] : em->levelRequests)
          askedByProgram.insert(name);
    if (depth == 0)
    {
      std::unordered_set<const VariableDecl*> started; // (one that the edit changed and that had an error is on the list twice)
      for (VariableDecl* v : startupGlobals)
        if (started.insert(v).second)
          emitters[0]->emitStartupGlobal(v);
    }
    // (the kept code names them, or none any more: asked about once all is emitted). One whose definition fails now with an error that each
    // function naming it tells ("a use of the global ..., whose definition failed"): codegen in full where one of them stays.
    auto madeNow = [&](VariableDecl* v, const Ty* classTy, const std::string& name)
    {
      const size_t errorsBefore = emitters[0]->errors.size();
      emitters[0]->emitStartupGlobal(v, classTy);
      sh.globalsUnchecked.insert(name);
      if (emitters[0]->errors.size() == errorsBefore || namedByKept(sh, NameKeySet{name}, globalsGoing, onParts).empty())
        return true;
      out.declined = "the definition of " + name + ", which a text that stays names, has an error now";
      return false;
    };
    if (depth == 0)
    {
      NameKeySet made; // (one with an error before is on the list twice where a text names it)
      for (const auto& [v, classTy] : membersAnew)
        if (const std::string name = memberName(v, classTy); made.insert(name).second && !madeNow(v, classTy, name))
          return out;
      for (const auto& [v, name] : constantsAnew)
        if (made.insert(name).second && !madeNow(v, nullptr, name))
          return out;
    }
    if (depth == 0)
      for (const Shared::GlobalInit& g : globalsAgain)
      {
        Emitter& em = *emitters[0];
        // One that is constant data now (an edit made what its initializer calls read no global built at startup, a build fixed
        // the function a constexpr global's initializer calls after one with an error in it): its readers fold it in a build from
        // scratch. Codegen in full: until 2026-12-13 its constructor was emitted again, the program the same, its code not a
        // build from scratch's (kpp/server_constant_global_that_stops_being_a_constant).
        if (constantNow(em, g))
        {
          out.declined = "the global " + g.name + " is built at startup, and its initializer is a constant now";
          return out;
        }
        // Its initializer and type as a build from scratch takes them (globalForOnce), under its class's arguments: an edit of an
        // initializer alone puts the new one in the kept declaration (BodyGraft), and the record holds the one it was emitted
        // with. Until 2026-12-13 that one was emitted again: `i32 g = pick() + 10;` kept building `pick()`, silently
        // (kpp/server_global_built_at_startup_takes_its_edited_initializer).
        TemplateArgs args; // (a variable template's object's as they are: its class's among them)
        VariableDecl* def = g.definition ? g.definition : em.variableDefinition(g.v, g.classTy);
        const bool instance = g.classTy || !g.args.empty();
        if (!g.args.empty())
          args.pairs = g.args;
        else if (g.classTy)
          args = em.global.definitionArgs(def, em.global.classArgsOf(g.classTy));
        Expr* init = instance ? em.instanceInitializer(def, args) : def->init;
        const Ty* declared = instance ? em.global.typeOfDeclIn(g.v, args) : em.global.typeOfDecl(g.v);
        if (declared != g.t)
        {
          out.declined = "the global " + g.name + " is built at startup, and its type is another now";
          return out;
        }
        Emitter::ArgsScope argsScope(em, instance ? &args : nullptr);
        Restore<const Ty*> classRestore(em.currentClassTy);
        em.currentClassTy = g.classTy;
        const Emitter::ErrorsSoFar before = em.errorsSoFar();
        try
        {
          em.startupAt = g.startupAt;
          em.emitGlobalConstructor(g.v, g.name, g.t, init, g.at, g.perThread, g.definition, g.build);
          em.startupAt.reset();
        }
        catch (Emitter::Unsupported&)
        {
          em.startupAt.reset();
          // For an error that the checker reported (`const Counter counter{doubled(4)};`, doubled renamed) those that read it say nothing more
          // (globalFor), and the next build makes it again. Until 2026-12-30 codegen in full (spec
          // kpp/server_error_in_a_global_s_initializer_keeps_the_rest_of_the_program).
          if (!g.args.empty() || (em.lastFailureAsked && !(def->file && def->endToken > def->token && em.global.checkerErrorWithin(def->file, def->token, def->endToken - 1))))
          {
            out.declined = "the constructor of " + g.name + " could not be emitted";
            return out;
          }
          em.takeErrorsBack(before);
          ++em.hiddenErrors;
          sh.failedGlobals[{g.v, g.classTy}] = {"a use of the global " + em.shownVariable(g.v, g.classTy) + ", whose definition failed (" + em.lastFailure + ")", false};
          sh.erroredGlobals.insert({g.v, g.classTy, g.name});
          continue;
        }
        ++out.emittedAgain;
      }
    if (depth == 0)
      for (const Operator& o : operators) // (none made again by its writer meanwhile)
      {
        try
        {
          emitters[0]->emitCallOperatorOnDemand(o.closure, o.callType, o.name);
        }
        catch (Emitter::Unsupported&)
        {
          out.declined = "the call operator " + o.name + " could not be emitted";
          return out;
        }
        ++out.emittedAgain;
      }
    if (depth == 0)
      for (const Ty* t : ownOperators)
      {
        const Shared::OwnOperator own = sh.ownCallOperators.at(t);
        bool emitted = false;
        try
        {
          emitted = own.unmade ? emitters[0]->emitUnmadeCallOperator(t)
                               : emitters[0]->emitOwnCallOperator(t, own.instance, emitters[0]->lambdaOf(t));
        }
        catch (Emitter::Unsupported&)
        {
        }
        if (!emitted)
        {
          out.declined = "the call operator of a constant's lambda (" + e.types.toString(t, &e.symbols) + ") could not be emitted again";
          return out;
        }
        ++out.emittedAgain;
      }
    collectNextLevel(emitters, level);
  }
  if (!sh.closureOfOther.empty())
  {
    out.declined = "the closure of " + sh.closureOfOther + ", which has another type now beside what was made for the one it had";
    return out;
  }
  gatherProgramFunctions(sh, emitters, 1);
  // (a static member of a class template's instance that the emission named first, built at startup)
  startupsChanged = startupsChanged || sh.startups.size() != startupsKept;
  // The program's entry (emitEntry), written again with main: it calls main with argc and argv or without, as main takes them,
  // and names main's line in its debug information; a session made by a build whose main failed has none. The one a full
  // build writes: main's, or on Windows wmain's when the program has no main. The old one is a dropped text of its module, the
  // new one a text emitted now, sorted in among the kept ones as from scratch, and its module assembled again when it changed.
  // Until 2026-12-12 the new one took the old one's place, out of order when its name changed (Windows: main's parameters choose
  // main or wmain), and --verify-incremental said "what it wrote differs". Main added (to a program that had none, its build
  // failing to link) is written too: until 2026-12-13 only main emitted again was, and the program linked no entry
  // ("undefined symbol: main") until a build from scratch.
  if (mainAdded || owners.count("@kpp.main") || owners.count("@kpp.wmain"))
  {
    auto isEntry = [](const Shared::Definition& d)
    { return d.owner.empty() && (d.text.starts_with("define i32 @main(") || d.text.starts_with("define i32 @wmain(")); };
    auto literalsOf = [](const std::string& text, auto&& each)
    {
      irNamesIn(text, [&](size_t at, size_t length)
      {
        std::string_view name = std::string_view(text).substr(at, length);
        if (name.starts_with("@.str.") || name.starts_with("@.wstr.") || name.starts_with("@.data.") ||
            name.starts_with("@.params."))
          each(name);
      });
    };
    NameKeySet entryLiterals; // (the old one's)
    for (unsigned k = 0; k < sh.moduleCount; ++k)
    {
      std::vector<Shared::Definition>& defs = sh.definitions[k];
      Dropped& was = dropped[k];
      for (size_t i = 0; i < was.keptDefinitions && i < defs.size();)
      {
        if (!isEntry(defs[i]))
        {
          ++i;
          continue;
        }
        literalsOf(defs[i].text, [&](std::string_view name) { entryLiterals.insert(std::string(name)); });
        was.definitions.insert(std::upper_bound(was.definitions.begin(), was.definitions.end(), defs[i].text), defs[i].text);
        defs.erase(defs.begin() + ptrdiff_t(i));
        --was.keptDefinitions;
      }
    }
    if (!e.emitEntry("@kpp.main") && sh.target.windows())
      e.emitEntry("@kpp.wmain");
    // (a literal the old one named and the new one does not, a message of the code that makes main's arguments UTF-8 on Windows:
    // in the shared declarations, as a full build's entry is shared code, it stays there, defined in its home module, where a
    // build from scratch has none)
    for (unsigned k = 0; k < sh.moduleCount && !entryLiterals.empty(); ++k)
      for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
        if (isEntry(sh.definitions[k][i]))
          literalsOf(sh.definitions[k][i].text, [&](std::string_view name)
          {
            if (auto it = entryLiterals.find(name); it != entryLiterals.end())
              entryLiterals.erase(it);
          });
    if (!entryLiterals.empty())
    {
      out.declined = "the program's entry no longer names " + *std::min_element(entryLiterals.begin(), entryLiterals.end()) +
                     ", a literal of the shared declarations";
      return out;
    }
  }
  // A program function taken out that a text still names, kept or emitted now: its declaration stays (`int readA();`, its
  // definition taken out), so the walks of its callers read no change, and nothing defines it now. A build from scratch says it
  // "is used, but no definition of it was found" (generate: Shared::undefinedUses); here no module would declare it (clang:
  // "use of undefined value"). Codegen in full gives the error. Until 2026-12-13 the server's build failed with clang's or the
  // link's message (the edit fuzzer, seed 47: a global's initializer that called it).
  {
    NameKeySet takenOut;
    std::vector<size_t> lengths;
    for (FunctionDecl* f : removed)
      if (e.isProgramFunction(f))
        if (std::string name = e.functionName(f, {}, nullptr); !sh.definedIn.count(name) && takenOut.insert(name).second)
          lengths.push_back(name.size());
    std::vector<std::string> namedIn(takenOut.empty() ? 0 : sh.moduleCount); // (by module, the first its texts name)
    onParts(namedIn.size(), [&](size_t k)
    {
      std::string& named = namedIn[k];
      auto look = [&](std::string_view text, size_t at, size_t length)
      {
        if (named.empty() && std::find(lengths.begin(), lengths.end(), length) != lengths.end() &&
            takenOut.count(text.substr(at, length)))
          named = std::string(text.substr(at, length));
      };
      for (const Shared::Definition& d : sh.definitions[k])
        for (auto [at, length] : d.names)
          look(d.text, at, length);
      for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
        irNamesIn(o.text, [&](size_t at, size_t length) { look(o.text, at, length); });
    });
    for (const std::string& named : namedIn)
      if (!named.empty())
      {
        out.declined = "the function " + named + ", taken out, is named by a text that stays or is emitted now";
        return out;
      }
  }
  // A program function used where no definition of it is found now (Shared::undefinedUses: noted by the emission that declared
  // it, this build's or one before, whose function failed on another error): a build from scratch says it "is used, but no
  // definition of it was found" (generate). Codegen in full gives the error. Until 2026-12-14 a definition taken out (its
  // declaration kept) while its one caller failed on another error, or with its last call, gave no such error: no text that
  // stayed named it, and the caller emitted again once fixed, or the call added again, found its name claimed by the definition
  // that went and noted no use; the build failed with clang's "use of undefined value" (found by the edit fuzzer, seed 127; spec
  // kpp/server_function_used_with_its_definition_taken_out_while_its_caller_fails_is_reported).
  if (!sh.stubMissing)
    for (const auto& [name, f] : sh.undefinedUses)
      if (!sh.definedIn.count(name))
      {
        out.declined = "the function " + name + " is used, but no definition of it was found";
        return out;
      }
  // What the texts emitted now ask for under a name that was taken (Emitter::askedTaken): one whose kept definition is of another
  // function, an overload that the arguments took before the edit, is dropped and made of the function asked for, by a rebuild of its
  // own (rebuildLLVM). Until 2026-12-23 the program went on with the other overload, SILENT: `i32 toText() const` put in Item, where
  // `textOf(const T& t) requires (requires { t.toText(); })` stands beside `textOf(const T& t)` (spec
  // kpp/server_overload_that_an_edit_has_taken_instead_of_another_of_its_name).
  std::vector<std::string> takenOverNow;
  std::map<std::string, Instantiation> askedTaken; // (each of its first requester by name, as collectNextLevel has it)
  for (auto& em : emitters)
  {
    for (Instantiation& item : em->askedTaken)
      if (auto [it, isNew] = askedTaken.try_emplace(item.name, item); !isNew && item.requestedBy < it->second.requestedBy)
        it->second = std::move(item);
    em->askedTaken.clear();
  }
  {
    std::vector<std::unordered_map<std::string_view, const Instantiation*>> byModule(sh.moduleCount);
    std::vector<std::vector<const Instantiation*>> others(sh.moduleCount + 1);
    for (const auto& [name, item] : askedTaken)
    {
      if (auto home = sh.definedIn.find(name); home != sh.definedIn.end() && home->second < sh.moduleCount)
        byModule[home->second].emplace(name, &item);
      // (one that failed when it was emitted again, `toText()` taken out of Item: its errors are no more the program's)
      if (std::any_of(emitters.begin(), emitters.end(), [&, &name = name, &item = item](const std::unique_ptr<Emitter>& em)
          {
            auto failed = em->erroringInstances.find(name);
            return failed != em->erroringInstances.end() && failed->second.f != item.f;
          }))
        others.back().push_back(&item);
    }
    onParts(sh.moduleCount, [&](size_t k)
    {
      if (!byModule[k].empty())
        for (const Shared::Definition& d : sh.definitions[k])
          if (d.emitted)
            if (auto item = byModule[k].find(d.name); item != byModule[k].end() && d.emitted->f != item->second->f)
              others[k].push_back(item->second);
    });
    for (const std::vector<const Instantiation*>& items : others)
      for (const Instantiation* item : items)
      {
        session.takenOver.insert_or_assign(item->name, *item);
        session.takenOverAll.insert_or_assign(item->name, *item);
      }
    for (const auto& [name, item] : session.takenOver)
      takenOverNow.push_back(name);
  }
  // The functions made on demand that the dropped texts named: one that the texts emitted now do not name may be named by no
  // text any more (the edit took out its last call), and a build from scratch does not make such a function. Whether some
  // text still reaches it is asked of every text (unreachedOnDemand: a pass over the program's definitions, so only when a
  // name was lost). What a definition emitted now names is not lost, when that definition is a program function's or its
  // function did not lose a naming itself. A build with errors lacks the texts of the functions that failed, and a check
  // writes nothing: asked by the first build without errors that writes its modules (Shared::onDemandUnchecked). The
  // unreached ones go in a rebuild of their own (rebuildLLVM), and this one assembles no module.
  // And the polymorphic class instances whose layout a dropped text used (and that are still laid out): such a class's member
  // functions and its tables keep each other once nothing else uses it, the functions named by the vtables, the layout used
  // by the functions (kpp/server_polymorphic_class_instance_no_longer_used: `Square<int64>` gone from main left its area()).
  // A class that is no instance has the program's own functions for members, which are always emitted. One whose layout a
  // definition emitted now uses lost nothing, as a name does not.
  // So may one that a layout held which went or changed (`class Square<T> : public Sides<T>`, a data member taken out).
  std::unordered_set<const Ty*> lostLayouts;
  auto layoutLostIn = [&](std::unordered_set<const Ty*>& lost, const Ty* used)
  {
    while (used && used->kind == TyKind::Array)
      used = used->inner;
    if (const Ty* t = used ? layoutKey(used) : nullptr; t && !t->args.empty())
      if (auto it = sh.structs.find(t); it != sh.structs.end() && it->second.polymorphic && !it->second.vtableText.empty())
        lost.insert(t);
  };
  auto layoutLost = [&](const Ty* used) { layoutLostIn(lostLayouts, used); };
  // A class's own member functions are no use of it, neither one dropped nor one emitted now, and what an instance made for it uses, a
  // template given it, is none until the program is found to name that one. Until 2026-12-30 any definition emitted now kept the layout:
  // `Poly<u8>`, whose last use an edit took out that also changed Poly's `ask`, stayed with its tables, its destructor and `ask`, emitted
  // again for the tables alone (--verify-incremental: "what it wrote differs"; spec
  // kpp/server_polymorphic_class_instance_goes_with_its_last_use_though_its_member_is_edited).
  for (const std::vector<const Ty*>* list : {&std::as_const(usesLost), &std::as_const(heldBefore), &unusedBefore})
    for (const Ty* used : *list)
      layoutLost(used);
  for (const Ty* t : unusedBefore)
    if (auto it = sh.structs.find(t); it != sh.structs.end())
      for (const std::vector<const Ty*>* fields : {&it->second.fieldTypes, &it->second.memberTypes})
        for (const Ty* f : *fields)
          layoutLost(f);
  // Which texts name each of `asked`, global constants (`@X`) and types (`%X`) of the shared declarations: per part, the modules
  // first (a module's definitions, static locals and own declarations), then the shared texts; per name, NamedByModule where a
  // module's own text does, NamedByShared where a shared one does, among them a function of the shared definitions homed in the
  // module (a destructor helper, an enumeration's str()). A definition's own name is no use of it, nor are those in the
  // definition of a constant that is no more (Shared::globalsGone) or in the functions that build or destroy the constant.
  // (withDeclarations false: the shared declarations are not asked. ownApart false: those functions' names are uses, as
  // where a module that has one takes the constant's declaration.)
  constexpr char NamedByModule = 1, NamedByShared = 2;
  auto textsNaming = [&](const std::vector<std::string>& asked, bool withDeclarations = true, bool ownApart = true)
  {
    NameViewKeyMap<uint32_t> index;
    NameFilter like(asked.size());
    size_t shortest = SIZE_MAX, longest = 0;
    bool types = false;
    NameKeyMap<uint32_t> ownFunctions; // (of the constants asked about: each one's number)
    for (const std::string& name : asked)
    {
      if (ownApart)
        for (std::string& function : functionsOf(name))
          ownFunctions.emplace(std::move(function), uint32_t(index.size()));
      index.emplace(name, uint32_t(index.size()));
      like.add(name);
      shortest = std::min(shortest, name.size());
      longest = std::max(longest, name.size());
      types = types || name.starts_with("%");
    }
    std::vector<std::string_view> shared;
    auto addShared = [&](std::string_view text)
    {
      constexpr size_t together = size_t(256) << 10;
      while (!text.empty())
      {
        const size_t end = text.size() > together ? text.find('\n', together) : std::string_view::npos;
        shared.push_back(text.substr(0, end == std::string_view::npos ? end : end + 1));
        text.remove_prefix(shared.back().size());
      }
    };
    addShared(sh.shared.text);
    if (withDeclarations)
      eachKeptDeclarations(sh, addShared);
    for (const SharedText* text : {&sh.shared, &sh.decls})
      if (withDeclarations || text == &sh.shared)
        for (const std::string& entry : text->entries)
          addShared(entry);
    std::vector<std::vector<char>> namedBy(sh.moduleCount + shared.size());
    onParts(namedBy.size(), [&](size_t part)
    {
      std::vector<char> found(asked.size(), 0);
      uint32_t own = UINT32_MAX; // (the constant that the text being read builds or destroys)
      auto ownOf = [&](const std::string& owner)
      {
        auto it = ownFunctions.empty() ? ownFunctions.end() : ownFunctions.find(owner);
        return it == ownFunctions.end() ? UINT32_MAX : it->second;
      };
      auto look = [&](std::string_view name, char by)
      {
        if (name.size() >= shortest && name.size() <= longest)
          if (auto it = index.find(name); it != index.end() && it->second != own)
            found[it->second] |= by;
      };
      auto scan = [&](std::string_view text, char by)
      {
        for (size_t from = 0; from < text.size();)
        {
          size_t end = text.find('\n', from);
          end = end == std::string_view::npos ? text.size() : end + 1;
          std::string_view line = text.substr(from, end - from);
          from = end;
          if (line.starts_with("%"))
            continue; // (a type's line: what takes it is told by the types it names, TypeLine::uses)
          if (const size_t is = line.starts_with("@") ? line.find(" = ") : std::string_view::npos; is != std::string_view::npos)
            line.remove_prefix(is);
          irNamesIn(line, [&](size_t at, size_t length) { look(line.substr(at, length), by); });
          if (types)
            Emitter::typeNamesIn(line, [&](std::string_view name) { look(name, by); });
        }
      };
      if (part >= sh.moduleCount)
        scan(shared[part - sh.moduleCount], NamedByShared);
      else
      {
        for (const Shared::Definition& d : sh.definitions[part])
        {
          const char by = d.name.empty() && d.owner.empty() ? NamedByShared : NamedByModule;
          own = ownOf(d.owner);
          d.names.eachLike(like, [&](size_t at, size_t length) { look(std::string_view(d.text).substr(at, length), by); });
          if (types)
            for (auto [at, length] : d.types)
              if (length >= shortest && length <= longest)
                look(std::string_view(d.text).substr(at, length), by);
        }
        for (const Shared::OwnedEntry& o : sh.ownedEntries[part])
        {
          own = ownOf(o.owner);
          scan(o.text, NamedByModule);
        }
        own = UINT32_MAX;
        for (const std::vector<std::string>* entries : {&sh.keptModuleEntries[part], &sh.moduleDecls[part].entries})
          for (const std::string& entry : *entries)
            scan(entry, NamedByModule);
      }
      namedBy[part] = std::move(found);
    });
    return namedBy;
  };
  // The tables of a class with a changed layout that this build's code laid out again: a module's entry of the kept text takes the new
  // one here (keptTables; one laid out later does below), and what the old text alone named may be named by no text now. Until
  // 2026-12-23 the destructor that does nothing (@kpp.nodtor), which such a table had named while the class needed none, stayed
  // in the program once a class it holds got one (spec kpp/server_class_held_by_a_polymorphic_one_given_a_destructor_leaves_no_code).
  std::vector<char> tablesAgain(sh.moduleCount, 0); // (the modules with a table made again)
  for (const KeptTables& t : keptTables)
  {
    auto now = layoutsGone.count(t.key) ? sh.structs.end() : sh.structs.find(t.key);
    if (now == sh.structs.end() || now->second.failed)
      continue;
    for (auto [old, made] : {std::pair{&t.vtableText, &now->second.vtableText}, std::pair{&t.descriptorText, &now->second.descriptorText}})
    {
      if (old->empty() || made->empty() || *made == *old)
        continue;
      NameViewKeySet names;
      irNamesIn(*made, [&](size_t at, size_t length) { names.insert(std::string_view(*made).substr(at, length)); });
      irNamesIn(*old, [&](size_t at, size_t length)
      {
        if (std::string_view name = std::string_view(*old).substr(at, length); !names.count(name))
          noteLost(name, std::string());
      });
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (std::string& entry : sh.keptModuleEntries[k])
          if (entry == *old)
          {
            entry = *made;
            tablesAgain[k] = 1;
          }
    }
  }
  std::set<std::string> globalsUnnamed;     // (those of Shared::globalsGone that this build found named by no text)
  std::vector<std::string> startupsUnnamed; // (the functions that build or destroy one that no other text names: the next rebuild drops them)
  NameKeySet unreachedBeside;               // (in a build with errors: the functions made on demand that no text reaches)
  if (!lost.empty() || sh.onDemandUnchecked || !lostLayouts.empty() || !sh.helpersUnchecked.empty() || !lostGlobals.empty() ||
      !sh.globalsUnchecked.empty() || !erroredInstances.empty())
  {
    // (own: the global whose definition the text is, or whose startup function: its name there is no use of it. Until 2026-12-30 the last use
    // of an instance's static member taken out in an edit that changed the instance's argument too left the member, made anew for the changed
    // argument, with its startup function (--verify-incremental: "what it wrote differs"; found by the generated programs *-member-unused))
    auto named = [&](std::string_view name, std::string_view own)
    {
      if (auto it = lost.find(name); it != lost.end())
        lost.erase(it);
      if (auto it = name == own ? lostGlobals.end() : lostGlobals.find(name); it != lostGlobals.end())
        lostGlobals.erase(it);
    };
    // (a global constant's definition made now is a text emitted now too)
    for (const std::string& entry : sh.decls.entries)
    {
      const std::string own = lostGlobals.empty() ? std::string() : globalOfEntry(entry);
      irNamesIn(entry, [&](size_t at, size_t length) { named(std::string_view(entry).substr(at, length), own); });
    }
    // (the owners of the definitions emitted now that are made for a class instance whose layout may be lost)
    NameKeySet madeForLost;
    if (!lostLayouts.empty())
    {
      std::unordered_map<const Ty*, bool> known; // (each type's verdict, once taken)
      std::function<bool(const Ty*)> ofLost = [&](const Ty* t)
      {
        if (!t)
          return false;
        if (const auto it = known.find(t); it != known.end())
          return it->second;
        known[t] = false;
        const Ty* key = layoutKey(t);
        const bool found = (key && lostLayouts.count(key)) || ofLost(t->inner) || std::any_of(t->args.begin(), t->args.end(), ofLost);
        return known[t] = found;
      };
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
          if (const Shared::Definition& d = sh.definitions[k][i]; d.emitted && !sh.programOwned(d.owner) &&
              (ofLost(d.emitted->classTy) || std::any_of(d.emitted->args.pairs.begin(), d.emitted->args.pairs.end(), [&](const auto& arg) { return ofLost(arg.second); })))
            madeForLost.insert(d.owner);
    }
    for (unsigned k = 0; k < sh.moduleCount && (!lost.empty() || !lostLayouts.empty() || !lostGlobals.empty()); ++k)
    {
      for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
        if (const Shared::Definition& d = sh.definitions[k][i]; sh.programOwned(d.owner) || !lost.count(d.owner))
        {
          const auto init = lostGlobals.empty() ? sh.globalInits.end() : sh.globalInits.find(d.owner);
          for (auto [at, length] : d.names)
            named(std::string_view(d.text).substr(at, length), init == sh.globalInits.end() ? std::string_view() : std::string_view(init->second.name));
          if (!madeForLost.count(d.owner))
            for (const Ty* t : d.layouts)
              lostLayouts.erase(layoutKey(t));
        }
      for (size_t i = dropped[k].keptOwned; i < sh.ownedEntries[k].size(); ++i)
        if (const Shared::OwnedEntry& o = sh.ownedEntries[k][i]; sh.programOwned(o.owner) || !lost.count(o.owner))
          irNamesIn(o.text, [&](size_t at, size_t length) { named(std::string_view(o.text).substr(at, length), {}); });
    }
    const bool failing = std::any_of(emitters.begin(), emitters.end(), [](const std::unique_ptr<Emitter>& em)
    {
      return !em->errors.empty() || em->unattributedErrors || em->hiddenErrors != 0;
    });
    // The global constants made on demand that no text names now go: a build from scratch makes none that nothing names (one an
    // explicit instantiation makes, or a member specialized for its class's instance, it does). One that functions build or
    // destroy goes in the next rebuild, those with it (above). So does a string that a constant or an edited enumeration's
    // function named: one that only modules' texts name is defined by each of them, as a build from scratch defines it. A build
    // with errors or a check leaves the question to the first build without errors that writes its modules, as below. Until
    // 2026-12-22 such a constant stayed, with the functions its data names (--verify-incremental: "what it wrote differs"; spec
    // kpp/server_static_member_of_an_instance_goes_with_its_last_use), and an enumerator renamed whose old name was a string
    // elsewhere too generated the program in full.
    sh.globalsUnchecked.insert(lostGlobals.begin(), lostGlobals.end());
    std::vector<std::string> askedAgain; // (those whose functions go first)
    while (!failing && assembleModules && !sh.globalsUnchecked.empty())
    {
      std::vector<std::string> list;
      auto askedAbout = [&](const std::string& name)
      {
        if (name.starts_with("@."))
          return sh.literalShard(name).shared.count(name) != 0;
        auto member = sh.instanceGlobalMembers.find(name);
        if (member == sh.instanceGlobalMembers.end())
        {
          // (an explicit specialization that is built at startup is, whether anything names it or not: buildSpecialization)
          auto object = sh.variableObjects.find(name);
          return onDemand(name) ||
                 (object != sh.variableObjects.end() &&
                  !(Emitter::specializesVariableTemplate(object->second.source) && !(object->second.source->flags & (DF_Constexpr | DF_ThreadLocal)) &&
                    builtAtStartup(name)));
        }
        const VariableDecl* definition = e.variableDefinition(member->second.first, member->second.second);
        return !(definition && (definition->flags & DF_Specialization)) && !sh.instanceStartupPlaces.count(name);
      };
      for (const std::string& name : sh.globalsUnchecked)
        if (askedAbout(name))
          list.push_back(name);
      sh.globalsUnchecked.clear();
      lostGlobals.clear();
      if (list.empty())
        break;
      const std::vector<std::vector<char>> namedBy = textsNaming(list);
      std::set<std::string> unnamedNow;
      for (size_t i = 0; i < list.size(); ++i)
      {
        char by = 0;
        for (const std::vector<char>& named : namedBy)
          by |= named[i];
        const std::string& name = list[i];
        const bool literal = name.starts_with("@.");
        if (literal ? (by & NamedByShared) != 0 : by != 0)
          continue;
        if (std::vector<std::string> functions = functionsOf(name); !functions.empty())
        {
          startupsUnnamed.insert(startupsUnnamed.end(), functions.begin(), functions.end());
          askedAgain.push_back(name);
          continue; // (asked about again there)
        }
        dropGlobal(name);
        globalsUnnamed.insert(name);
        unnamedNow.insert(name);
        if (!literal)
          droppedBeyond = true; // (the functions it named are asked about, below)
        else if (by)
        {
          Shared::LiteralShard& shard = sh.literalShard(name);
          for (unsigned k = 0; k < sh.moduleCount; ++k)
            if (namedBy[k][i] && shard.modules[k].insert(name).second)
              sh.moduleDecls[k] += Emitter::literalDefinition(name, shard.contents.find(name)->second);
        }
      }
      // (one that this build made anew, a static member of an instance that read a change (membersAnew), goes from what the build
      // adds. Until 2026-12-23 it stayed: `Size<Pair<i32, u8>>::VALUE` once an edit of an alias that the head of a partial
      // specialization names gave the program the specialization's: spec
      // kpp/server_what_a_specialization_is_for_taken_out_is_an_error)
      if (!unnamedNow.empty())
        std::erase_if(sh.decls.entries, [&](const std::string& entry)
        {
          const std::string made = globalOfEntry(entry);
          if (made.empty() || !unnamedNow.count(made))
            return false;
          namedNoMore(entry, made);
          return true;
        });
      sh.globalsUnchecked.insert(lostGlobals.begin(), lostGlobals.end());
    }
    // (Asked whatever the texts of those functions name: a lambda's that holds nothing name no global, `static constexpr auto SCALE = [](i32 x) {
    // return x * 3; };`. One of a class template's instance stayed then, without the lambda's code, which goes with its last call, and the next
    // use of it was a link error, "undefined symbol"; one of the program stayed with its code until 2026-12-30: spec
    // kpp/server_lambda_that_a_constant_holds_goes_with_its_last_use)
    sh.globalsUnchecked.insert(askedAgain.begin(), askedAgain.end());
    forgetGlobals();
    // The candidates: the lost names that are functions made on demand and defined. None in the rebuild that drops what the
    // one before it found unreached, unless it dropped more than that (an instance made for a dropped one's closure): that
    // pass found everything its texts left unreached, and what it reached, the dropped ones did not reach it.
    NameKeySet candidates;
    if (unreached.empty() || droppedBeyond)
      for (const std::string& name : lost)
        if (sh.definedIn.count(name) && (sh.requested.contains(name) || sh.thunkClosures.count(name) || ownOperatorOf(name)))
          candidates.insert(name);
    // (the layouts an earlier build left with the question)
    lostLayouts.insert(sh.layoutsUnchecked.begin(), sh.layoutsUnchecked.end());
    std::erase_if(lostLayouts, [&](const Ty* t) { return !sh.structs.count(t); });
    const bool open = sh.onDemandUnchecked; // (an earlier build left the question to this one: every text is asked)
    bool ask = open || !candidates.empty() || !lostLayouts.empty();
    // (a check writes no module: the pass over the definitions is left to the first build that does, an editor's checks
    // between two builds being many)
    sh.onDemandUnchecked = ask && (failing || !assembleModules);
    sh.layoutsUnchecked.assign(lostLayouts.begin(), lostLayouts.end());
    if (!sh.onDemandUnchecked)
      sh.layoutsUnchecked.clear();
    // A shared helper, a function the emitters write once for the program and home in one module (Shared::emittedShared: SEH's
    // @kpp_destroy_unwinding, which destroys an object whose destructor may throw while an exception unwinds), that the dropped
    // texts named and no text names now: a build from scratch writes none, so it goes from its home module, assembled again
    // without it (dropDestructorHelper), and a later use writes it again. A helper whose own text named another takes that one
    // with it when no other text names it. A build with errors (the texts of the functions that failed are missing) or a check
    // leaves the question to the first build without errors that writes its modules (Shared::helpersUnchecked). Until
    // 2026-12-13 such a helper stayed: a member whose destructor may throw, taken out of Part, left the helper that main's
    // cleanup had called defined (--target windows; --verify-incremental: "what it wrote differs", kpp/server_helper_of_a_
    // destructor_that_may_throw_goes_with_its_last_call).
    for (const std::string& name : lost)
      if (auto it = sh.emittedShared.find(name); it != sh.emittedShared.end() && it->second && !sh.requested.contains(name))
        sh.helpersUnchecked.insert(name);
    while (!failing && assembleModules && !sh.helpersUnchecked.empty())
    {
      std::vector<std::string> list;
      for (const std::string& name : sh.helpersUnchecked)
        if (auto it = sh.emittedShared.find(name); it != sh.emittedShared.end() && it->second && sh.definedIn.count(name))
          list.push_back(name);
      sh.helpersUnchecked.clear();
      std::sort(list.begin(), list.end());
      // Each one's own definition in its home module, among those the build keeps (a helper is homed once its build is
      // assembled): its own name there is no use of it.
      NameViewKeyMap<uint32_t> index;
      NameFilter like(list.size());
      std::unordered_map<const Shared::Definition*, uint32_t> ownDefinition;
      size_t shortest = SIZE_MAX, longest = 0;
      for (const std::string& name : list)
      {
        uint32_t j = uint32_t(index.size());
        index.emplace(name, j);
        like.add(name);
        shortest = std::min(shortest, name.size());
        longest = std::max(longest, name.size());
        unsigned home = sh.definedIn.find(name)->second;
        const std::vector<Shared::Definition>& defs = sh.definitions[home];
        for (size_t i = 0; i < dropped[home].keptDefinitions && i < defs.size(); ++i)
        {
          const std::string& text = defs[i].text;
          if (!defs[i].name.empty())
            continue;
          size_t at = text.starts_with("define ") ? 0 : text.find("\ndefine ");
          if (at != std::string::npos && std::string_view(text).substr(at, text.find('\n', at + 1) - at).find(" " + name + "(") != std::string_view::npos)
          {
            ownDefinition.emplace(&defs[i], j);
            break;
          }
        }
      }
      if (list.empty())
        break;
      const unsigned workers = std::max(1u, std::min(session.threads, sh.moduleCount));
      std::vector<std::vector<char>> namedBy(workers + 1, std::vector<char>(list.size(), 0));
      auto look = [&](std::vector<char>& into, std::string_view name, uint32_t own)
      {
        if (name.size() >= shortest && name.size() <= longest)
          if (auto it = index.find(name); it != index.end() && it->second != own)
            into[it->second] = 1;
      };
      // (a text read line by line: a `declare` line names what it declares, no use of it)
      auto scan = [&](std::vector<char>& into, std::string_view text)
      {
        for (size_t from = 0; from < text.size();)
        {
          size_t end = text.find('\n', from);
          end = end == std::string_view::npos ? text.size() : end + 1;
          std::string_view line = text.substr(from, end - from);
          if (!line.starts_with("declare "))
            irNamesIn(line, [&](size_t at, size_t length) { look(into, line.substr(at, length), UINT32_MAX); });
          from = end;
        }
      };
      // (A class's table names its destructor wherever the class is laid out, as in a build from scratch, which makes the table's text
      // with the layout: also one that no module stores, no code constructing the class. Not that of an instance that goes below.)
      const std::unordered_set<const Ty*> goingBelow(unusedBefore.begin(), unusedBefore.end());
      std::vector<const std::string*> tables;
      for (const auto& [key, info] : sh.structs)
        if (!info.vtableText.empty() && !goingBelow.count(key))
          tables.push_back(&info.vtableText);
      std::atomic<size_t> nextTable{0};
      std::atomic<unsigned> nextModule{0};
      auto byModules = [&](unsigned t)
      {
        for (size_t i; (i = nextTable++) < tables.size();)
          scan(namedBy[t], *tables[i]);
        for (unsigned k; (k = nextModule++) < sh.moduleCount;)
        {
          for (const Shared::Definition& d : sh.definitions[k])
          {
            auto own = d.name.empty() ? ownDefinition.find(&d) : ownDefinition.end();
            d.names.eachLike(like, [&](size_t at, size_t length)
            {
              look(namedBy[t], std::string_view(d.text).substr(at, length), own == ownDefinition.end() ? UINT32_MAX : own->second);
            });
          }
          for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
            scan(namedBy[t], o.text);
          for (const std::vector<std::string>* entries : {&sh.keptModuleEntries[k], &sh.moduleDecls[k].entries}) // (this build's tables too)
            for (const std::string& entry : *entries)
              scan(namedBy[t], entry);
        }
      };
      onThreads(workers, byModules);
      scan(namedBy[workers], sh.shared.text);
      eachKeptDeclarations(sh, [&](std::string_view text) { scan(namedBy[workers], text); });
      for (const SharedText* text : {&sh.shared, &sh.decls})
        for (const std::string& entry : text->entries)
          scan(namedBy[workers], entry);
      // (each unnamed one with its text, taken before any goes: a definition dropped moves the others of its module)
      std::vector<std::pair<std::string, std::string>> unnamed;
      for (auto& [d, j] : ownDefinition)
        if (std::none_of(namedBy.begin(), namedBy.end(), [&](const std::vector<char>& by) { return by[j] != 0; }))
          unnamed.push_back({list[j], d->text});
      if (unnamed.empty())
        break;
      std::sort(unnamed.begin(), unnamed.end());
      for (const auto& [helper, text] : unnamed)
      {
        if (!dropDestructorHelper(helper))
        {
          out.declined = "a shared helper " + helper + " that no text names now, which is in every module's shared definitions";
          return out;
        }
        // (the helpers its text named are asked again, and the functions made on demand: this one may have been the last to name one)
        irNamesIn(text, [&](size_t at, size_t length)
        {
          std::string name(std::string_view(text).substr(at, length));
          if (name == helper)
            return;
          if (sh.requested.contains(name))
          {
            if (!sh.programOwned(name) && sh.definedIn.count(name))
              ask = candidates.insert(std::move(name)).second || ask;
          }
          else if (auto it = sh.emittedShared.find(name); it != sh.emittedShared.end() && it->second)
            sh.helpersUnchecked.insert(std::move(name));
        });
      }
    }
    if (ask && !failing && assembleModules)
    {
      auto asked = std::chrono::steady_clock::now();
      std::vector<const Ty*> unusedLayouts;
      const std::vector<const Ty*> layoutsAsked(lostLayouts.begin(), lostLayouts.end());
      bool answered = false;
      if (!open)
      {
        std::unordered_map<const Ty*, const StructInfo*> spelled;
        for (const Ty* t : layoutsAsked)
          spelled.emplace(t, &sh.structs.find(t)->second);
        if (!spelled.empty())
        {
          std::unordered_set<const StructInfo*> infos;
          for (const auto& [t, info] : spelled)
            infos.insert(info);
          for (auto* entry : entriesWhere(sh.structsByType, [&](auto& entry) { return infos.count(entry.second) != 0; }))
            spelled.emplace(entry->first, entry->second);
        }
        std::vector<std::string> gone;
        answered = unreachedFrom(sh, session.threads, candidates, layoutsAsked, spelled, [&](const std::string& name) { return ownOperatorOf(name) != nullptr; }, gone,
                                 unusedLayouts);
        if (answered)
          unreachedNow = std::move(gone);
        else
          unusedLayouts.clear();
        if (answered && sh.checkBarrier) // (the specification's runs: what every text gives)
        {
          std::vector<const Ty*> unusedInAll;
          const std::vector<std::string> inAll = unreachedOnDemand(sh, session.threads, false, layoutsAsked, &unusedInAll);
          if (inAll != unreachedNow || std::set<const Ty*>(unusedInAll.begin(), unusedInAll.end()) != std::set<const Ty*>(unusedLayouts.begin(), unusedLayouts.end()))
            out.errors.push_back("codegen: of the functions made on demand no text reaches " + std::to_string(inAll.size()) + " (" + (inAll.empty() ? "" : inAll.front()) + "), and " +
                                 std::to_string(unreachedNow.size()) + " (" + (unreachedNow.empty() ? "" : unreachedNow.front()) + ") by who names them; of the layouts " +
                                 std::to_string(unusedInAll.size()) + " and " + std::to_string(unusedLayouts.size()));
        }
      }
      if (!answered)
        unreachedNow = unreachedOnDemand(sh, session.threads, false, layoutsAsked, &unusedLayouts);
      out.unreachedAsked = std::chrono::duration<double>(std::chrono::steady_clock::now() - asked).count();
      // A polymorphic class instance that no text uses any more: its member functions are among the unreached ones, which go in the
      // next rebuild, and its layout goes there with its destructor helper, once none of their texts uses it (unusedBefore, below);
      // its tables go from the modules as their askers do (dropUnusedTables). Until 2026-11-25 they all stayed, the program right
      // and its code not a build from scratch's, and until 2026-12-22 codegen ran in full.
      unusedNow = std::move(unusedLayouts);
      std::sort(unusedNow.begin(), unusedNow.end(), [&](const Ty* a, const Ty* b) { return e.types.toString(a, &e.symbols) < e.types.toString(b, &e.symbols); });
    }
    unreachedNow.insert(unreachedNow.end(), startupsUnnamed.begin(), startupsUnnamed.end());
    // An instance whose emission failed is no error of the program once no text reaches it: the edit took its last naming
    // away (main's call takes an overload added since, or fails before it now), and a build from scratch does not make it. A
    // build with errors asks it of the instances whose emission failed that no program function asked for now, and runs codegen
    // in full when one is not reached (the functions that failed have no text, and were all emitted again: what they asked for
    // counts as what it would name, Emitter::failedRequests). Until 2026-12-13 the server's build failed with the error of an
    // instance nothing used, and gave an instance's errors that a build from scratch, whose main fails before asking for it, does
    // not. Until 2026-12-24 it asked only when a function that has a definition had lost a naming, which an instance that failed
    // has none of: `total(Bad())` made `total(Good())`, the error in total's body, went on failing the build
    // (kpp/server_error_in_an_instance_goes_when_its_call_is_corrected).
    // An instance with an error that the checker alone finds is emitted all the same (control that can reach the end of a function which
    // returns a value, a static_assert that fails). Until 2026-12-24 its error was shown also where main fails before it asks for that
    // instance now, and a check went on showing it once its last use was taken out
    // (kpp/server_error_of_an_instance_that_no_code_asks_for_is_not_shown).
    if (failing || !assembleModules)
    {
      std::vector<std::string> failedInstances;
      for (auto& em : emitters)
        for (const auto& [name, inst] : em->erroringInstances)
          if (!askedByProgram.count(name))
            failedInstances.push_back(name);
      std::sort(failedInstances.begin(), failedInstances.end());
      failedInstances.erase(std::unique(failedInstances.begin(), failedInstances.end()), failedInstances.end());
      std::vector<const Ty*> unusedLayouts; // (a virtual function of a class instance that nothing uses now: its tables alone name it)
      NameKeySet failedReleased;
      std::vector<std::pair<std::string, std::string>> failedAsks;
      std::vector<std::pair<std::string, const Ty*>> failedLayouts;
      for (auto& em : emitters)
      {
        failedAsks.insert(failedAsks.end(), em->failedRequests.begin(), em->failedRequests.end());
        failedLayouts.insert(failedLayouts.end(), em->failedLayouts.begin(), em->failedLayouts.end());
      }
      bool shown = false;
      // (The tables of a class instance that no walk asks for now stay with the functions made for it and name its virtual functions, but
      // no code asks for those: they count where a text that is reached uses its layout, as those of lostLayouts do, or the layout of a
      // class instance that holds it. So do those of a class instance that an instance with an error is a member of, or uses: a template's
      // own walk may ask for that one, and nothing for the template's instances. Until 2026-12-30 such a function counted as reached
      // whatever used the class: `using Prodction = Item;`, a mistyped name, then a data member renamed that `Frame<Item>::height` reads
      // gave the error in height too, which a build from scratch, where nothing makes a Frame<Item>, does not give; spec
      // kpp/server_error_in_a_virtual_function_that_no_code_asks_for_is_not_shown.)
      if (!failedInstances.empty() || countsOnDemand(sh, emitters, askedByProgram))
      {
        std::unordered_set<const Ty*> layoutsAsked = lostLayouts, seen;
        auto holdsAsked = [&](const std::vector<const Ty*>& fields)
        {
          return std::any_of(fields.begin(), fields.end(), [&](const Ty* field)
          {
            while (field && field->kind == TyKind::Array)
              field = field->inner;
            return field && layoutsAsked.count(layoutKey(field)) != 0;
          });
        };
        for (auto& em : emitters)
          for (const auto& [name, inst] : em->erroringInstances)
            layoutLostIn(layoutsAsked, inst.classTy);
        for (const auto& [by, used] : failedLayouts)
          if (std::binary_search(failedInstances.begin(), failedInstances.end(), by))
            layoutLostIn(layoutsAsked, used);
        std::vector<const Ty*> instances;
        for (const auto& [t, info] : sh.structs)
          if (!info.vtableText.empty() && !t->args.empty())
            instances.push_back(t);
        for (bool more = true; more; more = !instances.empty())
        {
          seen.insert(instances.begin(), instances.end());
          for (const Ty* alone : e.global.askedByNoWalk(instances))
            layoutsAsked.insert(alone);
          instances.clear();
          if (!layoutsAsked.empty())
            for (const auto& [t, info] : sh.structs)
              if (!t->args.empty() && !seen.count(t) && (holdsAsked(info.fieldTypes) || holdsAsked(info.memberTypes)))
                instances.push_back(t);
        }
        for (const std::string& name : unreachedOnDemand(sh, session.threads, false, std::vector<const Ty*>(layoutsAsked.begin(), layoutsAsked.end()),
                                                         &unusedLayouts, failedInstances, failedAsks, failedLayouts))
        {
          unreachedBeside.insert(name);
          if (std::binary_search(failedInstances.begin(), failedInstances.end(), name))
          {
            failedReleased.insert(name);
            shown = shown || std::any_of(emitters.begin(), emitters.end(), [&](const std::unique_ptr<Emitter>& em) { return em->shownInstances.count(name) != 0; });
          }
        }
      }
      // One whose error is given goes in the next rebuild, as what no text reaches does in a build without errors, and so does the code
      // that leads to it alone, and any other whose own error or warning counts, which nothing reaches: `helper(wrong)` made
      // `helper(right)`, where helper calls an instance that is right and that one calls the one with the error. What else nothing reaches
      // stays until the first build without errors: the function whose error keeps it from asking for it is corrected first, most times.
      // Where nothing else failed this is that build, and all goes that nothing reaches: `total(Good()) + total(Bad())` made
      // `total(Good())` by the edit that gives what total asks of Bad another type (spec
      // kpp/server_instance_that_goes_with_its_last_use_may_fail_in_the_same_edit). Until 2026-12-30 codegen ran in full.
      const std::vector<const void*> countingHere = unreachedBeside.empty() ? std::vector<const void*>() : usesGone(sh, emitters, unreachedBeside);
      const bool alone = !failedReleased.empty() && std::none_of(emitters.begin(), emitters.end(), [&](const std::unique_ptr<Emitter>& em)
      {
        return em->unattributedErrors || !em->erroring.empty() || !em->erroredGlobals.empty() ||
               std::any_of(em->erroringInstances.begin(), em->erroringInstances.end(), [&](const auto& entry) { return !failedReleased.count(entry.first); });
      });
      if (alone)
      {
        failedReleased.clear();
        unreachedNow.insert(unreachedNow.end(), unreachedBeside.begin(), unreachedBeside.end());
        std::sort(unreachedNow.begin(), unreachedNow.end());
        unusedNow = std::move(unusedLayouts);
        std::sort(unusedNow.begin(), unusedNow.end(), [&](const Ty* a, const Ty* b) { return e.types.toString(a, &e.symbols) < e.types.toString(b, &e.symbols); });
        sh.onDemandUnchecked = true;
      }
      else if (shown || !countingHere.empty())
      {
        std::unordered_set<const void*> wrong(countingHere.begin(), countingHere.end());
        for (const auto& [copy, now] : e.global.olderCopies(wrong))
          wrong.insert(copy);
        NameKeySet going = std::exchange(failedReleased, {});
        std::unordered_set<const Ty*> goingLayouts; // (those of unusedLayouts whose tables name one)
        for (bool more = true; more;)
        {
          more = false;
          for (const Ty* t : unusedLayouts)
            if (!goingLayouts.count(t))
            {
              const StructInfo& info = sh.structs.find(t)->second;
              irNamesIn(info.vtableText, [&](size_t at, size_t length)
              {
                if (going.count(std::string_view(info.vtableText).substr(at, length)))
                  more = goingLayouts.insert(t).second || more;
              });
            }
          std::vector<std::vector<std::string>> found(sh.moduleCount);
          onParts(sh.moduleCount, [&](size_t k)
          {
            for (const Shared::Definition& d : sh.definitions[k])
              if (unreachedBeside.count(d.owner) && !going.count(d.owner) &&
                  (std::any_of(d.names.begin(), d.names.end(), [&](NameList::Name name) { return going.count(std::string_view(d.text).substr(name.at, name.length)) != 0; }) ||
                   std::any_of(d.inlined.begin(), d.inlined.end(), [&](const void* copy) { return wrong.count(copy) != 0; }) ||
                   (!goingLayouts.empty() && std::any_of(d.layouts.begin(), d.layouts.end(), [&](const Ty* t) { return goingLayouts.count(layoutKey(t)) != 0; }))))
                found[k].push_back(d.owner);
            for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
              if (unreachedBeside.count(o.owner) && !going.count(o.owner))
                irNamesIn(o.text, [&](size_t at, size_t length)
                {
                  if (going.count(std::string_view(o.text).substr(at, length)))
                    found[k].push_back(o.owner);
                });
          });
          for (std::vector<std::string>& names : found)
            for (std::string& name : names)
              more = going.insert(std::move(name)).second || more;
        }
        for (const std::string& name : going)
          unreachedNow.push_back(name);
        std::sort(unreachedNow.begin(), unreachedNow.end());
        unusedNow.assign(goingLayouts.begin(), goingLayouts.end());
        std::sort(unusedNow.begin(), unusedNow.end(), [&](const Ty* a, const Ty* b) { return e.types.toString(a, &e.symbols) < e.types.toString(b, &e.symbols); });
        sh.onDemandUnchecked = true; // (the others: the first build without errors asks)
      }
      // (Its errors follow from ones that the checker reported, and none is shown: it goes, and the functions that fail with it ask for
      // it again when they are emitted again. One that a kept text names, which none of those asks for then, is emitted again itself:
      // `std::DefaultDelete<Square>::operator()`, in the destructor of a std::UniquePtr<Square> whose Square cannot be laid out. What the
      // checker found in it, or in the code of any other that nothing reaches, counts no more: usesGone, below.)
      if (!failedReleased.empty())
      {
        std::vector<std::vector<std::string>> named(sh.moduleCount);
        onParts(sh.moduleCount, [&](size_t k)
        {
          auto note = [&](std::string_view name)
          {
            if (failedReleased.count(name))
              named[k].emplace_back(name);
          };
          for (const Shared::Definition& d : sh.definitions[k])
            for (auto [at, length] : d.names)
              note(std::string_view(d.text).substr(at, length));
          for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
            irNamesIn(o.text, [&](size_t at, size_t length) { note(std::string_view(o.text).substr(at, length)); });
          for (const std::string& entry : sh.keptModuleEntries[k])
            irNamesIn(entry, [&](size_t at, size_t length) { note(std::string_view(entry).substr(at, length)); });
        });
        for (const std::vector<std::string>& names : named)
          for (const std::string& name : names)
            failedReleased.erase(name);
        for (const std::string& name : failedReleased)
        {
          for (auto& em : emitters)
          {
            em->erroringInstances.erase(name);
            std::erase_if(em->failedUses, [&](const auto& used) { return used.first == name; });
          }
          releaseName(name);
        }
        forgetReleased(failedReleased); // (asked for by the emissions of this build)
      }
    }
  }
  unreachedNow.insert(unreachedNow.end(), takenOverNow.begin(), takenOverNow.end());
  // --debug-info: a class's definition lists the member functions a definition names (Shared::DebugTypeText::hasCode,
  // Emitter::debugMethodWithCode). The definitions dropped and the ones emitted now say which member functions lost theirs and
  // which got one (each names its declaration, `declaration: !T` and its key, in its class, `scope: !T`): their classes are
  // defined again below (homeDebugClasses, which marks the home of a definition that changed unassembled), as a build from
  // scratch defines them.
  bool classesNamedAgain = false;
  // Which of these classes a definition's text or a global's metadata names, itself or through the types it names and the
  // definitions of the classes among them: from the classes back, 64 at once.
  auto debugNamed = [&](const std::vector<uint64_t>& asked)
  {
    std::vector<char> named(asked.size(), 0);
    for (size_t first = 0; first < asked.size(); first += 64)
    {
      const size_t count = std::min<size_t>(64, asked.size() - first);
      uint64_t open = count == 64 ? ~uint64_t(0) : (uint64_t(1) << count) - 1; // (the ones that nothing found names yet)
      std::unordered_map<uint64_t, uint64_t> leads, step; // the types that lead to them, each with the ones it leads to; the last step's
      for (size_t i = 0; i < count; ++i)
        step[asked[first + i]] |= uint64_t(1) << i;
      auto leadsTo = [&](const uint64_t* keys, size_t n)
      {
        uint64_t to = 0;
        for (size_t i = 0; i < n; ++i)
          if (auto it = step.find(keys[i]); it != step.end())
            to |= it->second;
        return to;
      };
      while (open && !step.empty())
      {
        for (const auto& [key, to] : step)
          leads[key] |= to;
        std::atomic<uint64_t> found{0};
        onParts(sh.moduleCount, [&](size_t k)
        {
          uint64_t here = 0;
          for (const Shared::Definition& d : sh.definitions[k])
            here |= leadsTo(d.text.typeKeys(), d.text.typeKeyCount());
          found |= here;
        });
        for (const auto& [global, text] : sh.debugGlobals)
          for (size_t at = text.find("!T"); at != std::string::npos; at = text.find("!T", at + 2))
            if (const std::optional<uint64_t> key = debugTypeKeyAt(text, at))
              found |= leadsTo(&*key, 1);
        open &= ~found.load();
        std::vector<std::vector<std::pair<uint64_t, uint64_t>>> next(Shared::debugTypeShardCount);
        onParts(next.size(), [&](size_t s)
        {
          for (const auto& [key, entry] : sh.debugTypeShards[s].types)
          {
            uint64_t to = leadsTo(entry.text.typeKeys().data(), entry.text.typeKeys().size());
            if (entry.type && sh.debugClassesDefined.count(key))
              to |= leadsTo(entry.definition.typeKeys().data(), entry.definition.typeKeys().size());
            if (to &= open; to)
              if (auto known = leads.find(key); known != leads.end())
                to &= ~known->second;
            if (to)
              next[s].push_back({key, to});
          }
        });
        step.clear();
        for (const auto& part : next)
          step.insert(part.begin(), part.end());
      }
      for (size_t i = 0; i < count; ++i)
        named[first + i] = !(open >> i & 1);
    }
    return named;
  };
  auto nameAgain = [&](const Ty* ct)
  {
    uint64_t key = debugClassKey(ct);
    Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
    if (auto it = shard.types.find(key); it != shard.types.end() && it->second.type)
    {
      it->second.generation = sh.debugGeneration; // (named now: homeDebugClasses defines it again)
      shard.classesNamed.push_back(key);
      classesNamedAgain = true;
      sh.debugTypesUnnamed.push_back(key); // (asked for below: the edit may have taken out the last text that names it)
    }
  };
  // And a class's definition holds its static constants' values (Emitter::staticConstant): the class of a changed global (a
  // static constant whose initializer was edited, or that read a name or a constant that changed), and a class whose static
  // constant's value read a changed constant (Shared::debugConstantReaders), are defined again below too, where this program's
  // debug information defines them.
  if (sh.fullDebugInfo)
  {
    for (const Decl* d : instancesOf)
      if (d->kind == NodeKind::EnumeratorDecl)
        if (auto it = sh.debugConstantReaders.find(d); it != sh.debugConstantReaders.end())
          for (const Ty* ct : it->second)
            nameAgain(ct);
    for (const Decl* g : changedGlobals)
    {
      if (g->kind != NodeKind::VariableDecl)
        continue;
      Decl* owner = (g->flags & DF_Static) ? e.global.owningClass(const_cast<Decl*>(g)) : nullptr;
      if (owner && owner->kind == NodeKind::ClassDecl && owner->templateParams.empty() && !e.global.isTemplateContext(owner))
        nameAgain(e.types.classType(owner, {}));
      if (auto it = sh.debugConstantReaders.find(g); it != sh.debugConstantReaders.end())
        for (const Ty* ct : it->second)
          nameAgain(ct);
    }
  }
  // And it lists its static and virtual member functions whether or not they have code, and describes each one listed by its access and
  // its declared type: a class that an edit gave a member function or took one from, or one of whose member functions has another access or
  // declared type now (describeAgain), is defined again too. (Until 2026-12-25 it was not: spec
  // kpp/server_member_functions_are_described_to_the_debugger_as_declared_now.)
  if (sh.fullDebugInfo && sh.target.windows())
  {
    for (const std::vector<FunctionDecl*>* functions : {&added, &removed})
      for (const FunctionDecl* f : *functions)
        if (f->parent && f->parent->kind == NodeKind::ClassDecl)
          sh.classesDescribedAgain.insert(f->parent);
    bool ofTemplates = false; // (one with instances: found among all the classes that are defined, some 10,000 in a large program)
    for (const Decl* c : sh.classesDescribedAgain)
      if (!c->templateParams.empty() || e.global.isTemplateContext(const_cast<Decl*>(c)))
        ofTemplates = true;
      else if (const Ty* ct = e.types.classType(const_cast<Decl*>(c), {}); sh.debugClassesDefined.count(debugClassKey(ct)))
        nameAgain(ct);
    if (ofTemplates)
      for (uint64_t key : sh.debugClassesDefined)
        if (const Shared::DebugTypeText* entry = sh.findDebugType(key); entry && entry->type && sh.classesDescribedAgain.count(entry->type->decl))
          nameAgain(entry->type);
  }
  if (sh.fullDebugInfo && sh.target.windows())
  {
    struct Change
    {
      int definitions = 0; // those emitted now less those dropped
      uint64_t classKey = 0;
    };
    std::unordered_map<uint64_t, Change> methods; // by the declaration's key
    auto note = [&](std::string_view text, int by)
    {
      static constexpr std::string_view declaration = ", declaration: !T", scope = ", scope: !T";
      for (size_t at = text.find(declaration); at != std::string_view::npos; at = text.find(declaration, at + 1))
      {
        size_t line = text.rfind('\n', at);
        size_t in = text.find(scope, line == std::string_view::npos ? 0 : line + 1);
        std::optional<uint64_t> method = debugTypeKeyAt(text, at + declaration.size() - 2);
        std::optional<uint64_t> cls = in < at ? debugTypeKeyAt(text, in + scope.size() - 2) : std::nullopt;
        if (!method || !cls)
          continue;
        Change& change = methods[*method];
        change.definitions += by;
        change.classKey = *cls;
      }
    };
    for (unsigned k = 0; k < sh.moduleCount; ++k)
    {
      for (const std::string& text : dropped[k].definitions)
        note(text, -1);
      for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
        note(sh.definitions[k][i].text, 1);
    }
    // (An edit that gives a member function another type makes a new function of the same place in the class: one rebuild emits it, and
    // the next drops the old one, which no text reaches any more. A function keeps its code while a definition that is left names it:
    // until 2026-12-25 that second rebuild took it from the class's list, spec
    // kpp/server_member_functions_are_described_to_the_debugger_as_declared_now.)
    std::vector<uint64_t> lost;
    for (const auto& [method, change] : methods)
      if (change.definitions < 0)
        lost.push_back(method);
    std::sort(lost.begin(), lost.end());
    std::vector<std::atomic<bool>> stays(lost.size());
    if (!lost.empty())
      onParts(sh.moduleCount, [&](size_t k)
      {
        for (const Shared::Definition& d : sh.definitions[k])
          for (size_t i = 0; i < d.text.typeKeyCount(); ++i)
            if (auto it = std::lower_bound(lost.begin(), lost.end(), d.text.typeKeys()[i]); it != lost.end() && *it == d.text.typeKeys()[i])
              stays[size_t(it - lost.begin())] = true;
      });
    // (the emission is done: the shards are read and written on this thread alone)
    for (const auto& [method, change] : methods)
    {
      if (change.definitions == 0 || (change.definitions < 0 && stays[size_t(std::lower_bound(lost.begin(), lost.end(), method) - lost.begin())]))
        continue;
      Shared::DebugTypeShard& methodShard = sh.debugTypeShard(method);
      if (auto it = methodShard.types.find(method); it != methodShard.types.end())
        it->second.hasCode = change.definitions > 0;
      Shared::DebugTypeShard& classShard = sh.debugTypeShard(change.classKey);
      if (auto it = classShard.types.find(change.classKey); it != classShard.types.end() && it->second.type)
      {
        it->second.generation = sh.debugGeneration; // (named now: homeDebugClasses defines those again)
        classShard.classesNamed.push_back(change.classKey);
        classesNamedAgain = true;
        sh.debugTypesUnnamed.push_back(change.classKey); // (asked for below, as those of nameAgain)
      }
    }
  }
  // An error, or a first use that added to the shared declarations (in every module): from scratch.
  // What it was goes to the server's log (the first one, cut).
  auto cut = [](const std::string& text) { return text.substr(0, std::min(text.find('\n'), size_t(240))); };
  if (!sh.objectsOfOthers.empty())
  {
    out.declined = "the variable template's object " + *std::min_element(sh.objectsOfOthers.begin(), sh.objectsOfOthers.end()) + ", which is of another specialization now";
    return out;
  }
  // The variable templates' objects (Shared::variableObjects) whose values the resolver forgot or changed (valuesChanged, above),
  // each made again with its value computed again, now with the code generator's hooks (a layout dropped above is laid out
  // again as the value measures it, its type line taking the old one's place below): one whose definition is another now takes
  // the kept one's place, as a constant's whose value changed (constantLines), and one that cannot be made again, or names
  // other globals or types now, is codegen in full. (One whose own type's layout changed names it: declined above.) So does one
  // whose written alignment, `alignas(sizeof(T))`, is another with the layouts as they are now.
  if (!sh.variableObjects.empty())
  {
    std::string_view text = sh.decls.text;
    auto namesIn = [](std::string_view line)
    {
      std::vector<std::string_view> names;
      irNamesIn(line, [&](size_t at, size_t length) { names.push_back(line.substr(at, length)); });
      Emitter::typeNamesIn(line, [&](std::string_view type) { names.push_back(type); });
      std::sort(names.begin(), names.end());
      names.erase(std::unique(names.begin(), names.end()), names.end());
      return names;
    };
    for (auto& [name, o] : sh.variableObjects)
    {
      if (!o.valueType)
        continue; // (zero, or built at startup or by each thread: globalInits)
      auto taken = valuesChanged.find(o.key);
      const std::string afterBefore = o.after;
      if (layoutsChange && !o.key.empty())
      {
        auto value = taken != valuesChanged.end() ? taken : sh.variableValues.find(o.key);
        if (value != sh.variableValues.end() && value->second.source->alignment)
        {
          TemplateArgs args;
          args.pairs = value->second.args;
          Emitter::ArgsScope scope(e, &args);
          try
          {
            o.after = ", comdat" + e.alignSuffix(o.type, e.variableAlignment(value->second.source, o.type, value->second.source, o.v), o.v) + "\n";
          }
          catch (Emitter::Unsupported&)
          {
            out.declined = "the variable template's object " + name + ", whose alignment cannot be worked out again";
            return out;
          }
        }
      }
      if (!o.key.empty() && taken == valuesChanged.end() && o.after == afterBefore)
        continue;
      std::string_view kept;
      std::string head = name + " = linkonce_odr ";
      for (size_t at = text.find(head); at != std::string_view::npos && kept.empty(); at = text.find(head, at + 1))
        if (at == 0 || text[at - 1] == '\n')
          kept = text.substr(at, text.find('\n', at) - at + 1);
      if (kept.empty() || sh.globalsGone.count(name))
        continue; // (one this build made: its definition is new, below)
      if (o.key.empty())
      {
        out.declined = "the variable template's object " + name + ", whose value is not kept";
        return out;
      }
      if (taken == valuesChanged.end())
      {
        constantLines[std::string(kept)] = std::string(kept.substr(0, kept.size() - afterBefore.size())) + o.after;
        continue;
      }
      VariableDecl* source = taken->second.source;
      std::vector<std::pair<Decl*, const Ty*>> args = taken->second.args;
      size_t inlinedBefore = e.inlinedNow.size();
      const Emitter::ErrorsSoFar before = e.errorsSoFar();
      bool layoutFailed = false;
      std::string line;
      try
      {
        ConstHooks hooks = e.foldHooks(o.v, layoutFailed);
        std::optional<ConstValue> now = e.global.variableTemplateValueFor(source, args, hooks);
        if (!layoutFailed)
          line = e.variableObjectLine(o, now, o.v);
      }
      catch (Emitter::Unsupported&)
      {
        line.clear();
      }
      bool failed = e.errors.size() != before.errors || e.hiddenErrors != before.hidden;
      e.takeErrorsBack(before);
      if (e.inlinedNow.size() > inlinedBefore)
        e.inlinedNow.resize(inlinedBefore);
      if (line.empty() || failed)
      {
        out.declined = "the variable template's object " + name + ", which cannot be made again";
        return out;
      }
      if (line == kept)
        continue;
      if (namesIn(line) != namesIn(kept))
      {
        out.declined = "the variable template's object " + name + ", whose definition names other globals or types now";
        return out;
      }
      constantLines[std::string(kept)] = line;
    }
  }
  // The dropped layouts not laid out again by a function emitted again: laid out now (a type line names them). Each new type
  // line goes into the shared declarations with what else the build changes there, below.
  if (!droppedKeys.empty())
  {
    for (const Ty* key : droppedKeys)
      if (!sh.structs.count(key) && !layoutsGone.count(key))
        try
        {
          emitters[0]->structFor(key, key->decl);
        }
        catch (Emitter::Unsupported&)
        {
        }
    // --debug-info: a class laid out again whose debug definition the build keeps is defined again with its new layout (its
    // size, members and offsets), as a build from scratch defines it: named now, homeDebugClasses defines it again (with the
    // build's other changes, below). Until 2026-12-13 one that no function emitted again
    // named (`Root`, which only a pointer parameter of a function the edit left as it was names) kept the old layout's
    // definition (--verify-incremental: "what it wrote differs"; kpp/server_class_given_a_data_member_has_its_new_debug_definition).
    // And until 2026-12-23 one kept its definition whose last text that named it went with the same edit, its destructor's: asked of
    // the texts, and left to the dropped ones' types (droppedDebugTypes, below; spec
    // kpp/server_class_whose_destructor_alone_named_it_has_no_debug_definition_without_it).
    if (sh.fullDebugInfo)
    {
      std::vector<const Ty*> unnamed; // (those that no emission of this build names)
      std::vector<uint64_t> asked;
      for (const Ty* key : droppedKeys)
        if (const Ty* ct = e.types.unqualified(key); sh.structs.count(key) && sh.debugClassesDefined.count(debugClassKey(ct)))
        {
          if (const Shared::DebugTypeText* entry = sh.findDebugType(debugClassKey(ct)); !entry || entry->generation == sh.debugGeneration)
          {
            nameAgain(ct);
            continue;
          }
          unnamed.push_back(ct);
          asked.push_back(debugClassKey(ct));
        }
      // (And the arrays of one, whose own debug types hold their sizes: that of `X kept[2];`, which no emission of this build may ask for,
      // is made again where a text still names it. Until 2026-12-23 it kept the old size, which Windows' debug information gives.)
      std::unordered_set<const Ty*> laidOutAgain;
      for (const Ty* key : droppedKeys)
        if (sh.structs.count(key))
          laidOutAgain.insert(e.types.unqualified(key));
      for (const Shared::DebugTypeShard& shard : sh.debugTypeShards)
        for (const auto& [key, array] : shard.arrays)
        {
          const Ty* element = array;
          while (element->kind == TyKind::Array)
            element = element->inner;
          if (laidOutAgain.count(e.types.unqualified(element)))
          {
            unnamed.push_back(array);
            asked.push_back(key);
          }
        }
      const std::vector<char> named = debugNamed(asked);
      for (size_t i = 0; i < asked.size(); ++i)
        if (named[i] && unnamed[i]->kind == TyKind::Array)
          e.debugType(unnamed[i]);
        else if (named[i])
          nameAgain(unnamed[i]);
        else if (unnamed[i]->kind != TyKind::Array)
          droppedDebugTypes.push_back(asked[i]);
    }
  }
  // (what the next rebuild drops is no code the build keeps: the constructor of a polymorphic class instance taken out, which
  // stores the table that went with it)
  const NameKeySet goingNext(unreachedNow.begin(), unreachedNow.end());
  // A function whose text names one that is no more, for the reason of codegen in full that the log gives.
  auto namerOf = [&](const std::string& name) -> std::string
  {
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      for (const Shared::Definition& d : sh.definitions[k])
        if (d.name != name)
          for (auto [at, length] : d.names)
            if (std::string_view(d.text).substr(at, length) == name)
              return d.name.empty() ? "a shared function" : d.name;
    return "kept code";
  };
  // Whether code the build keeps names a helper that went (droppedHelpers, goneHelpers) and that nothing made again:
  // a build from scratch defines it, and the link would find it undefined.
  auto keptNamesGone = [&](const std::string& helper)
  {
    if (auto again = sh.emittedShared.find(helper); again != sh.emittedShared.end() && again->second)
      return false;
    bool named = false;
    auto names = [&](std::string_view text)
    {
      irNamesIn(text, [&](size_t at, size_t length) { named = named || text.substr(at, length) == helper; });
    };
    for (unsigned k = 0; k < sh.moduleCount && !named; ++k)
    {
      for (const Shared::Definition& d : sh.definitions[k])
        for (auto [at, length] : d.names)
          named = named || (std::string_view(d.text).substr(at, length) == helper && !goingNext.count(d.owner));
      for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
        if (!goingNext.count(o.owner))
          names(o.text);
      for (const std::string& entry : sh.keptModuleEntries[k])
        names(entry);
    }
    names(sh.shared.text);
    eachKeptDeclarations(sh, names);
    for (const SharedText* text : {&sh.shared, &sh.decls})
      for (const std::string& entry : text->entries)
        names(entry);
    return named;
  };
  const bool withErrors = std::any_of(emitters.begin(), emitters.end(), [](const std::unique_ptr<Emitter>& em)
  {
    return !em->errors.empty() || em->unattributedErrors || em->hiddenErrors != 0;
  });
  if (!droppedKeys.empty())
  {
    // The kept tables made again: a module's entry of the old text takes the new one (keptTables, above). One whose class
    // could not be laid out again, or that has no such table now, is no text a build from scratch has: codegen in full.
    for (const KeptTables& t : keptTables)
    {
      if (layoutsGone.count(t.key))
        continue; // (a class taken out: its tables go from the modules no text asks for them in, dropUnusedTables)
      auto now = sh.structs.find(t.key);
      // One that cannot be laid out, for the type of a data member that an edit misspelled, or that the functions with errors would
      // have laid out: this build writes no module, and the one that corrects the errors makes the tables again. (Until 2026-12-23
      // codegen in full, for both: 1.9 s each in a program of 4,600 files; spec
      // kpp/server_undeclared_type_keeps_the_rest_of_the_program.)
      if (now == sh.structs.end() ? withErrors : now->second.failed)
      {
        session.tablesOfFailed.push_back(t);
        continue;
      }
      for (auto [old, made] : {std::pair{&t.vtableText, now == sh.structs.end() ? nullptr : &now->second.vtableText},
                               std::pair{&t.descriptorText, now == sh.structs.end() ? nullptr : &now->second.descriptorText}})
      {
        if (old->empty() || (made && *made == *old))
          continue;
        for (unsigned k = 0; k < sh.moduleCount; ++k)
          for (std::string& entry : sh.keptModuleEntries[k])
            if (entry == *old)
            {
              if (!made || made->empty())
              {
                out.declined = "a changed layout's tables, which " + e.types.toString(t.key, &e.symbols) + " does not make again";
                return out;
              }
              entry = *made;
              tablesAgain[k] = 1;
            }
      }
    }
  }
  for (const std::string& helper : droppedHelpers)
    if (keptNamesGone(helper))
    {
      if (withErrors) // (made by the functions that have them: the next build's question, as the tables)
      {
        session.helpersOfFailed.push_back(helper);
        continue;
      }
      out.declined = "a changed layout's helper " + helper + ", which nothing made again and " + namerOf(helper) + " names";
      return out;
    }
  // What is made for a lambda, its call operator, its thunk, the instances of templates made for its closure, belongs to the function whose
  // emission asked for it first, and went with it where that function is gone or was emitted again without the use. Others that stay may
  // use the lambda too: a constant's, a parameter's or a data member's default (`std::Function<i32(i32)> f = [](i32 n) { ... }`), one
  // that a function gives back. Codegen in full where such a text names what nothing made again. Until 2026-12-25 the program did not
  // link ("undefined symbol: __lambda_...::operator()(int32)") until that text was emitted again or the server ended (spec
  // kpp/server_lambda_that_two_functions_use_stays_while_one_does).
  if (!sh.lambdaCodeUnchecked.empty() && !withErrors && assembleModules && unreachedNow.empty() && unusedNow.empty())
  {
    std::vector<std::string> lost;
    for (const std::string& name : sh.lambdaCodeUnchecked)
      if (!sh.definedIn.count(name))
        lost.push_back(name);
    sh.lambdaCodeUnchecked.clear();
    if (!lost.empty())
      for (const std::vector<char>& named : textsNaming(lost))
        for (size_t i = 0; i < lost.size(); ++i)
          if (named[i])
          {
            out.declined = lost[i] + ", made for a lambda, went with the function that asked for it first, and " + namerOf(lost[i]) + " names it";
            return out;
          }
  }
  // Errors keep the session when they came from program functions' own emissions (as generate keeps
  // it), each of those emitted again only for its last error failing again.
  bool errors = false;
  NameKeyMap<FunctionDecl*> erroring;
  NameKeyMap<Instantiation> erroringInstances;
  for (auto& em : emitters)
    if (!em->errors.empty() || em->unattributedErrors || em->hiddenErrors)
    {
      errors = true;
      if (em->unattributedErrors || sh.despiteErrors || sh.failuresRemembered)
      {
        out.declined = "an error: " + cut(!em->errors.empty() ? em->errors.front() : em->hiddenErrors ? std::string("(one following from a checker error)") : std::string("(gone)"));
        return out;
      }
      erroring.insert(em->erroring.begin(), em->erroring.end());
      erroringInstances.insert(em->erroringInstances.begin(), em->erroringInstances.end());
      sh.layoutErrors.insert(em->layoutErrors.begin(), em->layoutErrors.end());
      sh.erroredGlobals.insert(em->erroredGlobals.begin(), em->erroredGlobals.end());
    }
  for (const std::string& name : erroredBefore)
    if (!erroring.count(name) && !erroringInstances.count(name))
    {
      out.declined = "the error of " + name + " went without a change to it";
      return out;
    }
  forgetFailures(sh, emitters, session.heldByFailed);
  // What is wrong in a template instance's code counts by the code that uses it, which this edit may have taken out: an error
  // that no code asks for now goes, one that code asks for still stays. Each use by which one counts is looked for in what the
  // program is made of now; where one counts no more, codegen in full tells: no error goes by an edit's build alone. (Until
  // 2026-12-24 what an earlier build had used counted for as long as the session stood: a server went on refusing a program
  // whose wrong value no code read any more, spec kpp/server_instance_s_error_goes_with_its_last_use.)
  // (Asked once nothing is left unreached, as is the next question: the next rebuild drops what has it.)
  // (One that only what no text reaches uses: those functions keep their definitions and names until the first build without an
  // error, and code that asks for one again does not emit it again. The next build looks for its use anew: countSetAside.)
  if (std::vector<const void*> gone = unreachedNow.empty() ? usesGone(sh, emitters, unreachedBeside) : std::vector<const void*>(); !gone.empty())
  {
    const std::vector<const void*> nowhere = unreachedBeside.empty() ? gone : usesGone(sh, emitters, {});
    if (!e.global.forgetUses(gone))
    {
      out.declined = "an error or a warning in an instance that no code uses now";
      return out;
    }
    std::erase_if(gone, [&](const void* copy) { return std::find(nowhere.begin(), nowhere.end(), copy) != nowhere.end(); });
    e.global.setUsesAside(gone);
  }
  // An error's note at a statement an edit replaced (the instance was emitted as its old requester asked for it): a build
  // from scratch asks for it anew.
  for (auto& em : emitters)
    if (em->notePlaceLost && unreachedNow.empty())
    {
      out.declined = "an error's note is at a statement an edit replaced";
      return out;
    }
  // The layouts only the dropped definitions used, which no definition uses now (a local `Boxed
  // extra(2.5)` taken out: Boxed<double>), nor a layout that stays, a closure or a global holds: a build from
  // scratch never lays them out, nor counts them. A layout that goes holds nothing: `Pair<i8, u16>`, which no function
  // constructs now, takes its base `PairBase<i8, u16>` with it, and that one its elements (until 2026-12-12 any layout's
  // fields held, those of the layouts that went too, and the bases stayed laid out and defined in the debug information:
  // kpp/server_bases_of_a_class_instance_no_longer_used_go_with_it). (One needed for a use no definition notes is laid
  // out again by that use.)
  std::set<std::string> linesUnused; // (their types' names)
  if (!droppedUses.empty() || !heldBefore.empty() || !unusedBefore.empty())
  {
    std::unordered_set<const Ty*> unusedLayouts;
    for (const std::vector<const Ty*>* list : {&std::as_const(droppedUses), &unusedBefore})
      for (const Ty* used : *list)
        if (const Ty* t = layoutKey(used); t && sh.structs.count(t))
          unusedLayouts.insert(t);
    // (and the layouts that one of them holds, and that a changed layout held as it was (heldBefore), each with the ones it
    // holds: `Storage<i64> storage;` taken out of Holder takes Storage<i64> with it, and that one its `Bytes<8>`, when nothing
    // else holds or uses them. A definition notes the layouts its emission laid out, which an emission after the first does
    // not lay out again: until 2026-12-13 they stayed, and defined in the debug information, once the definition that had
    // laid them out was emitted again (a line added above it) before the data member went
    // (kpp/server_classes_only_a_data_member_held_go_with_it). Not a polymorphic class's, which its member functions and
    // tables keep while a text reaches them (lostLayouts, above).)
    std::vector<const Ty*> holding(unusedLayouts.begin(), unusedLayouts.end());
    auto candidate = [&](const Ty* f)
    {
      while (f && f->kind == TyKind::Array)
        f = f->inner;
      const Ty* t = f ? layoutKey(f) : nullptr;
      if (auto it = t ? sh.structs.find(t) : sh.structs.end(); it != sh.structs.end() && !it->second.polymorphic)
        if (unusedLayouts.insert(t).second)
          holding.push_back(t);
    };
    for (const Ty* f : heldBefore)
      candidate(f);
    while (!holding.empty())
    {
      const StructInfo& info = sh.structs[holding.back()];
      holding.pop_back();
      for (const std::vector<const Ty*>* fields : {&info.fieldTypes, &info.memberTypes})
        for (const Ty* f : *fields)
          candidate(f);
    }
    // (the definitions emitted now first, after each module's kept ones: an edited function's emission mostly uses what its old
    // one did; the others' only while some layout is left)
    for (unsigned k = 0; k < sh.moduleCount && !unusedLayouts.empty(); ++k)
      for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
        for (const Ty* t : sh.definitions[k][i].layouts)
          unusedLayouts.erase(layoutKey(t));
    if (!unusedLayouts.empty())
    {
      // Then the kept ones, until each of these layouts is found used: first a few thousand on this thread, those of the modules that
      // something was dropped in, whose functions mostly use the same classes, then all of them on the threads. (Until 2026-12-30 every
      // definition was asked in every build, though nearly every class that an edited function uses is used by others.)
      std::unordered_map<const Ty*, uint32_t> numbers; // (by layoutKey)
      for (const Ty* t : unusedLayouts)
        numbers.emplace(t, uint32_t(numbers.size()));
      std::vector<std::atomic<bool>> used(numbers.size());
      std::atomic<size_t> open{numbers.size()};
      std::vector<std::vector<const Ty*>> spelled(sh.moduleCount); // (those whose key layoutKey finds, here)
      const uint64_t unusedBits = Shared::listBits(unusedLayouts);
      auto ask = [&](size_t k)
      {
        const size_t kept = std::min(dropped[k].keptDefinitions, sh.definitions[k].size());
        for (size_t i = 0; i < kept && open.load(std::memory_order_relaxed); ++i)
          if (const Shared::Definition& d = sh.definitions[k][i]; d.layoutBits & unusedBits)
            for (const Ty* t : d.layouts)
            {
              const Ty* u = e.types.unqualified(t);
              const Ty* key = u == t || sh.structs.count(t) ? t : sh.structs.count(u) ? u : nullptr;
              if (!key)
                spelled[k].push_back(t);
              else if (auto it = numbers.find(key); it != numbers.end() && !used[it->second].load(std::memory_order_relaxed) && !used[it->second].exchange(true))
                --open;
            }
      };
      std::vector<char> asked(sh.moduleCount, 0);
      size_t here = 0;
      for (size_t k = 0; k < sh.moduleCount && here < 4096 && open; ++k)
        if (!dropped[k].definitions.empty())
        {
          here += dropped[k].keptDefinitions;
          asked[k] = 1;
          ask(k);
        }
      if (open)
        onParts(sh.moduleCount, [&](size_t k)
        {
          if (!asked[k])
            ask(k);
        });
      for (const auto& [t, number] : numbers)
        if (used[number])
          unusedLayouts.erase(t);
      for (const std::vector<const Ty*>& types : spelled)
        for (const Ty* t : types)
          if (!unusedLayouts.empty())
            unusedLayouts.erase(layoutKey(t));
    }
    // (a field's class, also one held in an array: `RowCell cells[2]`; a layout that stays holds its fields' classes, a
    // union its members' (until 2026-12-12 none: its fields are its storage, and an anonymous struct of a union that only a
    // dropped function used went, its debug definition with it), and one it keeps so holds its own, kept below)
    std::vector<const Ty*> keptHere;
    auto held = [&](const Ty* f)
    {
      while (f && f->kind == TyKind::Array)
        f = f->inner;
      if (const Ty* t = f ? layoutKey(f) : nullptr; t && unusedLayouts.erase(t))
        keptHere.push_back(t);
    };
    if (!unusedLayouts.empty())
      for (auto& [key, info] : sh.structs)
        if (!unusedLayouts.count(key))
          for (const std::vector<const Ty*>* fields : {&info.fieldTypes, &info.memberTypes})
            for (const Ty* f : *fields)
              held(f);
    if (!unusedLayouts.empty())
      for (auto& [t, info] : sh.closures)
        for (const Ty* f : info.fieldTypes)
          held(f);
    // (a global's class, also its array's elements: the global's definition names it, constant data in the shared
    // declarations too, which the emission that first named the global laid out as that definition's use; emitted again,
    // that function names the global that is there, and `const void* at() { return &entries; }` names no class. Not a static
    // local's, whose function's definition noted it: that of a body an edit replaced is still in the list, and until 2026-12-22
    // it held its class's layout: spec kpp/server_polymorphic_class_instance_used_and_then_not_is_incremental)
    if (!unusedLayouts.empty())
      for (auto& [decl, name] : sh.globals)
        if (decl->kind == NodeKind::VariableDecl && !Emitter::isStaticLocal(static_cast<VariableDecl*>(decl)))
          held(e.global.typeOfDecl(decl));
    if (!unusedLayouts.empty())
      for (auto& [name, member] : sh.instanceGlobalMembers)
        if (VariableDecl* def = e.variableDefinition(member.first, member.second))
          held(e.global.typeOfDeclIn(member.first, e.global.definitionArgs(def, e.global.classArgsOf(member.second))));
    if (!unusedLayouts.empty())
      for (const auto& [name, object] : sh.variableObjects)
        held(object.type);
    // (a class whose layout a constant global's evaluation measured, its size or a member's offset (Shared::ConstantGlobal::
    // layouts): a build from scratch lays it out to evaluate the global, which a function emitted again does not do again, the
    // global defined; until 2026-12-12 it went with the function that had evaluated it, and the next edit of its layout left the
    // global's value as it was)
    if (!unusedLayouts.empty())
      for (const auto& [name, c] : sh.constantGlobals)
        for (const Ty* t : c.layouts)
          held(t);
    while (!keptHere.empty() && !unusedLayouts.empty())
    {
      const Ty* t = keptHere.back();
      keptHere.pop_back();
      if (auto it = sh.structs.find(t); it != sh.structs.end())
        for (const std::vector<const Ty*>* fields : {&it->second.fieldTypes, &it->second.memberTypes})
          for (const Ty* f : *fields)
            held(f);
    }
    if (!unusedLayouts.empty())
    {
      std::unordered_set<const StructInfo*> gone;
      for (const Ty* t : unusedLayouts)
        gone.insert(&sh.structs[t]);
      forgetSpellings(gone);
      for (const Ty* t : unusedLayouts)
      {
        if (sh.structs[t].polymorphic && !t->args.empty())
          if (const std::string made = sharedMadeFor(t); !made.empty())
          {
            out.declined = "a polymorphic class instance that no text uses any more, " + e.types.toString(t, &e.symbols) + ", has " + made + " made for it";
            return out;
          }
        // (and its helpers: the destructor's of a fixture class's base, taken out, which only the fixture class's called)
        for (const std::string& helper : classHelpers(sh.structs[t]))
          if (!dropDestructorHelper(helper))
          {
            out.declined = "the helper " + helper + " of " + e.types.toString(t, &e.symbols) + ", which nothing uses now, is in every module's shared definitions";
            return out;
          }
        if (sh.structs[t].complete)
          --sh.result.structs;
        sh.typeLinesGone.insert(sh.structs[t].name);
        linesUnused.insert(sh.structs[t].name);
        // (its name given back: a class declared in an instance's body is another type in the copy that the next use of the instance
        // makes, and had `.2` after its name until 2026-12-23; spec kpp/server_instance_that_only_codegen_asks_for_now_follows_what_it_reads)
        sh.irTypeNames.erase(sh.structs[t].name);
        sh.takeOutLayout(t);
        dropDebugClass(t);
      }
      onEachEmitter([](Emitter& em) { em.forgetLayoutAnswers(); });
      sh.finalLayouts.clear();
      sh.finalSizes.clear();
      sh.finalDestruction.clear();
    }
  }
  // --debug-info: a build from scratch defines the classes laid out that something names to the debugger (Emitter::homeDebugClasses). So
  // the definition of a class that only the dropped texts named goes, its layout still used (its size, a temporary), and with it
  // what it alone named; and a class whose layout went above and is laid out again is defined again where a text that stays names it, which
  // no emission of this build does. Until 2026-12-22 the first kept its definition and the second lost it (--verify-incremental
  // with --debug-info: "what it wrote differs"; spec kpp/server_class_only_measured_now_has_no_debug_definition,
  // kpp/server_polymorphic_class_instance_no_longer_used). So is a class that had no layout and that this build's code lays out by its
  // size alone, `sizeof(Foo)`, while a text that stays names it, a `Foo* p` of another class: until 2026-12-23 it stayed only declared to
  // the debugger (spec kpp/server_class_that_an_edit_measures_first_is_defined_to_the_debugger).
  // And what a class's definition named goes with it, or with the data member taken out of it, and what a global's metadata named with
  // the global (until 2026-12-23 each stayed; spec
  // kpp/server_class_whose_last_namer_to_the_debugger_goes_has_no_debug_definition).
  auto dropUnnamedDebugTypes = [&](bool namedNow) // (namedNow: those that this build named are asked for too)
  {
    std::unordered_set<uint64_t> through;
    while (!droppedDebugTypes.empty())
    {
      std::vector<uint64_t> asked;
      while (!droppedDebugTypes.empty())
      {
        const uint64_t key = droppedDebugTypes.back();
        droppedDebugTypes.pop_back();
        const Shared::DebugTypeText* entry = through.insert(key).second ? sh.findDebugType(key) : nullptr;
        if (entry && !entry->type)
          droppedDebugTypes.insert(droppedDebugTypes.end(), entry->text.typeKeys().begin(), entry->text.typeKeys().end());
        else if (entry && (namedNow || entry->generation != sh.debugGeneration) && sh.debugClassesDefined.count(key))
          asked.push_back(key);
      }
      const std::vector<char> named = debugNamed(asked);
      for (size_t i = 0; i < asked.size(); ++i)
        if (!named[i])
          dropDebugClass(sh.findDebugType(asked[i])->type); // (what its definition names is asked next)
    }
  };
  std::vector<uint64_t> debugClassesLaidOut;
  for (const Ty* t : sh.laidOutNow)
    if (const uint64_t key = debugClassKey(e.types.unqualified(t)); !sh.debugClassesDefined.count(key))
      debugClassesLaidOut.push_back(key);
  if (sh.fullDebugInfo && !(debugClassesDropped.empty() && debugClassesLaidOut.empty()))
  {
    debugClassesLaidOut.insert(debugClassesLaidOut.end(), debugClassesDropped.begin(), debugClassesDropped.end());
    std::sort(debugClassesLaidOut.begin(), debugClassesLaidOut.end());
    debugClassesLaidOut.erase(std::unique(debugClassesLaidOut.begin(), debugClassesLaidOut.end()), debugClassesLaidOut.end());
    // (A class that the body of an `auto` function declares is two types of one name: that of the function's own code and that of its one
    // instance, which its callers have. Where the layout that went is the one the entry was made of, the other takes its place. Until
    // 2026-12-24 the class had no definition for the debugger once the last caller was edited away, though the function's own variable is of
    // it; spec kpp/server_class_of_an_auto_function_without_callers_is_defined_to_the_debugger.)
    auto className = [](const Ty* t) // (none of a type that is no class with a name)
    {
      const auto* c = t->decl && t->decl->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(t->decl) : nullptr;
      return c && !c->name.empty() ? c->name.last().symbol : UINT32_MAX;
    };
    std::unordered_map<uint32_t, std::vector<uint64_t>> ofGoneLayout; // by the class's name
    for (uint64_t key : debugClassesLaidOut)
      if (const Shared::DebugTypeText* entry = sh.findDebugType(key); entry && entry->type && !sh.debugClassesDefined.count(key) && !e.laidOutClass(entry->type))
        if (const uint32_t name = className(entry->type); name != UINT32_MAX)
          ofGoneLayout[name].push_back(key);
    if (!ofGoneLayout.empty())
      for (const auto& [t, info] : sh.structs)
        if (auto it = ofGoneLayout.find(className(t)); it != ofGoneLayout.end())
          if (const uint64_t key = debugClassKey(e.types.unqualified(t)); std::find(it->second.begin(), it->second.end(), key) != it->second.end() && e.laidOutClass(t))
            sh.debugTypeShard(key).types.find(key)->second.type = e.types.unqualified(t);
    std::vector<uint64_t> again; // (laid out now or again, not named by this build's emissions)
    for (uint64_t key : debugClassesLaidOut)
      if (const Shared::DebugTypeText* entry = sh.findDebugType(key);
          entry && entry->type && entry->generation != sh.debugGeneration && !sh.debugClassesDefined.count(key) && e.laidOutClass(entry->type))
        again.push_back(key);
    const std::vector<char> namedStill = debugNamed(again);
    for (size_t i = 0; i < again.size(); ++i)
      if (namedStill[i])
      {
        Shared::DebugTypeShard& shard = sh.debugTypeShard(again[i]);
        shard.types.find(again[i])->second.generation = sh.debugGeneration; // (named now: homeDebugClasses defines it again)
        shard.classesNamed.push_back(again[i]);
      }
  }
  dropUnnamedDebugTypes(false);
  // The polymorphic class instances that the rebuild before this one found used by no text: their member functions went above, so
  // their layouts have to go too, or the instance used again would store a table whose functions nothing makes. One that something
  // else holds, a global's type or a constant that measured it: codegen in full.
  for (const Ty* t : unusedBefore)
    if (sh.structs.count(t))
    {
      out.declined = "a polymorphic class instance that no text uses any more, " + e.types.toString(t, &e.symbols) + ", stays laid out";
      return out;
    }
  std::erase_if(unusedNow, [&](const Ty* t) { return !sh.structs.count(t); });
  if (const char* first = !exceptionsBefore && sh.usesExceptions ? "a first throw: the exception runtime is written again"
                          : !noexceptFilterBefore && sh.usesNoexceptFilter
                            ? "a first noexcept function's filter (kpp.eh.filter.noexcept): the exception runtime is written again"
                          : !assertBefore && sh.usesAssert           ? "a first assert: the function that a failed one calls is written"
                          : !programExitBefore && sh.usesProgramExit ? "a first static object with a destructor: the function that registers it is written"
                          : !threadExitBefore && sh.usesThreadExit   ? "a first thread_local with a destructor: the function that registers it is written"
                                                                     : nullptr)
  {
    out.declined = first;
    return out;
  }
  // A shared function this build wrote first that a build from scratch homes in one module (above: a destructor helper,
  // `@kpp.dtor.X`, the vtable's destructor of a class added that declares none, implicitDestructor's; in a debug build each)
  // goes there as that build puts it, weak_odr, declared by the modules that name it (Shared::declareLines), and its home module
  // is assembled again with it (until 2026-11-27 the program was generated in full: a fixture test added to the game's tests).
  if (sh.moduleCount > 1 && sh.shared.entries.size() > sharedEntriesBefore)
  {
    std::vector<std::string> left(sh.shared.entries.begin(), sh.shared.entries.begin() + ptrdiff_t(sharedEntriesBefore));
    for (size_t i = sharedEntriesBefore; i < sh.shared.entries.size(); ++i)
    {
      std::string& entry = sh.shared.entries[i];
      std::string header, name = sharedFunctionIn(entry, header);
      if (name.empty() || (sh.importableModules != 0 && !name.starts_with("@kpp.dtor.")) || sh.definedIn.count(name))
      {
        left.push_back(std::move(entry));
        continue;
      }
      unsigned home = sh.emissionModule(std::hash<std::string>()(name));
      sh.declareLines[name] = Emitter::sharedDeclarationOf(header);
      if (size_t at = entry.find("define linkonce_odr "); at != std::string::npos)
        entry.replace(at, std::string_view("define linkonce_odr").size(), "define weak_odr");
      sh.definedIn[name] = home;
      sh.definitions[home].push_back(Shared::definitionOf(std::move(entry)));
      // (Whether the code that failed was all that names it is the question of the first build without errors. Until 2026-12-23 it
      // stayed: spec kpp/server_helper_that_only_code_with_an_error_named_goes_with_it.)
      if (errors)
        sh.helpersUnchecked.insert(name);
    }
    sh.shared.entries = std::move(left);
  }
  // What the build changes in the shared declarations, all at once: each entry its emissions added goes into their text where a
  // build from scratch has it (SharedText::finish: its entries sorted), in the place of the one of its name that is no more
  // (Shared::typeLinesGone, globalsGone), and a constant that is no more and that nothing made again goes from it. Such an
  // entry is a type's line (a class with a changed layout; a class instance laid out first by the edit, `Boxed<long long>`; the
  // closure of a lambda that captures another variable now), a C function's `declare` line, or a global constant made on demand, the
  // line of its comdat and its definition: a static member of a class template's instance, a variable template's object, a string
  // that one of those or an edited enumeration's function names. A constant whose value alone changed has its new definition in the
  // old one's place (constantLines). The modules that take from there what changed are assembled again: the one
  // that defines a constant (Shared::homedGlobals), those that defined a string themselves (dropSharedLiterals), and those
  // whose texts name a type whose line changed, or a constant whose type did; a module that names what is new has a new text.
  // (Until 2026-12-30 a changed class layout or constant had every module assembled again, 309 in a program of 4,600 files, where
  // a few hold it: 0.1 s to 0.17.)
  // In a build that homes no globals (a release build) every module carries the shared declarations, or what of them it
  // reaches. An entry of another kind, or one whose name the text defines otherwise: codegen in full. Until 2026-12-22 that
  // was every first use of such a constant, and every type with another line than the last of its name (a lambda of more than
  // 48 bytes handed to a std::Function where none was, a variable added to a lambda's captures).
  // (a shared function alone too, of a build that has them in every module: from 2026-12-22 to 2026-12-23 its text went lost where
  // nothing else was added, and the build failed: "use of undefined value '@pmf.Shape.Shape::area()'", the first pointer to a
  // virtual function taken in a release build; spec kpp/server_first_pointer_to_a_virtual_function_in_a_release_build)
  std::vector<unsigned> declarationModules;
  bool declarationsAgain = false;
  // The functions emitted again that are declared otherwise now under the name they had, one whose result type follows from what changed or
  // the thunk of a lambda that a pointer to function holds, where an edit elsewhere gives the lambda's parameter another type: each module
  // that names one declares it, also one whose texts call it nowhere (the table of its class, a constant that holds its address). Until
  // 2026-12-30 the lambda's kept the old line, `declare i32 @X(i8)` for an i16: spec
  // kpp/server_lambda_as_a_pointer_to_function_is_declared_with_its_new_types.
  std::vector<std::string> functionsRetyped;
  for (const auto& [name, line] : declaredBefore)
    if (auto it = sh.declareLines.find(name); it != sh.declareLines.end() && it->second != line)
      functionsRetyped.push_back(name);
  if (!sh.decls.entries.empty() || !sh.globalsGone.empty() || sh.shared.entries.size() > sharedEntriesBefore || !constantLines.empty() || !functionsRetyped.empty())
  {
    DeclarationChanges changes(sh);
    std::vector<std::string> firstUses; // (those that take codegen in full)
    bool everyModule = false;
    const std::set<std::string> goneBefore = sh.globalsGone;
    auto assembleHome = [&](const std::string& name)
    {
      if (auto home = sh.homedGlobals.find(name); home != sh.homedGlobals.end())
        declarationModules.push_back(home->second.home);
      else
        everyModule = true;
    };
    std::set<std::string> madeAgain;
    for (const std::string& entry : sh.decls.entries)
      if (std::string name = globalOfEntry(entry); sh.globalsGone.count(name))
        madeAgain.insert(std::move(name));
    // (a build that writes no module leaves the others to the first that does: what it lacks may name one)
    if (!errors && assembleModules && unreachedNow.empty() && madeAgain.size() < sh.globalsGone.size())
    {
      std::vector<std::string> gone, unknown;
      std::set_difference(sh.globalsGone.begin(), sh.globalsGone.end(), madeAgain.begin(), madeAgain.end(), std::back_inserter(gone));
      std::set_difference(gone.begin(), gone.end(), globalsUnnamed.begin(), globalsUnnamed.end(), std::back_inserter(unknown));
      if (!unknown.empty())
        for (const std::vector<char>& named : textsNaming(unknown))
          for (size_t i = 0; i < unknown.size(); ++i)
            if (named[i] & (unknown[i].starts_with("@.") ? NamedByShared : NamedByShared | NamedByModule))
            {
              out.declined = "the global " + unknown[i] + ", made for a type that is no more, which nothing made again and " + namerOf(unknown[i]) + " names";
              return out;
            }
      for (const std::string& name : gone)
      {
        const KeptGlobal kept = keptGlobal(sh, name);
        changes.takeOut(kept.comdat);
        changes.takeOut(kept.definition);
        assembleHome(name);
      }
      sh.globalsGone = madeAgain;
    }
    std::vector<std::string> added = std::move(sh.decls.entries), typesChanged, globalsMade, globalsRetyped;
    sh.decls.entries.clear();
    std::sort(added.begin(), added.end());
    added.erase(std::unique(added.begin(), added.end()), added.end());
    std::map<std::string, std::vector<std::string>> globals; // (each constant's entries: one, or its comdat's and its own)
    auto retyped = [](std::string_view definition, std::string_view before) // (whether the modules that declare the constant do it otherwise)
    {
      std::string_view ignored;
      auto elsewhere = [&](std::string_view line) { return Emitter::externalDeclarationOf(line.substr(0, line.size() - 1), ignored); };
      return elsewhere(definition) != elsewhere(before);
    };
    bool declared = false;
    for (std::string& entry : added)
    {
      const bool line = entry.find('\n') + 1 == entry.size();
      const size_t is = line && entry.starts_with("%") ? entry.find(" = type ") : std::string::npos;
      if (std::string global = globalOfEntry(entry); !global.empty())
        globals[std::move(global)].push_back(std::move(entry));
      else if (sh.typeLines.empty()) // (where a definition starts is told by them: entryPlace)
        firstUses.push_back(std::move(entry));
      else if (is != std::string::npos)
      {
        const std::string name = entry.substr(0, is);
        if (linesUnused.count(name) && !sh.irTypeNames.count(name))
          continue; // (laid out by this build, and nothing uses it: the line of no type)
        const bool gone = sh.typeLinesGone.erase(name) != 0;
        if (const auto kept = sh.typeIndex.find(name); kept != sh.typeIndex.end())
        {
          const std::string_view old = sh.typeLines[kept->second].line;
          if (old == std::string_view(entry).substr(0, entry.size() - 1))
            continue; // (the same line: a closure laid out again by its function, emitted again)
          if (!gone)
          {
            firstUses.push_back(std::move(entry));
            continue;
          }
          changes.takeOut(std::string_view(old.data(), old.size() + 1));
          typesChanged.push_back(name);
        }
        changes.putIn(std::move(entry));
      }
      else if (line && entry.starts_with("declare "))
      {
        changes.putIn(std::move(entry));
        declared = true;
      }
      else
        firstUses.push_back(std::move(entry));
    }
    for (auto& [name, entries] : globals)
    {
      std::string lines;
      for (const std::string& entry : entries)
        lines += entry;
      const std::string comdat = "$" + name.substr(1) + " = comdat any\n";
      const KeptGlobal kept = keptGlobal(sh, name);
      const bool gone = sh.globalsGone.erase(name) != 0;
      if (sh.typeLines.empty() || entries.size() > 2 || !lines.starts_with(comdat) || lines.size() == comdat.size() || (!kept.definition.empty() && !gone))
      {
        if (kept.definition.empty() || kept.definition != std::string_view(lines).substr(std::min(lines.size(), comdat.size())))
          firstUses.push_back(std::move(lines));
        continue;
      }
      const std::string_view definition = std::string_view(lines).substr(comdat.size());
      if (kept.definition == definition)
        continue;
      if (!kept.definition.empty())
      {
        changes.takeOut(kept.comdat);
        changes.takeOut(kept.definition);
        if (retyped(definition, kept.definition))
          globalsRetyped.push_back(name);
      }
      for (std::string& entry : entries)
        changes.putIn(std::move(entry));
      globalsMade.push_back(name);
    }
    std::vector<std::string> valuesAnew; // (the constants whose values changed)
    for (const auto& [old, now] : constantLines)
    {
      const std::string name = globalOfEntry(old);
      if (goneBefore.count(name))
        continue; // (taken out above, or made again)
      std::string_view kept = name.empty() ? std::string_view() : keptGlobal(sh, name).definition;
      if (kept != old)
      {
        const std::string_view text = sh.decls.text;
        const size_t at = text.starts_with(old) ? 0 : text.find("\n" + old);
        if (at == std::string_view::npos)
        {
          out.declined = "a constant's definition whose value changed, which the shared declarations do not have (" + cut(old) + ")";
          return out;
        }
        kept = text.substr(at + (at ? 1 : 0), old.size());
      }
      changes.replace(kept, now);
      if (name.empty())
        everyModule = true; // (an enumeration's values: each module's)
      else
        valuesAnew.push_back(name);
      if (!name.empty() && retyped(now, old))
        globalsRetyped.push_back(name);
    }
    if (sh.shared.entries.size() > sharedEntriesBefore)
      firstUses.insert(firstUses.end(), sh.shared.entries.begin() + ptrdiff_t(sharedEntriesBefore), sh.shared.entries.end());
    if (!firstUses.empty())
    {
      std::sort(firstUses.begin(), firstUses.end());
      out.declined = std::to_string(firstUses.size()) + " first use(s) added to the shared declarations, the first: " + cut(firstUses.front());
      return out;
    }
    everyModule = everyModule || (!sh.homeGlobals && (declared || !globalsMade.empty()));
    declarationsAgain = !changes.changes.empty();
    changes.make(e);
    for (const std::string& name : valuesAnew)
      assembleHome(name);
    for (const std::string& name : globalsMade)
    {
      assembleHome(name);
      if (name.starts_with("@."))
      {
        const Shared::LiteralShard& shard = sh.literalShard(name);
        for (unsigned k = 0; k < shard.modules.size(); ++k)
          if (shard.modules[k].count(name))
            declarationModules.push_back(k);
      }
    }
    // What the modules' texts are asked for: each module that names one of these is assembled again. The types whose lines changed,
    // with those whose lines name one, whatever the depth (a module that names one of them takes its line too), and the constants
    // and functions that are declared otherwise now.
    std::vector<std::string> asked;
    std::unordered_set<std::string_view> types;
    if (!typesChanged.empty())
    {
      std::vector<char> takes(sh.typeLines.size(), 0);
      std::vector<std::string_view> all;
      auto take = [&](size_t t)
      {
        takes[t] = 1;
        const std::string_view line = sh.typeLines[t].line;
        all.push_back(line.substr(0, line.find(" = type ")));
      };
      for (const std::string& name : typesChanged)
        take(sh.typeIndex.find(name)->second);
      for (bool more = true; more;)
      {
        more = false;
        for (size_t t = 0; t < sh.typeLines.size(); ++t)
          if (!takes[t] && std::any_of(sh.typeLines[t].uses.begin(), sh.typeLines[t].uses.end(), [&](uint32_t used) { return takes[used] != 0; }))
          {
            take(t);
            more = true;
          }
      }
      asked.assign(all.begin(), all.end());
      types.insert(all.begin(), all.end());
    }
    asked.insert(asked.end(), globalsRetyped.begin(), globalsRetyped.end());
    asked.insert(asked.end(), functionsRetyped.begin(), functionsRetyped.end());
    // And what the shared declarations write with one of those, which a module takes from there, no text of its own naming the
    // type or the constant: a constant with an object of such a class in its definition, its home's, and in its declaration, the
    // modules' that name it; the declaration of a function that gives such a class, `ptr sret(%struct.X)`, those modules' that
    // name the function (one that only takes its address); the home of a constant that holds the address of such a function or
    // constant declares that. The lines of another kind, and the shared definitions, are every module's. So are all of them in a
    // build that homes no globals, a release build. (Until 2026-12-30 in a debug build too.)
    if (!asked.empty() && !everyModule)
    {
      using Kind = Shared::DeclUnit::Kind;
      struct Found
      {
        std::vector<std::string> names;
        std::vector<unsigned> homes;
        bool everyModule = false;
      };
      auto look = [&](size_t count, auto&& at) // at(i, found) for each of `count`, on the threads
      {
        constexpr size_t together = 4096;
        std::vector<Found> found(count / together + 1);
        onParts(found.size(), [&](size_t part)
        {
          for (size_t i = part * together; i < std::min(count, (part + 1) * together); ++i)
            at(i, found[part]);
        });
        for (const Found& f : found)
        {
          asked.insert(asked.end(), f.names.begin(), f.names.end());
          declarationModules.insert(declarationModules.end(), f.homes.begin(), f.homes.end());
          everyModule = everyModule || f.everyModule;
        }
      };
      auto namesType = [&](std::string_view line)
      {
        bool named = false;
        Emitter::typeNamesIn(line, [&](std::string_view name) { named = named || types.count(name) != 0; });
        return named;
      };
      if (!types.empty())
      {
        for (const NameKeyMap<std::string>* declarations : {&sh.declareLines, &sh.requestDeclarations})
          look(declarations->size(), [&](size_t i, Found& found)
          {
            const auto& [name, line] = declarations->begin()[i];
            if (line.find("sret(%") == std::string::npos || !namesType(line))
              return;
            found.names.push_back(name);
            found.everyModule = found.everyModule || !sh.homeGlobals;
          });
        look(sh.homeGlobals ? sh.declUnits.size() : 0, [&](size_t i, Found& found)
        {
          const Shared::DeclUnit& unit = sh.declUnits[i];
          if (unit.kind == Kind::Type || unit.kind == Kind::Comdat || !namesType(unit.text))
            return;
          if (unit.kind == Kind::Declare)
            found.names.emplace_back(Emitter::declaredName(unit.text));
          else if (unit.kind == Kind::Copy)
            found.everyModule = true;
          else if (const auto& [name, global] = sh.homedGlobals.begin()[unit.which]; !sh.globalsGone.count(std::string(name)))
          {
            found.names.emplace_back(name);
            found.homes.push_back(global.home);
          }
        });
      }
      std::sort(asked.begin(), asked.end());
      asked.erase(std::unique(asked.begin(), asked.end()), asked.end());
      const NameKeySet globalsAsked(std::find_if(asked.begin(), asked.end(), [](const std::string& name) { return !name.starts_with("%"); }), asked.end());
      look(sh.homeGlobals && !globalsAsked.empty() ? sh.declUnits.size() : 0, [&](size_t i, Found& found)
      {
        const Shared::DeclUnit& unit = sh.declUnits[i];
        if (unit.kind != Kind::Global && unit.kind != Kind::Copy)
          return;
        const size_t is = unit.kind == Kind::Global ? unit.text.find(" = ") : 0; // (its own name is no use of it)
        bool named = false;
        irNamesIn(unit.text.substr(is), [&](size_t at, size_t length) { named = named || globalsAsked.count(unit.text.substr(is + at, length)) != 0; });
        if (named && unit.kind == Kind::Copy)
          found.everyModule = true;
        else if (named)
          found.homes.push_back(sh.homedGlobals.begin()[unit.which].second.home);
      });
      const std::vector<std::vector<char>> namedBy = textsNaming(asked, !sh.homeGlobals, false);
      for (size_t part = 0; part < namedBy.size(); ++part)
        if (std::any_of(namedBy[part].begin(), namedBy[part].end(), [](char by) { return by != 0; }))
        {
          if (part < sh.moduleCount)
            declarationModules.push_back(unsigned(part));
          else
            everyModule = true;
        }
    }
    if (everyModule)
      for (unsigned k = 0; k < sh.moduleCount; ++k)
        declarationModules.push_back(k);
    std::sort(declarationModules.begin(), declarationModules.end());
    declarationModules.erase(std::unique(declarationModules.begin(), declarationModules.end()), declarationModules.end());
  }
  if (sharedReplaced && !declarationsAgain) // (an enumeration's function in the shared definitions, above)
  {
    sh.typeLines.clear();
    sh.typeIndex.clear();
    e.prepareModuleTexts();
    declarationsAgain = true;
  }
  // (the classes whose member functions with code changed, or their layouts: defined again, unless prepareModuleTexts did above; and
  // the homes made again without the classes whose definitions went with their layouts)
  // And a class that no definition was made for yet, or one that went with its layout in an earlier build, which this build names: laid
  // out by a function that names it nowhere (its member functions inlined until now) or laid out again, its type line is in the shared
  // declarations already, so no new type line called prepareModuleTexts for it. (Also one that the build before named while it had no
  // layout: that of an instance whose code failed then.)
  bool firstNamed = false;
  std::vector<const Ty*> namedUndefined;
  for (Shared::DebugTypeShard& shard : sh.debugTypeShards)
  {
    std::lock_guard lock(shard.mutex);
    for (uint64_t key : shard.classesNamed)
      if (auto it = shard.types.find(key); it != shard.types.end() && it->second.type && it->second.generation == sh.debugGeneration)
      {
        firstNamed = firstNamed || it->second.definitionGeneration == UINT32_MAX;
        if (!sh.debugClassesDefined.count(key))
          namedUndefined.push_back(it->second.type);
      }
  }
  firstNamed = firstNamed || std::any_of(namedUndefined.begin(), namedUndefined.end(), [&](const Ty* t) { return e.laidOutClass(t) != nullptr; });
  if ((classesNamedAgain || !debugClassesDropped.empty() || firstNamed) && !declarationsAgain)
    e.homeDebugClasses();
  for (Shared::DebugTypeShard& shard : sh.debugTypeShards)
  {
    sh.debugTypesUnnamed.insert(sh.debugTypesUnnamed.end(), shard.typesUnnamed.begin(), shard.typesUnnamed.end());
    shard.typesUnnamed.clear();
  }
  if (!sh.debugTypesUnnamed.empty()) // (what the definitions made again name no more, a class laid out again among it)
  {
    const size_t droppedBefore = debugClassesDropped.size();
    droppedDebugTypes = std::exchange(sh.debugTypesUnnamed, {});
    dropUnnamedDebugTypes(true);
    if (debugClassesDropped.size() != droppedBefore)
      e.homeDebugClasses(); // (their homes without them)
  }
  // A class whose definition went and that no emission of this build named again: its home loses the definition.
  for (uint64_t key : debugClassesDropped)
    if (!sh.debugClassesDefined.count(key) && sh.moduleCount)
    {
      Shared::DebugTypeShard& shard = sh.debugTypeShard(key);
      if (auto it = shard.types.find(key); it != shard.types.end())
      {
        it->second.definition.clear();
        it->second.definitionGeneration = UINT32_MAX;
      }
      sh.unassembled.resize(sh.moduleCount);
      sh.unassembled[key % sh.moduleCount] = true;
    }
  sh.classesDescribedAgain.clear();
  std::vector<unsigned> which;
  std::vector<bool> linesOnly(sh.moduleCount, false); // (texts changed in their lines alone, debug or assert lines: linesOnlyModules)
  std::vector<char> textChanged(sh.moduleCount, 0), linesChanged(sh.moduleCount, 0); // (which, and linesOnly: set by the threads)
  onParts(sh.moduleCount, [&](size_t k)
  {
    // (before the merge below, which sorts by text: those not written by addDefinition, a shared function homed now, main's.
    // The kept ones, hundreds of thousands, are outlines since the build that made them.)
    if (!sh.definitionTexts)
      for (size_t i = dropped[k].keptDefinitions; i < sh.definitions[k].size(); ++i)
        Shared::outlineText(sh.definitions[k][i], sh.fullDebugInfo);
    Dropped& was = dropped[k];
    std::vector<Shared::Definition>& defs = sh.definitions[k];
    std::vector<Shared::OwnedEntry>& owned = sh.ownedEntries[k];
    // (a first use declared something in this module, a table of a class taken out went from it, or one was made again)
    bool declared = !sh.moduleDecls[k].entries.empty() || !tablesTakenOut[k].empty() || tablesAgain[k];
    if (was.definitions.empty() && was.owned.empty() && defs.size() == was.keptDefinitions && owned.size() == was.keptOwned && !declared &&
        !sharedReplaced)
      return;
    // The new definitions sorted and merged in among the kept ones (as from scratch, all in order).
    auto byText = [](const Shared::Definition& a, const Shared::Definition& b) { return a.text < b.text; };
    std::sort(defs.begin() + was.keptDefinitions, defs.end(), byText);
    bool same = !declared && defs.size() - was.keptDefinitions == was.definitions.size() &&
                std::equal(was.definitions.begin(), was.definitions.end(), defs.begin() + was.keptDefinitions,
                           [](const std::string& a, const Shared::Definition& b) { return a == b.text; });
    // (or the same but for its lines: a function emitted again because an edit moved its lines or its positions, its code the
    // one it had; the server patches the object's line tables and assert lines, LinePatch.hpp)
    bool linesCandidate = !same && !declared && !sharedReplaced && sh.patchableLines && defs.size() - was.keptDefinitions == was.definitions.size();
    if (same || linesCandidate)
    {
      std::vector<std::string> ownedNow;
      for (size_t i = was.keptOwned; i < owned.size(); ++i)
        ownedNow.push_back(owned[i].text);
      std::sort(ownedNow.begin(), ownedNow.end());
      if (same)
        same = ownedNow == was.owned;
      // (its definitions the same but for their debug lines, its owned entries but for their lines; without --debug-info its
      // definitions are the same, and its assert lines' constants changed alone)
      if (!same && !sharedReplaced && sh.patchableLines)
        linesChanged[k] = sameButLines(was.definitions, defs.begin() + was.keptDefinitions, defs.end()) && sameButLines(was.owned, ownedNow);
    }
    mergeIn(defs, was.keptDefinitions, byText);
    textChanged[k] = !same || sharedReplaced; // (else its text would be the one it has)
  });
  for (unsigned k = 0; k < sh.moduleCount; ++k)
    if (textChanged[k])
    {
      which.push_back(k);
      linesOnly[k] = linesChanged[k];
    }
  // (the modules that what changed in the shared declarations, or an edited enumeration's debug type, changes, whatever their
  // definitions: above. One whose definitions only moved too is compiled, not patched: until 2026-12-23 its object kept, in a
  // debug build for Windows, the constant it defines as it was, spec kpp/server_constant_made_again_beside_moved_lines.)
  for (const auto& [key, before] : enumDebugBefore)
    if (const Shared::DebugTypeText* now = sh.findDebugType(key); now && now->text != before)
      holdersAgain({key});
  std::vector<uint64_t> methodsChanged; // (the member functions that this build describes otherwise)
  for (Shared::DebugTypeShard& shard : sh.debugTypeShards)
  {
    methodsChanged.insert(methodsChanged.end(), shard.methodsChanged.begin(), shard.methodsChanged.end());
    shard.methodsChanged.clear();
  }
  holdersAgain(std::move(methodsChanged));
  for (const std::vector<unsigned>* more : {&declarationModules, &enumDebugModules})
    for (unsigned k : *more)
      if (k < sh.moduleCount)
      {
        if (std::find(which.begin(), which.end(), k) == which.end())
          which.push_back(k);
        linesOnly[k] = false;
      }
  // Each of those modules' declarations again: those kept, those a first use added now (kept from here on), and its functions'
  // own. Each module's on the threads, as a build from scratch finishes them: a module's step touches its own lists, the literals'
  // shards under their locks; the emitters' constant caches lose the literals dropped once all are done. (Until 2026-12-14 one
  // module after another: the game's edit that adds a data member to Inserter makes 16 modules' declarations again, and its
  // codegen took 1.73 s, now 1.22 s, with --check on 4 threads.)
  {
    std::vector<std::vector<std::string>> literalsDropped(which.size());
    std::atomic<size_t> next{0};
    std::atomic<bool> outOfMemory{false};
    auto declsAgain = [&](unsigned)
    {
      try
      {
        for (size_t i; (i = next++) < literalsDropped.size();)
        {
          unsigned k = which[i];
          std::vector<std::string>& kept = sh.keptModuleEntries[k];
          kept.insert(kept.end(), sh.moduleDecls[k].entries.begin(), sh.moduleDecls[k].entries.end());
          dropSharedLiterals(sh, k, kept);
          literalsDropped[i] = dropUnusedLiterals(sh, k, kept);
          dropUnusedTables(sh, k, kept);
          std::vector<std::string> entries = kept;
          appendOwnedEntries(sh, k, entries);
          sh.moduleDecls[k].entries = std::move(entries);
          sh.moduleDecls[k].text.clear();
          sh.moduleDecls[k].finish();
        }
      }
      catch (const std::bad_alloc&)
      {
        outOfMemory = true; // (thrown again below, on this thread, as the loop on one thread threw it)
      }
    };
    onThreads(std::max(1u, std::min(session.threads, unsigned(which.size()))), declsAgain);
    if (outOfMemory)
      throw std::bad_alloc();
    for (const std::vector<std::string>& keys : literalsDropped)
      forgetConstants(emitters, keys);
  }
  // A table of a class taken out (tablesTakenOut, above) that a text the module keeps names, and that no emission gave it again:
  // codegen in full (none is expected: what stored or named the tables named the class).
  for (unsigned k = 0; k < sh.moduleCount; ++k)
    for (const std::string& name : tablesTakenOut[k])
    {
      if (sh.vtablesIn[k].count(name))
        continue;
      bool named = false;
      auto names = [&](std::string_view text)
      {
        irNamesIn(text, [&](size_t at, size_t length) { named = named || text.substr(at, length) == name; });
      };
      for (const Shared::Definition& d : sh.definitions[k])
        for (auto [at, length] : d.names)
          named = named || (std::string_view(d.text).substr(at, length) == name && !goingNext.count(d.owner));
      for (const Shared::OwnedEntry& o : sh.ownedEntries[k])
        if (!goingNext.count(o.owner))
          names(o.text);
      for (const std::string& entry : sh.keptModuleEntries[k])
        names(entry);
      if (named)
      {
        out.declined = "the table " + name + " of a class an edit took out, which module " + std::to_string(k) + "'s kept code names";
        return out;
      }
    }
  // A destructor helper that went with a type taken out (goneHelpers) and that a module's text names now, nothing having made it
  // again: codegen in full. Asked once the modules are assembled: a removed class's vtable that names its helper goes from them
  // there (dropUnusedTables). Such a text: a class instance taken out whose static member is destroyed at exit,
  // `PrototypeList<ItemPrototype>` once main uses it no more, or once ItemPrototype moved below its base template (another class
  // of the same name, whose instance names the global that is there): the global's exit function, kept, names the helper of
  // its `std::Vector<const ItemPrototype*>`. Until 2026-12-13 the link found `kpp.dtor.X` undefined.
  for (const std::string& helper : goneHelpers)
    if (keptNamesGone(helper))
    {
      out.declined = "the helper " + helper + " of a type taken out, which nothing made again and " + namerOf(helper) + " names";
      return out;
    }
  // (module 0 lists the startup functions: one added or removed changes its text, in more than its lines: until 2026-12-23 an
  // edit that moved its definitions' lines too had its object patched, the list as it was, and the variable added was never built;
  // spec kpp/server_variable_built_at_startup_added_beside_moved_lines)
  if (startupsChanged && sh.moduleCount > 0)
  {
    if (std::find(which.begin(), which.end(), 0u) == which.end())
      which.insert(which.begin(), 0u);
    linesOnly[0] = false;
  }
  // (a module a file of which got an edit piece (addEditPieces): its program piece without that file's functions, and the piece)
  for (unsigned k : sh.editModulesNow)
    if (k < sh.moduleCount)
    {
      if (std::find(which.begin(), which.end(), k) == which.end())
        which.push_back(k);
      linesOnly[k] = false; // (its program piece lost the file's functions: compiled, never patched)
    }
  sh.editModulesNow.clear();
  // --debug-info: a global defined in a file whose lines an edit moved has its DIGlobalVariable's line made again
  // (Emitter::debugGlobal); one that changed changes its home module's text, in its debug metadata alone (a
  // DIGlobalVariable's line is in no CodeView record: its object stays the one it has, patched). Until
  // 2026-11-10 it kept the line of the build before (--verify-incremental: the module's text not a build from
  // scratch's). So does a static member of a class template's instance, its type the instance's (until 2026-12-07
  // it kept its line: a line added above `Table<T>`, kpp/server_lambda_in_a_constant_follows_a_layout_an_inlined_body_
  // and_a_moved_line with --debug-info). The files are those of the functions whose lines moved and those whose positions
  // moved (until 2026-12-12 only the first: a global below a moved line in a file whose functions stayed kept its line).
  if (sh.fullDebugInfo && sh.homeGlobals && (!movedLines.empty() || !movedPositions.empty()))
  {
    std::unordered_set<const ParsedFile*> movedFiles;
    for (const FunctionDecl* f : movedLines)
      movedFiles.insert(f->file);
    for (const MovedPositions& m : movedPositions)
      movedFiles.insert(m.file);
    auto lineAgain = [&](const std::string& name, VariableDecl* def, const Ty* t)
    {
      if (t && sh.homedGlobals.count(name) && sh.debugGlobals.count(debugGlobalKey(name)))
        e.debugGlobal(name, def, t); // (one whose line changed is noted: Shared::debugGlobalsRemade, below)
    };
    auto moved = [&](const VariableDecl* def) { return def && movedFiles.count(def->file) != 0; };
    // (a function's constant is where the declaration stands that its data was made from last: one of an instance's old copy, which has
    // its name, is at the line it had)
    auto replacedByAnother = [&](const Decl* d, const std::string& name)
    {
      const auto constant = Emitter::isAutomaticLocal(d) ? sh.constantGlobals.find(name) : sh.constantGlobals.end();
      return constant != sh.constantGlobals.end() && constant->second.v != d;
    };
    for (auto* entry : entriesWhere(sh.globals, [&](auto& global)
         {
           return global.first->kind == NodeKind::VariableDecl && moved(e.variableDefinition(static_cast<VariableDecl*>(global.first))) &&
                  !replacedByAnother(global.first, global.second);
         }))
      lineAgain(entry->second, e.variableDefinition(static_cast<VariableDecl*>(entry->first)), e.global.typeOfDecl(entry->first));
    for (auto& [name, member] : sh.instanceGlobalMembers)
      if (VariableDecl* def = e.variableDefinition(member.first, member.second); moved(def))
        lineAgain(name, def, e.global.typeOfDeclIn(member.first, e.global.definitionArgs(def, e.global.classArgsOf(member.second))));
  }
  // --debug-info: a global whose metadata this build made otherwise than it was (Emitter::debugGlobal: its line made again above,
  // or the global emitted again) has its home module assembled again, whose text names that metadata by its key alone
  // (appendDebugTypes); its object patched where the metadata changed in its lines alone. A global emitted again for a function
  // its initializer names has the text it had: one naming a function that an edit took out of the global's file into another,
  // the lines above the global taken out with it. Until 2026-12-13 its metadata, made with its new line as it was emitted, was
  // what the lines made again above found, the same, and no module's text changed: the global kept the line of the build before
  // (--verify-incremental with --debug-info: "what it wrote differs"; spec
  // kpp/server_global_naming_a_function_moved_to_another_file_has_its_debug_line).
  if (sh.fullDebugInfo && sh.homeGlobals)
    for (const auto& [name, before] : sh.debugGlobalsRemade)
    {
      auto home = sh.homedGlobals.find(name);
      if (home == sh.homedGlobals.end())
        continue;
      auto now = sh.debugGlobals.find(debugGlobalKey(name));
      if (now != sh.debugGlobals.end() && now->second == before)
        continue; // (dropped above and made again as it was)
      const unsigned k = home->second.home;
      const bool lines = now != sh.debugGlobals.end() && withoutLines(before) == withoutLines(now->second);
      const bool changed = std::find(which.begin(), which.end(), k) != which.end();
      if (!changed)
        which.push_back(k);
      linesOnly[k] = lines && (!changed || linesOnly[k]);
    }
  sh.debugGlobalsRemade.clear();
  std::sort(which.begin(), which.end());
  // --debug-info: a generated destructor is at its class's line, which no function holds: one of a class in a file whose
  // lines an edit moved is given the line a build from scratch writes, in its home module's text (its object's line table
  // patched where the build's lines are).
  if (sh.debugInfo && !sh.describedDestructors.empty() && (!movedLines.empty() || !movedPositions.empty()))
  {
    std::unordered_set<const ParsedFile*> movedFiles;
    for (const FunctionDecl* f : movedLines)
      movedFiles.insert(f->file);
    for (const MovedPositions& m : movedPositions)
      movedFiles.insert(m.file);
    for (auto& [helper, t] : sh.describedDestructors)
    {
      Decl* def = t->decl ? e.global.definitionOf(t->decl) : nullptr;
      if (!def || !movedFiles.count(def->file))
        continue;
      auto home = sh.definedIn.find(helper);
      if (home == sh.definedIn.end())
        continue;
      size_t line = e.generatedDestructorLine(t);
      if (!line)
        continue;
      const std::string named = " " + helper + "(";
      for (Shared::Definition& d : sh.definitions[home->second])
      {
        std::string_view text = d.text;
        size_t at = text.starts_with("define ") ? 0 : text.find("\ndefine ");
        if (!d.name.empty() || at == std::string_view::npos || text.substr(at, text.find('\n', at + 1) - at).find(named) == std::string_view::npos)
          continue;
        if (std::string now = generatedDestructorAtLine(text, line); now != text)
        {
          d = Shared::definitionOf(std::move(now));
          if (std::find(which.begin(), which.end(), home->second) == which.end())
          {
            which.push_back(home->second);
            linesOnly[home->second] = sh.patchableLines;
          }
        }
        break;
      }
    }
  }
  sh.erroring = std::move(erroring);
  sh.erroringInstances = std::move(erroringInstances);
  sh.unassembled.resize(sh.moduleCount);
  sh.unassembledInputs.resize(sh.moduleCount);
  // A debug build in pieces, its pieces each taken by its inputs (pieceInputsOf) and trace (Shared::PieceTrace): not with the
  // release's placement, which moves definitions between modules (Emitter::placeShortDefinitions).
  const bool byInputs = sh.splitPieces && !sh.importableModules && !sh.reachShared;
  if (errors || !assembleModules || !unreachedNow.empty())
  {
    // Nothing assembled (a build with errors writes no module, nor does a check: assembleModules false; nor one that left
    // functions made on demand unreached, which rebuildLLVM drops in a rebuild that follows this one at once): the modules
    // that changed are assembled by the first build without errors that writes them, those of their pieces whose inputs
    // changed since the last build that assembled them when taken by their inputs.
    for (unsigned k : which)
      (byInputs ? sh.unassembledInputs : sh.unassembled)[k] = true;
    sh.declaredInTexts = std::move(declaredBefore);
    for (auto& em : emitters)
    {
      out.errors.insert(out.errors.end(), em->errors.begin(), em->errors.end());
      out.failedFunctions.insert(out.failedFunctions.end(), em->failedFunctions.begin(), em->failedFunctions.end());
      out.hiddenErrors += em->hiddenErrors;
    }
    sortDiagnostics(out.errors);
    std::sort(out.failedFunctions.begin(), out.failedFunctions.end());
    out.functions = sh.functions;
    out.structs = session.result.structs;
    session.usable = true;
    rebuilt = true;
    return out;
  }
  // A name that a function had before the edit (renamedFunctions) is in no text now, or else in one of code whose walk did not read the
  // function's declared type, which is not emitted again: codegen in full. (Asked once nothing is left unreached: what the edit leaves
  // unused may have it, `apply<Level>` that calls `void set(Level level)`.)
  if (!session.oldNames.empty())
  {
    std::vector<std::string> gone;
    for (const std::string& name : session.oldNames)
      if (!sh.definedIn.count(name))
        gone.push_back(name);
    std::sort(gone.begin(), gone.end());
    gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
    const std::vector<std::vector<char>> namedBy = gone.empty() ? std::vector<std::vector<char>>() : textsNaming(gone);
    for (size_t i = 0; i < gone.size(); ++i)
      if (std::any_of(namedBy.begin(), namedBy.end(), [&](const std::vector<char>& named) { return named[i] != 0; }))
      {
        out.declined = "the function " + gone[i] + ", which has another name now, is named by a text that stays";
        return out;
      }
  }
  // (each piece of a module an earlier build left unassembled as it was told, unassembled: a module whose debug definitions
  // changed (Emitter::homeDebugClasses), or whose objects a build did not make)
  std::vector<char> everyPiece(sh.moduleCount, 0);
  for (unsigned k = 0; k < sh.moduleCount; ++k)
    if (sh.unassembled[k] || sh.unassembledInputs[k])
    {
      which.push_back(k);
      everyPiece[k] = sh.unassembled[k];
      linesOnly[k] = false; // (what an earlier build left unassembled changed otherwise)
    }
  // Folding again, as a build from scratch folds this program (Shared::foldInstances), from what the last fold found: a module
  // whose instances left out or aliases are not the ones its text has (another's code changed, or the one kept) is assembled
  // again.
  double foldSeconds = 0;
  if (sh.foldInstances)
  {
    auto foldStart = std::chrono::steady_clock::now();
    std::vector<char> foldChanged = foldInstances(sh, session.threads);
    foldSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - foldStart).count();
    for (unsigned k = 0; k < sh.moduleCount; ++k)
      if (foldChanged[k])
      {
        which.push_back(k);
        linesOnly[k] = false;
      }
  }
  // Placed again (Emitter::placeShortDefinitions), once folded, as a build from scratch places: a definition placed elsewhere
  // than before changes both modules, and a module whose definitions changed, or whose instances left out or kept did, changes
  // those its definitions are placed in (the aliases of one kept are defined where it is placed).
  if (sh.importableModules)
  {
    NameKeyMap<unsigned> before = sh.placedIn;
    e.placeShortDefinitions(session.threads);
    auto at = [&](const NameKeyMap<unsigned>& placed, const std::string& name)
    {
      if (auto it = placed.find(name); it != placed.end())
        return it->second;
      auto in = sh.definedIn.find(name);
      return in == sh.definedIn.end() ? 0u : in->second;
    };
    std::vector<unsigned> also;
    for (const auto* placed : {&before, &sh.placedIn})
      for (auto& [name, module] : *placed)
        if (at(before, name) != at(sh.placedIn, name))
        {
          also.push_back(at(before, name));
          also.push_back(at(sh.placedIn, name));
        }
    for (unsigned k : which)
      for (const Shared::Definition& d : sh.definitions[k])
        if (std::string_view header = std::string_view(d.text).substr(0, d.text.find('\n')); header.find('@') != std::string_view::npos)
        {
          size_t from = header.find('@');
          size_t end = header[from + 1] == '"' ? header.find('"', from + 2) + 1 : header.find('(', from);
          std::string name(header.substr(from, end - from));
          also.push_back(at(before, name));
          also.push_back(at(sh.placedIn, name));
        }
    which.insert(which.end(), also.begin(), also.end());
    for (unsigned k : also)
      if (k < linesOnly.size())
        linesOnly[k] = false;
    std::sort(which.begin(), which.end());
    which.erase(std::unique(which.begin(), which.end()), which.end());
  }
  std::sort(which.begin(), which.end());
  which.erase(std::unique(which.begin(), which.end()), which.end());
  out.modulesTaken = which.size();
  out.modulesInAll = sh.moduleCount;
  sh.unassembled.assign(sh.moduleCount, false);
  sh.unassembledInputs.assign(sh.moduleCount, false);
  // A module changed: its pieces assembled again (the one whose text is the same keeps its object), in a debug build in pieces
  // those whose inputs changed since their last assembly (pieceInputsOf), or a text their trace took (pieceTraceStands). The
  // body edit of a function assembled its module's three pieces again, two of them only to find them the same: the game's Linux
  // debug build on 4 cores, 0.24 to 0.28 s of the edit's 0.33 to 0.39 s of codegen, for an instance piece of 52 MB and a program
  // piece of 29 MB (2026-12-07). KPP_CHECK_PIECES: those whose inputs are the same are assembled too, and each one's text compared
  // with its last.
  const unsigned outputs = sh.outputModules();
  auto piecesOf = [&](unsigned k)
  {
    std::vector<unsigned> pieces{k};
    if (sh.splitPieces)
    {
      pieces.push_back(k + sh.moduleCount);
      for (unsigned i : editPiecesOf(sh, k))
        pieces.push_back(i);
    }
    return pieces;
  };
  std::vector<uint64_t> inputs;
  std::vector<char> stands; // (per output piece: its inputs and trace are those of its last assembly)
  if (byInputs)
  {
    inputs.assign(outputs, 0);
    stands.assign(outputs, 0);
    sh.pieceInputs.resize(outputs, 0);
    sh.pieceTraces.resize(outputs);
    sh.takenTextsHashed = false;
    if (which.size() * 8 > sh.moduleCount)
      hashTakenTexts(sh, session.threads);
    const uint64_t shared = pieceSharedInputs(sh, session.threads);
    std::atomic<size_t> nextInputs{0};
    auto take = [&](unsigned t)
    {
      for (size_t i; (i = nextInputs++) < which.size();)
      {
        pieceInputsOf(*emitters[t], sh, which[i], shared, inputs);
        for (unsigned piece : piecesOf(which[i]))
          stands[piece] = inputs[piece] == sh.pieceInputs[piece] && pieceTraceStands(sh, sh.pieceTraces[piece]);
      }
    };
    onThreads(std::max(1u, std::min(session.threads, unsigned(which.size()))), take);
  }
  const bool checkPieces = byInputs && getenv("KPP_CHECK_PIECES");
  std::vector<unsigned> assembled, compared; // (compared: KPP_CHECK_PIECES' pieces whose inputs are the same)
  for (unsigned k : which)
    for (unsigned i : piecesOf(k))
      if (!byInputs || everyPiece[k] || !stands[i])
        assembled.push_back(i);
      else if (checkPieces)
        compared.push_back(i);
  const size_t toAssemble = assembled.size();
  assembled.insert(assembled.end(), compared.begin(), compared.end());
  out.modules.resize(outputs);
  out.changedModules.assign(outputs, false);
  std::optional<PieceSources> sources =
      prepareAssembly(sh, session.threads, size_t(std::count_if(assembled.begin(), assembled.end(), [&](unsigned i)
      {
        return !sh.splitPieces || (i >= sh.moduleCount && i < 2 * sh.moduleCount); // (instance pieces: outputPieces)
      })));
  std::vector<std::string> pieceErrors(assembled.size());
  std::vector<Shared::PieceTrace> traces(byInputs ? outputs : 0);
  std::atomic<size_t> nextModule{0};
  if (sh.form != ModuleForm::Text)
    out.pieces.resize(outputs);
  auto assemble = [&](unsigned t)
  {
    for (size_t i; (i = nextModule++) < assembled.size();)
      outputModule(*emitters[t], assembled[i], session.prefix, sources ? &*sources : nullptr, &pieceErrors[i], byInputs ? &traces[assembled[i]] : nullptr,
                   false, out.modules[assembled[i]], out.pieces.empty() ? nullptr : &out.pieces[assembled[i]]);
  };
  onThreads(std::max(1u, std::min(session.threads, unsigned(assembled.size()))), assemble);
  sh.headNames = {};
  for (const std::string& errors : pieceErrors)
    if (!errors.empty())
    {
      out.declined = errors.substr(0, errors.find('\n')); // (the build from scratch reports them all)
      return out;
    }
  if (checkPieces)
  {
    sh.pieceTexts.resize(outputs, 0);
    std::vector<char> same(outputs, 0);
    for (size_t n = toAssemble; n < assembled.size(); ++n)
    {
      unsigned i = assembled[n];
      const ModulePieces* pieces = out.pieces.empty() ? nullptr : &out.pieces[i];
      if (uint64_t h = handedHash(out.modules[i], pieces); sh.pieceTexts[i] && h != sh.pieceTexts[i])
        fprintf(stderr, "kpp: KPP_CHECK_PIECES: output module %u's text changed, yet what it is assembled from is what it was\n", i);
      else
      {
        same[i] = 1; // (the same: it keeps its object, as a piece not assembled does)
        out.modules[i].clear();
        if (pieces)
          out.pieces[i] = {};
      }
    }
    std::erase_if(assembled, [&](unsigned i) { return same[i] != 0; });
  }
  out.foldSeconds = foldSeconds;
  for (unsigned i : assembled)
  {
    out.changedModules[i] = true;
    if (byInputs)
    {
      sh.pieceInputs[i] = inputs[i];
      sh.pieceTraces[i] = std::move(traces[i]);
    }
    else if (i < sh.pieceInputs.size())
      sh.pieceInputs[i] = 0; // (assembled otherwise: its next assembly by its inputs takes it again)
    if (checkPieces)
      sh.pieceTexts[i] = handedHash(out.modules[i], out.pieces.empty() ? nullptr : &out.pieces[i]);
  }
  out.linesOnlyModules.assign(outputs, false);
  for (unsigned k : which)
    if (linesOnly[k])
    {
      out.linesOnlyModules[k] = true;
      if (sh.splitPieces)
      {
        out.linesOnlyModules[k + sh.moduleCount] = true;
        for (unsigned i : editPiecesOf(sh, k))
          out.linesOnlyModules[i] = true;
      }
    }
  out.functions = sh.functions;
  out.structs = session.result.structs;
  session.usable = true;
  rebuilt = true;
  return out;
}
