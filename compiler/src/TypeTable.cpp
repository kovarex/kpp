#include "TypeTable.hpp"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{
  uint64_t mix(uint64_t h, uint64_t v)
  {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h;
  }

  uint64_t hashTy(const Ty& t)
  {
    uint64_t h = uint64_t(t.kind);
    h = mix(h, t.bits);
    h = mix(h, (t.isUnsigned << 0) | (t.isConst << 1) | (t.isVolatile << 2) | (t.variadic << 3) | (t.isExpansion << 4));
    h = mix(h, t.count);
    h = mix(h, uint64_t(t.value));
    h = mix(h, reinterpret_cast<uintptr_t>(t.inner));
    h = mix(h, reinterpret_cast<uintptr_t>(t.decl));
    h = mix(h, t.args.size());
    for (const Ty* a : t.args)
      h = mix(h, reinterpret_cast<uintptr_t>(a));
    return h;
  }

  bool sameTy(const Ty& a, const Ty& b)
  {
    if (a.kind != b.kind || a.bits != b.bits || a.isUnsigned != b.isUnsigned || a.isConst != b.isConst ||
        a.isVolatile != b.isVolatile || a.variadic != b.variadic || a.isExpansion != b.isExpansion || a.count != b.count ||
        a.value != b.value || a.inner != b.inner || a.decl != b.decl || a.args.size() != b.args.size())
      return false;
    for (size_t i = 0; i < a.args.size(); ++i)
      if (a.args[i] != b.args[i])
        return false;
    return true;
  }

  std::atomic<uint64_t> nextTableId{1};

  // A thread's cache of the types it interned (any table's: a slot names its table, and ids are
  // never reused), in front of the shards' locks. Every intern took its shard's lock, shared or
  // not, and at 32 threads a quarter of the resolve's work was spent waiting on those (the shared
  // acquire writes the lock's line; a new type's exclusive one stops its shard's readers). A type
  // is never changed or freed while its table lives, so a hit needs no lock.
  struct InternCache
  {
    static constexpr size_t slotCount = 1 << 14;
    struct Slot
    {
      uint64_t table = 0, hash = 0;
      const Ty* ty = nullptr;
    };
    std::unique_ptr<Slot[]> slots{new Slot[slotCount]};
  };
  thread_local InternCache internCache;

  // A type kept on the type it is made from (Ty::Derived), and keeping one: the table's own answer, made once, so
  // a thread that reads null makes it as before and every thread keeps the same.
  const Ty* known(const Ty*& slot) { return std::atomic_ref<const Ty*>(slot).load(std::memory_order_acquire); }
  const Ty* keep(const Ty*& slot, const Ty* made)
  {
    std::atomic_ref<const Ty*>(slot).store(made, std::memory_order_release);
    return made;
  }
}

struct TypeTable::Impl
{
  static constexpr uint32_t shardCount = 64;
  // A shard's types by their hash, found without a lock: open addressing, each slot set once, to the type's address with the top
  // bits of its hash above it (48 bits of address). A full table is replaced by one of twice the size that holds the same types;
  // the old one stays for the readers still in it. Until 2026-12-29 a reader-writer lock was taken for each type that the thread
  // had not asked for lately, and its counter, which each reader writes, went from core to core.
  struct Table
  {
    explicit Table(size_t size) : mask(size - 1), slots(new std::atomic<uint64_t>[size]())
    {
    }

    size_t mask;
    std::unique_ptr<std::atomic<uint64_t>[]> slots;
  };
  struct alignas(64) Shard
  {
    std::atomic<const Table*> table{nullptr};
    alignas(64) std::mutex mutex; // (the writers')
    std::vector<std::unique_ptr<Table>> tables; // the current one last
    std::vector<std::unique_ptr<Ty>> owned;
    std::vector<uint64_t> hashes; // (owned's)
    std::vector<std::unique_ptr<const Ty*[]>> argStorage;

    static uint64_t entry(const Ty* ty, uint64_t hash)
    {
      static_assert(sizeof(void*) == 8);
      return uint64_t(reinterpret_cast<uintptr_t>(ty)) | (hash >> 48) << 48;
    }
    const Ty* find(uint64_t hash, const Ty& t) const
    {
      const Table* in = this->table.load(std::memory_order_acquire);
      if (!in)
        return nullptr;
      for (size_t i = (hash / shardCount) & in->mask;; i = (i + 1) & in->mask)
      {
        const uint64_t e = in->slots[i].load(std::memory_order_acquire);
        if (!e)
          return nullptr;
        if (e >> 48 != hash >> 48)
          continue;
        const Ty* ty = reinterpret_cast<const Ty*>(uintptr_t(e & 0xFFFF'FFFF'FFFFull));
        if (sameTy(*ty, t))
          return ty;
      }
    }
    // (under mutex) The type and its hash were added last to owned and hashes.
    void place()
    {
      auto put = [](const Table& in, uint64_t hash, const Ty* ty)
      {
        size_t i = (hash / shardCount) & in.mask;
        while (in.slots[i].load(std::memory_order_relaxed))
          i = (i + 1) & in.mask;
        in.slots[i].store(entry(ty, hash), std::memory_order_release);
      };
      const Table* in = this->table.load(std::memory_order_relaxed);
      if (in && this->owned.size() * 3 <= (in->mask + 1) * 2)
      {
        put(*in, this->hashes.back(), this->owned.back().get());
        return;
      }
      auto bigger = std::make_unique<Table>(in ? (in->mask + 1) * 2 : 64);
      for (size_t i = 0; i < this->owned.size(); ++i)
        put(*bigger, this->hashes[i], this->owned[i].get());
      this->table.store(bigger.get(), std::memory_order_release);
      this->tables.push_back(std::move(bigger));
    }
  };

  const uint64_t id = nextTableId++;
  Shard shards[shardCount];
  std::atomic<size_t> count{0};
  std::mutex classInstancesMutex;
  std::vector<const Ty*> classInstances; // in the order they were made (classInstances())
  std::mutex lookedIntoMutex;
  std::vector<const Ty*> lookedInto; // (instancesLookedInto())
};

TypeTable::TypeTable() : impl(new Impl)
{
  Ty t{TyKind::Void};
  void_ = intern(t);
  t = Ty{TyKind::Bool};
  bool_ = intern(t);
  t = Ty{TyKind::Nullptr};
  nullptr_ = intern(t);
  t = Ty{TyKind::Unknown};
  unknown_ = intern(t);
  t.value = 1;
  refused_ = intern(t);
  t = Ty{TyKind::Auto};
  auto_ = intern(t);
  t.count = 1;
  decltypeAuto_ = intern(t);
  for (int isUnsigned = 0; isUnsigned < 2; ++isUnsigned)
    for (int i = 0; i < 4; ++i)
    {
      t = Ty{TyKind::Int};
      t.bits = uint8_t(8 << i);
      t.isUnsigned = isUnsigned != 0;
      ints_[isUnsigned][i] = intern(t);
    }
}

TypeTable::~TypeTable() { delete impl; }

const Ty* TypeTable::functionSet(uint32_t k)
{
  Ty t{TyKind::Unknown};
  t.count = k + 1;
  return intern(t);
}

const Ty* TypeTable::intern(const Ty& t)
{
  uint64_t h = hashTy(t);
  InternCache::Slot& slot = internCache.slots[(h >> 6) % InternCache::slotCount]; // (the shard is picked by the low bits)
  if (slot.ty && slot.table == impl->id && slot.hash == h && sameTy(*slot.ty, t))
    return slot.ty;
  auto found = [&](const Ty* ty)
  {
    slot = {impl->id, h, ty};
    return ty;
  };
  Impl::Shard& shard = impl->shards[h % Impl::shardCount];
  if (const Ty* ty = shard.find(h, t))
    return found(ty);
  std::lock_guard lock(shard.mutex);
  if (const Ty* ty = shard.find(h, t))
    return found(ty); // (another thread made it meanwhile)
  auto owned = std::make_unique<Ty>(t);
  owned->dependence = 0; // (t may be a copy of another type, changed; Ty::derived is never copied)
  owned->lookedInto = 0;
  owned->unknownIn = 0;
  owned->basesEnd = 0;
  owned->asksItself = 0;
  if (!t.args.empty())
  {
    // Copy the argument list so the caller's storage can be temporary.
    auto storage = std::make_unique<const Ty*[]>(t.args.size());
    for (size_t i = 0; i < t.args.size(); ++i)
      storage[i] = t.args[i];
    owned->args.data = storage.get();
    shard.argStorage.push_back(std::move(storage));
  }
  const Ty* result = owned.get();
  shard.owned.push_back(std::move(owned));
  shard.hashes.push_back(h);
  shard.place();
  ++impl->count;
  if (result->kind == TyKind::Class && !result->args.empty())
  {
    std::lock_guard instancesLock(impl->classInstancesMutex);
    impl->classInstances.push_back(result);
  }
  return found(result);
}

size_t TypeTable::size() const { return impl->count.load(); }

size_t TypeTable::sizeWithoutUnknown(unsigned threads) const
{
  // The shards counted on several threads, each with its own memo (a type's answer does not depend on which walk
  // asked first): on one thread the walk of the game's debug build took 0.12 s, every CPU but one idle, after the
  // resolve of each --verbose build.
  std::atomic<uint32_t> nextShard{0};
  std::atomic<size_t> total{0};
  auto worker = [&]
  {
    std::unordered_map<const Ty*, bool> memo;
    auto mentions = [&](auto& self, const Ty* t, int depth) -> bool
    {
      if (!t || depth > 64)
        return false;
      if (t->kind == TyKind::Unknown)
        return true;
      // (an unnamed class made in no file, the placeholder such an answer leaves as a default argument: `?@0`)
      if (t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(t->decl)->name.empty() &&
          !t->decl->file && t->decl->token == 0)
        return true;
      if (auto it = memo.find(t); it != memo.end())
        return it->second;
      bool found = self(self, t->inner, depth + 1);
      for (const Ty* a : t->args)
        found = found || self(self, a, depth + 1);
      memo.emplace(t, found);
      return found;
    };
    size_t n = 0;
    for (uint32_t i; (i = nextShard.fetch_add(1, std::memory_order_relaxed)) < Impl::shardCount;)
    {
      Impl::Shard& s = impl->shards[i];
      std::lock_guard lock(s.mutex);
      for (const std::unique_ptr<Ty>& t : s.owned)
        n += !mentions(mentions, t.get(), 0);
    }
    total.fetch_add(n, std::memory_order_relaxed);
  };
  std::vector<std::thread> pool;
  for (unsigned t = 1; t < std::min<unsigned>(threads, Impl::shardCount); ++t)
    pool.emplace_back(worker);
  worker();
  for (std::thread& t : pool)
    t.join();
  return total.load();
}

std::vector<const Ty*> TypeTable::classInstances(size_t from)
{
  std::lock_guard lock(impl->classInstancesMutex);
  return std::vector<const Ty*>(impl->classInstances.begin() + std::min(from, impl->classInstances.size()), impl->classInstances.end());
}

const Ty*& TypeTable::described()
{
  static thread_local const Ty* enumeration = nullptr;
  return enumeration;
}

bool& TypeTable::patternWhole()
{
  static thread_local bool whole = false;
  return whole;
}

bool& TypeTable::checkAlone()
{
  static thread_local bool alone = false;
  return alone;
}

bool TypeTable::lookIntoFirst(const Ty* t)
{
  if (!t->decl || !ofInstance(t))
  {
    std::atomic_ref<uint8_t>(t->lookedInto).store(2, std::memory_order_relaxed);
    return true;
  }
  const Ty* bare = unqualified(t);
  if (bare == described() || patternWhole() || checkAlone())
    return isLookedInto(bare);
  if (t != bare)
    std::atomic_ref<uint8_t>(t->lookedInto).store(1, std::memory_order_relaxed);
  if (std::atomic_ref<uint8_t>(bare->lookedInto).exchange(1, std::memory_order_relaxed))
    return true;
  std::lock_guard lock(impl->lookedIntoMutex);
  impl->lookedInto.push_back(bare);
  return true;
}

std::vector<const Ty*> TypeTable::instancesLookedInto(size_t from)
{
  std::lock_guard lock(impl->lookedIntoMutex);
  return std::vector<const Ty*>(impl->lookedInto.begin() + std::min(from, impl->lookedInto.size()), impl->lookedInto.end());
}

const Ty* TypeTable::intType(uint8_t bits, bool isUnsigned)
{
  switch (bits)
  {
    case 8: return ints_[isUnsigned][0];
    case 16: return ints_[isUnsigned][1];
    case 32: return ints_[isUnsigned][2];
    case 64: return ints_[isUnsigned][3];
    default: break;
  }
  Ty t{TyKind::Int};
  t.bits = bits;
  t.isUnsigned = isUnsigned;
  return intern(t);
}

const Ty* TypeTable::longType(bool isUnsigned)
{
  Ty t{TyKind::Int};
  t.bits = this->cLongBits;
  t.isUnsigned = isUnsigned;
  t.count = 1;
  return intern(t);
}

int TypeTable::integerRank(const Ty* t)
{
  if (!t || (t->kind != TyKind::Int && t->kind != TyKind::Char && t->kind != TyKind::Bool))
    return 0;
  if (t->kind == TyKind::Bool)
    return 1;
  if (t->isLong())
    return 5;
  return t->bits <= 8 ? 2 : t->bits <= 16 ? 3 : t->bits <= 32 ? 4 : 6;
}

const Ty* TypeTable::usualArithmetic(const Ty* a, const Ty* b)
{
  // An SSE vector with a scalar, or with a vector of its type: the vector, the scalar given to every lane, as clang's GCC
  // vectors have it (Emitter::vectorArithmetic builds it, interop/sse_vector_operators_lane_by_lane). As a float's or an
  // int's, `v * 2.0f` was a float, lane 0 times 2.
  if (a->kind == TyKind::Vector || b->kind == TyKind::Vector)
    return a->kind == TyKind::Vector ? a : b;
  if (a->kind == TyKind::Float || b->kind == TyKind::Float)
    return floatType(std::max<uint8_t>(a->kind == TyKind::Float ? a->bits : 0, b->kind == TyKind::Float ? b->bits : 0));
  if (a->kind != TyKind::Int || b->kind != TyKind::Int)
    return a->kind == TyKind::Int ? a : b;
  if (a == b)
    return a;
  if (a->isUnsigned == b->isUnsigned)
    return integerRank(a) >= integerRank(b) ? a : b;
  const Ty* u = a->isUnsigned ? a : b;
  const Ty* s = a->isUnsigned ? b : a;
  if (integerRank(u) >= integerRank(s))
    return u;
  if (s->bits > u->bits)
    return s; // the signed type holds every value of the unsigned one
  return s->isLong() ? longType(true) : intType(s->bits, true); // its unsigned counterpart
}

const Ty* TypeTable::charType(uint8_t bits, bool isUnsigned)
{
  Ty t{TyKind::Char};
  t.bits = bits;
  t.isUnsigned = isUnsigned;
  return intern(t);
}

const Ty* TypeTable::wcharType()
{
  Ty t{TyKind::Char};
  t.bits = this->cWcharBits;
  t.isUnsigned = this->cWcharUnsigned;
  t.count = 1;
  return intern(t);
}

const Ty* TypeTable::promoted(const Ty* t)
{
  switch (t->kind)
  {
    case TyKind::Bool: return intType(32);
    case TyKind::Char: return t->bits == 32 && t->isUnsigned ? intType(32, true) : intType(32); // ([conv.prom] 2)
    case TyKind::Int: return t->bits < 32 ? intType(32) : t;
    default: return t;
  }
}

const Ty* TypeTable::floatType(uint8_t bits)
{
  Ty t{TyKind::Float};
  t.bits = bits;
  return intern(t);
}

const Ty* TypeTable::pack(Span<const Ty*> elements)
{
  Ty t{TyKind::Pack};
  t.args = elements;
  return intern(t);
}

const Ty* TypeTable::expansion(const Ty* pattern)
{
  if (!pattern || pattern->kind == TyKind::Pack || pattern->isExpansion)
    return pattern;
  Ty copy = *pattern;
  copy.isExpansion = true;
  return intern(copy);
}

const Ty* TypeTable::patternOf(const Ty* t)
{
  if (!t || !t->isExpansion)
    return t;
  Ty copy = *t;
  copy.isExpansion = false;
  return intern(copy);
}

const Ty* TypeTable::element(Decl* pack, uint32_t index, uint32_t count)
{
  Ty t{TyKind::Param};
  t.decl = pack;
  t.count = index + 1;
  t.value = count;
  return intern(t);
}

const Ty* TypeTable::elements(Decl* pack, uint32_t count)
{
  std::vector<const Ty*> all;
  for (uint32_t i = 0; i < count; ++i)
    all.push_back(element(pack, i, count));
  return this->pack(Span<const Ty*>{all.data(), count});
}

const Ty* TypeTable::withParts(const Ty* t, const Ty* inner, Span<const Ty*> args)
{
  Ty copy = *t;
  copy.inner = inner;
  copy.args = args;
  return intern(copy);
}

// Type constructors distribute over packs: `const Args&...` with Args = (int, String) is the
// pack (const int&, const String&).
#define KPP_DISTRIBUTE(expr) \
  if (inner && inner->kind == TyKind::Pack) \
  { \
    std::vector<const Ty*> mapped; \
    for (const Ty* e : inner->args) \
    { \
      const Ty* inner = e; \
      mapped.push_back(expr); \
    } \
    return pack(Span<const Ty*>{mapped.data(), uint32_t(mapped.size())}); \
  }

const Ty* TypeTable::pointer(const Ty* inner)
{
  KPP_DISTRIBUTE(pointer(inner))
  if (!inner)
  {
    Ty t{TyKind::Pointer};
    return intern(t);
  }
  if (const Ty* made = known(inner->derived.pointer))
    return made;
  Ty t{TyKind::Pointer};
  t.inner = inner;
  return keep(inner->derived.pointer, intern(t));
}

const Ty* TypeTable::lref(const Ty* inner)
{
  KPP_DISTRIBUTE(lref(inner))
  if (inner->isReference())
    return inner->kind == TyKind::LRef ? inner : lref(inner->inner); // reference collapsing
  if (const Ty* made = known(inner->derived.lref))
    return made;
  Ty t{TyKind::LRef};
  t.inner = inner;
  return keep(inner->derived.lref, intern(t));
}

const Ty* TypeTable::rref(const Ty* inner)
{
  KPP_DISTRIBUTE(rref(inner))
  if (inner->isReference())
    return inner;
  if (const Ty* made = known(inner->derived.rref))
    return made;
  Ty t{TyKind::RRef};
  t.inner = inner;
  return keep(inner->derived.rref, intern(t));
}

const Ty* TypeTable::array(const Ty* element, uint32_t count, bool zeroBound)
{
  Ty t{TyKind::Array};
  t.inner = element;
  t.count = count;
  t.value = zeroBound && count == 0 ? 1 : 0;
  return intern(t);
}

const Ty* TypeTable::dependentArray(const Ty* element, Decl* boundParam)
{
  Ty t{TyKind::Array};
  t.inner = element;
  t.decl = boundParam;
  return intern(t);
}

const Ty* TypeTable::computedArray(const Ty* element, const Ty* bound)
{
  Ty t{TyKind::Array};
  t.inner = element;
  t.args = Span<const Ty*>{&bound, 1};
  return intern(t);
}

const Ty* TypeTable::vectorType(const Ty* element, uint32_t count)
{
  Ty t{TyKind::Vector};
  t.inner = element;
  t.count = count;
  return intern(t);
}

const Ty* TypeTable::function(const Ty* result, Span<const Ty*> params, bool variadic, bool cConvention, bool isNoexcept, Decl* noexceptParam, uint8_t memberQualifiers)
{
  Ty t{TyKind::Function};
  t.inner = result;
  t.args = params;
  t.variadic = variadic;
  t.count = (cConvention ? 1 : 0) | (isNoexcept ? 2 : 0) | (uint32_t(memberQualifiers) << 2);
  t.decl = noexceptParam;
  return intern(t);
}

const Ty* TypeTable::functionLike(const Ty* like, const Ty* result, Span<const Ty*> params)
{
  return function(result, params, like->variadic, like->isCConvention(), like->isNoexcept(), like->decl, like->memberQualifiers());
}

const Ty* TypeTable::withNoexcept(const Ty* t, bool isNoexcept)
{
  if (!t || t->kind != TyKind::Function || (t->isNoexcept() == isNoexcept && !t->decl))
    return t;
  return function(t->inner, t->args, t->variadic, t->isCConvention(), isNoexcept, nullptr, t->memberQualifiers());
}

const Ty* TypeTable::withMemberQualifiers(const Ty* t, uint8_t memberQualifiers)
{
  if (!t || t->kind != TyKind::Function || t->memberQualifiers() == memberQualifiers)
    return t;
  return function(t->inner, t->args, t->variadic, t->isCConvention(), t->isNoexcept(), t->decl, memberQualifiers);
}

const Ty* TypeTable::classType(Decl* decl, Span<const Ty*> args)
{
  Ty t{TyKind::Class};
  t.decl = decl;
  t.args = args;
  return intern(t);
}

const Ty* TypeTable::braceList(Decl* initializerList, const Ty* element, Span<const Ty*> elements, Span<uint32_t> designators)
{
  Ty t{TyKind::Class};
  t.decl = initializerList;
  t.args = Span<const Ty*>{&element, 1};
  t.count = 1;
  t.inner = elements.empty() ? nullptr : pack(elements);
  if (!designators.empty())
  {
    // (an interned pack, so that two lists naming the same members are one type)
    std::vector<const Ty*> names;
    for (uint32_t d : designators)
      names.push_back(valueType(nullptr, d == UINT32_MAX ? -1 : int64_t(d)));
    t.value = int64_t(reinterpret_cast<intptr_t>(pack(Span<const Ty*>{names.data(), uint32_t(names.size())})));
  }
  return intern(t);
}

const Ty* TypeTable::designatorsOf(const Ty* list)
{
  return list && list->isBraceList() && list->value ? reinterpret_cast<const Ty*>(intptr_t(list->value)) : nullptr;
}

const Ty* TypeTable::emptyBraceList(Decl* initializerList)
{
  Ty t{TyKind::Class};
  t.decl = initializerList;
  const Ty* element = unknown_;
  t.args = Span<const Ty*>{&element, 1};
  t.count = 1;
  t.inner = pack({});
  return intern(t);
}

const Ty* TypeTable::enumType(Decl* decl, Span<const Ty*> args)
{
  Ty t{TyKind::Enum};
  t.decl = decl;
  t.args = args;
  return intern(t);
}

const Ty* TypeTable::valueType(const Ty* of, int64_t value)
{
  Ty t{TyKind::Value};
  t.inner = of;
  t.value = value;
  return intern(t);
}

int64_t TypeTable::floatBits(double value, uint8_t bits)
{
  if (bits == 32)
  {
    float f = float(value);
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return int64_t(u);
  }
  uint64_t u;
  memcpy(&u, &value, sizeof u);
  return int64_t(u);
}

double TypeTable::floatOfBits(int64_t raw, uint8_t bits)
{
  if (bits == 32)
  {
    uint32_t u = uint32_t(raw);
    float f;
    memcpy(&f, &u, sizeof f);
    return double(f);
  }
  uint64_t u = uint64_t(raw);
  double d;
  memcpy(&d, &u, sizeof d);
  return d;
}

const Ty* TypeTable::functionValue(const Ty* of, Decl* function, const Ty* instance, Span<const Ty*> own)
{
  Ty t{TyKind::Value};
  t.inner = of;
  t.decl = function;
  std::vector<const Ty*> args;
  if (instance)
    args.push_back(instance);
  args.insert(args.end(), own.begin(), own.end());
  t.args = Span<const Ty*>{args.data(), uint32_t(args.size())};
  t.count = (instance ? 2u : 0u) | (own.empty() ? 0u : 4u);
  return intern(t);
}

const Ty* TypeTable::objectValue(const Ty* of, Span<const Ty*> parts)
{
  Ty t{TyKind::Value};
  t.inner = of;
  t.args = parts;
  t.count = 1;
  return intern(t);
}

const Ty* TypeTable::member(const Ty* memberType, Decl* decl, const Ty* cls)
{
  Ty t{TyKind::Member};
  t.inner = memberType;
  t.decl = decl;
  const Ty* args[1] = {cls};
  if (cls)
    t.args = Span<const Ty*>{args, 1};
  return intern(t);
}

const Ty* TypeTable::param(Decl* decl)
{
  Ty t{TyKind::Param};
  t.decl = decl;
  t.isExpansion = decl && decl->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(decl)->isPack;
  return intern(t);
}

const Ty* TypeTable::param(Decl* decl, Span<const Ty*> args)
{
  Ty t{TyKind::Param};
  t.decl = decl;
  t.args = args;
  return intern(t);
}

const Ty* TypeTable::dependentMember(const Ty* of, uint32_t symbol)
{
  Ty t{TyKind::DependentMember};
  t.inner = of;
  t.value = symbol;
  return intern(t);
}

const Ty* TypeTable::dependentMember(const Ty* of, uint32_t symbol, Span<const Ty*> args)
{
  Ty t{TyKind::DependentMember};
  t.inner = of;
  t.value = symbol;
  t.args = args;
  t.count = 2;
  return intern(t);
}

const Ty* TypeTable::memberTemplate(const Ty* of, uint32_t symbol)
{
  Ty t{TyKind::DependentMember};
  t.inner = of;
  t.value = symbol;
  t.count = 3;
  return intern(t);
}

const Ty* TypeTable::dependentTrait(const Ty* of, uint32_t symbol)
{
  Ty t{TyKind::DependentMember};
  t.inner = of;
  t.value = symbol;
  t.count = 1;
  return intern(t);
}

const Ty* TypeTable::lambda(const Ty* result, Span<const Ty*> params, Decl* closure, int64_t instance, uint32_t element, bool unbound)
{
  Ty t{TyKind::Lambda};
  t.inner = result;
  t.args = params;
  t.decl = closure;
  t.value = instance;
  t.count = element;
  t.variadic = unbound;
  return intern(t);
}

const Ty* TypeTable::memberPointer(const Ty* member, const Ty* cls)
{
  // `auto C::*... members` with C = (A, B) and the member types (int, double): the pack
  // (int A::*, double B::*), the two packs in step (a pack and a single type: the single one
  // with each element).
  bool memberPack = member && member->kind == TyKind::Pack, classPack = cls && cls->kind == TyKind::Pack;
  if (memberPack || classPack)
  {
    size_t n = memberPack ? member->args.size() : cls->args.size();
    if (memberPack && classPack && cls->args.size() != n)
      return unknown();
    std::vector<const Ty*> mapped;
    for (size_t i = 0; i < n; ++i)
      mapped.push_back(memberPointer(memberPack ? member->args[i] : member, classPack ? cls->args[i] : cls));
    return pack(Span<const Ty*>{mapped.data(), uint32_t(mapped.size())});
  }
  if (cls)
    cls = unqualified(cls); // (`i32 C::*` with C = const Item names the class Item: one type with `i32 Item::*`)
  Ty t{TyKind::MemberPointer};
  t.inner = member;
  t.decl = cls && cls->kind == TyKind::Class ? cls->decl : nullptr;
  const Ty* args[1] = {cls};
  if (cls)
    t.args = Span<const Ty*>{args, 1};
  return intern(t);
}

const Ty* TypeTable::qualified(const Ty* t, bool isConst, bool isVolatile)
{
  if (!t || (!isConst && !isVolatile) || t->isReference() || t->kind == TyKind::Function)
    return t;
  if (t->kind == TyKind::Pack)
  {
    std::vector<const Ty*> mapped;
    for (const Ty* e : t->args)
      mapped.push_back(qualified(e, isConst, isVolatile));
    return pack(Span<const Ty*>{mapped.data(), uint32_t(mapped.size())});
  }
  if (t->kind == TyKind::Array) // (the elements' qualifiers; an array whose bound is a parameter keeps it: `const T` of T = U[N])
    return arrayLike(t, qualified(t->inner, isConst, isVolatile));
  if ((t->isConst || !isConst) && (t->isVolatile || !isVolatile))
    return t; // (as qualified as asked already)
  const bool constAlone = isConst && !isVolatile; // (the one kept on t)
  if (constAlone)
    if (const Ty* made = known(t->derived.constQualified))
      return made;
  Ty copy = *t;
  copy.isConst |= isConst;
  copy.isVolatile |= isVolatile;
  return constAlone ? keep(t->derived.constQualified, intern(copy)) : intern(copy);
}

bool TypeTable::qualificationConverts(const Ty* from, const Ty* to)
{
  if (!from || !to || from == to || from->kind != TyKind::Pointer || to->kind != TyKind::Pointer)
    return false;
  auto element = [](const Ty* t) {
    while (t->kind == TyKind::Array && t->inner)
      t = t->inner;
    return t;
  };
  auto bare = [&](const Ty* t) {
    std::vector<const Ty*> levels;
    for (; t->kind == TyKind::Array && t->inner; t = t->inner)
      levels.push_back(t);
    t = unqualified(t);
    for (size_t i = levels.size(); i-- > 0;)
      t = arrayLike(levels[i], t);
    return t;
  };
  bool constAbove = true;
  for (const Ty *a = from->inner, *b = to->inner; a && b;)
  {
    const Ty* ea = element(a);
    const Ty* eb = element(b);
    if ((ea->isConst && !eb->isConst) || (ea->isVolatile && !eb->isVolatile))
      return false;
    if ((ea->isConst != eb->isConst || ea->isVolatile != eb->isVolatile) && !constAbove)
      return false;
    const Ty* ua = bare(a);
    const Ty* ub = bare(b);
    if (ua == ub)
      return true;
    constAbove = constAbove && eb->isConst;
    if ((ua->kind == TyKind::Pointer && ub->kind == TyKind::Pointer) ||
        (ua->kind == TyKind::MemberPointer && ub->kind == TyKind::MemberPointer && !ua->args.empty() && !ub->args.empty() && ua->args[0] == ub->args[0]))
    {
      a = ua->inner;
      b = ub->inner;
    }
    else if (ua->kind == TyKind::Array && ub->kind == TyKind::Array && !ua->decl && !ub->decl &&
             ((ua->count == ub->count && ua->isZeroBound() == ub->isZeroBound()) || ub->isUnboundedArray() || ua->computedBound() || ub->computedBound()))
    {
      a = a->inner;
      b = b->inner;
    }
    else
      return false;
  }
  return false;
}

bool TypeTable::similar(const Ty* a, const Ty* b)
{
  for (int depth = 0; depth < 16 && a && b; ++depth)
  {
    a = unqualified(a);
    b = unqualified(b);
    if (a == b)
      return true;
    const bool pointers = a->kind == TyKind::Pointer && b->kind == TyKind::Pointer;
    const bool members = a->kind == TyKind::MemberPointer && b->kind == TyKind::MemberPointer && !a->args.empty() && !b->args.empty() && a->args[0] == b->args[0];
    const bool arrays = a->kind == TyKind::Array && b->kind == TyKind::Array && (a->count == b->count || !a->count || !b->count);
    if (!pointers && !members && !arrays)
      return false;
    a = a->inner;
    b = b->inner;
  }
  return false;
}

bool TypeTable::referenceCompatible(const Ty* from, const Ty* to)
{
  const Ty* a = pointer(from);
  const Ty* b = pointer(to);
  return a == b || qualificationConverts(a, b);
}

const Ty* TypeTable::unqualified(const Ty* t)
{
  if (!t || (!t->isConst && !t->isVolatile))
    return t;
  if (const Ty* made = known(t->derived.unqualified))
    return made;
  Ty copy = *t;
  copy.isConst = false;
  copy.isVolatile = false;
  return keep(t->derived.unqualified, intern(copy));
}

const Ty* TypeTable::decay(const Ty* t)
{
  if (!t)
    return t;
  t = stripRef(t);
  if (t->kind == TyKind::Array)
    return pointer(t->inner);
  if (t->kind == TyKind::Function)
    return pointer(t);
  return unqualified(t);
}

const Ty* TypeTable::typedUnionValueType(const Ty* t)
{
  if (!t)
    return t;
  t = unqualified(stripRef(t));
  return t->kind == TyKind::Function ? pointer(t) : t;
}

namespace
{
  // The template parameters a lambda binds itself (written, or invented for its `auto`
  // parameters): a lambda type that mentions only those is not dependent; its call operator is a
  // template, instantiated per call.
  struct BoundParams
  {
    bool contains(Decl* d) const
    {
      for (const BoundParams* b = this; b; b = b->outer)
      {
        if (!d && b->ofClosure)
          return true;
        for (Decl* p : b->params)
          if (p == d)
            return true;
      }
      return false;
    }

    Span<Decl*> params;
    const BoundParams* outer;
    // A lambda's own: a part of its type that only the arguments of a call tell (GlobalScope::Impl::asPattern) is its as well.
    bool ofClosure = false;
  };

  bool dependentWalk(const Ty* t, const BoundParams* bound);

  // The answer with no parameter bound is kept in the type, which never changes: until 2026-12-01 each question walked the
  // whole type, and asked of a tuple of 27 function pointers, OpenTTD's network command callbacks, at every match of
  // its elements' specializations, that walk was 44% of OpenTTD's check. A type no parameter makes dependent is not
  // dependent with some bound either.
  bool dependent(const Ty* t, const BoundParams* bound)
  {
    if (!t)
      return false;
    std::atomic_ref<uint8_t> kept(t->dependence);
    uint8_t known = kept.load(std::memory_order_relaxed);
    if (known == 1 || (known == 2 && !bound))
      return known == 2;
    bool result = dependentWalk(t, bound);
    if (!bound)
      kept.store(result ? 2 : 1, std::memory_order_relaxed);
    return result;
  }

  bool dependentWalk(const Ty* t, const BoundParams* bound)
  {
    switch (t->kind)
    {
      case TyKind::Param: return !(bound && bound->contains(t->decl));
      case TyKind::Auto: return true;
      // (`[]<typename U>(List<U> list, typename List<U>::Item item) { ... }` is of a type that depends on nothing around the lambda:
      // until 2026-12-24 a variable that held it was code generation's "a local of unknown type")
      case TyKind::DependentMember:
        return !bound || !dependent(t->inner, nullptr) || dependent(t->inner, bound) ||
               std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return dependent(a, bound); });
      case TyKind::Array:
        if (t->decl && !(bound && bound->contains(t->decl)))
          return true; // `T[N]` with N a parameter
        return dependent(t->inner, bound) || (t->computedBound() && dependent(t->computedBound(), bound));
      case TyKind::Pointer: case TyKind::LRef: case TyKind::RRef:
        return dependent(t->inner, bound);
      case TyKind::Value:
        return dependent(t->inner, bound) ||
               (t->decl && std::any_of(t->args.begin(), t->args.end(), [&](const Ty* a) { return dependent(a, bound); }));
      case TyKind::MemberPointer:
        return dependent(t->inner, bound) || (!t->args.empty() && dependent(t->args[0], bound));
      case TyKind::Lambda:
      {
        // A lambda written in a template's body, or in a generic lambda's, where the parameters are bound to nothing, whatever its own
        // parameters and result are: as a class declared there ([temp.dep.type] 9), it may capture an object of a parameter's type.
        // Until 2026-12-30 it was dependent only where those name a parameter: `std::Vector<decltype(f)>` of `auto f = [value](i32 n) {
        // return twice(n); };`, value a T, was an error, "the requires clause of truncate cannot be evaluated for T = __lambda_...", and
        // so was a call of a function whose constraint asks for its size or a trait (spec templates/
        // lambda_that_captures_a_template_s_object_is_dependent).
        if (t->isUnboundClosure())
          return true;
        BoundParams own{Span<Decl*>{}, bound, true};
        if (t->decl && t->decl->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(t->decl)->lambda)
          own.params = static_cast<ClassDecl*>(t->decl)->lambda->templateParams;
        if (dependent(t->inner, &own))
          return true;
        for (const Ty* a : t->args)
          if (dependent(a, &own))
            return true;
        return false;
      }
      case TyKind::Function: case TyKind::Class: case TyKind::Enum: case TyKind::Pack: case TyKind::Member:
        if (t->kind == TyKind::Function && t->decl)
          return true; // `noexcept(N)`
        // A class that the body of a template declares as written (a function template's, a member function's of a class template, defined
        // in the class or out of it), as in C++ ([temp.dep.type] 9). Until 2026-11-29 it was not: the walk of the template took
        // `Array<Local>` for an instance, walked its members, and a requires clause given Local could not be evaluated (Unreal's
        // GenerateClusterCenters, whose FClusterMovedHereToMakeCompile holds a TVector<T>: DestructItems' clause). So is one that a generic
        // lambda or the body of a `for constexpr` declares, as written, wherever these are. (Until 2026-12-24 the loop's was not:
        // `std::Vector<Local>` in such a body had that error.)
        if (t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && TypeTable::declaredInTemplateBody(t->decl))
          return true;
        if (dependent(t->inner, bound))
          return true;
        for (const Ty* a : t->args)
          if (dependent(a, bound))
            return true;
        return false;
      default:
        return false;
    }
  }
}

bool TypeTable::isDependent(const Ty* t) const { return dependent(t, nullptr); }

bool TypeTable::declaredInTemplateBody(const Decl* d)
{
  if ((d->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d)->patterns > 0) ||
      (d->kind == NodeKind::EnumDecl && static_cast<const EnumDecl*>(d)->patterns > 0))
    return true;
  bool inFunction = false;
  for (const Decl* p = d->parent; p; p = p->parent)
  {
    if (p->kind == NodeKind::FunctionDecl)
    {
      if (p->attributes & ATTR_InstanceCopy)
        return false;
      inFunction = true;
    }
    else if (p->kind == NodeKind::NamespaceDecl)
      return false; // (no template encloses a namespace)
    if (inFunction && !p->templateParams.empty())
      return true;
  }
  return false;
}

bool TypeTable::isDependentBeside(const Ty* t, Span<Decl*> bound) const
{
  BoundParams own{bound, nullptr};
  return dependent(t, &own);
}

// Until 2026-11-08 `V<>::v()` was "V::v of the class template V without its argument Ts", until 2026-12-22 `V<>::In::v()`, of a
// class nested in it, called a function that nothing defined, and until 2026-12-23 a class deriving from Row<i8> derived from
// Row<> too, silently.
bool TypeTable::ofInstance(const Ty* t)
{
  if (!t || !t->args.empty())
    return t != nullptr;
  const Span<Decl*> params = instanceParamsOf(t->decl);
  return !params.empty() && std::all_of(params.begin(), params.end(), [](Decl* p) { return static_cast<TemplateParamDecl*>(p)->isPack; });
}

std::string TypeTable::namespaceName(const Decl* ns, const SymbolTable& symbols)
{
  auto* n = static_cast<const NamespaceDecl*>(ns);
  if (n->name == UINT32_MAX)
    return {};
  if (n->nested.parts.size() <= 1)
    return std::string(symbols.name(n->name));
  // (until 2026-11-22 the first part alone: `UE::Core::Private::Helper` and `UE::Net::Private::Helper` were both
  // `UE::Helper`, one IR symbol, which clang refused in one module and the linker could merge across two)
  std::string out;
  for (const NamePart& part : n->nested.parts)
    out += (out.empty() ? "" : "::") + std::string(symbols.name(part.symbol));
  return out;
}

std::string TypeTable::enclosingSourcePath(const Decl* d, const SymbolTable& symbols, std::string& why)
{
  std::string path;
  for (const Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::NamespaceDecl)
    {
      if (static_cast<const NamespaceDecl*>(p)->name != UINT32_MAX)
        path = namespaceName(p, symbols) + "::" + path;
    }
    else if (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
    {
      if (p->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(p)->templateParams.empty())
      {
        why = "a type declared in a class template";
        return {};
      }
      const QualifiedName& outer = p->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(p)->name : static_cast<const EnumDecl*>(p)->name;
      if (outer.empty() || outer.last().symbol == UINT32_MAX)
      {
        why = "a type declared in an unnamed class";
        return {};
      }
      path = std::string(symbols.name(outer.last().symbol)) + "::" + path;
    }
    else if (p->kind == NodeKind::FunctionDecl)
    {
      why = "a type local to a function";
      return {};
    }
  return path;
}

std::string TypeTable::sourceName(const Ty* t, const SymbolTable& symbols, std::string& why, const std::function<std::string(const Ty*)>& aliasOf) const
{
  if (!t || !why.empty())
    return {};
  std::string prefix = std::string(t->isConst ? "const " : "") + (t->isVolatile ? "volatile " : "");
  auto declPath = [&](Decl* d) -> std::string
  {
    const QualifiedName* name = d && d->kind == NodeKind::ClassDecl ? &static_cast<ClassDecl*>(d)->name
                              : d && d->kind == NodeKind::EnumDecl  ? &static_cast<EnumDecl*>(d)->name
                                                                    : nullptr;
    if (!name || name->empty() || name->last().symbol == UINT32_MAX)
    {
      why = "an unnamed class";
      return {};
    }
    std::string own(symbols.name(name->last().symbol));
    if (!alternativeStructShown(d, own).empty())
    {
      why = "an anonymous struct alternative";
      return {};
    }
    if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->lambda)
    {
      why = "a lambda's closure";
      return {};
    }
    std::string path = enclosingSourcePath(d, symbols, why);
    return why.empty() ? path + own : std::string();
  };
  switch (t->kind)
  {
    case TyKind::Void: return prefix + "void";
    case TyKind::Bool: return prefix + "bool";
    case TyKind::Char: return prefix + (t->isWchar() ? "wchar_t" : t->bits == 8 ? (t->isUnsigned ? "char8_t" : "char") : t->bits == 16 ? "char16_t" : "char32_t");
    case TyKind::Int:
      if (t->isLong())
        return prefix + (t->isUnsigned ? "unsigned long" : "long");
      return prefix + (t->isUnsigned ? "u" : "i") + std::to_string(t->bits);
    case TyKind::Float: return prefix + (t->bits == 32 ? "f32" : "f64");
    case TyKind::Pointer:
    {
      std::string inner = sourceName(t->inner, symbols, why, aliasOf);
      return why.empty() ? inner + "*" + (t->isConst ? " const" : "") + (t->isVolatile ? " volatile" : "") : std::string();
    }
    case TyKind::LRef: case TyKind::RRef:
    {
      std::string inner = sourceName(t->inner, symbols, why, aliasOf);
      return why.empty() ? inner + (t->kind == TyKind::LRef ? "&" : "&&") : std::string();
    }
    case TyKind::Array:
    {
      std::string bounds;
      const Ty* a = t;
      for (; a && a->kind == TyKind::Array; a = a->inner)
      {
        if (a->decl || (!a->count && !a->isZeroBound()))
        {
          why = "an array of no known bound";
          return {};
        }
        bounds += "[" + std::to_string(a->count) + "]";
      }
      std::string inner = sourceName(a, symbols, why, aliasOf);
      return why.empty() ? prefix + inner + bounds : std::string();
    }
    case TyKind::Class: case TyKind::Enum:
    {
      if (aliasOf && !t->args.empty())
        if (std::string alias = aliasOf(t); !alias.empty())
          return prefix + alias; // `EntityID`, the one alias of ID<EntityPrototype> (design.md 8.3)
      std::string s = declPath(t->decl);
      if (!why.empty())
        return {};
      if (!t->args.empty())
      {
        s += "<";
        for (size_t i = 0; i < t->args.size(); ++i)
        {
          const Ty* a = t->args[i];
          std::string arg;
          if (a && a->kind == TyKind::Value && !a->isObjectValue() && !a->decl && !(a->inner && a->inner->kind == TyKind::Float))
            arg = a->inner && a->inner->kind == TyKind::Bool ? (a->value ? "true" : "false") : std::to_string(a->value);
          else if (a && a->kind == TyKind::Value)
          {
            why = "a class template's instance with an argument that is no type and no integer";
            return {};
          }
          else if (a && a->kind == TyKind::Pack)
          {
            for (size_t j = 0; j < a->args.size(); ++j)
              arg += (j ? ", " : "") + sourceName(a->args[j], symbols, why, aliasOf);
          }
          else
            arg = sourceName(a, symbols, why, aliasOf);
          if (!why.empty())
            return {};
          if (!(a && a->kind == TyKind::Pack && a->args.empty()))
            s += (s.back() == '<' ? "" : ", ") + arg;
        }
        s += ">";
      }
      return prefix + s;
    }
    case TyKind::Nullptr: return prefix + "decltype(nullptr)";
    default:
      why = t->kind == TyKind::Lambda ? "a lambda's closure" : t->kind == TyKind::Function ? "a function type" : "a type kpp has no name for here";
      return {};
  }
}

std::string TypeTable::toString(const Ty* t, const SymbolTable* symbols, bool qualified) const
{
  if (!t)
    return "<null>";
  std::string s;
  // `T^` (design.md "T^"): the standard library's UniquePtr<T> with its default deleter, printed as
  // it is written short (errors, the language server's hover). Not in a qualified name (the IR's,
  // debug info's), which stays UniquePtr<T, DefaultDelete<T>>.
  const Ty* owned = nullptr;
  if (!qualified && symbols && t->kind == TyKind::Class && t->decl && t->decl->kind == NodeKind::ClassDecl && t->decl->file &&
      t->decl->file->isLibrary && !t->args.empty() && t->args.size() <= 2)
  {
    const QualifiedName& name = static_cast<ClassDecl*>(t->decl)->name;
    auto named = [&](const Decl* d, std::string_view want)
    {
      const QualifiedName& n = static_cast<const ClassDecl*>(d)->name;
      return !n.empty() && n.last().symbol != UINT32_MAX && symbols->name(n.last().symbol) == want;
    };
    const Ty* deleter = t->args.size() == 2 ? t->args[1] : nullptr;
    if (!name.empty() && named(t->decl, "UniquePtr") &&
        (!deleter || (deleter->kind == TyKind::Class && deleter->decl && deleter->decl->kind == NodeKind::ClassDecl &&
                      deleter->decl->file == t->decl->file && named(deleter->decl, "DefaultDelete") && deleter->args.size() == 1 &&
                      deleter->args[0] == t->args[0] && !deleter->isConst && !deleter->isVolatile)))
      owned = t->args[0];
  }
  // A const pointer has its qualifiers after the `*` (`Widget* const`): before it they read as the
  // pointee's, and `const Widget**` and `Widget* const*` printed alike, one IR name for two
  // classes (ReverseIterator's methods were emitted for whichever of the two came first). An owner
  // the same (`Item^ const`, a const owner; `const Item^` owns a const Item).
  bool qualifiersAfter = t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer || owned;
  if (t->isConst && !qualifiersAfter)
    s += "const ";
  if (t->isVolatile && !qualifiersAfter)
    s += "volatile ";
  auto ownName = [&](Decl* d) -> std::string
  {
    if (!d || !symbols)
      return "?";
    const QualifiedName* name = nullptr;
    if (d->kind == NodeKind::ClassDecl)
      name = &static_cast<ClassDecl*>(d)->name;
    else if (d->kind == NodeKind::EnumDecl)
      name = &static_cast<EnumDecl*>(d)->name;
    else if (d->kind == NodeKind::FunctionDecl)
      name = &static_cast<FunctionDecl*>(d)->name; // a function as a template argument
    else if (d->kind == NodeKind::VariableDecl)
      name = &static_cast<VariableDecl*>(d)->name; // a data member as one (`readField<&Pos::x>`: never "?", which made it Pos::y's instance too)
    else if (d->kind == NodeKind::TemplateParamDecl)
    {
      if (const size_t place = ParameterPlaces::of(d))
        return "#" + std::to_string(place);
      uint32_t n = static_cast<TemplateParamDecl*>(d)->name;
      return n == UINT32_MAX ? "T" : std::string(symbols->name(n));
    }
    else if (d->kind == NodeKind::UsingAliasDecl) // an alias template given to a template template parameter
      return static_cast<UsingAliasDecl*>(d)->name == UINT32_MAX ? "?" : std::string(symbols->name(static_cast<UsingAliasDecl*>(d)->name));
    if (!name || name->empty() || name->last().symbol == UINT32_MAX)
      return "?";
    std::string_view own = symbols->name(name->last().symbol);
    if (std::string_view shown = alternativeStructShown(d, own); !shown.empty())
    {
      // An anonymous struct alternative: the alternative's name, after the union's outside a qualified name.
      const QualifiedName& u = static_cast<ClassDecl*>(d->parent)->name;
      return qualified || u.empty() || u.last().symbol == UINT32_MAX ? std::string(shown) : std::string(symbols->name(u.last().symbol)) + "::" + std::string(shown);
    }
    return std::string(own);
  };
  // Which element of a `for constexpr` a class's copy of the body is for: each element's is a type of its own.
  auto elementOf = [](Decl* d) -> std::string { return d->elementMark ? "#e" + std::to_string(d->elementMark) : std::string(); };
  // A specialisation's mark in the path of what is declared in it, as its own name has it (the class case below): Box<T*>'s
  // Inner is not Box<T>'s, nor is Box<f32>'s Box<f64>'s. Until 2026-12-02 their names were one, "Box::Inner<int32>" for the
  // Inner of Box<int32> and of Box<int32*>, "Box::Inner" for those of two explicit specialisations, so that one instance of a
  // template over them (`std::Vector<Box<int32*>::Inner>`), and one member function of the classes, served both, silently.
  auto specialisationOf = [](Decl* p) -> std::string
  {
    if (p->kind != NodeKind::ClassDecl || !(p->flags & DF_Specialization))
      return std::string();
    if (DebuggerSpelling::current) // (a debugger's: the arguments, where the specialisation names them all)
      if (std::string written = DebuggerSpelling::current->specialisationWritten(p); !written.empty())
        return written;
    return "/spec" + numberInFile(p);
  };
  // name, with the namespaces, classes and functions around d before it; local: d is in a function's body.
  auto withPath = [&](Decl* d, std::string name, bool& local) -> std::string
  {
    for (Decl* p = d->parent; p; p = p->parent)
      if (p->kind == NodeKind::NamespaceDecl && symbols && static_cast<NamespaceDecl*>(p)->name != UINT32_MAX)
        name = namespaceName(p, *symbols) + "::" + name;
      else if (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
        name = ownName(p) + elementOf(p) + specialisationOf(p) + "::" + name;
      else if (p->kind == NodeKind::FunctionDecl)
      {
        std::string function = ownName(p);
        if (uint64_t mark = static_cast<FunctionDecl*>(p)->instanceMark)
        {
          char buf[24];
          snprintf(buf, sizeof buf, "#%llx", (unsigned long long)mark); // the instantiation it is local to
          function += buf;
        }
        name = function + "::" + name;
        local = true;
      }
    return name;
  };
  // A class or enum with the namespaces and classes around it (qualified), and a class declared
  // in a function with its number in its file, since its path alone may not be unique.
  auto declName = [&](Decl* d) -> std::string
  {
    std::string name = ownName(d);
    if (!qualified && d && symbols && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) && d->file && d->file->isLibrary &&
        d->file->libraryScope != UINT32_MAX)
    {
      // The standard library's class in a message: std::Map, std::filesystem::path (kovarex, 2026-11-09), a program's own
      // Map beside it. (A class nested in a class keeps its bare name, as every class's does here.)
      std::string spaces;
      const Decl* p = d->parent;
      for (; p && p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->name != UINT32_MAX; p = p->parent)
        spaces = namespaceName(p, *symbols) + "::" + spaces;
      return !p && !spaces.empty() ? spaces + name : name;
    }
    if (!qualified || !d || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl && d->kind != NodeKind::UsingAliasDecl))
      return name;
    bool local = name == "?"; // an anonymous class is told apart by where it is declared too
    name = withPath(d, name + elementOf(d), local);
    // Its number in its file, not its place, which a line added above it would change while a compile
    // server keeps the code that names it (`f::Local@6c1f0e2a_3`, ClassDecl::number). (Not a lambda's closure,
    // whose name is its file's tag and its number, `__lambda_6c1f0e2a_1`.)
    if (local && !(d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->lambda))
      name += "@" + numberInFile(d);
    return filePrivatePrefix(d) + name; // (two files' private classes of one name: design.md 15)
  };
  switch (t->kind)
  {
    case TyKind::Void: s += "void"; break;
    case TyKind::Bool: s += "bool"; break;
    case TyKind::Char: s += t->isWchar() ? "wchar_t" : t->bits == 8 ? (t->isUnsigned ? "char8_t" : "char") : t->bits == 16 ? "char16_t" : "char32_t"; break;
    case TyKind::Int:
      if (t->isLong())
      {
        s += t->isUnsigned ? "unsigned long" : "long";
        break;
      }
      if (t->isUnsigned)
        s += "u";
      s += "int" + std::to_string(t->bits);
      break;
    case TyKind::Float: s += t->bits == 32 ? "float" : "double"; break;
    case TyKind::Nullptr: s += "nullptr_t"; break;
    case TyKind::Pointer: s += toString(t->inner, symbols, qualified) + "*"; break;
    case TyKind::LRef: s += toString(t->inner, symbols, qualified) + "&"; break;
    case TyKind::RRef: s += toString(t->inner, symbols, qualified) + "&&"; break;
    case TyKind::Array:
    {
      // An array of arrays as C++ spells it, the outer bound first: `int32[2][3]` is two rows of three.
      std::string bounds;
      const Ty* a = t;
      for (; a && a->kind == TyKind::Array; a = a->inner)
        bounds += "[" + (a->decl                         ? declName(a->decl)
                         : a->computedBound()            ? toString(a->computedBound(), symbols, qualified)
                         : a->count || a->isZeroBound() ? std::to_string(a->count)
                                                        : std::string()) + "]";
      s += toString(a, symbols, qualified) + bounds;
      break;
    }
    case TyKind::Lambda:
      if (t->decl)
      {
        s += declName(t->decl);
        if (t->value != 0)
        {
          char buf[24];
          snprintf(buf, sizeof buf, "#%llx", (unsigned long long)t->value); // the enclosing instantiation
          s += buf;
        }
        break;
      }
      [[fallthrough]];
    case TyKind::Function:
      s += (t->kind == TyKind::Lambda ? "lambda " : t->isCConvention() ? "extern C " : "") + toString(t->inner, symbols, qualified) + "(";
      for (size_t i = 0; i < t->args.size(); ++i)
        s += (i ? ", " : "") + toString(t->args[i], symbols, qualified);
      s += t->variadic ? ", ...)" : ")";
      if (uint8_t q = t->memberQualifiers())
        s += std::string(q & MemberConst ? " const" : "") + (q & MemberVolatile ? " volatile" : "") + (q & MemberLValue ? " &" : "") + (q & MemberRValue ? " &&" : "");
      if (t->kind == TyKind::Function && t->decl)
        s += " noexcept(" + declName(t->decl) + ")";
      else if (t->isNoexcept())
        s += " noexcept";
      break;
    case TyKind::Class:
    case TyKind::Enum:
      if (owned)
      {
        s += toString(owned, symbols, qualified) + "^";
        break;
      }
      if (t->isBraceList() && !t->args.empty() && t->args[0]->kind == TyKind::Unknown && t->inner && t->inner->kind == TyKind::Pack && t->inner->args.empty())
      {
        s += "{}"; // (emptyBraceList: an argument `{}` in an error)
        break;
      }
      s += declName(t->decl);
      if (DebuggerSpelling::current && t->decl && (t->decl->flags & DF_Specialization))
        if (std::string shown = DebuggerSpelling::current->specialisationArguments(t); !shown.empty())
        {
          s += shown; // (a debugger's: a specialisation's instance with the arguments that made it)
          break;
        }
      if (!t->args.empty())
      {
        // A pack that is one argument before another (a member class template's enclosing pack, Inner<[int8, int16],
        // int32>; a partial specialization's first of two packs) in brackets: its elements, written out, would make
        // instances of other arguments one name, which the IR's names are (until 2026-12-02 Outer<i8, i16>::Inner<i32>
        // and Outer<i8>::Inner<i16, i32> had one function `Outer::Inner<int8, int16, int32>::count()`, silently).
        s += "<";
        for (size_t i = 0, written = 0; i < t->args.size(); ++i)
        {
          bool bracket = t->args[i] && t->args[i]->kind == TyKind::Pack && i + 1 < t->args.size();
          std::string one = toString(t->args[i], symbols, qualified);
          if (DebuggerSpelling::current && !bracket && one.empty())
            continue; // (a debugger's: an empty pack at the end is nothing, with no comma before it)
          s += (written++ ? ", " : "") + std::string(bracket ? "[" : "") + one + (bracket ? "]" : "");
        }
        s += ">";
      }
      if (t->decl && (t->decl->flags & DF_Specialization))
        s += "/spec" + numberInFile(t->decl); // a specialisation (partial: its own arguments; full: Flag<true> beside Flag<false>) is not the primary's instantiation
      break;
    case TyKind::Param: s += declName(t->decl); break;
    case TyKind::DependentMember:
      if (t->isDependentTrait())
        s += "std::" + (symbols ? std::string(symbols->name(uint32_t(t->value))) : std::string("?")) + "<" + toString(t->inner, symbols, qualified) + ">";
      else
        s += toString(t->inner, symbols, qualified) + "::" + (symbols ? std::string(symbols->name(uint32_t(t->value))) : std::string("?"));
      if (t->isAppliedMember())
      {
        s += "<";
        for (size_t i = 0; i < t->args.size(); ++i)
          s += (i ? ", " : "") + toString(t->args[i], symbols, qualified);
        s += ">";
      }
      break;
    case TyKind::Value:
      if (t->isObjectValue())
      {
        // A class object as the argument, by its parts' values: `Fixed{3, 14}` (two of equal parts
        // are one argument, and one instantiation name).
        s += toString(t->inner, symbols, qualified) + "{";
        for (size_t i = 0; i < t->args.size(); ++i)
          s += (i ? ", " : "") + toString(t->args[i], symbols, qualified);
        s += "}";
      }
      else if (t->decl)
      {
        // A function, a variable or a member as the argument, named with its namespaces and classes: `Functions::add` and
        // `Folding::add` are different arguments (and instantiation names). In the IR's names (qualified) by all that tells
        // it apart, as one name there is one function: its type before it, `(int32(int8)*)&pick`, as a number's (two
        // overloads; a conversion function), its enumeration, the function its class is in, and its file's tag where it is
        // private. Until 2026-12-23 the namespaces and classes alone there too: one `call<&pick>` served pick(i8) and
        // pick(i16), two files' private functions of one name and two enumerations' methods, silently.
        const bool whole = qualified && !DebuggerSpelling::current;
        std::string path = ownName(t->decl);
        if (whole)
        {
          bool local = false;
          path = filePrivatePrefix(t->decl) + withPath(t->decl, std::move(path), local);
          // (a local class's by the number of the class, as declName has it: two blocks of a function may each have a Local)
          if (Decl* around = t->decl->parent; local && around)
            path += "@" + numberInFile(around->kind == NodeKind::ClassDecl || around->kind == NodeKind::EnumDecl ? around : t->decl);
          s += "(" + toString(t->inner, symbols, qualified) + ")";
        }
        else
          for (Decl* p = t->decl->parent; p; p = p->parent)
            if (p->kind == NodeKind::NamespaceDecl && symbols && static_cast<NamespaceDecl*>(p)->name != UINT32_MAX)
              path = namespaceName(p, *symbols) + "::" + path;
            else if (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
              path = ownName(p) + (qualified ? specialisationOf(p) : std::string()) + "::" + path;
        s += (t->inner && t->inner->isReference() ? "" : "&") + path; // (an object for a reference parameter: its name)
        if (const Span<const Ty*> own = t->functionArguments(); !own.empty())
        {
          s += "<"; // (a function template's instance: `&one<int64>`)
          for (size_t i = 0; i < own.size(); ++i)
            s += (i ? ", " : "") + toString(own[i], symbols, qualified);
          s += ">";
        }
        // (a member of a class template's instance: the declaration is every instance's)
        if (t->inner && t->inner->kind == TyKind::MemberPointer && !t->inner->args.empty() && t->inner->args[0] && !t->inner->args[0]->args.empty())
          s += whole ? std::string() : " of " + toString(t->inner->args[0], symbols, qualified);
        else if (const Ty* instance = t->functionInstance())
          s += " of " + toString(instance, symbols, qualified);
      }
      else if (t->inner && t->inner->kind == TyKind::Float)
      {
        // A floating value by its shortest text that reads back as it, always with its point (`V<0.5>`, `V<-0.0>`,
        // `V<2.0>`), a float's with its f (`V<0.5f>`), a NaN by its bits: two arguments of other bits, or a floating
        // one and an integer, never one text (the text names instances in the IR, where one name is one function).
        double d = floatOfBits(t->value, t->inner->bits);
        char buf[64];
        if (d != d)
          snprintf(buf, sizeof buf, "nan(0x%llX)", (unsigned long long)t->value);
        else
        {
          auto r = t->inner->bits == 32 ? std::to_chars(buf, buf + sizeof buf - 8, float(d)) : std::to_chars(buf, buf + sizeof buf - 8, d);
          *r.ptr = 0;
          if (!strpbrk(buf, ".eEin"))
            strcat(buf, ".0");
        }
        s += buf;
        if (t->inner->bits == 32)
          s += "f";
      }
      else
      {
        // In the IR's names (qualified), an integer of another type than int's with its type: `V<(uint32)0>` beside
        // `V<0>`, `V<(char8)97>` beside `V<97>`, an auto parameter's two arguments ([temp.type] 2.1) and two names, one
        // function each (until 2026-11-08 one name, one function for both: its static shared, its sizeof(A) the first
        // one's). A message keeps the number alone.
        bool plainInt = !t->inner || t->inner->kind == TyKind::Bool ||
                        (t->inner->kind == TyKind::Int && t->inner->bits == 32 && !t->inner->isUnsigned && !t->inner->isLong());
        if (qualified && !plainInt)
          s += "(" + toString(t->inner, symbols, qualified) + ")";
        s += t->inner && t->inner->kind == TyKind::Bool ? (t->value ? "true" : "false") : std::to_string(t->value);
      }
      break;
    case TyKind::Member:
      s += "member " + (t->decl ? declName(t->decl) : std::string("?"));
      break;
    case TyKind::MemberPointer:
      s += toString(t->inner, symbols, qualified) + " " + (t->args.empty() ? declName(t->decl) : toString(t->args[0], symbols, qualified)) + "::*";
      break;
    case TyKind::Auto: s += t->count == 1 ? "decltype(auto)" : "auto"; break;
    case TyKind::Pack:
      for (size_t i = 0; i < t->args.size(); ++i)
        s += (i ? ", " : "") + toString(t->args[i], symbols, qualified);
      break;
    case TyKind::Vector:
    {
      // By the intrinsics' name of its lanes (GlobalScope's built-in names: __m128 is 4 floats, __m128d 2 doubles, __m128i
      // 4 int32, each __m256 one twice as many, __m64 one int64), any other as LLVM writes it (`<8 x i16>`): a name of its
      // own, also in the IR. Named by its lanes' kind alone, an __m256 was an __m128: bytes<__m256> had bytes<__m128>'s
      // name, so its call ran that instance (16 bytes for 32), and lanes(__m256) was a second lanes(__m128).
      const Ty* lane = t->inner;
      bool integer = lane && lane->kind == TyKind::Int && !lane->isUnsigned && !lane->isLong();
      bool f32 = lane && lane->kind == TyKind::Float && lane->bits == 32, f64 = lane && lane->kind == TyKind::Float && lane->bits == 64;
      bool i32 = integer && lane->bits == 32;
      uint32_t bits = lane ? t->count * lane->bits : 0;
      if (integer && lane->bits == 64 && t->count == 1)
        s += "__m64";
      else if ((f32 || f64 || i32) && (bits == 128 || bits == 256))
        s += std::string(bits == 128 ? "__m128" : "__m256") + (f64 ? "d" : i32 ? "i" : "");
      else
        s += "<" + std::to_string(t->count) + " x " + toString(lane, symbols, qualified) + ">";
      break;
    }
    case TyKind::Unknown: s += "<unknown>"; break;
  }
  if (t->isConst && qualifiersAfter)
    s += " const";
  if (t->isVolatile && qualifiersAfter)
    s += " volatile";
  if (t->isExpansion)
    s += "...";
  return s;
}
