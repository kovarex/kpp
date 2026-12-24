// Folding (Shared::foldInstances), a debug build's and a release build's: the instances whose code is the same compiled
// once, the others left out of their modules and defined as aliases of the one kept, in its text (Emitter::moduleText).
// What a fold finds is kept for the next (Shared::FoldState): a compile server's build after an edit keys again only the
// definitions made since and the candidates that call them, and folds again the sets of instances they leave and join.
#include "Emitter.hpp"
#include "KeptThreads.hpp"

#include <array>
#include <thread>

using codegen::append; // (functions outside namespace codegen)

namespace
{
constexpr uint32_t NoSlot = UINT32_MAX;
constexpr unsigned ShardCount = 64; // (FoldState's tables are in shards, each filled and changed on one thread)
}

// What a definition's text is made of (takeShape, once), and a candidate's part in the folds while its definition stays.
struct codegen::Shared::Definition::FoldShape
{
  std::vector<uint64_t> takes; // the names whose addresses it takes, its own and the literals' aside, hashed (NameHash)
  // A candidate's:
  FoldKey hash; // its text's, its own name, the names it uses and the types it names by their places
  std::vector<std::pair<uint32_t, uint32_t>> names; // the `@names` it uses (offset, length), its own aside, in order of first use
  std::vector<uint8_t> uses;                         // per name: 1 called, 2 used otherwise (its address taken), 3 both
  std::vector<std::pair<uint32_t, uint32_t>> types;  // the `%struct.` and `%closure.` names in it, in order of first use
  bool candidate = false; // an instance's own definition, external, that folding could keep or leave out
  bool selfTaken = false; // a candidate whose text takes its own address (it is never left out)
  // A candidate's, from the first fold that saw it:
  std::string name;
  uint64_t nameHash = 0;
  uint32_t slot = NoSlot;                 // its place in FoldState::nodes
  const Definition* definition = nullptr; // (the last fold's: a module's list of definitions moves them)
  unsigned module = 0;
  FoldKey key;                            // its key, once keyed: the set it is in (FoldState::sets)
  bool keyed = false;
  bool taken = false;                     // a text takes its address (it is never left out)
  std::vector<uint32_t> callees;          // the candidates it calls (slots), in the order of its names
  std::vector<uint32_t> callers;          // the candidates that call it
  std::vector<uint64_t> callHashes;       // the names it calls, hashed (NameHash), once a fold asks
  std::vector<uint64_t> typeHashes;       // the types it names, hashed, once a fold asks
  bool callsHashed = false;
  bool typesHashed = false;
  // A fold's own:
  uint32_t seen = 0;          // the last fold that found it in a module whose definitions had changed
  FoldKey next;               // its key again
  uint32_t cone = NoSlot;     // its place among the candidates keyed again
  bool dirty = false;         // its callees found again
  bool dead = false;          // its definition went
  bool affected = false;      // (a callers list to clean)
};

// What the last fold found (a compile server's session keeps it for the next): each candidate's node, by its slot.
struct codegen::Shared::FoldState
{
  // Each module's definitions as the last fold had them: their shapes, held here, so that none of another definition is ever
  // taken for one that went, and the first one's place. A module that has the same ones still is not gone through.
  struct Module
  {
    const Definition* first = nullptr;
    std::vector<std::shared_ptr<Definition::FoldShape>> shapes;
  };
  std::vector<Module> modules;
  // A part of the declarations' texts (fold's textsOf): its hash, and the names whose addresses it takes, hashed (NameHash).
  struct Declarations
  {
    uint64_t hash = 0;
    std::vector<uint64_t> takes;
  };
  std::vector<Declarations> declarations;
  // By a name's hash, how often those above and the definitions' shapes take its address; in the shard of the hash (slotShard).
  std::array<FlatMap<uint64_t, uint32_t>, ShardCount> takers;
  uint32_t folds = 0;
  struct KeyHash
  {
    size_t operator()(const FoldKey& k) const { return size_t(k.a); }
  };
  using Set = FlatMap<FoldKey, std::vector<uint32_t>, KeyHash>;
  std::vector<std::shared_ptr<Definition::FoldShape>> nodes; // the candidates by slot (a slot is not used again: null once gone)
  // A living candidate's slot by its name, in the shard of its name's hash (slotShard); each key's candidates by their names'
  // hashes (then names), the first kept, in the shard of its key (setShard). A shard is a table of its own, so that each is
  // filled on a thread of its own, in the order one thread would fill it: what a table holds is not of the number of threads.
  std::array<NameKeyMap<uint32_t>, ShardCount> slotOf;
  std::array<Set, ShardCount> sets;
  uint64_t types = 0;                                         // the type lines the keys were taken with (typesHash)
  std::vector<FoldKey> layouts;                               // their layouts (layoutKeys), by Shared::typeIndex
  NameKeyMap<FoldKey> layoutOf;                               // and by their names
  std::vector<uint64_t> moduleSums; // per module, what folding changes in its texts: each instance left out and alias, summed
  size_t living = 0;
};

namespace
{
using codegen::Shared;
using Definition = Shared::Definition;
using FoldKey = Shared::FoldKey;
using FoldShape = Shared::Definition::FoldShape;
using FoldState = Shared::FoldState;

// A 128-bit hash fed in words (two lanes of different steps): no fold is decided by two texts' 64 bits alike.
struct FoldHash
{
  uint64_t a = 0x243f6a8885a308d3ull, b = 0x13198a2e03707344ull;

  void word(uint64_t w)
  {
    a = (a ^ w) * 0x9fb21c651e98df25ull;
    a ^= a >> 29;
    b = std::rotl((b + w) * 0xd6e8feb86659fd93ull, 31);
  }
  void bytes(std::string_view s)
  {
    size_t i = 0;
    for (; i + 8 <= s.size(); i += 8)
    {
      uint64_t w;
      memcpy(&w, s.data() + i, 8);
      this->word(w);
    }
    uint64_t w = 0;
    memcpy(&w, s.data() + i, s.size() - i);
    this->word(w);
    this->word(s.size());
  }
  void key(const Shared::FoldKey& k)
  {
    this->word(k.a);
    this->word(k.b);
  }
  Shared::FoldKey done() const
  {
    auto finish = [](uint64_t x)
    {
      x ^= x >> 33;
      x *= 0xff51afd7ed558ccdull;
      x ^= x >> 33;
      x *= 0xc4ceb9fe1a85ec53ull;
      return x ^ (x >> 33);
    };
    return {finish(this->a), finish(this->b ^ std::rotl(this->a, 17))};
  }
};

// The words that stand for what a shape leaves out of its text (each different from any 8 bytes of text: a top byte of 0xFx).
constexpr uint64_t SelfWord = 0xF100000000000000ull;    // the definition's own name
constexpr uint64_t NameWord = 0xF200000000000000ull;    // + a name's place among the names it uses
constexpr uint64_t TypeWord = 0xF300000000000000ull;    // + a type's place among the types it names
constexpr uint64_t SubprogramWord = 0xF400000000000000ull; // its debug information's subprogram, from its file on
constexpr uint64_t TypeListWord = 0xF500000000000000ull;   // a list of debug types (its subroutine type's)
constexpr uint64_t CycleWord = 0xF600000000000000ull;      // a key of a function that calls itself through another

// Where the `@name` at text[at] ends, as irNamesIn reads one: a quoted name at its closing quote, another over [A-Za-z0-9-$._].
size_t nameEnd(std::string_view text, size_t at)
{
  if (at + 1 < text.size() && text[at + 1] == '"')
  {
    size_t end = text.find('"', at + 2);
    return end == std::string_view::npos ? text.size() : end + 1;
  }
  size_t end = at + 1;
  while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '-' || text[end] == '$' || text[end] == '.' || text[end] == '_'))
    ++end;
  return end;
}

// The place of name (a view into text) among names (places in text), added at the end when it is new. A long list is
// looked up in index, made once it is.
uint32_t placeOf(std::string_view text, std::string_view name, std::vector<std::pair<uint32_t, uint32_t>>& names,
                 std::unique_ptr<NameViewKeyMap<uint32_t>>& index)
{
  if (index)
  {
    auto [it, added] = index->try_emplace(name, uint32_t(names.size()));
    if (added)
      names.push_back({uint32_t(name.data() - text.data()), uint32_t(name.size())});
    return it->second;
  }
  for (uint32_t i = 0; i < names.size(); ++i)
    if (text.substr(names[i].first, names[i].second) == name)
      return i;
  names.push_back({uint32_t(name.data() - text.data()), uint32_t(name.size())});
  if (names.size() > 24)
  {
    index = std::make_unique<NameViewKeyMap<uint32_t>>();
    for (uint32_t i = 0; i < names.size(); ++i)
      index->emplace(text.substr(names[i].first, names[i].second), i);
  }
  return uint32_t(names.size() - 1);
}

// Whether a name could be a function's (a string literal's, half of those whose addresses the definitions take, is not).
bool couldBeFunction(std::string_view name) { return !name.starts_with("@.str."); }

// The names whose addresses a text takes, any it uses other than in a call, but for its own, added hashed (NameHash) to takes.
void takenIn(std::string_view text, std::string_view own, std::vector<uint64_t>& takes)
{
  for (size_t at = text.find('@'); at != std::string_view::npos; at = text.find('@', at + 1))
  {
    size_t end = nameEnd(text, at);
    if (end < text.size() && text[end] == '(')
      continue; // (a call, or a declare or define line)
    if (std::string_view name = text.substr(at, end - at); name != own && couldBeFunction(name))
      takes.push_back(NameHash::hash(name.data(), name.size()));
    at = end - 1;
  }
}

void onceEach(std::vector<uint64_t>& hashes)
{
  std::sort(hashes.begin(), hashes.end());
  hashes.erase(std::unique(hashes.begin(), hashes.end()), hashes.end());
}

// The one shape of the definitions that are no candidates and take no address, most of them. (Without a count of its holders,
// which every thread would change.)
FoldShape plainShape;
const std::shared_ptr<FoldShape> Plain(std::shared_ptr<FoldShape>(), &plainShape);

// Whether d could be kept or folded: an instance's own definition (not a function the program writes, nor its lambdas'),
// defined with external linkage (a definition every module carries, linkonce_odr or weak_odr, is no candidate), with a name a
// linker reads as it is (no escape).
bool candidate(const Shared& sh, const Definition& d)
{
  if (d.name.empty() || d.name.find('\\') != std::string::npos || sh.programOwned(d.owner))
    return false;
  std::string_view header(d.text.data(), std::min(d.text.size(), d.text.find('\n')));
  if (!header.starts_with("define ") || header.find(" comdat") != std::string_view::npos)
    return false;
  std::string_view second = header.substr(7, header.find(' ', 7) - 7);
  for (const char* linkage : {"linkonce_odr", "weak_odr", "linkonce", "weak", "internal", "private", "available_externally", "extern_weak",
                              "common", "external", "hidden", "protected", "dllexport", "dllimport"})
    if (second == linkage)
      return false;
  return true;
}


// d's shape (FoldShape), taken once. A candidate's: its text's hash with its own name, each other `@name` and each type's name
// by its place among those it names, and of its debug information what says where its code is (each location's line and scope,
// each block's, each variable's name, argument and line, its subprogram's file and line), not its names nor its types: what
// its machine code and its line tables are, once the names and types are known (foldInstances). Any definition's: the names
// it uses other than in a call, whose addresses are taken.
void takeShape(const Shared& sh, const Definition& d)
{
  auto s = std::make_shared<FoldShape>();
  s->candidate = candidate(sh, d);
  std::string_view t = d.text;
  size_t bodyEnd = t.rfind("\n}\n");
  bodyEnd = bodyEnd == std::string_view::npos ? t.size() : bodyEnd + 3;
  std::unique_ptr<NameViewKeyMap<uint32_t>> nameIndex, typeIndex;
  if (!s->candidate)
  {
    // (the names alone, those whose addresses it takes)
    takenIn(t.substr(0, bodyEnd), d.name, s->takes);
    onceEach(s->takes);
    d.fold = s->takes.empty() ? Plain : std::move(s);
    return;
  }
  s->name = d.name;
  s->nameHash = NameHash()(d.name);
  FoldHash h;
  size_t from = 0;
  auto flush = [&](size_t to)
  {
    if (to > from)
      h.bytes(t.substr(from, to - from));
  };
  for (size_t at = 0; at < bodyEnd; ++at)
  {
    char c = t[at];
    if (c == '@')
    {
      size_t end = nameEnd(t, at);
      std::string_view name = t.substr(at, end - at);
      flush(at);
      if (name == d.name)
      {
        h.word(SelfWord);
        s->selfTaken = s->selfTaken || end >= t.size() || t[end] != '(';
      }
      else
      {
        uint32_t place = placeOf(t, name, s->names, nameIndex);
        if (s->uses.size() <= place)
          s->uses.resize(place + 1, 0);
        s->uses[place] |= end < t.size() && t[end] == '(' ? 1 : 2;
        h.word(NameWord + place);
      }
      from = end;
      at = end - 1;
    }
    else if (c == '%' && (t.substr(at + 1, 7) == "struct." || t.substr(at + 1, 8) == "closure."))
    {
      size_t end = at + 1;
      while (end < t.size() && (isalnum((unsigned char)t[end]) || t[end] == '.' || t[end] == '_'))
        ++end;
      flush(at);
      h.word(TypeWord + placeOf(t, t.substr(at, end - at), s->types, typeIndex));
      from = end;
      at = end - 1;
    }
  }
  flush(bodyEnd);
  for (size_t u = 0; u < s->uses.size(); ++u)
    if (std::string_view name = t.substr(s->names[u].first, s->names[u].second); (s->uses[u] & 2) && couldBeFunction(name))
      s->takes.push_back(NameHash::hash(name.data(), name.size()));
  // Its metadata (Emitter::debugLines): the subprogram from its file on (its name, its class and its declaration are the
  // instance's), no list of types, each variable without its type.
  for (size_t at = bodyEnd; at < t.size();)
  {
    size_t end = t.find('\n', at);
    end = end == std::string_view::npos ? t.size() : end + 1;
    std::string_view line = t.substr(at, end - at);
    at = end;
    if (size_t file = line.find(", file: "); file != std::string_view::npos && line.find("!DISubprogram(") != std::string_view::npos)
    {
      size_t declaration = line.find(", declaration: ", file);
      h.word(SubprogramWord);
      h.bytes(line.substr(file, (declaration == std::string_view::npos ? line.size() : declaration) - file));
    }
    else if (line.find(" = !{") != std::string_view::npos)
      h.word(TypeListWord);
    else if (size_t type = line.find(", type: "); type != std::string_view::npos && line.find("!DILocalVariable(") != std::string_view::npos)
    {
      size_t typeEnd = line.find_first_of(",)", type + 8);
      h.bytes(line.substr(0, type));
      h.bytes(typeEnd == std::string_view::npos ? std::string_view() : line.substr(typeEnd));
    }
    else
      h.bytes(line);
  }
  s->hash = h.done();
  d.fold = std::move(s);
}

// A fold's threads: codegen's kept ones, as many as the build has.
class Threads
{
public:
  explicit Threads(unsigned count) : count(std::max(1u, count)) {}
  unsigned size() const { return this->count; }

  // Runs work(t) for each t in [0, size()), and returns once each has run: each on a thread of its own, or where there is little
  // to do (so many items) one after another on this one, as waking the others takes longer.
  template<typename F>
  void run(size_t items, F&& work)
  {
    if (items >= 256)
      codegen::onThreads(this->count, work);
    else
      for (unsigned t = 0; t < this->count; ++t)
        work(t);
  }

private:
  const unsigned count;
};

// item(i) for each i in [0, count), on as many threads as there are chunks of it, chunk by chunk.
template<typename F>
void forEach(Threads& threads, size_t count, size_t chunk, F&& item)
{
  std::atomic<size_t> next{0};
  auto work = [&](unsigned)
  {
    for (size_t i; (i = next.fetch_add(chunk, std::memory_order_relaxed)) < count;)
      for (size_t j = i; j < std::min(count, i + chunk); ++j)
        item(j);
  };
  codegen::onThreads(unsigned(std::clamp<size_t>((count + chunk - 1) / chunk, 1, threads.size())), work);
}

// item(i, list) for each i in [0, count), on every thread, each chunk with a list of its own: the chunks' lists, in the order of
// i (one after another, what one thread would make).
template<typename T, typename F>
std::vector<std::vector<T>> gatheredLists(Threads& threads, size_t count, size_t chunk, F&& item)
{
  const size_t chunks = (count + chunk - 1) / chunk;
  std::vector<std::vector<T>> lists(chunks);
  forEach(threads, chunks, 1, [&](size_t c)
  {
    for (size_t i = c * chunk; i < std::min(count, (c + 1) * chunk); ++i)
      item(i, lists[c]);
  });
  return lists;
}

// The same lists joined.
template<typename T, typename F>
std::vector<T> gathered(Threads& threads, size_t count, size_t chunk, F&& item)
{
  std::vector<std::vector<T>> lists = gatheredLists<T>(threads, count, chunk, std::forward<F>(item));
  size_t total = 0;
  for (const std::vector<T>& list : lists)
    total += list.size();
  std::vector<T> joined;
  joined.reserve(total);
  for (std::vector<T>& list : lists)
    joined.insert(joined.end(), std::make_move_iterator(list.begin()), std::make_move_iterator(list.end()));
  return joined;
}

// Each thread's items of [0, count): those owner(i) gives it (NoSlot: no thread's), in order.
template<typename F>
std::vector<std::vector<uint32_t>> byOwner(Threads& threads, size_t count, F&& owner)
{
  const unsigned n = threads.size();
  const size_t chunk = std::max<size_t>(1024, count / (size_t(n) * 8) + 1);
  const size_t chunks = (count + chunk - 1) / chunk;
  std::vector<std::vector<uint32_t>> lists(chunks * n); // per chunk, per thread
  forEach(threads, chunks, 1, [&](size_t c)
  {
    for (size_t i = c * chunk; i < std::min(count, (c + 1) * chunk); ++i)
      if (uint32_t t = owner(i); t != NoSlot)
        lists[c * n + t].push_back(uint32_t(i));
  });
  std::vector<std::vector<uint32_t>> owned(n);
  threads.run(count, [&](unsigned t)
  {
    for (size_t c = 0; c < chunks; ++c)
      owned[t].insert(owned[t].end(), lists[c * n + t].begin(), lists[c * n + t].end());
  });
  return owned;
}

// The shard of a name's slot (by its NameHash) and of a key's set: bits their tables' buckets are not picked by.
unsigned slotShard(uint64_t nameHash) { return unsigned(nameHash % ShardCount); }
unsigned setShard(const FoldKey& key) { return unsigned(key.b % ShardCount); }

NameKeyMap<uint32_t>& slotsOf(FoldState& st, std::string_view name)
{
  return st.slotOf[slotShard(NameHash::hash(name.data(), name.size()))];
}

// The slot of the living candidate so named, or NoSlot.
uint32_t slotNamed(const FoldState& st, std::string_view name)
{
  const NameKeyMap<uint32_t>& slots = st.slotOf[slotShard(NameHash::hash(name.data(), name.size()))];
  auto it = slots.find(name);
  return it == slots.end() ? NoSlot : it->second;
}

// Each type line's layout (Shared::typeLines): its body's hash with the types it names by their layouts, so that two
// instances' types of the same fields are one.
std::vector<Shared::FoldKey> layoutKeys(const Shared& sh)
{
  std::vector<Shared::FoldKey> keys(sh.typeLines.size());
  std::vector<char> state(sh.typeLines.size(), 0); // 1 being taken, 2 taken
  std::function<Shared::FoldKey(uint32_t)> keyOf = [&](uint32_t i) -> Shared::FoldKey
  {
    if (state[i] == 2)
      return keys[i];
    FoldHash h;
    std::string_view line = sh.typeLines[i].line;
    if (state[i] == 1) // (a type that holds itself: by its name)
    {
      h.bytes(line.substr(0, line.find(" = ")));
      return h.done();
    }
    state[i] = 1;
    size_t body = line.find(" = type ");
    body = body == std::string_view::npos ? 0 : body + 8;
    size_t from = body;
    for (size_t at = line.find('%', body); at != std::string_view::npos; at = line.find('%', at + 1))
    {
      size_t end = at + 1;
      while (end < line.size() && (isalnum((unsigned char)line[end]) || line[end] == '.' || line[end] == '_'))
        ++end;
      auto it = sh.typeIndex.find(line.substr(at, end - at));
      if (it == sh.typeIndex.end())
        continue;
      h.bytes(line.substr(from, at - from));
      h.key(keyOf(it->second));
      from = end;
      at = end - 1;
    }
    h.bytes(line.substr(from));
    keys[i] = h.done();
    state[i] = 2;
    return keys[i];
  };
  for (uint32_t i = 0; i < sh.typeLines.size(); ++i)
    keyOf(i);
  return keys;
}

// One entry of what folding changes in a module's texts, hashed for its module's sum (FoldState::moduleSums), from the names'
// hashes (NameHash): an instance left out, or an alias of the one kept.
uint64_t entryFinish(uint64_t h)
{
  h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull; // (splitmix64's finish: the sum's terms each well mixed)
  h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
  return h ^ (h >> 31);
}
uint64_t leftOutHash(uint64_t name) { return entryFinish(name ^ (1 * 0x9E3779B97F4A7C15ull)); }
uint64_t aliasHash(uint64_t name, uint64_t kept) { return entryFinish(std::rotl(name ^ (2 * 0x9E3779B97F4A7C15ull), 23) ^ kept); }

uint64_t hashAfter(uint64_t h, uint64_t next) { return (std::rotl(h, 5) ^ next) * 0x9E3779B97F4A7C15ull; }

// The type lines' hash: a fold whose types are not those the last keys took keys every candidate again. In parts of so many
// lines, each hashed by itself: forParts(parts, part) runs part(p) for each.
template<typename F>
uint64_t typesHash(const Shared& sh, F&& forParts)
{
  constexpr size_t lines = 1024;
  std::vector<uint64_t> parts((sh.typeLines.size() + lines - 1) / lines, 0);
  forParts(parts.size(), [&](size_t p)
  {
    for (size_t i = p * lines; i < std::min(sh.typeLines.size(), (p + 1) * lines); ++i)
      parts[p] = hashAfter(parts[p], NameHash::hash(sh.typeLines[i].line.data(), sh.typeLines[i].line.size()));
  });
  uint64_t h = sh.typeLines.size();
  for (uint64_t part : parts)
    h = hashAfter(h, part);
  return h;
}

// One more (or one less) for each of the names, hashed, among those whose addresses the texts take. A name none took before, or
// none takes now, is added to crossed.
void countTakes(Threads& threads, FoldState& st, const std::vector<uint64_t>& names, bool more, std::vector<uint64_t>& crossed)
{
  std::vector<std::vector<uint64_t>> crossedIn(threads.size());
  threads.run(names.size(), [&](unsigned t)
  {
    for (uint64_t name : names)
      if (unsigned shard = slotShard(name); shard % threads.size() == t)
      {
        FlatMap<uint64_t, uint32_t>& takers = st.takers[shard];
        if (more)
        {
          if (takers[name]++ == 0)
            crossedIn[t].push_back(name);
        }
        else if (auto it = takers.find(name); it != takers.end() && --it->second == 0)
        {
          takers.erase(name);
          crossedIn[t].push_back(name);
        }
      }
  });
  for (const std::vector<uint64_t>& those : crossedIn)
    crossed.insert(crossed.end(), those.begin(), those.end());
}

// Whether a text takes the address of the candidate (it is never left out then), as the names are counted now.
bool addressTaken(const FoldState& st, const FoldShape& s) { return s.selfTaken || st.takers[slotShard(s.nameHash)].contains(s.nameHash); }

bool keyBefore(const FoldKey& x, const FoldKey& y) { return x.a != y.a ? x.a < y.a : x.b < y.b; }

// The keys sorted, on the threads: pieces sorted side by side, then merged two by two.
void sortKeys(Threads& threads, std::vector<FoldKey>& keys)
{
  size_t pieces = 1;
  while (pieces * 2 <= threads.size() && keys.size() / (pieces * 2) >= 4096)
    pieces *= 2;
  std::vector<size_t> at(pieces + 1);
  for (size_t p = 0; p <= pieces; ++p)
    at[p] = keys.size() * p / pieces;
  forEach(threads, pieces, 1, [&](size_t p) { std::sort(keys.begin() + at[p], keys.begin() + at[p + 1], keyBefore); });
  std::vector<FoldKey> merged(pieces > 1 ? keys.size() : 0);
  for (size_t width = 1; width < pieces; width *= 2)
  {
    forEach(threads, pieces / (2 * width), 1, [&](size_t pair)
    {
      size_t low = at[pair * 2 * width], middle = at[pair * 2 * width + width], high = at[pair * 2 * width + 2 * width];
      std::merge(keys.begin() + low, keys.begin() + middle, keys.begin() + middle, keys.begin() + high, merged.begin() + low,
                 keyBefore);
    });
    keys.swap(merged);
  }
}

// The types' layouts (layoutKeys), each by its name too.
void takeLayouts(const Shared& sh, std::vector<FoldKey>& layouts, NameKeyMap<FoldKey>& layoutOf)
{
  layouts = layoutKeys(sh);
  layoutOf.reserve(sh.typeLines.size());
  for (uint32_t i = 0; i < sh.typeLines.size(); ++i)
  {
    std::string_view line = sh.typeLines[i].line;
    layoutOf.emplace(std::string(line.substr(0, line.find(" = "))), layouts[i]);
  }
}

// What a fold did (KPP_CHECK_FOLD's report).
struct FoldDone
{
  bool incremental = false;
  size_t dirty = 0, keyed = 0, sets = 0;
};

// A fold: from what the last one found, or from scratch (its first, or for a change of more than a quarter of the candidates).
// Returns, per module, whether what folding changes in its texts changed. Its steps run on every thread where they can, and
// what each finds is what one thread would: a table is filled in the order one thread would fill it (a shard of it by one
// thread), a list in the order of what it lists.
std::vector<char> fold(Shared& sh, Threads& pool, bool fromScratch, FoldDone& done)
{
  if (!sh.foldState)
    sh.foldState = std::make_shared<FoldState>();
  FoldState& st = *sh.foldState;
  const unsigned threads = pool.size();
  const unsigned modules = unsigned(sh.definitions.size());
  st.moduleSums.resize(modules, 0);
  st.modules.resize(modules);
  const std::vector<uint64_t> sumsBefore = st.moduleSums;
  const uint32_t thisFold = ++st.folds;
  // The modules whose definitions are not the ones the last fold had, and every definition's shape (its own, taken once: a
  // compile server's build takes those of the definitions it made).
  std::vector<char> anew(modules, 0);
  std::vector<const Definition*> unshaped = gathered<const Definition*>(pool, modules, 1, [&](size_t k, std::vector<const Definition*>& list)
  {
    const std::vector<Definition>& definitions = sh.definitions[k];
    const FoldState::Module& last = st.modules[k];
    bool same = !fromScratch && definitions.data() == last.first && definitions.size() == last.shapes.size();
    for (size_t i = 0; i < definitions.size(); ++i)
    {
      same = same && definitions[i].fold == last.shapes[i];
      if (!definitions[i].fold)
        list.push_back(&definitions[i]);
    }
    anew[k] = !same;
  });
  forEach(pool, unshaped.size(), 64, [&](size_t i) { takeShape(sh, *unshaped[i]); });
  // Their candidates the last fold saw, each at its definition now, and those it did not (born); what came and what went; the
  // dead: the candidates among those that went.
  struct Change
  {
    std::vector<std::shared_ptr<FoldShape>> last, came, went;
    std::vector<std::pair<const Definition*, unsigned>> born;
  };
  std::vector<Change> changes(modules);
  std::atomic<bool> movedModule{false};
  forEach(pool, modules, 1, [&](size_t k)
  {
    if (!anew[k])
      return;
    FoldState::Module& module = st.modules[k];
    changes[k].last.swap(module.shapes);
    module.first = sh.definitions[k].data();
    module.shapes.reserve(sh.definitions[k].size());
    for (const Definition& d : sh.definitions[k])
    {
      module.shapes.push_back(d.fold);
      if (d.fold == Plain)
        continue;
      FoldShape& s = *d.fold;
      if (s.seen == 0)
        changes[k].came.push_back(d.fold);
      s.seen = thisFold;
      if (!s.candidate)
        continue;
      if (s.slot == NoSlot)
        changes[k].born.push_back({&d, unsigned(k)});
      else if (s.definition = &d; s.module != k)
        movedModule.store(true, std::memory_order_relaxed);
    }
  });
  forEach(pool, modules, 1, [&](size_t k) // (once each module has seen its own: one may have moved to another)
  {
    for (std::shared_ptr<FoldShape>& s : changes[k].last)
      if (s != Plain && s->seen != thisFold)
        changes[k].went.push_back(std::move(s));
  });
  std::vector<std::pair<const Definition*, unsigned>> born;
  std::vector<uint32_t> dead;
  for (const Change& change : changes)
  {
    born.insert(born.end(), change.born.begin(), change.born.end());
    for (const std::shared_ptr<FoldShape>& s : change.went)
      if (s->slot != NoSlot)
        dead.push_back(s->slot);
  }
  std::sort(dead.begin(), dead.end());
  // (a slot is not used again: the slots are made anew once more than half of them are gone)
  const bool scratch = fromScratch || st.nodes.empty() || movedModule.load() || (dead.size() + born.size()) * 4 > st.living ||
                       st.nodes.size() > 2 * st.living + 4096;
  done.incremental = !scratch;
  if (scratch)
  {
    if (!st.nodes.empty()) // (else each one is born)
    {
      using Born = std::pair<const Definition*, unsigned>;
      born = gathered<Born>(pool, modules, 1, [&](size_t k, std::vector<Born>& list)
      {
        for (const Definition& d : sh.definitions[k])
          if (d.fold->candidate)
            list.push_back({&d, unsigned(k)});
      });
    }
    forEach(pool, st.nodes.size(), 1024, [&](size_t slot)
    {
      if (const std::shared_ptr<FoldShape>& node = st.nodes[slot]) // (a living one: taken again as a new one, from the shape it has)
      {
        FoldShape& s = *node;
        s.slot = NoSlot;
        s.keyed = s.taken = s.dirty = s.dead = s.affected = false;
        s.cone = NoSlot;
        s.callees.clear();
        s.callers.clear();
      }
    });
    st.nodes.clear();
    for (NameKeyMap<uint32_t>& slots : st.slotOf)
      slots.clear();
    for (FoldState::Set& sets : st.sets)
      sets.clear();
    st.living = 0;
    sh.folded.clear();
    sh.foldedInto.clear();
    std::fill(st.moduleSums.begin(), st.moduleSums.end(), 0);
    dead.clear();
    st.types = 0; // (the layouts taken below)
    st.layouts.clear();
    st.layoutOf.clear();
    st.nodes.reserve(born.size());
    st.declarations.clear();
    for (FlatMap<uint64_t, uint32_t>& takers : st.takers)
      takers.clear();
  }
  // From scratch, the types' layouts are taken on a thread of their own while the candidates' callees and levels are found
  // (only the keys read them).
  std::vector<FoldKey> besideLayouts;
  NameKeyMap<FoldKey> besideLayoutOf;
  uint64_t besideTypes = 0;
  std::thread beside;
  if (scratch)
    beside = std::thread([&]
    {
      besideTypes = typesHash(sh, [](size_t parts, auto&& part)
      {
        for (size_t p = 0; p < parts; ++p)
          part(p);
      });
      takeLayouts(sh, besideLayouts, besideLayoutOf);
    });
  std::vector<uint32_t> dirty; // the candidates whose callees are found again: the new ones, those that called what changed
  auto markDirty = [&](uint32_t slot)
  {
    FoldShape& s = *st.nodes[slot];
    if (!s.dirty && !s.dead)
    {
      s.dirty = true;
      dirty.push_back(slot);
    }
  };
  // The dead: their names free (one may come back, emitted again), their callers' callees found again.
  NameViewKeySet deadNames;
  for (uint32_t slot : dead)
    st.nodes[slot]->dead = true;
  for (uint32_t slot : dead)
  {
    FoldShape& s = *st.nodes[slot];
    deadNames.insert(std::string_view(s.name));
    NameKeyMap<uint32_t>& slots = slotsOf(st, s.name);
    if (auto it = slots.find(s.name); it != slots.end() && it->second == slot)
      slots.erase(it);
    for (uint32_t c : s.callers)
      markDirty(c);
  }
  // The new: a slot each (each one new, so not dirty yet), and its name in its shard of slotOf.
  std::vector<uint32_t> fresh(born.size());
  {
    const uint32_t base = uint32_t(st.nodes.size());
    st.nodes.resize(base + born.size());
    std::vector<uint64_t> nameHashes(born.size());
    forEach(pool, born.size(), 1024, [&](size_t i)
    {
      auto [d, k] = born[i];
      FoldShape& s = *d->fold;
      s.slot = base + uint32_t(i);
      s.definition = d;
      s.module = k;
      s.dirty = true;
      st.nodes[s.slot] = d->fold;
      nameHashes[i] = s.nameHash;
      fresh[i] = s.slot;
    });
    dirty.insert(dirty.end(), fresh.begin(), fresh.end());
    std::array<size_t, ShardCount> counts{};
    for (uint64_t h : nameHashes)
      ++counts[slotShard(h)];
    pool.run(born.size(), [&](unsigned t)
    {
      for (unsigned shard = t; shard < ShardCount; shard += threads)
        st.slotOf[shard].reserve(st.slotOf[shard].size() + counts[shard]);
      for (size_t i = 0; i < born.size(); ++i)
        if (unsigned shard = slotShard(nameHashes[i]); shard % threads == t)
          st.slotOf[shard][born[i].first->name] = base + uint32_t(i);
    });
  }
  st.living = st.living + born.size() - dead.size();
  // A new one whose name was no candidate's at the last fold: a candidate that called that name called no candidate by it, and
  // its key changes (none should: a name is a candidate's or not by what it is; the check is the price of being sure).
  if (!scratch)
  {
    std::vector<uint64_t> wanted;
    NameViewKeySet wantedNames;
    for (uint32_t slot : fresh)
      if (const FoldShape& s = *st.nodes[slot]; !deadNames.count(s.name))
      {
        wanted.push_back(s.nameHash);
        wantedNames.insert(std::string_view(s.name));
      }
    if (!wanted.empty())
    {
      std::sort(wanted.begin(), wanted.end());
      std::vector<std::vector<uint32_t>> found(threads);
      std::atomic<size_t> next{0};
      pool.run(st.nodes.size(), [&](unsigned t)
      {
        for (size_t i; (i = next.fetch_add(512)) < st.nodes.size();)
          for (size_t j = i; j < std::min(st.nodes.size(), i + 512); ++j)
          {
            FoldShape* s = st.nodes[j].get();
            if (!s || s->dead || s->dirty)
              continue;
            std::string_view text = s->definition->text;
            if (!s->callsHashed)
            {
              for (size_t u = 0; u < s->names.size(); ++u)
                if (s->uses[u] == 1)
                  s->callHashes.push_back(NameHash::hash(text.data() + s->names[u].first, s->names[u].second));
              s->callsHashed = true;
            }
            for (uint64_t h : s->callHashes)
              if (std::binary_search(wanted.begin(), wanted.end(), h))
              {
                for (size_t u = 0; u < s->names.size(); ++u)
                  if (s->uses[u] == 1 && wantedNames.count(text.substr(s->names[u].first, s->names[u].second)))
                  {
                    found[t].push_back(uint32_t(j));
                    break;
                  }
                break;
              }
          }
      });
      for (const std::vector<uint32_t>& slots : found)
        for (uint32_t slot : slots)
          markDirty(slot);
    }
  }
  // The types, when their lines changed (a class's layout, a new lambda's closure): each one's layout by its name; a candidate
  // that names one whose layout changed, or that came or went, is keyed again.
  if (!scratch)
    if (const uint64_t types = typesHash(sh, [&](size_t parts, auto&& part) { forEach(pool, parts, 4, part); });
        types != st.types || st.layouts.size() != sh.typeLines.size())
    {
      std::vector<FoldKey> layouts;
      NameKeyMap<FoldKey> layoutOf;
      takeLayouts(sh, layouts, layoutOf);
      NameViewKeySet changedTypes;
      for (uint32_t i = 0; i < sh.typeLines.size(); ++i)
      {
        std::string_view line = sh.typeLines[i].line;
        std::string_view name = line.substr(0, line.find(" = "));
        if (auto it = st.layoutOf.find(name); it == st.layoutOf.end() || !(it->second == layouts[i]))
          changedTypes.insert(name);
      }
      for (const auto& [name, layout] : st.layoutOf)
        if (!layoutOf.count(name))
          changedTypes.insert(std::string_view(name));
      if (!changedTypes.empty())
      {
        std::vector<uint64_t> wanted;
        for (std::string_view name : changedTypes)
          wanted.push_back(NameHash::hash(name.data(), name.size()));
        std::sort(wanted.begin(), wanted.end());
        std::vector<std::vector<uint32_t>> found(threads);
        std::atomic<size_t> next{0};
        pool.run(st.nodes.size(), [&](unsigned t)
        {
          for (size_t i; (i = next.fetch_add(512)) < st.nodes.size();)
            for (size_t j = i; j < std::min(st.nodes.size(), i + 512); ++j)
            {
              FoldShape* s = st.nodes[j].get();
              if (!s || s->dead || s->dirty)
                continue;
              std::string_view text = s->definition->text;
              if (!s->typesHashed)
              {
                for (const auto& [at, length] : s->types)
                  s->typeHashes.push_back(NameHash::hash(text.data() + at, length));
                s->typesHashed = true;
              }
              for (size_t u = 0; u < s->typeHashes.size(); ++u)
                if (std::binary_search(wanted.begin(), wanted.end(), s->typeHashes[u]) &&
                    changedTypes.count(text.substr(s->types[u].first, s->types[u].second)))
                {
                  found[t].push_back(uint32_t(j));
                  break;
                }
            }
        });
        for (const std::vector<uint32_t>& slots : found)
          for (uint32_t slot : slots)
            markDirty(slot);
      }
      st.layouts = std::move(layouts);
      st.layoutOf = std::move(layoutOf);
      st.types = types;
    }
  // The callers lists without the dead and the dirty, whose callees are found again: each one's callees, by their names, and
  // each callee's callers in the order of the dirty (each thread fills the lists of a range of callees' slots).
  {
    std::vector<uint32_t> affected;
    auto unlink = [&](const FoldShape& s)
    {
      for (uint32_t c : s.callees)
        if (FoldShape& callee = *st.nodes[c]; !callee.dead && !callee.affected)
        {
          callee.affected = true;
          affected.push_back(c);
        }
    };
    for (uint32_t slot : dead)
      unlink(*st.nodes[slot]);
    for (uint32_t slot : dirty)
      unlink(*st.nodes[slot]);
    for (uint32_t c : affected)
    {
      FoldShape& callee = *st.nodes[c];
      std::erase_if(callee.callers, [&](uint32_t x) { return !st.nodes[x] || st.nodes[x]->dead || st.nodes[x]->dirty; });
      callee.affected = false;
    }
    const size_t chunk = std::max<size_t>(256, dirty.size() / (size_t(threads) * 8) + 1);
    const size_t chunks = (dirty.size() + chunk - 1) / chunk;
    const uint64_t slots = st.nodes.size();
    // per chunk of dirty, per range of slots: (callee, caller)
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> calls(chunks * threads);
    forEach(pool, chunks, 1, [&](size_t c)
    {
      for (size_t j = c * chunk; j < std::min(dirty.size(), (c + 1) * chunk); ++j)
      {
        FoldShape& s = *st.nodes[dirty[j]];
        std::string_view text = s.definition->text;
        s.callees.clear();
        for (size_t u = 0; u < s.names.size(); ++u)
          if (s.uses[u] == 1)
            if (uint32_t callee = slotNamed(st, text.substr(s.names[u].first, s.names[u].second)); callee != NoSlot)
            {
              s.callees.push_back(callee);
              calls[c * threads + size_t(uint64_t(callee) * threads / slots)].push_back({callee, dirty[j]});
            }
      }
    });
    pool.run(dirty.size(), [&](unsigned t)
    {
      for (size_t c = 0; c < chunks; ++c)
        for (auto [callee, caller] : calls[c * threads + t])
          st.nodes[callee]->callers.push_back(caller);
    });
  }
  // The candidates keyed again: the dirty ones and every candidate that calls one, through any number of calls (from scratch,
  // every candidate is dirty).
  std::vector<uint32_t> cone = dirty;
  forEach(pool, cone.size(), 4096, [&](size_t i) { st.nodes[cone[i]]->cone = uint32_t(i); });
  if (!scratch)
    for (size_t i = 0; i < cone.size(); ++i)
      for (uint32_t c : st.nodes[cone[i]]->callers)
        if (FoldShape& caller = *st.nodes[c]; caller.cone == NoSlot)
        {
          caller.cone = uint32_t(cone.size());
          cone.push_back(c);
        }
  // Their keys, callees before their callers: a candidate's shape, each name it uses (a callee's key, another's own text), each
  // type it names (its layout). A function in a cycle longer than itself keeps its own key, and so its own code. Tarjan's
  // components come out callees first: each one's level is one more than its callees' highest (a cycle's is 0: its keys name
  // no callee), and the keys of a level are taken on every thread (the game: 175,112 candidates in 27 levels, 74,707 in the
  // first). The components are found in arrays of their own: each one's callees in the cone, by their places in it.
  {
    auto keyOf = [&](FoldShape& s, bool cycle)
    {
      FoldHash h;
      if (cycle)
      {
        h.word(CycleWord);
        h.bytes(s.name);
        s.next = h.done();
        return;
      }
      h.key(s.hash);
      std::string_view text = s.definition->text;
      size_t c = 0;
      for (size_t u = 0; u < s.names.size(); ++u)
      {
        std::string_view name = text.substr(s.names[u].first, s.names[u].second);
        if (s.uses[u] == 1 && c < s.callees.size() && st.nodes[s.callees[c]]->name == name)
        {
          const FoldShape& callee = *st.nodes[s.callees[c++]];
          h.key(callee.cone != NoSlot ? callee.next : callee.key);
        }
        else
          h.bytes(name);
      }
      for (const auto& [at, length] : s.types)
      {
        auto it = sh.typeIndex.find(text.substr(at, length));
        if (it != sh.typeIndex.end())
          h.key(st.layouts[it->second]);
        else
          h.bytes(text.substr(at, length));
      }
      s.next = h.done();
    };
    const uint32_t m = uint32_t(cone.size());
    // v's callees in the cone: coneCallees[calleesFrom[v]] up to coneCallees[calleesFrom[v + 1]]
    std::vector<uint32_t> calleesFrom(m + 1, 0), coneCallees;
    forEach(pool, m, 1024, [&](size_t v)
    {
      uint32_t count = 0;
      for (uint32_t c : st.nodes[cone[v]]->callees)
        count += st.nodes[c]->cone != NoSlot;
      calleesFrom[v + 1] = count;
    });
    for (uint32_t v = 0; v < m; ++v)
      calleesFrom[v + 1] += calleesFrom[v];
    coneCallees.resize(calleesFrom[m]);
    forEach(pool, m, 1024, [&](size_t v)
    {
      uint32_t at = calleesFrom[v];
      for (uint32_t c : st.nodes[cone[v]]->callees)
        if (uint32_t w = st.nodes[c]->cone; w != NoSlot)
          coneCallees[at++] = w;
    });
    std::vector<uint32_t> order(m, NoSlot), low(m), stack, level(m, 0);
    std::vector<char> onStack(m, 0), inCycle(m, 0);
    std::vector<std::vector<uint32_t>> levels; // each level's candidates (their places in the cone)
    uint32_t counter = 0;
    std::vector<std::pair<uint32_t, uint32_t>> work; // (candidate in the cone, next callee)
    for (uint32_t root = 0; root < m; ++root)
    {
      if (order[root] != NoSlot)
        continue;
      work.push_back({root, 0});
      while (!work.empty())
      {
        auto& [v, next] = work.back();
        if (next == 0 && order[v] == NoSlot)
        {
          order[v] = low[v] = counter++;
          stack.push_back(v);
          onStack[v] = 1;
        }
        bool descended = false;
        const uint32_t from = calleesFrom[v], callees = calleesFrom[v + 1] - from;
        while (next < callees)
        {
          uint32_t w = coneCallees[from + next++];
          if (order[w] == NoSlot)
          {
            work.push_back({w, 0});
            descended = true;
            break;
          }
          if (onStack[w])
            low[v] = std::min(low[v], order[w]);
        }
        if (descended)
          continue;
        uint32_t done = v;
        if (low[done] == order[done])
        {
          size_t first = stack.size();
          do
            --first;
          while (stack[first] != done);
          bool cycle = stack.size() - first > 1;
          uint32_t at = 0;
          if (!cycle)
            for (uint32_t i = calleesFrom[done]; i < calleesFrom[done + 1]; ++i)
              if (uint32_t w = coneCallees[i]; w != done)
                at = std::max(at, level[w] + 1);
          if (levels.size() <= at)
            levels.resize(at + 1);
          for (size_t i = first; i < stack.size(); ++i)
          {
            onStack[stack[i]] = 0;
            inCycle[stack[i]] = cycle;
            level[stack[i]] = at;
            levels[at].push_back(stack[i]);
          }
          stack.resize(first);
        }
        work.pop_back();
        if (!work.empty())
          low[work.back().first] = std::min(low[work.back().first], low[done]);
      }
    }
    if (beside.joinable())
    {
      beside.join();
      st.layouts = std::move(besideLayouts);
      st.layoutOf = std::move(besideLayoutOf);
      st.types = besideTypes;
    }
    for (const std::vector<uint32_t>& those : levels)
      forEach(pool, those.size(), 256, [&](size_t j) { keyOf(*st.nodes[cone[those[j]]], inCycle[those[j]] != 0); });
  }
  // The candidates whose addresses a text takes: a definition's use other than a call (its shape's), any use in the
  // declarations (a vtable's, a global's constant data, the startup list), the shared definitions'. The names are counted, those
  // of what came more and of what went less, so that a build after an edit reads the texts it changed alone. The declarations in
  // parts: each module's with what its functions own, the shared ones' in pieces of whole lines, the shared statics and startup
  // functions.
  std::vector<uint64_t> crossed; // the names, hashed, that a text takes now and none did, or the other way
  {
    std::vector<std::string_view> shared;
    for (std::string_view text : {std::string_view(sh.decls.text), std::string_view(sh.shared.text)})
      while (!text.empty())
      {
        const size_t end = text.size() > (size_t(256) << 10) ? text.find('\n', size_t(256) << 10) : std::string_view::npos;
        shared.push_back(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
      }
    // (a release build's placed declarations are lines of the modules' own, copied or moved there by the placement that
    // follows the fold: Emitter::placeShortDefinitions)
    auto textsOf = [&](size_t part, auto&& each)
    {
      if (part < modules)
      {
        if (part < sh.moduleDecls.size())
          each(std::string_view(sh.moduleDecls[part].text));
        if (part < sh.ownedEntries.size())
          for (const Shared::OwnedEntry& o : sh.ownedEntries[part])
            each(std::string_view(o.text));
      }
      else if (part == modules)
      {
        for (const auto& [name, text] : sh.sharedStatics)
          each(std::string_view(text));
        for (const Shared::Startup& startup : sh.startups)
          each(std::string_view(startup.function));
      }
      else if (part - modules - 1 < shared.size())
        each(shared[part - modules - 1]);
    };
    // (the parts of the last fold that are no more take nothing now)
    const size_t parts = std::max(st.declarations.size(), modules + 1 + shared.size());
    st.declarations.resize(parts);
    std::vector<std::vector<uint64_t>> came(parts), went(parts);
    forEach(pool, parts, 1, [&](size_t p)
    {
      uint64_t hash = 0;
      textsOf(p, [&](std::string_view text) { hash = hashAfter(hash, NameHash::hash(text.data(), text.size())); });
      FoldState::Declarations& part = st.declarations[p];
      if (hash == part.hash)
        return;
      part.hash = hash;
      went[p].swap(part.takes);
      textsOf(p, [&](std::string_view text) { takenIn(text, {}, part.takes); });
      onceEach(part.takes);
      came[p] = part.takes;
    });
    auto shapesTake = [&](std::vector<uint64_t>& list, const std::vector<std::shared_ptr<FoldShape>>& shapes)
    {
      for (const std::shared_ptr<FoldShape>& s : shapes)
        list.insert(list.end(), s->takes.begin(), s->takes.end());
    };
    std::vector<uint64_t> more = gathered<uint64_t>(pool, modules, 1, [&](size_t k, std::vector<uint64_t>& list)
    {
      shapesTake(list, scratch ? st.modules[k].shapes : changes[k].came);
    });
    std::vector<uint64_t> less;
    if (!scratch)
      for (const Change& change : changes)
        shapesTake(less, change.went);
    for (size_t p = 0; p < parts; ++p)
    {
      more.insert(more.end(), came[p].begin(), came[p].end());
      less.insert(less.end(), went[p].begin(), went[p].end());
    }
    countTakes(pool, st, more, true, crossed); // (before those that went: most are taken again by what came)
    countTakes(pool, st, less, false, crossed);
  }
  // The candidates of the last fold among those: their sets are folded again.
  std::vector<uint32_t> retaken;
  if (!scratch && !crossed.empty())
  {
    onceEach(crossed);
    retaken = gathered<uint32_t>(pool, st.nodes.size(), 1024, [&](size_t slot, std::vector<uint32_t>& list)
    {
      const FoldShape* s = st.nodes[slot].get();
      if (s && !s->dead && s->keyed && std::binary_search(crossed.begin(), crossed.end(), s->nameHash) && addressTaken(st, *s) != s->taken)
        list.push_back(uint32_t(slot));
    });
  }
  // The sets to fold again: those the dead leave, those the candidates keyed anew leave and join, those of a candidate whose
  // address is taken now and was not, or the other way.
  std::vector<FoldKey> touched = gathered<FoldKey>(pool, cone.size(), 1024, [&](size_t i, std::vector<FoldKey>& list)
  {
    const FoldShape& s = *st.nodes[cone[i]];
    if (s.keyed && s.next == s.key)
      return;
    if (s.keyed)
      list.push_back(s.key);
    list.push_back(s.next);
  });
  for (const std::vector<uint32_t>* those : {&dead, &retaken})
    for (uint32_t slot : *those)
      if (const FoldShape& s = *st.nodes[slot]; s.keyed)
        touched.push_back(s.key);
  sortKeys(pool, touched);
  touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
  done.dirty = dirty.size();
  done.keyed = cone.size();
  done.sets = touched.size();
  // A set's part in what folding changes: of each set of candidates of one key, the first by its name's hash (then its name) is
  // kept, the same in every build of the same program; each other folds into it where no text takes its address (C++ gives each
  // function an address of its own). Each touched set's part is taken out (as the last fold found it), the candidates moved,
  // then each one's part as it is now. Each thread changes the sets of its shards, in the order one thread would.
  struct Part
  {
    uint32_t kept = NoSlot;     // a set of two or more: the one kept
    std::vector<uint32_t> left; // and those left out
  };
  std::vector<Part> was(touched.size());
  std::vector<const std::vector<uint32_t>*> now(touched.size(), nullptr);
  {
    auto ownerOf = [&](const FoldKey& key) { return setShard(key) % threads; };
    std::vector<std::vector<uint32_t>> touchedBy = byOwner(pool, touched.size(), [&](size_t i) { return ownerOf(touched[i]); });
    std::vector<std::vector<uint32_t>> leaveBy = byOwner(pool, cone.size(), [&](size_t i)
    {
      const FoldShape& s = *st.nodes[cone[i]];
      return s.keyed && !(s.next == s.key) ? ownerOf(s.key) : NoSlot;
    });
    std::vector<std::vector<uint32_t>> joinBy = byOwner(pool, cone.size(), [&](size_t i)
    {
      const FoldShape& s = *st.nodes[cone[i]];
      return !s.keyed || !(s.next == s.key) ? ownerOf(s.next) : NoSlot;
    });
    pool.run(touched.size() + cone.size(), [&](unsigned t)
    {
      for (uint32_t i : touchedBy[t])
      {
        const FoldState::Set& sets = st.sets[setShard(touched[i])];
        auto it = sets.find(touched[i]);
        if (it == sets.end() || it->second.size() < 2)
          continue;
        was[i].kept = it->second[0];
        for (size_t j = 1; j < it->second.size(); ++j)
          if (!st.nodes[it->second[j]]->taken)
            was[i].left.push_back(it->second[j]);
      }
      for (uint32_t slot : dead)
        if (const FoldShape& s = *st.nodes[slot]; s.keyed && ownerOf(s.key) == t)
          if (auto it = st.sets[setShard(s.key)].find(s.key); it != st.sets[setShard(s.key)].end())
            std::erase(it->second, slot);
      for (uint32_t i : leaveBy[t])
      {
        const FoldShape& s = *st.nodes[cone[i]];
        if (auto it = st.sets[setShard(s.key)].find(s.key); it != st.sets[setShard(s.key)].end())
          std::erase(it->second, cone[i]);
      }
      for (uint32_t i : joinBy[t])
      {
        const FoldShape& s = *st.nodes[cone[i]];
        st.sets[setShard(s.next)][s.next].push_back(cone[i]);
      }
    });
    forEach(pool, cone.size(), 1024, [&](size_t i)
    {
      FoldShape& s = *st.nodes[cone[i]];
      s.key = s.next;
      s.keyed = true;
      s.cone = NoSlot;
      s.dirty = false;
      s.taken = addressTaken(st, s);
    });
    for (uint32_t slot : retaken)
      st.nodes[slot]->taken = addressTaken(st, *st.nodes[slot]);
    auto before = [&](uint32_t x, uint32_t y)
    {
      const FoldShape& a = *st.nodes[x];
      const FoldShape& b = *st.nodes[y];
      return a.nameHash != b.nameHash ? a.nameHash < b.nameHash : a.name < b.name;
    };
    pool.run(touched.size(), [&](unsigned t)
    {
      for (uint32_t i : touchedBy[t])
      {
        FoldState::Set& sets = st.sets[setShard(touched[i])];
        if (auto it = sets.find(touched[i]); it != sets.end())
        {
          if (it->second.empty())
            sets.erase(it);
          else
            std::sort(it->second.begin(), it->second.end(), before);
        }
      }
      for (uint32_t i : touchedBy[t]) // (once its shards change no more)
      {
        const FoldState::Set& sets = st.sets[setShard(touched[i])];
        if (auto it = sets.find(touched[i]); it != sets.end())
          now[i] = &it->second;
      }
    });
  }
  // The parts taken out, in the order of the sets, then the parts as they are now: the instances left out and the aliases
  // gathered on the threads, with the names copied there, then each table filled on a thread of its own in that order.
  for (size_t i = 0; i < touched.size(); ++i)
    if (const Part& part = was[i]; part.kept != NoSlot)
    {
      const FoldShape& kept = *st.nodes[part.kept];
      for (uint32_t slot : part.left)
      {
        const FoldShape& s = *st.nodes[slot];
        st.moduleSums[s.module] -= leftOutHash(s.nameHash);
        st.moduleSums[kept.module] -= aliasHash(s.nameHash, kept.nameHash);
        sh.folded.erase(s.name);
      }
      sh.foldedInto.erase(kept.name);
    }
  struct Alias
  {
    std::string leftOut, alias; // its name, twice: for sh.folded and for its kept one's list
    std::string kept;           // the one kept, where it is the first alias in its set (empty after)
    unsigned module, keptModule;
    uint64_t leftOutSum, aliasSum;
  };
  auto aliasesOf = [&](size_t i, std::vector<Alias>& list)
  {
    const std::vector<uint32_t>* members = now[i];
    if (!members || members->size() < 2)
      return;
    const FoldShape& kept = *st.nodes[(*members)[0]];
    bool first = true;
    for (size_t j = 1; j < members->size(); ++j)
    {
      const FoldShape& s = *st.nodes[(*members)[j]];
      if (s.taken)
        continue;
      list.push_back({s.name, s.name, first ? kept.name : std::string(), s.module, kept.module, leftOutHash(s.nameHash),
                      aliasHash(s.nameHash, kept.nameHash)});
      first = false;
    }
  };
  std::vector<std::vector<Alias>> aliases = gatheredLists<Alias>(pool, touched.size(), 256, aliasesOf);
  size_t count = 0, kept = 0;
  for (const std::vector<Alias>& list : aliases)
    for (const Alias& a : list)
    {
      ++count;
      kept += !a.kept.empty();
    }
  std::atomic<unsigned> nextTable{0};
  pool.run(count, [&](unsigned)
  {
    for (unsigned table; (table = nextTable++) < 3;)
      if (table == 0)
      {
        sh.folded.reserve(sh.folded.size() + count);
        for (std::vector<Alias>& list : aliases)
          for (Alias& a : list)
            sh.folded.insert(std::move(a.leftOut));
      }
      else if (table == 1)
      {
        sh.foldedInto.reserve(sh.foldedInto.size() + kept);
        std::vector<std::string>* names = nullptr;
        for (std::vector<Alias>& list : aliases)
          for (Alias& a : list)
          {
            if (!a.kept.empty())
              names = &sh.foldedInto[std::move(a.kept)];
            names->push_back(std::move(a.alias));
          }
      }
      else
        for (const std::vector<Alias>& list : aliases)
          for (const Alias& a : list)
          {
            st.moduleSums[a.module] += a.leftOutSum;
            st.moduleSums[a.keptModule] += a.aliasSum;
          }
  });
  for (uint32_t slot : dead)
    st.nodes[slot].reset();
  std::vector<char> changed(modules, 0);
  for (unsigned k = 0; k < modules; ++k)
    changed[k] = st.moduleSums[k] != sumsBefore[k];
  return changed;
}

// What a fold found, for KPP_CHECK_FOLD's comparison: the instances left out, and each kept one with its aliases, sorted, and how
// often each name's address is taken, summed.
std::vector<std::string> foundBy(const Shared& sh)
{
  std::vector<std::string> found;
  uint64_t taken = 0;
  for (const FlatMap<uint64_t, uint32_t>& takers : sh.foldState->takers)
    for (const auto& [name, count] : takers)
      taken += entryFinish(name) * count;
  found.push_back("addresses taken " + std::to_string(taken));
  for (const std::string& name : sh.folded)
    found.push_back("left out " + name);
  for (const auto& [kept, aliases] : sh.foldedInto)
  {
    std::string line = "kept " + kept + ":";
    for (const std::string& alias : aliases)
      append(line, " ", alias);
    found.push_back(std::move(line));
  }
  std::sort(found.begin(), found.end());
  return found;
}
}

auto codegen::foldInstances(Shared& sh, unsigned threads) -> std::vector<char>
{
  Threads pool(threads);
  FoldDone done;
  std::vector<char> changed = fold(sh, pool, false, done);
  // KPP_CHECK_FOLD: a fold from what the last one found is compared with one from scratch, which this build then keeps; a
  // difference is said on stderr (KPP_CHECK_FOLD=2: each match too).
  const char* check = getenv("KPP_CHECK_FOLD");
  if (done.incremental && check)
  {
    std::vector<std::string> found = foundBy(sh);
    std::vector<uint64_t> sums = sh.foldState->moduleSums;
    FoldDone again;
    fold(sh, pool, true, again);
    std::vector<std::string> expected = foundBy(sh);
    if (found == expected && sums == sh.foldState->moduleSums)
    {
      if (std::string_view(check) == "2")
        fprintf(stderr, "kpp: fold checked: from the last one as from scratch (%zu entries; %zu candidates found their callees again, %zu "
                      "keyed again, %zu sets folded again)\n", found.size(), done.dirty, done.keyed, done.sets);
    }
    else
    {
      size_t at = 0;
      while (at < found.size() && at < expected.size() && found[at] == expected[at])
        ++at;
      fprintf(stderr, "kpp: KPP_CHECK_FOLD: the fold from the last one found %zu entries, from scratch %zu; first difference: %s / %s\n",
              found.size(), expected.size(), at < found.size() ? found[at].c_str() : "(none)", at < expected.size() ? expected[at].c_str() : "(none)");
      for (unsigned k = 0; k < changed.size(); ++k)
        changed[k] = 1; // (every module assembled again, as the fold from scratch has it)
    }
  }
  return changed;
}
