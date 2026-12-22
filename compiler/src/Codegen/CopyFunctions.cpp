// A release build without ThinLTO (Shared::copiedLines): each module has copies of the short functions of the others that it
// calls, for its optimizer to inline (available_externally: no object has them), and a function that no module but its own
// names is internal there. An edit of a function then changes its module and those with a copy of it, and no link optimizes.
#include "Emitter.hpp"

#include <atomic>
#include <map>

namespace
{
using codegen::Shared;
using Emitter = codegen::Emitter;
using HeadNames = Shared::HeadNames;
constexpr uint32_t none = HeadNames::none;

struct Function
{
  const Shared::Definition* definition = nullptr;
  uint32_t lines = 0;
  bool copied = false;                 // whether a module may have a copy
  bool internal = false;               // whether it may be internal to its module
  std::vector<uint32_t> calls, uses;   // the numbers of the names it calls, and of those it names otherwise
  std::vector<std::string_view> needs; // the lines of its module's declarations that it names, and what those name
};

using LinesFor = NameViewKeyMap<std::vector<std::string_view>>;

// The line of a definition's text that defines the function, or nothing.
std::string_view headerOf(std::string_view text)
{
  size_t define = text.starts_with("define ") ? 0 : text.find("\ndefine ");
  if (define == std::string_view::npos)
    return {};
  define += define ? 1 : 0;
  return text.substr(define, text.find('\n', define) - define);
}

// A name as definedBy gives it, with its sigil before it.
std::string_view withSigil(std::string_view name) { return {name.data() - 1, name.size() + 1}; }

template<typename F>
void forEachOn(unsigned threads, size_t count, F&& f)
{
  std::atomic<size_t> next{0};
  auto run = [&]
  {
    f([&](size_t& i) { return (i = next++) < count; });
  };
  std::vector<std::thread> pool;
  for (unsigned t = 1; t < std::min<size_t>(std::max(1u, threads), count); ++t)
    pool.emplace_back(run);
  run();
  for (std::thread& t : pool)
    t.join();
}

// What the copies of function f (of the module whose declarations are lines) take with them; it has none when it names a line
// that is its module's alone (a static variable).
void takeNeeds(Function& f, const LinesFor& lines)
{
  if (lines.empty())
    return;
  std::vector<std::string_view> work;
  NameViewKeySet seen;
  std::string_view text = f.definition->text;
  for (auto [at, length] : f.definition->names)
    work.push_back(text.substr(at + 1, length - 1));
  while (!work.empty())
  {
    std::string_view name = work.back();
    work.pop_back();
    auto it = lines.find(name);
    if (it == lines.end() || !seen.insert(name).second)
      continue;
    for (std::string_view line : it->second)
    {
      if (Emitter::localLine(line))
      {
        f.copied = false;
        f.needs.clear();
        return;
      }
      f.needs.push_back(line);
      codegen::irNamesIn(line, [&](size_t at, size_t length) { work.push_back(line.substr(at + 1, length - 1)); });
    }
  }
}
}

void codegen::copyShortFunctions(Shared& sh, unsigned threads)
{
  HeadNames& numbers = sh.headNames;
  const unsigned modules = sh.moduleCount;
  const size_t count = numbers.count();
  // An instance that folding left out is called as the one kept. (Its alias, in the kept one's module, is for the declarations
  // that name it.)
  std::vector<uint32_t>& keptOf = numbers.kept;
  keptOf.assign(count, none);
  for (const auto& [kept, aliases] : sh.foldedInto)
    if (uint32_t to = numbers.numberOf(sh, kept); to != none)
      for (const std::string& alias : aliases)
        if (uint32_t n = numbers.numberOf(sh, alias); n != none)
          keptOf[n] = to;
  auto keptFor = [&](uint32_t n) { return n == none || keptOf[n] == none ? n : keptOf[n]; };
  std::vector<std::atomic<char>> aliased(count);
  // Every function, by its name's number.
  std::vector<Function> functions(count);
  std::vector<LinesFor> linesFor(modules);
  forEachOn(threads, modules, [&](auto&& take)
  {
    for (size_t k; take(k);)
    {
      Emitter::forEachLine(sh.moduleDecls[k].text, [&](std::string_view line)
      {
        if (std::string_view name = Emitter::definedBy(line); !name.empty())
          linesFor[k][name].push_back(line);
      });
      for (const Shared::Definition& d : sh.definitions[k])
      {
        std::string_view text = d.text, header = headerOf(text), name = Emitter::definedBy(header);
        if (name.empty() || Emitter::localLine(header))
          continue;
        const uint32_t self = numbers.numberOf(sh, withSigil(name));
        if (self == none)
          continue;
        Function& f = functions[self];
        f.definition = &d;
        for (auto [at, length] : d.names)
        {
          uint32_t n = keptFor(numbers.numberOf(sh, text.substr(at, length)));
          if (n != none && n != self)
            (at + length < text.size() && text[at + length] == '(' ? f.calls : f.uses).push_back(n);
        }
        std::string_view body = text.substr(0, pieces::bodyEnd(text));
        f.lines = uint32_t(std::count(body.begin(), body.end(), '\n'));
        f.internal = (name.starts_with("kpp.") || (name[0] == '"' && name.find('(') != std::string_view::npos)) &&
                     header.find(" section ") == std::string_view::npos && header.find(" dllexport ") == std::string_view::npos;
        if (header.find(" alwaysinline") != std::string_view::npos)
          f.lines = 0;
        f.copied = f.lines <= sh.copiedLines && !(numbers.facts[self].flags & HeadNames::SharedDeclared) && header.find(" noinline") == std::string_view::npos &&
                   header.find(", ...)") == std::string_view::npos;
        if (f.copied)
          takeNeeds(f, linesFor[k]);
      }
    }
  });
  std::vector<std::vector<uint32_t>> definedHere(modules);
  for (uint32_t n = 0; n < count; ++n)
    if (functions[n].definition && !(numbers.facts[n].flags & HeadNames::Folded))
      definedHere[numbers.facts[n].module].push_back(n);
  // The copies: what the module's functions call, up to copiedLines lines, what those call, up to copiedDecay times as many,
  // and so on. The shortest way to a function comes first, which allows the longest.
  std::vector<std::atomic<char>> outside(count);
  forEachOn(threads, modules, [&](auto&& take)
  {
    std::vector<char> copied(count, 0);
    for (size_t k; take(k);)
    {
      std::vector<Shared::Copy>& copies = sh.copiedHere[k];
      copies.clear();
      std::string& decls = sh.copiedDecls[k];
      decls.clear();
      std::vector<std::pair<uint32_t, double>> work;
      NameViewKeySet has; // (what its declarations define or declare)
      std::vector<uint32_t> named;
      auto namesOf = [&](std::string_view text)
      {
        irNamesIn(text, [&](size_t at, size_t length)
        {
          uint32_t n = numbers.numberOf(sh, text.substr(at, length));
          if (n == none)
            return;
          if (keptOf[n] != none)
            aliased[n].store(1, std::memory_order_relaxed);
          named.push_back(keptFor(n));
        });
      };
      for (std::string_view text : {std::string_view(sh.moduleDecls[k].text), std::string_view(sh.placedDecls[k])})
        Emitter::forEachLine(text, [&](std::string_view line)
        {
          std::string_view name = Emitter::definedBy(line);
          if (name.empty())
            return;
          has.insert(name);
          namesOf(line);
          if (line.starts_with("define ")) // (a thunk: what it calls is inlined too)
            for (uint32_t n : named)
              work.push_back({n, double(sh.copiedLines)});
          for (uint32_t n : named)
            if (numbers.facts[n].module != k)
              outside[n].store(1, std::memory_order_relaxed);
          named.clear();
        });
      for (uint32_t n : definedHere[k])
        for (uint32_t c : functions[n].calls)
          work.push_back({c, double(sh.copiedLines)});
      for (size_t i = 0; i < work.size(); ++i)
      {
        auto [n, limit] = work[i];
        const Function& f = functions[n];
        if (copied[n] || !f.copied || f.lines > limit || numbers.facts[n].module == k || has.count(std::string_view(numbers.nameOf(sh, n)).substr(1)))
          continue;
        copied[n] = 1;
        copies.push_back({f.definition, n});
        for (uint32_t c : f.calls)
          if (!copied[c])
            work.push_back({c, limit * sh.copiedDecay});
      }
      std::sort(copies.begin(), copies.end(), [&](const Shared::Copy& a, const Shared::Copy& b) { return numbers.nameOf(sh, a.number) < numbers.nameOf(sh, b.number); });
      std::map<std::string, std::string_view> needed; // sigil and name -> the line
      for (const Shared::Copy& copy : copies)
        for (std::string_view line : functions[copy.number].needs)
        {
          std::string_view name = Emitter::definedBy(line);
          if (has.count(name))
            continue;
          if (line.starts_with("declare "))
            if (uint32_t n = numbers.numberOf(sh, withSigil(name)); n != none && (copied[n] || numbers.facts[n].module == k))
              continue;
          needed.emplace(std::string(line.substr(0, 1)) + std::string(name), line);
        }
      for (const auto& [key, line] : needed)
        append(decls, line, "\n");
      namesOf(decls);
      auto use = [&](uint32_t n)
      {
        if (numbers.facts[n].module != k)
          outside[n].store(1, std::memory_order_relaxed);
      };
      for (uint32_t n : named)
        use(n);
      auto usesOf = [&](const Function& f)
      {
        for (uint32_t n : f.calls)
          use(n);
        for (uint32_t n : f.uses)
          use(n);
      };
      for (uint32_t n : definedHere[k])
        usesOf(functions[n]);
      for (const Shared::Copy& copy : copies)
      {
        usesOf(functions[copy.number]);
        copied[copy.number] = 0;
      }
    }
  });
  // (what the shared texts name, any module may carry, and the first runs the startup functions of all)
  auto everywhere = [&](std::string_view name)
  {
    uint32_t n = numbers.numberOf(sh, name);
    if (n == none)
      return;
    if (keptOf[n] != none)
      aliased[n].store(1, std::memory_order_relaxed);
    outside[keptFor(n)].store(1, std::memory_order_relaxed);
  };
  forEachOn(threads, (sh.reachUnitNames.size() + 255) / 256, [&](auto&& take)
  {
    for (size_t block; take(block);)
      for (size_t i = block * 256; i < std::min(sh.reachUnitNames.size(), (block + 1) * 256); ++i)
        for (std::string_view name : sh.reachUnitNames[i])
          if (name.data()[-1] == '@')
            everywhere(withSigil(name));
  });
  for (std::string_view name : sh.reachRoots)
    if (name.data()[-1] == '@')
      everywhere(withSigil(name));
  for (const Shared::Startup& s : sh.startups)
    everywhere(s.function);
  for (uint32_t n = 0; n < count; ++n)
    if (keptOf[n] != none)
      numbers.facts[n].flags |= aliased[n].load(std::memory_order_relaxed) ? HeadNames::Aliased : 0;
    else if (functions[n].definition && functions[n].internal && !outside[n].load(std::memory_order_relaxed))
      numbers.facts[n].flags |= HeadNames::Internal;
}
