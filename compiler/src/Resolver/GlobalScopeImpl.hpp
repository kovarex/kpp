#pragma once
// GlobalScope::Impl, the resolver's state and work (resolver.hpp's GlobalScope), and what its parts share: a
// header since 2026-11-05 (resolver.cpp split, stage 2), the parts each a translation unit of its own as they convert.
#include "resolver.hpp"
#include "consteval.hpp"
#include "instance.hpp"
#include "Ast/AstWalk.hpp"
#include "source.hpp"
#include "Restore.hpp"
#include "Parallel.hpp"
#include "LineStarts.hpp"
#include <array>
#include <bit>
#include <cctype>
#include <climits>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
extern "C" __declspec(dllimport) void __stdcall GetCurrentThreadStackLimits(unsigned long long* lowLimit, unsigned long long* highLimit);
#endif

// A state that other threads wait for (Impl::waitBuilt: an instance record's, a class's bases') set to 2, built,
// and those threads woken, with a sequentially consistent fence between the store and the notify. GCC 16's libstdc++
// (16.2's __notify_impl) reads its count of the address's waiters with no fence after the store, so on x86-64 that read
// can pass the store while the store waits in the store buffer: a waiter that read 1 and counted itself in that gap
// slept on with the state 2, woken by no one (GCC PR127757, a fix posted in October 2026). kpp's check of zlib's
// conversion hung so on Arch Linux (GCC 16.2.1), 3 times in 1,500 runs under gdb and once in 3,000 without it: a
// codegen thread waiting in instanceInitializer on a futex whose word was 2, every other thread idle. With the fence,
// no hang in 3,000 runs.
inline void markBuilt(std::atomic<int>& state)
{
  state.store(2, std::memory_order_release);
  std::atomic_thread_fence(std::memory_order_seq_cst);
  state.notify_all();
}

enum class ScopeKind : uint8_t { Namespace, Class, Enum };

// An error the checker reported: where (the file and the token) and what. Rendered as the text a
// build prints (`path:line: error: message`, the place as sourceLocation writes it) only when the
// errors are asked for (GlobalScope::checkerErrors); kept by place, so that what asks whether a
// function or a range of tokens has one reads the place, never the text.
struct CheckerError
{
  bool operator==(const CheckerError&) const = default;
  std::string text() const; // (TypeOfAst.cpp)
  // Whether it says that a name is none for the code that writes it: not declared, private to other code, a member that a type does not
  // have, no type where one is written, or no value where one is wanted; or that a type is none (`T&` of void), or that nobody is told the
  // bases of a class (Impl::clauseAsksItself). What cannot be told for want of it follows from it.
  bool missesName() const;
  struct Hash
  {
    size_t operator()(const CheckerError& e) const
    {
      return std::hash<const void*>()(e.file) ^ (size_t(e.token) * 2654435761u) ^ (std::hash<std::string>()(e.message) << 1);
    }
  };

  const ParsedFile* file;
  uint32_t token;
  std::string message;
  // A name declared and never used (a local, a parameter, a capture, a private field): codegen emits the code as written,
  // so it fails at nothing of it (GlobalScope::hasCheckerErrorsCodegenFails).
  bool unused = false;
  // Of a template's instance, one that code generation says itself where it emits the code, with who asked for the instance (a value
  // that only a cast converts): it hides no error of code generation's, and is left out where that one was said
  // (GlobalScope::checkerErrors).
  bool codegenSays = false;
  // What it says cannot be told because of a type that is not known, or holds one that is not (Impl::holdsUnknown), or because
  // of an error in the text of this node of file (a static_assert's condition), if there is one once every walk is done: not
  // shown while a name is reported as missing (missesName, GlobalScope::checkerErrors).
  bool follows = false;
  Node* because = nullptr;
  // The types of the instance it is in: it follows if one of them holds a type that is not known, which is asked when the errors
  // are shown, as most are of instances that no code uses and are none.
  std::vector<const Ty*> madeFor;
  // Shown only where no other error stands in the text of because: what nobody else says of it (Walker::checkUnevaluated).
  bool alone = false;
};

using ErrorLists = std::vector<const std::vector<CheckerError>*>;

struct Entry
{
  Decl* decl;
  Scope* scope; // Non-null when the declaration opens a scope (namespace, class or enum definition).
};

// --- Dependencies (docs/compile-speed.md, "The dependency record") ----------------------------
// What one unit of the front end's work read: a function body's walk, an instance's, a
// declaration's declared type, a scope's bases and using-directives. Every name it looked up,
// found or not, in whichever scope (a new declaration of that name could change the answer, from
// any file: invalidating by the name alone is coarser than by (scope, name) and recording it is
// much cheaper, 1.3 -> 2.1 s of resolve with the scopes), and what it used that other units computed and cached (a declared type, a scope's relations, a
// class or function instance), and the function bodies the compile-time evaluator ran for it
// (a constexpr function's body edit changes what they computed). A later edit invalidates the
// units that read what it changed.
enum : uint8_t { USE_DeclaredType = 1, USE_ScopeRelations, USE_ClassInstance, USE_Instance, USE_RanBody, USE_ClassMembers };
// Not a use: a checker error a cached answer's computation reported (its text), collected
// (CollectUses) so that the answer's later askers report it too (Impl::replayUses).
enum : uint8_t { USE_ReportedError = 64 };
// Not a use either, and never in a unit's record: a type whose layout a cached answer's computation took (its size, its
// alignment, a member's offset: Impl::measuredLayout), collected so that the code generator lays it out for each later
// asker it lends its layouts (Impl::replayUses), as for the asker that computed the answer. 7: takenHere keys it by
// the type's address plus 7, which no use's address plus its kind is (each is aligned to 8, the kinds below 7).
enum : uint8_t { USE_MeasuredLayout = 7 };
// Nor this: a copy of a template instance's code, no function's, that a cached answer's computation used (Impl::useCopy), collected
// so that it counts for each later asker too (Impl::replayUses). 8: its address plus 8 lies in it, so is no other use's key.
enum : uint8_t { USE_UsedCopy = 8 };
// Nor these: a variable template's value, a concept's or a built-in trait's (TakenValue) that a cached answer's computation took,
// collected so that the code generator's hooks are told it for each later asker too (Impl::tookValue), as the asker that computed the
// answer told them. 9: its address plus 9 lies in it too.
enum : uint8_t { USE_TakenValue = 9 };
// Nor this: the function whose body declares what a cached answer's computation ran or read, a local class's member function, a local
// constant, a lambda (Impl::readUnder). What those are, the function's walk decides: the answer goes when it is done again
// (GlobalScope::invalidateReaders). 10: no function's address plus 10 is another node's plus its kind, which would lie within it.
enum : uint8_t { USE_DeclaredIn = 10 };
// Nor this: a class template's instance that a cached answer's computation asked about but left, as it was for a check of the
// compiler's own or for an expansion's pattern with its packs whole (TypeTable::lookInto): a later asker that is neither looks into it
// (Impl::replayUses). 11: a type's address plus 11 lies in it.
enum : uint8_t { USE_LeftInstance = 11 };
// A cached answer that was asked, by what computing it read (AnswerReads), in a unit's record as in another answer's: what stands there is
// read by whoever asked. 12: its address plus 12 lies in it.
enum : uint8_t { USE_KeptAnswer = 12 };

// A recorded name: a symbol looked up in a namespace's or an enumeration's scope (or coarsely, by
// the symbol alone), or a symbol looked up in a class's scope with that scope (memberName): an edit
// of one class's member is read by the lookups in that class and the classes derived from it, not by
// every lookup of the name. One vector of both keeps a unit's record the size it was (a build in its
// own process records nothing and pays nothing for it).
using RecordedName = uint64_t;
inline RecordedName memberName(uint32_t scopeId, uint32_t symbol) { return (RecordedName(scopeId) + 1) << 32 | symbol; }
inline uint32_t recordedSymbol(RecordedName n) { return uint32_t(n); }
inline bool isMemberName(RecordedName n) { return (n >> 32) != 0; }

#include "PackedReads.hpp"
#include "AnswerReads.hpp"

// A field of a parsed file's node as it was before a walk rewrote it (Walker::noteRewrite): its address and its bytes.
struct Rewrite
{
  void* at;
  uint32_t size;
  alignas(8) unsigned char was[16];
};

struct Dependencies;
// Gives InstanceAskers the instances part asks for, unit their asker, when program's index is made (GlobalScope.cpp).
void noteAskers(uint8_t program, Dependencies* unit, const DependencyList& part);

// A unit's dependencies. Several threads may record into one (a declared type two threads compute
// at once): each records into a list of its own, merged when its part of the work ends.
struct Dependencies
{
  // A spin lock, of one byte: a std::mutex is 80, in each of 400 k instance records, and the merges are short.
  struct Lock
  {
    void lock() { while (held.exchange(true, std::memory_order_acquire)) std::this_thread::yield(); }
    void unlock() { held.store(false, std::memory_order_release); }

    std::atomic<bool> held{false};
  } mutex;
  // The program whose index of instances' askers this unit's requests go into (InstanceAskers: 0, none), and whether the unit
  // is a root of the instances' reach (a walk or a declared type: GlobalScope::dropUnusedInstances).
  uint8_t program = 0;
  bool root = false;
  // What was ever added to the list, a bit for each name and use, many to a bit (bitOf): an edit's search for the readers of a few of
  // them opens only the lists that may hold one, of hundreds of thousands (GlobalScope::invalidateReaders). Never cleared.
  std::atomic<uint32_t> bits{0};
  static uint32_t bitOf(RecordedName n) { return uint32_t(1) << ((recordedSymbol(n) * 0x9E3779B1u) >> 28); }
  static uint32_t bitOf(uint8_t kind, const void* what)
  {
    const uint32_t hash = uint32_t(((reinterpret_cast<uintptr_t>(what) >> 4) * 0x9E3779B97F4A7C15ull) >> 32);
    return kind == USE_DeclaredType    ? uint32_t(1) << (16 + (hash >> 29))
           : kind == USE_RanBody       ? uint32_t(1) << (24 + (hash >> 30))
           : kind == USE_ClassMembers  ? uint32_t(1) << (28 + (hash >> 30))
           : kind == USE_KeptAnswer    ? static_cast<const AnswerReads*>(what)->bits // (all that is read through it)
                                       : 0;
  }
  static constexpr uint32_t ofDeclaredTypes = 0x00FF0000; // (every bit that a declared type may have)
  bool mayHold(uint32_t any) const { return (bits.load(std::memory_order_relaxed) & any) != 0; }
  void add(DependencyList& part)
  {
    if (part.empty())
      return;
    part.tidy();
    uint32_t added = 0;
    for (RecordedName n : part.names)
      added |= bitOf(n);
    for (uint64_t u : part.uses)
    {
      const auto [kind, what] = unpackedUse(u);
      added |= bitOf(kind, what);
    }
    if (added & ~bits.load(std::memory_order_relaxed))
      bits.fetch_or(added, std::memory_order_relaxed);
    {
      std::lock_guard lock(mutex);
      if (list.empty())
        list = PackedReads(part.names, part.uses);
      else if (DependencyList now = list.unpacked(); !now.takesIn(part)) // (a declared type nobody caches is computed again and again)
        list = PackedReads(now.names, now.uses);
    }
    if (program && !part.uses.empty())
      noteAskers(program, this, part);
  }
  // Whether the unit asks for instance (kind: USE_Instance or USE_ClassInstance) as its list is now.
  bool asksFor(uint8_t kind, const void* instance)
  {
    const uint64_t asked = packedUse(kind, instance);
    std::lock_guard lock(mutex);
    for (auto use = list.uses().begin(); use != std::default_sentinel; ++use)
      if (use.value >= asked)
        return use.value == asked; // (they are sorted)
    return false;
  }
  // Takes one use out of the list (under its mutex).
  void forgetUse(uint8_t kind, const void* what)
  {
    DependencyList now = list.unpacked();
    std::erase(now.uses, packedUse(kind, what));
    list = PackedReads(now.names, now.uses);
  }
  void noteRewrite(void* at, size_t size)
  {
    std::lock_guard lock(mutex);
    if (!rewrites)
      rewrites = std::make_unique<std::vector<Rewrite>>();
    Rewrite& r = rewrites->emplace_back();
    r.at = at;
    r.size = uint32_t(size);
    std::memcpy(r.was, at, size);
  }
  // The fields its walks rewrote, as they were written, last rewrite first (under its mutex): where a compile server forgets
  // the record, before the unit is walked again, which decides anew what the code is and must find it as written.
  void putBackRewrites()
  {
    if (!rewrites)
      return;
    for (auto r = rewrites->rbegin(); r != rewrites->rend(); ++r)
      std::memcpy(r->at, r->was, r->size);
    rewrites.reset();
  }

  // What it read, each name and use once, sorted.
  PackedReads list;
  // What its walks rewrote of the nodes they own, in order (Walker::noteRewrite: a Text's pieces packed into one argument,
  // a call's arguments arranged by type, ...), in a compile server's build; null: nothing.
  std::unique_ptr<std::vector<Rewrite>> rewrites;
};

// A compile server's index of who asks for each class and function instance, made at its first edit that needs it (one that may
// leave an instance no one asks for, GlobalScope::dropUnusedInstances, or drops one that others may ask for,
// recheckInstancesOf), and kept from then on by every unit's merge (Dependencies::add): an edit finds whether its candidates
// are still asked for by following the askers back to a walk or a declared type, instead of following every unit's requests
// forward from every walk (kovarex, 2026-12-19: 0.5 to 0.65 s of each edit of a game test on 4 threads). An asker is kept
// until its target is pruned, and checked against its list as it is now: one that no longer asks for it, or is no instance in
// the tables (dropped) and no root, leads nowhere. Units taken out are kept (GlobalScope's forgottenUnits), so that an asker is
// never freed memory.
struct InstanceAskers
{
  struct Askers
  {
    uint8_t kind = 0; // USE_Instance or USE_ClassInstance
    uint32_t pruned = 0; // units' size after the last pruning: duplicates sorted out once it doubles
    std::vector<Dependencies*> units;
  };
  struct Shard
  {
    std::mutex mutex;
    std::unordered_map<const void*, Askers> map;
  };
  Shard shards[64];
  Shard& shardOf(const void* target) { return shards[(reinterpret_cast<uintptr_t>(target) >> 6) % std::size(shards)]; }
  void note(Dependencies* unit, uint8_t kind, const void* target)
  {
    Shard& shard = shardOf(target);
    std::lock_guard lock(shard.mutex);
    Askers& a = shard.map[target];
    a.kind = kind;
    if (!a.units.empty() && a.units.back() == unit)
      return;
    a.units.push_back(unit);
    if (a.units.size() > 2 * size_t(a.pruned) + 16)
    {
      std::sort(a.units.begin(), a.units.end());
      a.units.erase(std::unique(a.units.begin(), a.units.end()), a.units.end());
      a.pruned = uint32_t(a.units.size());
    }
  }
};
// Each program's index, by its number (Dependencies::program; GlobalScope gives each a number of its own, 1 to 255 in turn).
inline std::atomic<InstanceAskers*> instanceAskers[256];

// Whether an answer's askers are each told of a use that computing the answer met (AnswerReads::told), not by the answer's name alone: what
// they do something with (Impl::replayUses), and what the instances' reach is asked of units for (GlobalScope::dropUnusedInstances).
inline bool toldToEach(uint8_t kind, const void* what)
{
  return kind == USE_ClassMembers ? static_cast<const Node*>(what)->kind == NodeKind::EnumDecl
                                  : kind != 0 && kind != USE_DeclaredType && kind != USE_ScopeRelations && kind != USE_KeptAnswer;
}

// Whether this build records dependencies: a compile server's builds do (the incremental builds
// after them use them), a build in its own process does not (it would only pay for them: 10 to 17%
// of a single thread's resolve).
inline bool recordingDependencies = false;

// Whether the instances' statistics are counted (GlobalScope::countStatistics).
inline bool countingStatistics = true;

// The list this thread's lookups are recorded into (null: none).
inline thread_local DependencyList* recordingInto = nullptr;

// The unit whose checker errors this thread reports (its dependencies; null: none): a unit walked or
// checked again takes back what it reported (Impl::forgetErrorsOf), one that is not keeps it.
inline thread_local const void* reportingUnit = nullptr;

// Whether this thread checks the class instances' static_asserts (GlobalScope::checkInstanceStaticAsserts), outside any walk:
// what it leaves to the layouts is its own (Impl::LayoutAssert::ofInstanceCheck).
inline thread_local bool checkingInstanceAsserts = false;
// The class template's instance whose check this thread does (GlobalScope::checkClassInstances; null: none): what it reports
// is the instance's (Impl::classInstanceErrors).
inline thread_local const Ty* checkedInstance = nullptr;

// The lambdas of expansions' patterns whose bodies this thread is in, the innermost first (GlobalScope::Impl::boundToElement).
inline thread_local const ElementClosure* elementClosures = nullptr;

// How many times a lookup's guard cut it short without cycleCutAt (a declaration's target looked up while it is, a
// scope's bases, using-directives or `using enum`s resolved while they are, a class's layout asked while it is made).
inline thread_local uint64_t lookupCuts = 0;
// The lowest level (Impl::cachedLevels) at which something that such a guard cut short had begun, 0 where that is not told: an answer
// computed across one that began around its computation is the way its asker came, and is not kept (Impl::cutLookup,
// CachedEvaluation::lookupCutFromOutside).
inline thread_local int lookupCutAt = INT_MAX;
// Set by Impl::keptChain for the lookup that computes a scope chain's answer, which takes it at once.
inline thread_local bool computingChain = false;

// A cached computation's reads, collected (CollectUses): kind 0 is a name (its RecordedName in
// what's bits), else a use.
using CollectedUse = std::pair<uint8_t, const void*>;

// What a USE_TakenValue points at, kept for the GlobalScope's life: a variable template or a concept (source) with the arguments of its
// parameters, or a built-in trait's name (source null) with its arguments.
struct TakenValue
{
  VariableDecl* source = nullptr;
  std::vector<std::pair<Decl*, const Ty*>> args;
  std::string trait;
  std::vector<const Ty*> types;
};

// How much deeper a cached answer's computation nested its evaluations: names, calls
// (Impl::CachedEvaluation).
struct Nesting
{
  int names = 0;
  int calls = 0;
  int levels = 0; // cached computations, itself included
};
inline thread_local std::vector<CollectedUse>* usesCollector = nullptr;

// The unit and the collection this thread records into, numbered (0: none; RecordInto, CollectUses): each one's list is
// on the stack, where a later unit's or collection's may be. A unit's or a collection's list only grows while it is
// recorded into, and one inside it ends leaving it as it was: the outer's number comes back when the inner ends, and
// what was taken under it is still in its list. (64 bits: no number comes back in a compile server's life.)
inline thread_local uint64_t unitNumber = 0, collectionNumber = 0;
// Where a read goes, into the unit, the collection or both, by the number of the one of them that was begun last (CollectNothing has one of
// its own; 0: nowhere).
inline thread_local uint64_t readsPlace = 0, readsPlaces = 0;

// Whether the unit was begun inside the collection (true without one): what is read goes into both. If not, it goes into the collection,
// which gives the unit what it holds as it ends (CollectUses): the name of the answer that was kept with it, where one was.
inline thread_local bool unitInside = true;
// The unit that takes what is read here at once (null: none).
inline DependencyList* recordingAtOnce() { return unitInside ? recordingInto : nullptr; }

// What was taken already where it goes (readsPlace), the last of 4096 in each slot: a name (a lookup's, a replayed one's), a use, or a
// cached answer's reads whole (replayCollected). A lookup visits a chain of scopes with one symbol, a walk asks for one declaration's type
// many times, a cached answer replays what it read, and what an inner collection gathered goes to the outer one, which may have most of it
// already. Until 2026-12-06 a unit took each lookup's name but the one before it, and each cached answer's whole list at each ask:
// OpenTTD's network command dispatch table (a walk and 1,600 instances converting written names that name specializations, which the
// specialization cache answers, 6 M times) recorded 977 M names, 2.6 M of them different within their units: the resolve 19.4 s instead of
// 10.2, a compile server of 10.5 GB instead of 2.4. (Until 2026-12-29 names, uses, answers and collections each had a table, and most reads
// were looked up in two.)
struct RecentReads
{
  // Whether read (a name's or a use's key) was taken here; if not, it is now.
  bool taken(uint64_t read)
  {
    Slot& s = slotOf(read);
    if (s.read == read && s.place == readsPlace)
      return true;
    s = {read, readsPlace};
    return false;
  }
  // The same without taking it.
  bool has(uint64_t read)
  {
    const Slot& s = slotOf(read);
    return s.read == read && s.place == readsPlace;
  }
  // (a name odd, a use's address and kind even)
  static uint64_t keyOf(RecordedName n) { return uint64_t(n) << 1 | 1; }
  static uint64_t keyOf(uint8_t kind, const void* what) { return uint64_t(reinterpret_cast<uintptr_t>(what) + kind) << 1; }

  struct Slot
  {
    uint64_t read = 0;
    uint64_t place = 0;
  } slots[4096];
  Slot& slotOf(uint64_t read) { return slots[(read * 0x9E3779B97F4A7C15ull) >> 52]; }
};
// (Each is made by its thread's first use and freed as the thread ends: OF_THREAD's owner. What is read at every lookup is the plain
// pointer: a thread_local variable with a destructor asks at every use whether the thread's variables are made.)
template<typename T, int OF_THREAD>
T* madeOfThread()
{
  static thread_local std::unique_ptr<T> owner;
  owner = std::make_unique<T>();
  return owner.get();
}
constinit inline thread_local RecentReads* recentReads = nullptr;
inline bool takenHere(uint64_t read)
{
  if (!recentReads)
    recentReads = madeOfThread<RecentReads, 1>();
  return recentReads->taken(read);
}
// (a reported error is taken each time)
inline bool takenHere(const CollectedUse& u)
{
  return u.first < USE_ReportedError && takenHere(u.first == 0 ? RecentReads::keyOf(RecordedName(reinterpret_cast<uintptr_t>(u.second))) : RecentReads::keyOf(u.first, u.second));
}

// Takes u into the current collection. recentReads forgets: two reads of one slot, each putting the other out, were
// taken at every ask, so a constant that asks the one before it twice, that one the one before it, and so on, had such
// reads twice as many times at each step (8 GB for a chain of 20; which reads share a slot is their addresses', another in
// each run: until 2026-12-20 a check of Blender with ceres filled 120 GB, one run in five). So a list that has doubled
// since it was last looked at is made to have each read once, the first one's place kept: it is never longer than twice
// its different reads.
inline thread_local size_t collectedLimit = 256;
inline void collect(const CollectedUse& u)
{
  std::vector<CollectedUse>& uses = *usesCollector;
  if (uses.size() >= collectedLimit)
  {
    struct Hash
    {
      size_t operator()(const CollectedUse& c) const { return size_t((reinterpret_cast<uintptr_t>(c.second) + c.first) * 0x9E3779B97F4A7C15ull >> 8); }
    };
    std::unordered_set<CollectedUse, Hash> seen;
    seen.reserve(uses.size());
    std::erase_if(uses, [&](const CollectedUse& c) { return !seen.insert(c).second; });
    collectedLimit = std::max<size_t>(256, uses.size() * 2);
  }
  uses.push_back(u);
}

// A value taken, into the current collection.
inline void collectTaken(const TakenValue* taken)
{
  if (CollectedUse u{USE_TakenValue, taken}; usesCollector && !takenHere(u))
    collect(u);
}

// A name into the current unit and collection, unless they took it already.
inline void takeName(RecordedName n)
{
  if (!readsPlace || takenHere(RecentReads::keyOf(n)))
    return;
  if (usesCollector)
    collect({0, reinterpret_cast<const void*>(uintptr_t(n))});
  if (DependencyList* unit = recordingAtOnce())
    unit->names.push_back(n);
}

inline void recordName(uint32_t symbol)
{
  if (!recordingDependencies) // (a build in its own process: nothing to look at, not even a thread's state)
    return;
  takeName(symbol);
}

// A lookup in a class's scope: recorded with the scope (memberName).
inline void recordMember(uint32_t scopeId, uint32_t symbol)
{
  if (!recordingDependencies)
    return;
  takeName(memberName(scopeId, symbol));
}

// What methods(T) read, the list of a class's member functions: recorded as a name in the class's scope that no lookup asks for,
// so that a function put into the class or taken out of it, or made private, finds what read the list
// (GlobalScope::changedMethodsOf).
constexpr uint32_t METHOD_LIST_SYMBOL = UINT32_MAX - 1;

inline void recordUse(uint8_t kind, const void* what)
{
  if (!recordingDependencies)
  {
    // A build in its own process records nothing, but a cached answer's computation keeps the bodies it ran, which its
    // later askers hear of as their own runs (Impl::replayUses), the code generator's hooks among them: what codegen makes
    // of an answer is then a compile server's, whichever asker computed it first (until 2026-11-10 a static constant's debug
    // value, which a function run leaves out, was in a build in its own process and not in a server's: FixedPointCyclicProgress's
    // ValuesPerOne, whose MaxValue an earlier asker had computed by running std::Limits<u16>::max()).
    if (kind == USE_RanBody && usesCollector && !takenHere({kind, what}))
      collect({kind, what});
    return;
  }
  // (what is a declaration, a scope or a record: aligned, so the kind fits in its low bits)
  if (!readsPlace || takenHere(RecentReads::keyOf(kind, what)))
    return;
  if (usesCollector)
    collect({kind, what});
  if (DependencyList* unit = recordingAtOnce())
    unit->uses.push_back(packedUse(kind, what));
}

#include "RecordInto.hpp"

// The lists of this thread's collections, one in another, each kept for the next one at its depth.
struct CollectedLists
{
  std::vector<std::unique_ptr<std::vector<CollectedUse>>> lists;
  size_t depth = 0;
};
constinit inline thread_local CollectedLists* collectedLists = nullptr;

// What a cached answer's computation recorded (the evaluator's caches, the trait answers, the
// specialisation cache): a later asker the cache answers read it too, so it is replayed into the
// asker's unit (replayUses). Nested: what an inner collection gathers belongs to the outer one as
// well. In a build that records nothing, the bodies it ran alone (recordUse).
// The unit around it has what it gathered once it ends, as a later asker has it. (Until 2026-12-29 the unit took what was read at once: the
// whole of it, where a later asker takes the answer's name, and without what a unit begun inside read, which a later asker takes.)
struct CollectUses
{
  CollectUses() : uses(ofItsDepth())
  {
    usesCollector = &uses;
    collectedLimit = 256;
    collectionNumber = readsPlace = ++readsPlaces;
    unitInside = false;
  }
  ~CollectUses()
  {
    usesCollector = saved;
    collectedLimit = savedLimit;
    collectionNumber = savedNumber;
    readsPlace = savedPlace;
    unitInside = savedInside;
    if (saved || recordingInto)
      for (const CollectedUse& u : uses)
        give(u);
    uses.clear();
    if (const size_t depth = --collectedLists->depth; uses.capacity() > (depth < 16 ? 8192 : depth < 256 ? 256 : 32))
      std::vector<CollectedUse>().swap(uses);
  }
  CollectUses(const CollectUses&) = delete;
  CollectUses& operator=(const CollectUses&) = delete;

  // What was read so far, for the answer that is kept (null: nothing). The unit and the collection around this one are given the name of
  // that, and what is collected from now on beside it.
  const AnswerReads* keep(KeptReads& kept);
  void forget(uint8_t kind)
  {
    std::erase_if(uses, [&](const CollectedUse& u) { return u.first == kind; });
  }
  const std::vector<CollectedUse>& collected() const { return uses; }

private:
  static std::vector<CollectedUse>& ofItsDepth()
  {
    if (!collectedLists)
      collectedLists = madeOfThread<CollectedLists, 2>();
    if (collectedLists->depth == collectedLists->lists.size())
      collectedLists->lists.push_back(std::make_unique<std::vector<CollectedUse>>());
    return *collectedLists->lists[collectedLists->depth++];
  }
  static void give(const CollectedUse& u)
  {
    const auto [kind, what] = u;
    if (kind == 0)
      takeName(RecordedName(reinterpret_cast<uintptr_t>(what)));
    else if (kind <= USE_ClassMembers || kind == USE_KeptAnswer)
      recordUse(kind, what);
    else if (usesCollector && !takenHere(u)) // (what no unit's record holds)
      collect(u);
  }

  std::vector<CollectedUse>& uses;
  std::vector<CollectedUse>* saved = usesCollector;
  uint64_t savedNumber = collectionNumber;
  uint64_t savedPlace = readsPlace;
  size_t savedLimit = collectedLimit;
  bool savedInside = unitInside;
  const AnswerReads* made = nullptr; // what keep gave last, and how many uses were collected then
  size_t madeSize = 0;
};

// A computation whose reads are kept with its own result, which every asker shares (a declaration's type: declaredTypeOf):
// they are in no collection around it. A later asker of that collection's answer has read the result, as one that finds it
// kept has, so an answer's reads are the same whoever computed the result first.
struct CollectNothing
{
  CollectNothing()
  {
    usesCollector = nullptr;
    unitInside = true;
    readsPlace = recordingInto ? ++readsPlaces : 0;
  }
  ~CollectNothing()
  {
    usesCollector = saved;
    unitInside = savedInside;
    readsPlace = savedPlace;
  }
  CollectNothing(const CollectNothing&) = delete;

  std::vector<CollectedUse>* saved = usesCollector;
  bool savedInside = unitInside;
  uint64_t savedPlace = readsPlace;
  CollectNothing& operator=(const CollectNothing&) = delete;
};

// A cached answer's collected reads, replayed into the asker's unit (and an outer collection).
// (Impl::replayUses: a body run tells the code generator's hooks too.)
// (Once into a unit and a collection: an answer asked again replays nothing new, recentReads. told: they hold what each asker is told
// though its unit took it, a body run or an error; such a list is under another key, so that replayedWhole does not find it. No use's key
// is one of these: 0 is no kind, and at an answer's reads is no declaration, whose type 1 would be.)
inline bool replayedWhole(const AnswerReads* reads) { return readsPlace && recentReads && recentReads->has(RecentReads::keyOf(0, reads)); }
inline void replayCollected(const AnswerReads* reads, bool told)
{
  if (!readsPlace || takenHere(RecentReads::keyOf(uint8_t(told), reads)))
    return;
  for (uint64_t u : reads->told())
    if (const auto [kind, what] = unpackedUse(u); kind == USE_DeclaredIn)
    {
      if (usesCollector && !takenHere({kind, what}))
        collect({kind, what});
    }
    else if (kind <= USE_ClassMembers) // (Impl::replayUses replays the others, which collects them again)
      recordUse(kind, what);
  if (reads->few)
  {
    for (RecordedName n : reads->own.names())
      takeName(n);
    for (auto [kind, what] : reads->own.uses())
      recordUse(kind, what);
  }
  else if (!reads->own.empty())
    recordUse(USE_KeptAnswer, reads);
}

// A class's member list read by position (aggregate initialisation, traits, layouts, reflection,
// implicit members), not through a name: recorded (USE_ClassMembers), so that an edit of the class's
// data members finds what read it.
// The classes whose member lists were read outside any unit while the files were resolved (or a
// compile server's edit was checked again): the build's own set (Impl::membersReadOutside) while
// its resolve runs, else none. An edit of one of their data members is built from scratch.
inline std::unordered_set<const void*>* membersOutsideSink = nullptr;
inline std::mutex membersOutsideMutex;
// This thread's classes being laid out (GlobalScope::LayoutReads), and the enumerations whose enumerators a layout read (a
// member's `std::Array<i32, E::count>`, in a class template's instance too, whose member type records it in no unit): the
// GlobalScope's own set (Impl::enumsReadByLayouts, under membersOutsideMutex). Layouts are kept, codegen's and the evaluator's,
// so an edit of those enumerators is built from scratch.
inline thread_local int layoutsUnderWay = 0;
inline thread_local const EnumDecl* enumeratorsUnderWay = nullptr; // (this thread's, the innermost: GlobalScope::EnumeratorReads)
inline std::unordered_set<const void*>* enumsLaidOutSink = nullptr;

template<typename C>
inline Span<Decl*> membersRead(C* c)
{
  if (!recordingDependencies)
    return c->members;
  recordUse(USE_ClassMembers, c);
  if (!recordingInto && membersOutsideSink && recordingDependencies)
  {
    std::lock_guard lock(membersOutsideMutex);
    membersOutsideSink->insert(c);
  }
  return c->members;
}

// The data member that a designator names (Impl::designatedMember), and the anonymous structs and unions it is in, outermost
// first; member null for none.
struct DesignatedMember
{
  VariableDecl* member = nullptr;
  std::vector<ClassDecl*> in;
};

// Whether two members that a list names in class c are of one union, c or an anonymous one in it, which holds one of them.
inline bool ofOneUnion(const ClassDecl* c, const DesignatedMember& a, const DesignatedMember& b)
{
  for (size_t i = 0; i < a.in.size() && i < b.in.size() && a.in[i] == b.in[i]; ++i)
    c = a.in[i];
  return c->keyword == Kw::union_;
}

// An enumeration's enumerators read by position, not through a name (whether a switch names them all, count, isValid() and
// an enumerator's name of a value evaluated, enumerators(E), `using enum E;` in a function): recorded as a class's member list
// is (USE_ClassMembers), so that a compile server's edit of the enumerators finds what read them.
inline Span<Decl*> enumeratorsRead(EnumDecl* e)
{
  if (!recordingDependencies)
    return e->enumerators;
  recordUse(USE_ClassMembers, e);
  if ((!recordingInto && membersOutsideSink) || (layoutsUnderWay && enumsLaidOutSink))
  {
    std::lock_guard lock(membersOutsideMutex);
    if (!recordingInto && membersOutsideSink)
      membersOutsideSink->insert(e);
    if (layoutsUnderWay && enumsLaidOutSink)
      enumsLaidOutSink->insert(e);
  }
  return e->enumerators;
}

#include "Scope.hpp"

namespace resolver_detail
{
#include "LocalStack.hpp"
#include "TypePlace.hpp"

  enum class Found : uint8_t { No, Local, Member, Global, Dependent };

  struct Lookup
  {
    Found found = Found::No;
    Decl* decl = nullptr;
    Scope* scope = nullptr;                        // Scope opened by decl, if any.
    const std::vector<Entry>* overloads = nullptr; // All entries with that name in the scope where it was found.
    Scope* foundIn = nullptr;                      // Scope the name was found in.
    Decl* ambiguousWith = nullptr; // another entity the name equally names (through a using-directive): an error
    Scope* ambiguousIn = nullptr;  // set with ambiguousWith when two bases of a class have the name: the other base's scope
    Decl* absent = nullptr;        // not found: the name is a false `when` declaration's in foundIn (design.md 19)
    Scope* injectedOf = nullptr;   // a specialization's scope, whose own name (its injected class name) found decl, the template it
                                   // specializes: in its code, or in a class derived from it (bare, the name is that specialization)
    Scope* injectedAlso = nullptr; // another base's class of that template, whose injected class name the lookup found too: with
                                   // arguments the name is the template, bare it is ambiguous ([temp.local] 4)
    Scope* twiceIn = nullptr;      // a class two of whose bases reach the declaration in twiceOf, a scope that the instances of a
    Scope* twiceOf = nullptr;      // class template share: two of its instances (Box<i8>, Box<i16>) have two members of the name,
                                   // ambiguous ([class.member.lookup] 6), which the walker, knowing the bases' arguments, reports
    // Of a qualified name that found nothing: which of its names, before a `::`, is of two classes, enumerations or namespaces, two
    // bases' members or what two namespaces that using-directives name declare (`Both::Inner::LIMIT`, namesTwo; the walker says so).
    uint32_t twoAt = UINT32_MAX;
    // Of a qualified name, for the access checks: the scope its last name was looked up in (foundIn, or of a class deriving from
    // foundIn's), and whether a name before the last may be a member that the code may not name (Walker::noteNamesBefore).
    Scope* namedIn = nullptr;
    bool closedPart = false;
    // Of a qualified name in a template's code whose arguments are not known: a name before the last is a class that they decide, so
    // that decl is what the primary templates give (convertType asks the qualifier's type).
    bool openPart = false;
    // Of one that a template's parameter decides (Found::Dependent, decl the parameter): which of its names is the parameter, and whether
    // that is an alias of it, `Uses<T>::Mine::Unit` with `using Mine = T;`.
    bool parameterAlias = false;
    uint32_t parameterPart = 0;
  };

  // Template parameter -> type, for members seen through an instantiation like Vector<int>.
  struct Subst
  {
    struct Pair
    {
      Pair() = default;
      Pair(Decl* param, const Ty* type, const Ty* pack = nullptr) : param(param), type(type), pack(pack) {}
      bool operator==(const Pair&) const = default;
      const Ty* whole() const { return pack ? pack : type; }

      Decl* param;
      const Ty* type;
      // Of a pack expansion's pattern for one element of the packs that it expands, whose names there are that element (type): the
      // pack, which an expansion in the pattern expands ([temp.variadic] 5), `sizeof...` counts, and what is declared around the
      // pattern has (Impl::withPacksWhole). Null for any other argument.
      const Ty* pack;
    };
    const Ty* find(Decl* param) const
    {
      const Pair* p = pairOf(param);
      return p ? p->type : nullptr;
    }
    const Ty* findWhole(Decl* param) const
    {
      const Pair* p = pairOf(param);
      return p ? p->whole() : nullptr;
    }
    // Whether an argument is one element of a pack.
    bool ofElement() const { return std::any_of(pairs.begin(), pairs.end(), [](const Pair& p) { return p.pack; }); }
    const Pair* pairOf(const Decl* param) const
    {
      for (const Pair& p : pairs)
        if (p.param == param)
          return &p;
      // In an instance of a generic lambda, a lambda of its body is a copy, with template parameters of its own, and what stands
      // around a declaration there is read from the body as it is written (Impl::collectVisibleLocalAliases), whose parameter
      // stands for the copy's.
      if (param && ofLambda(param))
        for (const Pair& p : pairs)
          if (p.param && p.param->token == param->token && p.param->file == param->file && ofLambda(p.param))
            return &p;
      return nullptr;
    }
    static bool ofLambda(const Decl* param)
    {
      const Decl* of = param->kind == NodeKind::TemplateParamDecl ? static_cast<const TemplateParamDecl*>(param)->of : nullptr;
      return of && of->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(of)->isClosure;
    }
    bool empty() const { return pairs.empty(); }
    // The arguments of the code around, behind these, which hide those of their own parameters: in S<4>, `typename S<N - 1>::T`
    // binds N to 3 alone. (Until 2026-12-24 the hidden ones were kept too, 3 and 4, then 2, 3 and 4 for the next: no two
    // instances asked for one's member with the same arguments, so each had the whole chain below it computed again.)
    // own: the parameters of the template that these are the arguments of, some of which have none yet: what the code around has
    // for them is another use's of the template (Alias<N - 1>'s defaulted argument, named in the type of Alias<N>).
    void addAround(const Subst* around, Span<Decl*> own = {})
    {
      if (!around)
        return;
      for (const Pair& p : around->pairs)
        if (std::none_of(pairs.begin(), pairs.end(), [&](const Pair& mine) { return mine.param == p.param; }) &&
            std::find(own.begin(), own.end(), p.param) == own.end())
          pairs.push_back(p);
    }

    InlineVector<Pair, 4> pairs;
    // A pattern that cannot match its argument at all (`const T` given a function type), as
    // against one that deduces nothing from it: partial specialization matching fails on it.
    bool failed = false;
    // Deducing a partial specialization's pattern from a class template's argument ([temp.class.spec.match]), not a
    // call's parameter from its argument: a class argument is not deduced through its bases, which only a call's
    // parameter is ([temp.deduct.call] 4.3). The match compares the substituted pattern with the argument, so a base
    // never made one; searching them only took time, each base of a Tuple's chain for each pattern of each lookup of
    // TupleElement (OpenTTD's dispatch table: 46 s of checking, 2026-12-01).
    bool ofSpecialization = false;
    // Deducing the pattern of a pack expansion from one argument: the packs of which this binds an element, none of them whole.
    const std::vector<Decl*>* elementPacks = nullptr;
    // Making a pattern (Impl::asPattern): `typename Same<X>::Type` stays the member of a class that is named, which deduces nothing
    // ([temp.deduct.type] 5.1). It is not looked up in Same, where every `Same<X>` says what it is.
    bool keepsMembers = false;
    // Deducing a pattern: how many of the pairs, the first ones, were there before it (Impl::bind).
    uint32_t given = 0;
    bool wasGiven(const Decl* param) const
    {
      const Pair* p = pairOf(param);
      return p && p < pairs.begin() + given;
    }
  };
  // args as they are, the packs whole.
  inline Subst wholeSubst(const TemplateArgs& args)
  {
    Subst s;
    for (const auto& [param, type] : args.pairs)
      s.pairs.push_back({param, type});
    return s;
  }
  // The arguments of a query about one instantiation, as the resolver binds them: in what a lambda of a pack expansion's pattern declares
  // the packs of its element to that element, as the walk that declared it has them (Impl::templateArgs is the way back; not in a pattern
  // that code generation types for one element after another, whose walk is told of them: TemplateArgs::elementPattern).
  inline Subst toSubst(const TemplateArgs& args)
  {
    Subst s = wholeSubst(args);
    if (!args.elementPacks.empty() && !args.elementPattern)
      for (Subst::Pair& p : s.pairs)
        if (const Ty* element = args.argumentOf(p.param); element && element != p.type)
          p = {p.param, element, p.type};
    return s;
  }

  // The arguments written before each one of a template's, by their parameters, for a constant parameter whose type
  // names them (`u16 (*F)(const Tspec*)` of `template<typename Tspec, ...>`: GlobalScope::Impl::functionArgument); none
  // from a pack's on, whose elements shift the parameters.
  struct EarlierArguments
  {
    Subst before;
    bool aligned = true;

    const Subst* get() const { return aligned ? &before : nullptr; }

    // Those of params given args so far, one each in order (`args[k]` for `params[k]`), after those of the class around a
    // member template, whose parameters a constant parameter's type may name as well.
    static EarlierArguments of(Span<Decl*> params, Span<const Ty* const> args, const Subst* around = nullptr)
    {
      EarlierArguments e;
      if (around)
        e.before = *around;
      for (size_t k = 0; k < args.size() && k < params.size(); ++k)
        e.add(params[k], args[k]);
      return e;
    }

    void add(Decl* param, const Ty* argument)
    {
      aligned = aligned && param && param->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(param)->isPack && argument &&
                argument->kind != TyKind::Pack;
      if (aligned)
        before.pairs.push_back({param, argument});
    }
  };

  inline bool isAllCaps(std::string_view s)
  {
    if (s.size() < 2)
      return false;
    bool letter = false;
    for (char c : s)
    {
      if (c >= 'a' && c <= 'z')
        return false;
      if (c >= 'A' && c <= 'Z')
        letter = true;
    }
    return letter;
  }
}
using namespace resolver_detail;

struct GlobalScope::Impl
{
#include "GlobalScopeImpl.inl"
#include "Indexer.hpp"
#include "Lookup.hpp"
#include "AudienceLists.hpp"
#include "TypeOfAst.hpp"
#include "AccessChecker.hpp"
#include "Interpreter.hpp"
#include "Instantiation.hpp"
#include "AnswersUnderWay.hpp"
#include "OverloadResolution.hpp"
#include "Walker.hpp"
#include "InstanceTasks.hpp"
};
