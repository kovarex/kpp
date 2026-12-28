// GlobalScope::Impl, the compile-time evaluator (its declarations in Interpreter.hpp, part of GlobalScopeImpl.hpp; design.md,
// "Compile-time evaluation: one interpreter"): a translation unit of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"
#include "../gcc_atomics.hpp"
#include "Parallel.hpp"

#include <bit>

namespace
{
  // KPP_VERIFY_DECISIONS=1: the interpreter's own choice of an operator function too, compared with the
  // one the checker recorded (design.md 24), as codegen's are (Emitter::verifyDecisions).
  bool verifyInterpreterDecisions()
  {
    static const bool on = [] { const char* v = std::getenv("KPP_VERIFY_DECISIONS"); return v && *v && *v != '0'; }();
    return on;
  }
}

// What this thread noted lately in lists that every asker of a kept answer adds to again (replayUses): what evaluations ran
// (ranInChecker), and what was read where nothing else notes it (ranOutside, readByEnumerations, readByLayouts). What is noted
// already takes no lock. By the lists' number (Impl::nextCacheOwner), another one where something is taken out of them.
namespace
{
  struct NotedLately
  {
    struct Slot
    {
      const void* what;
      uintptr_t by; // (a pointer and a bit, or a few bits alone)
      uint64_t number;
    };
    Slot slots[512];

    Slot& of(const void* what, uintptr_t by)
    {
      const uint64_t h = (uint64_t(reinterpret_cast<uintptr_t>(what)) >> 4) * 0x9E3779B97F4A7C15ull ^ (uint64_t(by) >> 4) * 0xC2B2AE3D27D4EB4Full;
      return slots[(h * 0x9E3779B97F4A7C15ull) >> 55];
    }
  };
  constinit thread_local NotedLately notedLately{};
}

auto GlobalScope::Impl::notedOutside(const Node* what, bool outside, bool layout) -> bool
{
  const EnumDecl* of = enumeratorValues ? enumeratorValues->e : enumeratorsUnderWay;
  if (enumeratorsUnderWay && enumeratorsUnderWay != of)
    return false; // (what the values of two enumerations read at once is noted for each)
  const uintptr_t by = reinterpret_cast<uintptr_t>(of), kinds = (outside ? 1 : 0) | (layout ? 2 : 0);
  NotedLately::Slot& slot = notedLately.of(what, by);
  const uint64_t number = cacheOwner.load(std::memory_order_relaxed);
  if (slot.what != what || slot.number != number || (slot.by & ~uintptr_t(3)) != by)
  {
    slot = {what, by | kinds, number};
    return false;
  }
  if ((slot.by & kinds) == kinds)
    return true;
  slot.by |= kinds;
  return false;
}

auto GlobalScope::Impl::constWhy() -> std::string&
{
  static thread_local std::string why;
  return why;
}

auto GlobalScope::Impl::constHooks() -> const ConstHooks*&
{
  static thread_local const ConstHooks* hooks = nullptr;
  return hooks;
}

auto GlobalScope::Impl::constStaticData() -> bool
{
  const ConstHooks* hooks = constHooks();
  return hooks && hooks->data && hooks->mode == ConstMode::Fold && !constRequired && cachedLevels == 0;
}

// (the emitter at work on this thread: GlobalScope::CodeReads)
static thread_local const GlobalScope::CodeReads* codeReads = nullptr;

GlobalScope::CodeReads::CodeReads(Note note, void* code) : note(note), code(code), around(codeReads) { codeReads = this; }
GlobalScope::CodeReads::~CodeReads() { codeReads = around; }

// Whether what the evaluator just ran or read (null: nothing to name) is recorded nowhere: in no unit, by no hook, with no code.
auto GlobalScope::Impl::readOutside(const Decl* read) -> bool
{
  return !recordingInto && !constHooks() && !(codeReads && codeReads->note(codeReads->code, read));
}

auto GlobalScope::Impl::readUnder(const Decl* d, const Decl* ownFunction) -> void
{
  if (!recordingDependencies || !usesCollector)
    return;
  const Decl* around = ownFunction;
  for (const Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl)
      around = p;
  if (CollectedUse u{USE_DeclaredIn, around}; around && !collectedAlready(u))
    collect(u);
}

auto GlobalScope::Impl::ranBody(const FunctionDecl* def) -> void
{
  if (const ConstHooks* h = constHooks(); h && h->ran)
    h->ran(def);
  else if (def->instanceMark) // (an instance's copy, run for the checker)
    ranInChecker(def);
  recordUse(USE_RanBody, def); // (and into a cached answer's collection)
  readUnder(def);
  if (!recordingDependencies)
    return;
  // A body a class's layout runs (its member's type `Bytes<outer()>`, an alignment) or an enumeration's values run (`Second =
  // compute()`) is noted with the constants they read (readByLayouts, readByEnumerations): the layouts and the values are kept as
  // they were made, so an edit of it is built from scratch. Until 2026-12-13 neither noted the bodies it ran. A layout made for a
  // `sizeof` the code generator folds ran them with its hooks, which note them with the code folding it, and in no unit: after an
  // edit of the `inner` that Box's `outer` calls, a compile server kept Box<i32, i8>'s layout, `sizeof(Holder)` 20 where a build
  // from scratch printed 24, silently (kpp/server_class_layout_that_ran_an_edited_function_is_made_again). And a walk that read
  // an enumerator's kept value recorded none of what computed it: after compute's edit, main's `i32 values[Second]` kept its 5
  // elements where a build from scratch has 9, and `valueOf<E::B>()` its instance for the old value, silently
  // (kpp/server_enumerator_values_that_ran_an_edited_function_are_computed_again).
  const bool outside = readOutside(def);
  const bool enumeration = enumeratorValues || enumeratorsUnderWay;
  if ((outside || enumeration || layoutsUnderWay) && !notedOutside(def, outside, layoutsUnderWay))
  {
    std::lock_guard lock(ranOutsideMutex);
    if (outside)
      ranOutside.insert(def);
    const Node* kept = enumeration || layoutsUnderWay ? ranForKept(def) : nullptr;
    if (kept)
      noteReadByEnumerations(kept);
    if (kept && layoutsUnderWay)
      readByLayouts.insert(kept);
  }
}

auto GlobalScope::Impl::ranLambda(const LambdaExpr* copy) -> void
{
  if (!recordingDependencies)
    return;
  recordUse(USE_RanBody, static_cast<const Node*>(copy));
  bool outside = readOutside(nullptr); // (its maker ran in the same evaluation, and is noted)
  if (outside || enumeratorValues || enumeratorsUnderWay || layoutsUnderWay)
  {
    std::lock_guard lock(ranOutsideMutex);
    if (outside)
      ranOutside.insert(copy);
    noteReadByEnumerations(copy);
    if (layoutsUnderWay)
      readByLayouts.insert(copy);
  }
}

auto GlobalScope::Impl::copiedFrom(const FunctionDecl* copy) -> const FunctionDecl*
{
  Span<Decl*> siblings = !copy->parent                                  ? (copy->file ? copy->file->decls : Span<Decl*>())
                         : copy->parent->kind == NodeKind::ClassDecl     ? static_cast<const ClassDecl*>(copy->parent)->members
                         : copy->parent->kind == NodeKind::EnumDecl      ? static_cast<const EnumDecl*>(copy->parent)->members
                         : copy->parent->kind == NodeKind::NamespaceDecl ? static_cast<const NamespaceDecl*>(copy->parent)->decls
                                                                         : Span<Decl*>();
  for (const Decl* s : siblings)
    if (s && s->kind == NodeKind::FunctionDecl && s->token == copy->token && s->file == copy->file && !(s->attributes & ATTR_InstanceCopy))
      return static_cast<const FunctionDecl*>(s);
  return nullptr;
}

auto GlobalScope::Impl::noteReadByEnumerations(const Node* read) -> void
{
  if (enumeratorValues)
    readByEnumerations[read].insert(enumeratorValues->e);
  if (enumeratorsUnderWay)
    readByEnumerations[read].insert(enumeratorsUnderWay);
}

auto GlobalScope::Impl::ranForKept(const FunctionDecl* def) -> const Node*
{
  if (!(def->attributes & ATTR_InstanceCopy))
    return def;
  auto [it, isNew] = keptCopySources.emplace(def, nullptr);
  if (isNew)
    it->second = copiedFrom(def);
  if (!it->second)
    keptCopiesUnplaced.insert(def->file);
  return it->second;
}

GlobalScope::LayoutReads::LayoutReads() { ++layoutsUnderWay; }
GlobalScope::LayoutReads::~LayoutReads() { --layoutsUnderWay; }

struct GlobalScope::EnumeratorReads::Noted
{
  Impl* impl;
  const EnumDecl* e;
  CollectUses reads; // (a computation around this one, another enumeration's or a cached answer's, has them too)
};

GlobalScope::EnumeratorReads::EnumeratorReads(GlobalScope& global, const EnumDecl* e) : around(enumeratorsUnderWay)
{
  enumeratorsUnderWay = e;
  if (recordingDependencies)
    noted.reset(new Noted{global.impl, e});
}

GlobalScope::EnumeratorReads::~EnumeratorReads()
{
  enumeratorsUnderWay = around;
  if (!noted)
    return;
  // (The names found in a class's scope alone: one found by its symbol is also every other enumeration's enumerator of that
  // name, and who names an enumerator that an edit changes is found through its walk.)
  auto read = [](const CollectedUse& u)
  {
    return u.first == USE_ClassMembers || u.first == USE_MeasuredLayout || u.first == USE_DeclaredType ||
           (u.first == 0 && isMemberName(RecordedName(reinterpret_cast<uintptr_t>(u.second))));
  };
  const std::vector<CollectedUse>& uses = noted->reads.uses;
  if (std::none_of(uses.begin(), uses.end(), read))
    return;
  Impl::EnumerationReadsShard& shard = noted->impl->enumerationReadsOf(noted->e);
  std::lock_guard lock(shard.mutex);
  std::set<CollectedUse>& kept = shard.reads[noted->e];
  for (const CollectedUse& u : uses)
    if (read(u))
      kept.insert(u);
}

// (the measurements of the class codegen lays out on this thread, the innermost: GlobalScope::MeasuredLayouts)
static thread_local std::vector<const Ty*>* measuredInto = nullptr;

GlobalScope::MeasuredLayouts::MeasuredLayouts(std::vector<const Ty*>& into) : saved(measuredInto) { measuredInto = &into; }
GlobalScope::MeasuredLayouts::~MeasuredLayouts() { measuredInto = saved; }
auto GlobalScope::Impl::measuring() -> const void* { return measuredInto; }

auto GlobalScope::Impl::readInitializer(const VariableDecl* def) -> void
{
  if (const ConstHooks* h = constHooks(); h && h->read)
    h->read(def);
  recordUse(USE_RanBody, static_cast<const Decl*>(def)); // (and into a cached answer's collection)
  readUnder(def);
  if (!recordingDependencies)
    return;
  const bool outside = readOutside(def);
  const bool enumeration = enumeratorValues || enumeratorsUnderWay;
  if ((outside || enumeration || layoutsUnderWay) && !notedOutside(def, outside, layoutsUnderWay))
  {
    std::lock_guard lock(ranOutsideMutex);
    if (outside)
      ranOutside.insert(def);
    noteReadByEnumerations(def);
    if (layoutsUnderWay)
      readByLayouts.insert(def);
  }
}

auto GlobalScope::Impl::useCopy(const void* copy) -> void
{
  if (const ConstHooks* h = constHooks(); !h)
    ranInChecker(copy);
  else if (h->used)
    h->used(copy);
  if (usesCollector && !collectedAlready({USE_UsedCopy, copy}))
    collect({USE_UsedCopy, copy});
}

auto GlobalScope::Impl::readInstanceInitializer(VariableDecl* def, const Subst* subst) -> void
{
  if (subst && !subst->empty() && def->init && def->file && def->file->tokens && !(def->flags & (DF_Typedef | DF_Extern)))
    readInstanceInitializer(def, 0, *subst);
}

auto GlobalScope::Impl::readInstanceInitializer(Decl* of, size_t parameter, const Subst& subst) -> void
{
  std::string key(reinterpret_cast<const char*>(&of), sizeof of);
  key.append(reinterpret_cast<const char*>(&parameter), sizeof parameter);
  for (const Subst::Pair& p : subst.pairs)
  {
    if (!p.type || !p.type->isKnown() || types.isDependent(p.type) || mentionsUnknown(p.type))
      return; // (no instance: checkInitializer)
    key.append(reinterpret_cast<const char*>(&p.param), sizeof p.param);
    key.append(reinterpret_cast<const char*>(&p.type), sizeof p.type);
  }
  InitializerReadShard& shard = initializerReads[(PointerKeyHash()(key) >> 58) % std::size(initializerReads)];
  const InitializerRead* read;
  {
    std::lock_guard lock(shard.mutex);
    std::unique_ptr<InitializerRead>& kept = shard.reads[std::move(key)];
    if (!kept)
    {
      kept = std::make_unique<InitializerRead>();
      kept->of = of;
      kept->parameter = parameter;
      kept->subst = subst;
      std::lock_guard unchecked(uncheckedInitializersMutex);
      uncheckedInitializers.push_back(kept.get());
    }
    read = kept.get();
  }
  useCopy(read);
}

auto GlobalScope::Impl::ranDefault(const ParamDecl* p) -> void
{
  if (p->parent && p->parent->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(p->parent)->instanceMark)
    useCopy(p);
}

auto GlobalScope::Impl::ranDeclaredDefault(FunctionDecl* f, size_t i, const Subst* subst) -> void
{
  // (its instance's arguments as a call of it has them in code generation, which makes that copy for the argument left out: those
  // of the classes around it and its own)
  Subst own;
  auto take = [&](Span<Decl*> params)
  {
    for (Decl* p : params)
      if (const Ty* t = subst ? subst->find(p) : nullptr; t && !own.find(p))
        own.pairs.push_back({p, t});
  };
  if (Decl* cls = owningClassOf(f))
    take(effectiveParams(cls));
  take(f->templateParams);
  if (!own.empty() && f->file && f->file->tokens)
    readInstanceInitializer(f, i, own);
}

auto GlobalScope::Impl::readEnumerator(const Decl* enumerator) -> void
{
  if (const ConstHooks* h = constHooks(); h && h->read)
    h->read(enumerator);
  recordUse(USE_RanBody, enumerator); // (and into a cached answer's collection)
  readUnder(enumerator);
}

auto GlobalScope::Impl::ranInChecker(const void* copy) -> void
{
  // For the walk that asked, the innermost on this thread; outside any walk (a class instance's static_assert, checked after
  // the walks), as plain code's.
  Walker::ConstAsker asker = walkOnStack ? walkOnStack->constAsker() : Walker::ConstAsker{nullptr, true};
  if (!asker.plain && !asker.in)
    return; // (an `if constexpr` branch the walk could not decide, which may be the discarded one)
  const void* by = asker.plain ? reportingUnit : asker.in;
  const uintptr_t byWhich = reinterpret_cast<uintptr_t>(by) | (asker.plain ? 1 : 0);
  // (the number before the run is noted: one that is taken out meanwhile is noted again)
  const uint64_t number = constRuns.number.load(std::memory_order_relaxed);
  NotedLately::Slot& slot = notedLately.of(copy, byWhich);
  if (slot.what == copy && slot.by == byWhich && slot.number == number)
    return;
  bool counts; // (a copy that plain code ran already counts, whichever unit's it is)
  {
    ConstRuns::Shard& shard = constRuns.of(asker.plain ? copy : by);
    std::lock_guard lock(shard.mutex);
    if (asker.plain)
    {
      std::vector<const void*>& units = shard.plain[copy];
      counts = units.empty();
      if (std::find(units.begin(), units.end(), by) == units.end())
        units.push_back(by);
    }
    else
      counts = shard.in[by].insert(copy);
  }
  if (counts)
    constCountedChanged();
  slot = {copy, byWhich, number};
}

auto GlobalScope::Impl::forgetCachedAnswers(const std::function<bool(const CollectedUse&)>& changed) -> void
{
  forgetKeptAnswers(); // (all of them: what they read is names, scopes and declarations, which an edit changes)
  forgetComputedAnswers(changed);
}

auto GlobalScope::Impl::forgetAnswersOf(const std::unordered_set<const void*>& instances) -> void
{
  forgetComputedAnswers([&](const CollectedUse& u) { return (u.first == USE_Instance || u.first == USE_ClassInstance) && instances.count(u.second); });
}

auto GlobalScope::Impl::forgetComputedAnswers(const std::function<bool(const CollectedUse&)>& changed) -> void
{
  auto meets = [&](const std::vector<CollectedUse>& uses)
  {
    for (const CollectedUse& u : uses)
      if (changed(u))
        return true;
    return false;
  };
  // Every cache's shards, on the machine's threads: the game's answers read so much that asking about each of their uses took
  // 0.03 s of an edit that added a function, on one.
  std::vector<std::function<void()>> parts;
  auto forgetIn = [&](auto& shards, auto forget)
  {
    for (auto& shard : shards)
      parts.push_back([&shard, forget]
      {
        std::unique_lock lock(shard.mutex);
        forget(shard);
      });
  };
  auto answers = [&](auto& shard) { std::erase_if(shard.answers, [&](const auto& e) { return meets(e.second.uses); }); };
  for (ConstantCache* cache : {&memberConstants, &variableTemplateValues})
    forgetIn(cache->shards, answers);
  forgetIn(keptCalls.shards, answers);
  forgetIn(specializationShards, answers);
  forgetIn(constLayouts, [&](ConstLayoutShard& shard) { std::erase_if(shard.layouts, [&](const auto& e) { return meets(e.second->uses); }); });
  for (ConstAnswers* kept : {&copyRunsCode, &hasConstructorTemplate, &assignRunsCode, &declaresOtherAssignment, &holdsMutable})
    forgetIn(kept->shards, answers);
  forgetIn(directBasesShards, answers);
  forgetIn(traitShards, [&](TraitShard& shard)
  {
    for (auto it = shard.uses.begin(); it != shard.uses.end();)
      if (meets(it->second))
      {
        shard.answers.erase(it->first);
        it = shard.uses.erase(it);
      }
      else
        ++it;
  });
  parallelFor(parts.size(), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i) { parts[i](); });
  constLayoutsNumber = ++constLayoutNumbers; // (no thread's constLayoutOf or constAnswer answers with one now)
  std::lock_guard lock(constLayoutsMutex);
  uncachedConstLayouts.clear(); // (no asker finds one again)
}

auto GlobalScope::Impl::replayUses(const std::vector<CollectedUse>& uses) -> void
{
  // (a run's use is a function's body, a constant's initializer or an enumerator's written value, by its declaration)
  auto ran = [&](const void* what)
  {
    auto* d = static_cast<const Decl*>(what);
    if (d->kind == NodeKind::VariableDecl)
      readInitializer(static_cast<const VariableDecl*>(d));
    else if (d->kind == NodeKind::EnumeratorDecl)
      readEnumerator(d);
    else if (d->kind == NodeKind::LambdaExpr) // (a generic lambda's copy for a call: constCallClosure)
      recordUse(USE_RanBody, what);
    else
      ranBody(currentCopy(static_cast<const FunctionDecl*>(d)));
  };
  if (!recordingDependencies)
  {
    for (const auto& [kind, what] : uses)
      if (kind == USE_RanBody)
        ran(what); // (the bodies alone: recordUse)
      else if (kind == USE_MeasuredLayout)
        measuredLayout(static_cast<const Ty*>(what)); // (and the layouts: collectMeasured)
      else if (kind == USE_UsedCopy)
        useCopy(what);
      else if (kind == USE_LeftInstance)
        lookInto(static_cast<const Ty*>(what));
    return;
  }
  // (names and uses that this unit and collection took from it already: nothing is new, and no one else is told of them)
  if (!constHooks() && !layoutsUnderWay && !measuredInto && replayedWhole(uses))
    return;
  bool told = false;
  for (const auto& [kind, what] : uses)
    if (kind == USE_RanBody)
    {
      ran(what);
      told = true;
    }
    else if (kind == USE_ClassMembers && layoutsUnderWay && static_cast<const Decl*>(what)->kind == NodeKind::EnumDecl)
    {
      // (a cached declared type that read an enumeration's enumerators, asked by a layout: enumeratorsRead's note)
      std::lock_guard lock(membersOutsideMutex);
      if (enumsLaidOutSink)
        enumsLaidOutSink->insert(what);
    }
    else if (kind == USE_ReportedError)
    {
      reportCheckerError(*static_cast<const CheckerError*>(what));
      told = true;
    }
    else if (kind == USE_MeasuredLayout)
      measuredLayout(static_cast<const Ty*>(what));
    else if (kind == USE_UsedCopy)
      useCopy(what);
    else if (kind == USE_TakenValue)
      tookValue(*static_cast<const TakenValue*>(what));
    else if (kind == USE_LeftInstance)
    {
      lookInto(static_cast<const Ty*>(what));
      told = told || !TypeTable::isLookedInto(static_cast<const Ty*>(what)); // (left again: the unit's next asker may be another)
    }
  replayCollected(uses, told);
}

auto GlobalScope::Impl::tookValue(const TakenValue& taken) -> void
{
  collectTaken(&taken);
  const ConstHooks* h = constHooks();
  if (!h || (taken.source ? !h->variable : !h->trait))
    return;
  if (!taken.source)
  {
    if (std::optional<bool> value = keptTraitValue(taken.trait, taken.types))
      h->trait(taken.trait, taken.types, *value);
    return;
  }
  std::vector<const void*> key{taken.source}; // (variableInstanceValue's)
  for (const auto& [param, type] : taken.args)
  {
    key.push_back(param);
    key.push_back(type);
  }
  // (it is kept as long as the answer is, whose reads hold its own; one that is not, told as no value, is taken for changed)
  const MemberConstant* kept = variableTemplateValues.find(key);
  h->variable(taken.source, taken.args, kept ? kept->value : ConstValue());
  ++variablesTold; // (keptCalls)
}

auto GlobalScope::Impl::measuredLayout(const Ty* t) -> void
{
  if (const ConstHooks* h = constHooks(); h && h->layout && !types.isDependent(t) && !mentionsUnknown(t))
    h->layout(t, false); // (its answer is the cached one's: laid out, as by the evaluation that computed it)
  collectMeasured(t);
}

auto GlobalScope::Impl::collectMeasured(const Ty* t) -> void
{
  if (usesCollector && !collectedAlready({USE_MeasuredLayout, t}))
    collect({USE_MeasuredLayout, t});
  if (measuredInto && std::find(measuredInto->begin(), measuredInto->end(), t) == measuredInto->end())
    measuredInto->push_back(t);
}

namespace
{
// A thread's own copy of a cache whose shared map keeps each answer for its GlobalScope's life (none is
// ever removed): enumValueRange's and declaredUnderlying's, which codegen's levels ask from every
// thread. A hit here takes no lock; their mutexes were 4.5% and 8% of codegen's samples, blocked (B's
// sampler on master's clean game build, 2026-11-08). It holds only what the shared map holds, so the
// answers are the same.
template<typename V> struct ThreadCopy
{
  uint64_t owner = 0; // the GlobalScope's cacheOwner the copy is of
  std::unordered_map<const Ty*, V> map;
  std::unordered_map<const Ty*, V>& of(uint64_t id)
  {
    if (owner != id)
    {
      map.clear();
      owner = id;
    }
    return map;
  }
};
} // namespace

auto GlobalScope::Impl::constArith() -> ConstArith
{
  auto range = [this](const Ty* e) { return enumValueRange(e); };
  if (const ConstHooks* h = constHooks())
    return ConstArith{types, constRequired ? ConstMode::Required : h->mode, &constWhy(), h->underlying ? h->underlying : [this](const Ty* e) { return declaredUnderlying(e); }, range};
  return ConstArith{types, ConstMode::Required, &constWhy(), [this](const Ty* e) { return declaredUnderlying(e); }, range};
}

auto GlobalScope::Impl::enumValueRange(const Ty* t) -> std::optional<std::pair<int64_t, int64_t>>
{
  t = t ? types.unqualified(t) : nullptr;
  if (!t || t->kind != TyKind::Enum || !t->decl)
    return std::nullopt;
  using Range = std::optional<std::pair<int64_t, int64_t>>;
  static thread_local ThreadCopy<Range> copy;
  std::unordered_map<const Ty*, Range>& mine = copy.of(cacheOwner.load(std::memory_order_relaxed));
  if (auto it = mine.find(t); it != mine.end())
    return it->second;
  // (this call's answer; a later one's the shared map's, another thread's when it kept one first)
  auto keep = [&](const Range& range) -> Range
  {
    Range kept;
    {
      std::lock_guard lock(enumRangeMutex);
      kept = enumRanges.emplace(t, range).first->second;
    }
    mine.emplace(t, kept);
    return range;
  };
  {
    std::lock_guard lock(enumRangeMutex);
    if (auto it = enumRanges.find(t); it != enumRanges.end())
    {
      Range kept = it->second;
      mine.emplace(t, kept);
      return kept;
    }
  }
  Decl* def = t->decl;
  if (!def->ownScope)
  {
    Entry e{def, nullptr};
    if (Scope* s = scopeOfEntry(e, 0))
      def = s->owner;
  }
  if (!def || def->kind != NodeKind::EnumDecl)
    return std::nullopt;
  auto* e = static_cast<EnumDecl*>(def);
  // A fixed underlying type (written, or an enum class's int) takes every value of it; an
  // instance's enumeration (`Flag<A>::Enum`) is left unchecked. Both for good, so kept: each
  // conversion to an enum class asked the shared map under its mutex.
  if (e->underlying || e->isClass || (e->isDefinition && t != types.enumType(e)))
    return keep(std::nullopt);
  if (!e->isDefinition)
    return std::nullopt;
  // Its enumerators are being evaluated on this thread (`B = A | 4` converts to the enumeration
  // while its range is unknown): no range yet, and none kept, nor what is computed from that.
  for (const EnumeratorValues* f = enumeratorValues; f; f = f->outer)
    if (f->e == e)
    {
      cycleCutAt = std::min(cycleCutAt, f->level);
      return std::nullopt;
    }
  int64_t low = 0, high = 0;
  LocalStack ofEnumeration(e);
  TypeContext ctx = enumeratorsContext(e, ofEnumeration);
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return std::nullopt;
  for (Decl* m : e->enumerators)
  {
    if (m->kind != NodeKind::EnumeratorDecl)
      continue;
    std::string* outer = &constWhy();
    std::string saved = *outer;
    std::optional<ConstValue> v = constValueOfDecl(m, ctx, 1);
    *outer = saved; // (an enumerator that does not evaluate is the enumeration's error, not this conversion's)
    if (!v || v->kind != ConstValue::Kind::Int)
      return std::nullopt;
    low = std::min(low, v->i), high = std::max(high, v->i);
  }
  // The smallest bit field that holds them all: [0, 2^M - 1] for no negative one, else the
  // two's complement range of M bits; at least one bit (an empty enumeration holds 0 and 1).
  auto bitsFor = [](int64_t x) { int b = 0; while (b < 63 && (x >> b) != 0) ++b; return b; };
  std::pair<int64_t, int64_t> range;
  if (low >= 0)
  {
    int m = std::max(1, bitsFor(high));
    range = {0, m >= 63 ? INT64_MAX : (int64_t(1) << m) - 1};
  }
  else
  {
    int m = std::max(bitsFor(high) + 1, bitsFor(~low) + 1);
    range = m >= 64 ? std::pair<int64_t, int64_t>{INT64_MIN, INT64_MAX} : std::pair<int64_t, int64_t>{-(int64_t(1) << (m - 1)), (int64_t(1) << (m - 1)) - 1};
  }
  return evaluation.cutFromOutside() ? range : keep(range); // (EnumeratorsFound::forThisAsker)
}

auto GlobalScope::Impl::keptEnumerators(const Ty* enumType) -> std::shared_ptr<const EnumeratorTable>
{
  static thread_local ThreadCopy<std::shared_ptr<const EnumeratorTable>> copy;
  std::unordered_map<const Ty*, std::shared_ptr<const EnumeratorTable>>& mine = copy.of(cacheOwner.load(std::memory_order_relaxed));
  if (auto it = mine.find(enumType); it != mine.end())
    return it->second;
  std::lock_guard lock(enumeratorTablesMutex);
  auto it = enumeratorTables.find(enumType);
  if (it == enumeratorTables.end())
    return nullptr; // (not computed yet: nothing kept here, a later call finds it)
  mine.emplace(enumType, it->second);
  return it->second;
}

auto GlobalScope::Impl::declaredUnderlying(const Ty* t, const Subst* local, EnumeratorsFound* found, const TypeContext* in) -> const Ty*
{
  if (t)
    lookInto(t); // (whoever asks: the kept answer may be one that its description for a debugger asked for first)
  static thread_local ThreadCopy<const Ty*> copy;
  std::unordered_map<const Ty*, const Ty*>& mine = copy.of(cacheOwner.load(std::memory_order_relaxed));
  if (auto it = mine.find(t); it != mine.end())
    return it->second;
  {
    std::shared_lock lock(underlyingMutex);
    if (auto it = underlyingTypes.find(t); it != underlyingTypes.end())
    {
      const Ty* kept = it->second;
      mine.emplace(t, kept);
      return kept;
    }
  }
  Decl* def = t ? t->decl : nullptr;
  if (def && !def->ownScope)
  {
    Entry e{def, nullptr};
    if (Scope* s = scopeOfEntry(e, 0))
      def = s->owner;
  }
  const Ty* u = nullptr;
  std::optional<EnumeratorReads> reads;
  if (def && def->kind == NodeKind::EnumDecl)
    reads.emplace(*outer, static_cast<EnumDecl*>(def));
  Subst instance = substFor(t); // (an instance's: `template<class T> struct S { enum : T { a }; };`)
  const Subst* own = instance.empty() ? local : &instance;
  if (def && def->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(def)->underlying)
  {
    DeclContext dc;
    if (!in)
      declContextFor(def, dc);
    const ParsedFile* file = def->file;
    const TypeContext ctx = in ? *in : TypeContext{dc.scope, &dc.params, own, file ? file->tokens : nullptr, file ? file->text : std::string_view()};
    // (Kept for whoever asks later, so what it read is no asker's: until 2026-12-23 it was the first one's, and none's where codegen
    // asked first, so that `enum Kind : typename T::Count` in a class template kept its size after an edit of T, silently.)
    RecordReads into(&underlyingReads);
    u = convertType(static_cast<EnumDecl*>(def)->underlying, ctx, 1);
    u = u ? types.unqualified(u) : nullptr;
    if (!u || !(u->kind == TyKind::Int || u->kind == TyKind::Char || u->kind == TyKind::Bool))
      return types.unknown(); // not kept: a later conversion may succeed
  }
  else if (def && def->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(def)->isClass && static_cast<EnumDecl*>(def)->isDefinition &&
           (types.longBits() == 64 || lastThatReachesOut(static_cast<EnumDecl*>(def))))
  {
    // Without a fixed type, off Windows: the first of int, unsigned, long, unsigned long that holds
    // its enumerators ([dcl.enum] 7, as g++ and clang have it; MSVC's is always int). None known
    // while they are being evaluated (`B = A | 4`), and nothing kept.
    // On Windows the values are found for one that asks for the size alone, an error on every target (asksForItsOwnSize): with the int
    // told at once, a specialization's pattern `Row<T, i32(sizeof(Kind))>` that another thread had asked for would hide the question.
    // (One that is no constant for another reason leaves it an int. Where a bound cut its value short those after it are not looked at,
    // each would run into the bound again, and so nothing around keeps the int.)
    auto* e = static_cast<EnumDecl*>(def);
    const bool alwaysInt = types.longBits() != 64;
    for (const EnumeratorValues* f = enumeratorValues; f; f = f->outer)
      if (f->e == e && (f->type == t || types.isDependent(t)))
      {
        cycleCutAt = std::min(cycleCutAt, f->level);
        if (found)
          found->notKnown = true;
        return nullptr;
      }
    CachedEvaluation evaluation;
    if (!evaluation.ok)
    {
      if (found)
        found->notKnown = true;
      return nullptr;
    }
    const EnumeratorDecl* forThisAsker = nullptr;
    int64_t low = 0, high = 0;
    LocalStack ofEnumeration(e);
    TypeContext ctx = enumeratorsContext(e, ofEnumeration);
    for (Decl* m : e->enumerators)
    {
      if (m->kind != NodeKind::EnumeratorDecl)
        continue;
      std::string* outer = &constWhy();
      std::string saved = *outer;
      const uint32_t asked = ownSizeAsked.times;
      std::optional<ConstValue> v = constValueOfDecl(m, ctx, 1, own);
      std::string why = std::exchange(*outer, saved); // (an enumerator that does not evaluate is the enumeration's error)
      if (!v || v->kind != ConstValue::Kind::Int)
      {
        if (alwaysInt && ownSizeAsked.times == asked)
        {
          if (!evaluation.tripped() && !evaluation.cutFromOutside())
            continue;
          cycleCutAt = 0;
          return nullptr;
        }
        // (One that a template's body declares as written is an int in the template's own walk, whatever its values: they may name the
        // template's parameters, and each instance has a copy of its own.)
        if (found && !TypeTable::declaredInTemplateBody(e))
          found->notKnown = true, found->unknown = static_cast<const EnumeratorDecl*>(m), found->why = std::move(why);
        return nullptr; // (of a template, or not known yet)
      }
      low = std::min(low, v->i), high = std::max(high, v->i);
      if (!forThisAsker && evaluation.cutFromOutside())
        forThisAsker = static_cast<const EnumeratorDecl*>(m);
    }
    if (!alwaysInt && (low < INT32_MIN || high > INT32_MAX))
      u = low >= 0 && high <= int64_t(UINT32_MAX) ? types.intType(32, true) : types.longType();
    if (forThisAsker)
    {
      if (found)
        found->forThisAsker = forThisAsker;
      return u;
    }
  }
  // (this call's answer; a later one's the shared map's, another thread's when it kept one first)
  const Ty* kept;
  {
    std::unique_lock lock(underlyingMutex);
    kept = underlyingTypes.emplace(t, u).first->second;
  }
  mine.emplace(t, kept);
  return u;
}

auto GlobalScope::Impl::constEval(Expr* e, const TypeContext& ctx, int depth) -> std::optional<int64_t>
{
  Restore requiredRestore(constRequired);
  constRequired = true;
  std::optional<ConstValue> v = constValue(e, ctx, depth);
  if (!v || v->kind != ConstValue::Kind::Int)
    return std::nullopt; // a floating value, an object, a pointer: no integer constant (a bound, a template argument)
  return v->i;
}

auto GlobalScope::Impl::designatedBitField(Expr* e) -> VariableDecl*
{
  e = designatedName(e);
  if (!e)
    return nullptr;
  Decl* d = e->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(e)->resolved : e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : nullptr;
  return d && d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->bitfield ? static_cast<VariableDecl*>(d) : nullptr;
}

auto GlobalScope::Impl::designatedName(Expr* e) -> Expr*
{
  for (;;)
  {
    if (!e)
      return nullptr;
    if (e->kind == NodeKind::ParenExpr)
    {
      e = static_cast<ParenExpr*>(e)->inner;
      continue;
    }
    if (e->kind == NodeKind::UnaryExpr)
    {
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword || u->postfix || u->call == OperatorCall::Function || (P(u->op) != P::PlusPlus && P(u->op) != P::MinusMinus))
        return nullptr;
      e = u->operand;
      continue;
    }
    if (e->kind == NodeKind::BinaryExpr)
    {
      auto* b = static_cast<BinaryExpr*>(e);
      if (b->isKeyword || b->call == OperatorCall::Function || (P(b->op) != P::Comma && !isAssignmentOperator(P(b->op))))
        return nullptr;
      e = P(b->op) == P::Comma ? b->rhs : b->lhs;
      continue;
    }
    break;
  }
  return e;
}

auto GlobalScope::Impl::bitFieldPromotion(Expr* e, const Ty* t, const Subst* subst, int depth) -> const Ty*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || (t->kind != TyKind::Int && t->kind != TyKind::Char) || t->bits < 32)
    return nullptr;
  std::optional<int64_t> width = bitFieldWidth(e, subst, depth);
  if (!width || *width > 32)
    return nullptr; // (wider: as its type)
  return *width < 32 || !t->isUnsigned ? types.intType(32) : types.intType(32, true);
}

auto GlobalScope::Impl::isBitField(Expr* e, const Subst* subst, int depth) -> bool
{
  while (e && (e->kind == NodeKind::ParenExpr || e->kind == NodeKind::HeldExpr))
    e = e->kind == NodeKind::HeldExpr ? static_cast<HeldExpr*>(e)->holder->inner : static_cast<ParenExpr*>(e)->inner;
  if (auto* c = e && e->kind == NodeKind::ConditionalExpr ? static_cast<ConditionalExpr*>(e) : nullptr)
    return isBitField(c->then, subst, depth) || isBitField(c->else_, subst, depth);
  return bitFieldWidth(e, subst, depth).has_value();
}

auto GlobalScope::Impl::bitFieldWidth(Expr* e, const Subst* subst, int depth) -> std::optional<int64_t>
{
  VariableDecl* field = designatedBitField(e);
  const Ty* bindingHolder = nullptr; // (a structured binding's class, when e names one of a bit field)
  if (!field)
  {
    // A structured binding that names a bit field is that field ([dcl.struct.bind] 5): `auto [a, b] = s;`
    // over `uint64_t w3 : 3` promotes a by the field's width. The binding's name resolves to the
    // hidden object; its number picks the class's named data member (Walker::bindingType's rule).
    Expr* x = designatedName(e);
    auto* name = x && x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x) : nullptr;
    auto* v = name && name->resolved && name->resolved->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(name->resolved) : nullptr;
    if (!v || v->structuredBindings.empty() || name->name.empty())
      return std::nullopt;
    size_t index = v->structuredBindings.size();
    for (size_t i = 0; i < v->structuredBindings.size(); ++i)
      if (static_cast<NameExpr*>(v->structuredBindings[i])->name.last().symbol == name->name.last().symbol)
        index = i;
    const Ty* hidden = v->cachedType.load(std::memory_order_acquire);
    if (!hidden || containsAuto(hidden))
      hidden = v->init ? v->init->ty : nullptr;
    const Ty* whole = hidden ? types.unqualified(types.stripRef(hidden)) : nullptr;
    if (index == v->structuredBindings.size() || !whole || whole->kind != TyKind::Class)
      return std::nullopt;
    bindingHolder = bindingMembersClass(whole);
    ClassDecl* def = bindingHolder ? classDefinition(bindingHolder) : nullptr;
    if (!def)
      return std::nullopt;
    const Subst holder = substFor(bindingHolder);
    size_t seen = 0;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->name.empty() &&
          !absentMember(m, holder) && seen++ == index)
      {
        field = static_cast<VariableDecl*>(m)->bitfield ? static_cast<VariableDecl*>(m) : nullptr;
        break;
      }
    if (!field)
      return std::nullopt;
  }
  // A class template's field has its instance's width (`uint32_t a : N` of Bits<3>): the arguments of
  // the object's class, or of its base, that declares it (an anonymous member's, its enclosing
  // class's), else those of the code asking (a member function's own names in an instance).
  Subst own;
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (bindingHolder && madeWithArguments(bindingHolder))
  {
    own = substFor(bindingHolder); // (a binding's field: its class's instance's width)
    subst = &own;
  }
  else if (e && e->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(e)->base && static_cast<MemberExpr*>(e)->base->ty)
  {
    auto* m = static_cast<MemberExpr*>(e);
    const Ty* object = types.unqualified(types.stripRef(m->base->ty));
    if (m->op == P::Arrow && object->kind == TyKind::Pointer && object->inner)
      object = types.unqualified(types.stripRef(object->inner));
    Decl* owner = field->parent;
    while (owner && owner->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(owner)->name.empty() && owner->parent)
      owner = owner->parent;
    std::function<const Ty*(const Ty*, int)> declaring = [&](const Ty* c, int level) -> const Ty*
    {
      if (!c || c->kind != TyKind::Class || level > 16)
        return nullptr;
      if (c->decl == owner)
        return c;
      if (const ConstClassLayout* layout = constLayoutOf(c, depth + 1))
        for (const Ty* b : layout->bases)
          if (const Ty* found = declaring(b, level + 1))
            return found;
      return nullptr;
    };
    if (const Ty* c = owner ? declaring(object, 0) : nullptr; c && madeWithArguments(c))
    {
      own = substFor(c);
      subst = &own;
    }
  }
  DeclContext dc;
  declContextFor(field, dc);
  TypeContext fieldCtx{dc.scope, &dc.params, subst && !subst->empty() ? subst : nullptr, field->file ? field->file->tokens : nullptr,
                       field->file ? field->file->text : std::string_view()};
  std::optional<int64_t> width = constEval(field->bitfield, fieldCtx, depth + 1);
  return width && *width >= 0 ? width : std::nullopt; // (one that is no constant here, a template's own: its instance's walk)
}

auto GlobalScope::Impl::constOperandValue(Expr* e, std::optional<ConstValue> v, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (v && v->kind == ConstValue::Kind::Int)
    if (const Ty* promoted = bitFieldPromotion(e, v->type, ctx.subst, depth))
      return constArith().convert(*v, promoted);
  return v;
}

auto GlobalScope::Impl::constCondition(Expr* e, const TypeContext& ctx, int depth) -> std::optional<bool>
{
  Restore requiredRestore(constRequired);
  constRequired = true;
  return constTruthOf(e, ctx, depth);
}

auto GlobalScope::Impl::constConverted(std::optional<ConstValue> v, const Ty* t) -> std::optional<ConstValue>
{
  if (!v || !t)
    return std::nullopt;
  t = types.unqualified(types.stripRef(t));
  // (`(void)x;`, a value discarded, the parameter a body does not use, Unreal's format checks: void, whatever it was,
  // as a call returning void is; it was no constant, and with it every constexpr body that wrote one)
  if (t->kind == TyKind::Void)
    return ConstValue::integer(0, types.voidType());
  if (t->kind == TyKind::Bool && (v->isAddress() || v->isMemberPointer()))
    return ConstValue::integer(v->truthy(), t); // (`bool any = &object;`, [conv.bool])
  if (t->kind == TyKind::Enum && (v->isPointer() || v->isAddress() || v->isMemberPointer()))
    if (const Ty* value = declaredUnderlying(t); value && types.unqualified(value)->kind == TyKind::Bool)
    {
      const std::optional<ConstValue> made = constConverted(std::move(v), types.boolType()); // (an explicit bool, by a cast: design.md 33)
      return made ? ConstValue::integer(made->i, t) : made;
    }
  if (t->isArithmetic() || t->kind == TyKind::Enum)
    return v->isScalar() || (v->isPointer() && t->kind == TyKind::Bool) ? constArith().convert(*v, t) : std::nullopt;
  if (t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr)
    return constPointerTo(*v, t);
  if (t->kind == TyKind::MemberPointer)
    return constMemberPointerTo(*v, t);
  if (t->kind == TyKind::Class && v->isObject() && v->type && types.unqualified(types.stripRef(v->type)) == t)
    return v;
  return std::nullopt;
}

auto GlobalScope::Impl::constMemberPointerTo(const ConstValue& v, const Ty* t) -> std::optional<ConstValue>
{
  // The null member pointer is the Int 0 of its type, as a null pointer is: nullptr given to one, and its type's
  // value-initialization (`Data{}`, `Data()`, `D{}`: constEmpty). Until 2026-12-01 it was no constant, so neither was
  // a call given one (Unreal's Projection: `if constexpr (TIsMemberPointerToFunction(DecayedInvocable0Type{}))`).
  // One to a member, converted (a cast, `const i32 Derived::* p(&Base::count);`): the same member as a type that it converts to
  // without a cast ([conv.mem] 2, [conv.qual]), or by a const_cast; another type's, which a cast may reinterpret it as, is no
  // constant.
  if (v.kind == ConstValue::Kind::Int && v.i == 0)
    return ConstValue::integer(0, t);
  if (v.isMemberPointer() && v.type)
    if (const Ty* from = types.unqualified(types.stripRef(v.type)); from == t || types.similar(from, t) || conversionRank(from, t, 0) < NotViable)
      return ConstValue::address(t, *v.target, ConstValue::Kind::MemberPointer);
  return std::nullopt;
}

auto GlobalScope::Impl::constDynamicPart(ConstPlace whole, const Ty* want, int depth) -> std::optional<ConstPlace>
{
  std::optional<ConstValue> object = constRead(whole);
  if (!object || !object->isObject() || !object->type || object->type->isBraceList() || !want)
    return std::nullopt;
  const Ty* complete = types.unqualified(types.stripRef(object->type));
  if (complete != want)
  {
    std::optional<ConstPath> base = constPartPath(complete, want, depth + 1);
    if (!base)
      return std::nullopt;
    whole.path.append(base->begin(), base->end());
    whole.bits = 0;
  }
  whole.type = want;
  return whole;
}

auto GlobalScope::Impl::constDynamicCast(NamedCastExpr* c, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const Ty* t = c->type ? convertType(c->type, ctx, depth + 1) : nullptr;
  if (!t)
    return std::nullopt;
  if (t->isReference())
  {
    std::optional<ConstPlace> at = constPlaceOf(c, ctx, depth + 1);
    return at ? constRead(*at) : std::nullopt;
  }
  std::optional<ConstValue> v = constValue(c->operand, ctx, depth + 1);
  const Ty* u = types.unqualified(t);
  if (!v || u->kind != TyKind::Pointer || !u->inner)
    return std::nullopt;
  if (v->kind == ConstValue::Kind::Int && v->i == 0)
    return v; // a null pointer stays null
  std::optional<ConstPlace> place = v->isAddress() && v->target && v->target->storage ? constStoragePlace(*v, "a dynamic_cast of", depth) : constPointeePlace(*v, depth);
  if (!place)
    return std::nullopt;
  ConstPlace whole = constDynamicPlace(*place, depth);
  if (!constRead(whole))
    return std::nullopt; // (a variable of static storage whose value no constant expression reads: `Square square;`)
  const Ty* want = types.unqualified(u->inner);
  if (want->kind == TyKind::Void)
    return ConstValue::address(t, constStorageTarget(whole)); // the complete object's address
  if (std::optional<ConstPlace> part = constDynamicPart(whole, want, depth))
    return ConstValue::address(t, constStorageTarget(*part));
  return ConstValue::integer(0, t); // no such object: the null pointer
}

auto GlobalScope::Impl::constPointerTo(const ConstValue& v, const Ty* t) -> std::optional<ConstValue>
{
  // The null pointer is the Int 0 of its type: its type chooses the function a constant calls with it (`Taker(Text())` of
  // `using Text = const char*;`).
  if (v.kind == ConstValue::Kind::Int && v.i == 0)
    return ConstValue::integer(0, t);
  if (t->kind != TyKind::Pointer || !t->inner)
    return std::nullopt;
  // (The pointee's own type, but for the const of each level: `const char* const* all = words;` of `char* words[2]`, `const i32
  // (*row)[3] = grid;`, [conv.qual]. Until 2026-12-23 only the first level's: no constant, so such a global was made at startup.)
  const Ty* want = types.unqualified(t->inner);
  const Ty* vt = v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
  if (v.isPointer() && vt && vt->kind == TyKind::Pointer && vt->inner && types.similar(vt->inner, want))
    return ConstValue::pointer(t, v.parts, v.i);
  if (v.isCast() && vt && vt->kind == TyKind::Pointer && vt->inner)
  {
    // (`(Handler)&slot` given to a member of that type: the same pointer, as a const one, a void* or one without its noexcept)
    const Ty* have = types.unqualified(vt->inner);
    const bool function = want->kind == TyKind::Function && have->kind == TyKind::Function && (!want->isNoexcept() || have->isNoexcept()) &&
                          types.withNoexcept(have, false) == types.withNoexcept(want, false);
    return want->kind == TyKind::Void || function || types.similar(have, want) ? std::optional(ConstValue::cast(t, v.parts->front())) : std::nullopt;
  }
  // A lambda with nothing in its brackets as a pointer to function ([expr.prim.lambda.closure] 8, a constant since C++17):
  // the address of the function the code generator makes of it (lambdaThunk), a target of no declaration owned by the
  // closure type, with the arguments of the template instance that made the closure, if one did (constClosure). Until
  // 2026-12-04 no constant: OpenTTD's widget table, `NWidgetFunction([]() -> ... { ... })` in a constexpr array of
  // NWidgetPart.
  if (v.isObject() && vt && vt->kind == TyKind::Lambda && want->kind == TyKind::Function)
  {
    LambdaExpr* l = lambdaOf(vt);
    if (!l || !l->captures.empty() || l->defaultCapture)
      return std::nullopt;
    ConstTarget function;
    function.owner = vt;
    {
      std::lock_guard lock(closureInstanceMutex);
      if (auto it = closureInstanceArgs.find(vt); it != closureInstanceArgs.end())
        function.args = it->second;
    }
    return ConstValue::address(t, std::move(function));
  }
  if (v.isAddress() && vt && vt->kind == TyKind::Pointer && vt->inner)
  {
    // `const Point* p = &origin;`, `void* p = &x;`, `const i32* const* p = &pointer;`, `Base* b = &derived;` (the base's part)
    const Ty* have = types.unqualified(vt->inner);
    if (have == want || want->kind == TyKind::Void || types.similar(have, want))
      return ConstValue::address(t, *v.target);
    // A function's address as a pointer to a function without its noexcept ([conv.fctptr]), and a noexcept function's as
    // a pointer to a noexcept one, which its address is though the type it is given here (declaredTypeOf's) has no
    // noexcept: `void (*const destroy)(void*) noexcept = &release;`, a table's `FunctionOperations(&This::copy,
    // &This::relocate, &This::destroy)`. Until 2026-12-07 the second was no constant, so such a table was made at startup,
    // and a global made before it read it as zero.
    if (want->kind == TyKind::Function && have->kind == TyKind::Function && types.withNoexcept(have, false) == types.withNoexcept(want, false) &&
        (!want->isNoexcept() || have->isNoexcept() || constFunctionIsNoexcept(*v.target)))
      return ConstValue::address(t, *v.target);
    if (std::optional<ConstPath> base = constPartPath(have, want, 0))
    {
      ConstTarget part = *v.target;
      part.path.append(base->begin(), base->end());
      return ConstValue::address(t, std::move(part));
    }
    if (v.target->storage)
    {
      // `(T*)p` of a void* or another pointer to the evaluation's own memory: to what is there,
      // when it is a T; malloc's bytes become Ts, also bytes typed as chars no one wrote yet
      // (`(E**)this->slots`).
      if (const Ty* there = constPointedType(v, 0); there && types.similar(there, want))
        return ConstValue::address(t, *v.target);
      if (std::optional<ConstValue> typed = constTypeAllocation(v, want, 0, have->kind != TyKind::Void))
        return ConstValue::address(t, *typed->target);
      // `static_cast<RbNode<E>*>(base)`: down to the object whose base part it points at.
      if (have->kind == TyKind::Class && want->kind == TyKind::Class)
        if (std::optional<ConstPath> base = constBasePath(want, have, 0); base && !base->empty() && v.target->path.size() >= base->size() &&
                                                                                     std::equal(base->begin(), base->end(), v.target->path.end() - base->size()))
        {
          ConstTarget whole = *v.target;
          whole.path.truncate(whole.path.size() - base->size());
          if (const Ty* there = constPointedType(ConstValue::address(t, whole), 0); there && types.unqualified(there) == want)
            return ConstValue::address(t, std::move(whole));
        }
    }
    return std::nullopt;
  }
  if (v.isObject() && vt && vt->kind == TyKind::Array && vt->inner && types.similar(vt->inner, want))
    return ConstValue::pointer(t, v.parts, 0);
  return std::nullopt;
}

auto GlobalScope::Impl::constCastPointer(const ConstValue& v, const Ty* t) -> std::optional<ConstValue>
{
  // Until 2026-12-23 no value, so that a table of handlers (`{"open", (Handler)&open}`: every table of Python's methods, oneTBB's
  // of the functions it looks for in a library) was filled at startup, and a global made before it read zeros.
  const Ty* to = t && !t->isReference() ? types.unqualified(t) : nullptr;
  if (!constStaticData() || !to || to->kind != TyKind::Pointer || !to->inner)
    return std::nullopt;
  const Ty* array = v.isObject() && v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
  const ConstValue from = v.isCast()                                                ? v.parts->front()
                        : array && array->kind == TyKind::Array && array->inner ? ConstValue::pointer(types.pointer(array->inner), v.parts, 0)
                                                                                    : v;
  const bool pointer = from.isPointer() || (from.isAddress() && from.target && !from.target->storage);
  if (!pointer && !(from.kind == ConstValue::Kind::Int && from.i != 0))
    return std::nullopt; // (an object of the evaluation itself, a class's object)
  const Ty* own = pointer && from.type ? types.unqualified(types.stripRef(from.type)) : nullptr;
  if (own && own->kind == TyKind::Pointer && own->inner && types.unqualified(own->inner) == types.unqualified(to->inner))
    return constPointerTo(from, to); // (cast back to its own type)
  return ConstValue::cast(to, from);
}

auto GlobalScope::Impl::constAsDeclared(std::optional<ConstValue> v, const Ty* t) -> std::optional<ConstValue>
{
  if (!v || !t)
    return v;
  const Ty* u = types.unqualified(types.stripRef(t));
  switch (u->kind)
  {
    case TyKind::Class:
      return v->isObject() && v->type && types.unqualified(types.stripRef(v->type)) == u ? v : std::nullopt;
    case TyKind::Lambda: // (a closure object, its captures its parts: constClosure)
      return v->isObject() && constSameLambda(v->type, u) ? v : std::nullopt;
    case TyKind::Array:
    {
      // An array of the element type, of the declared length (none written: any).
      const Ty* vt = v->isObject() && v->type ? types.unqualified(v->type) : nullptr;
      if (!vt || vt->kind != TyKind::Array || types.unqualified(vt->inner) != types.unqualified(u->inner) || (u->count && u->count != vt->count))
        return std::nullopt;
      return v;
    }
    case TyKind::MemberPointer:
      if (v->isMemberPointer())
        return ConstValue::address(u, *v->target, ConstValue::Kind::MemberPointer);
      return constMemberPointerTo(*v, u); // (the null one)
    case TyKind::Vector: // an SSE vector of this type (constVectorFrom's)
      return constIsObjectOf(*v, u) ? v : std::nullopt;
    case TyKind::Function:
    {
      // A reference to a function (`static constexpr auto& proc = CmdBuildRailroadTrack;`, `constexpr i32 (&f)(i32) = g;`):
      // the function's address, as the function's name gives it, a noexcept one's too ([conv.fctptr]); a call through the
      // reference runs it (constCallThrough). Until 2026-12-01 no constant: "the constexpr variable proc is no constant"
      // (OpenTTD's command traits), and a static_assert reading one declared with its type "cannot evaluate yet".
      const Ty* vt = v->isAddress() && v->target && v->target->decl && v->target->decl->kind == NodeKind::FunctionDecl && v->type
                   ? types.unqualified(types.stripRef(v->type)) : nullptr;
      const Ty* have = vt && vt->kind == TyKind::Pointer && vt->inner ? types.unqualified(vt->inner) : nullptr;
      if (!have || (have != u && types.withNoexcept(have, false) != u))
        return std::nullopt;
      return ConstValue::address(types.pointer(u), *v->target);
    }
    case TyKind::Void:
      return std::nullopt;
    case TyKind::Pointer: case TyKind::Nullptr:
      return constPointerTo(*v, u);
    default:
      // (`Direction d = side;` with an `implicit operator Direction()` of Side's own; until 2026-12-28 side's number as a Direction, silently)
      if (const std::optional<std::optional<ConstValue>> own = constEnumConversion(*v, u, false, 0))
        return *own;
      return u->isArithmetic() || u->kind == TyKind::Enum ? constConverted(v, u) : v;
  }
}

auto GlobalScope::Impl::constInitValue(Expr* init, const TypeContext& ctx, int depth, const Ty* declared) -> std::optional<ConstValue>
{
  // `&decode<3>` (or `decode<3>`) initializing a pointer to a function of a known type: a function template's other
  // arguments are that type's to deduce (constFunctionAddress's want), as the walk's bindTemplateAddress deduces them
  // where such a pointer is made at run time. Until 2026-11-30 the address was no constant (Unreal's TVariant Visit:
  // TWrapper's `static constexpr InvokeFn FuncPtr = &VisitApplyEncoded<EncodedIndex, VariantIndices...>;`, its Func and
  // Variants InvokeFn's parameters').
  // A reference to a function (`constexpr i32 (&f)(i32) = decode;`) the same: the instance of its type. A pointer to a member
  // function too: until 2026-12-23 `constexpr i32 (Q::*f)(i16) = &Q::get;` was the first get's in a constant, silently.
  if (const Ty* d = declared ? types.unqualified(types.stripRef(declared)) : nullptr;
      d && (((d->kind == TyKind::Pointer || d->kind == TyKind::MemberPointer) && d->inner && d->inner->kind == TyKind::Function) || d->kind == TyKind::Function) && init)
  {
    const Ty* function = d->kind == TyKind::Function ? d : d->inner;
    Expr* x = init->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(init)->args.size() == 1 ? static_cast<BraceInitExpr*>(init)->args[0] : init;
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<ParenExpr*>(x)->inner;
    auto* u = x && x->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(x) : nullptr;
    std::optional<P> op = u ? constOperator(u->op, u->isKeyword) : std::nullopt;
    if (op && *op == P::Amp && !u->postfix && d->kind != TyKind::Function)
      return constAddressOf(u->operand, ctx, depth + 1, d);
    auto* named = x && x->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(x) : nullptr;
    if (std::optional<std::optional<ConstValue>> chosen = named ? constOverloadOfType(named, d, ctx, depth, false) : std::nullopt)
      return *chosen; // of several functions, the one of the target's type
    if (x && x->kind == NodeKind::NameExpr)
      if (Decl* f = static_cast<NameExpr*>(x)->resolved; f && f->kind == NodeKind::FunctionDecl && !f->templateParams.empty() && !constLocal(x, ctx))
        return constFunctionAddress(static_cast<FunctionDecl*>(f), static_cast<NameExpr*>(x)->name, ctx, depth + 1, function);
  }
  if (init && init->kind == NodeKind::BraceInitExpr)
  {
    auto* b = static_cast<BraceInitExpr*>(init);
    if (b->args.empty() && declared && enumWithConstructors(declared))
      return constEnumConstruct(declared, {}, depth + 1); // `Dir d = {};`: its default constructor
    if (b->args.empty())
      return ConstValue::integer(0);
    return b->args.size() == 1 ? constValue(b->args[0], ctx, depth) : std::nullopt;
  }
  return constValue(init, ctx, depth);
}

auto GlobalScope::Impl::constObjectType(Expr* object, const TypeContext& ctx, bool arrow) -> const Ty*
{
  const Ty* t = object->ty && object->ty->isKnown() && !types.isDependent(object->ty) && !mentionsUnknown(object->ty)
              ? object->ty : typeOfSignatureExpression(object, ctx);
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (t && arrow)
    t = (t->kind == TyKind::Pointer || t->kind == TyKind::Array) && t->inner ? types.unqualified(t->inner) : nullptr;
  return t && t->kind == TyKind::Class && !types.isDependent(t) && !mentionsUnknown(t) ? t : nullptr;
}

auto GlobalScope::Impl::descriptorTypeOf(Expr* base, const TypeContext& ctx) -> const Ty*
{
  // The descriptor base names: a for constexpr's variable bound in ctx is that element's. In a function run at compile
  // time the loop's body is shared by its elements (constForConstexpr binds the variable per element in ctx's subst),
  // and the type the walker stored on the expression is the last element's: until 2026-11-25 every element read the last
  // one's m.name, m.hasInitializer, f.isNoDiscard (`same("y", m.name)` true for every member: the prototype explorer's
  // hidden-member check). Else the expression's own type, as before.
  if (base && base->kind == NodeKind::NameExpr && ctx.subst)
    if (Decl* d = static_cast<NameExpr*>(base)->resolved; d && d->kind == NodeKind::TemplateParamDecl)
      for (size_t i = ctx.subst->pairs.size(); i-- > 0;)
        if (ctx.subst->pairs[i].param == d && ctx.subst->pairs[i].type)
          return ctx.subst->pairs[i].type;
  // (a name nothing resolved yet, the parser's `a` in `a.type::baseID`'s decltype: the loop variable of that name bound in
  // ctx, when it is a descriptor)
  if (base && base->kind == NodeKind::NameExpr && ctx.subst && !static_cast<NameExpr*>(base)->resolved &&
      static_cast<NameExpr*>(base)->name.parts.size() == 1)
    for (size_t i = ctx.subst->pairs.size(); i-- > 0;)
      if (const Subst::Pair& p = ctx.subst->pairs[i]; p.type && p.param && p.param->kind == NodeKind::TemplateParamDecl &&
                                                      static_cast<TemplateParamDecl*>(p.param)->name == static_cast<NameExpr*>(base)->name.parts[0].symbol &&
                                                      types.stripRef(p.type)->kind == TyKind::Member)
        return p.type;
  if (!base)
    return nullptr;
  return base->ty && base->ty->isKnown() && !types.isDependent(base->ty) ? base->ty : typeOfSignatureExpression(base, ctx);
}

auto GlobalScope::Impl::constDescriptorTag(MemberExpr* m, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "tag")
    return std::nullopt;
  const Ty* t = descriptorTypeOf(m->base, ctx);
  t = t ? types.stripRef(t) : nullptr;
  size_t index = 0;
  ClassDecl* u = t && t->kind == TyKind::Member ? Walker::alternativeOf(t, index) : nullptr;
  if (!u || !u->tagEnum)
    return std::nullopt;
  auto& enumerators = static_cast<EnumDecl*>(u->tagEnum)->enumerators;
  if (index >= enumerators.size() || enumerators[index]->kind != NodeKind::EnumeratorDecl)
    return std::nullopt;
  if (Subst s = memberSubst(t->args[0], u->ownScope, depth + 1); !s.pairs.empty())
    return constValueOfDecl(enumerators[index], ctx, depth + 1, &s); // (the tag of a class template's instance)
  return constValueOfDecl(enumerators[index], ctx, depth + 1);
}

auto GlobalScope::Impl::constDescriptorHasInitializer(MemberExpr* m, const TypeContext& ctx) -> std::optional<ConstValue>
{
  // `m.hasInitializer`: whether a member descriptor's member has a default member initializer (design.md 8.3), a bool.
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "hasInitializer")
    return std::nullopt;
  const Ty* t = descriptorTypeOf(m->base, ctx);
  t = t ? types.stripRef(t) : nullptr;
  size_t index = 0;
  if (!t || t->kind != TyKind::Member || !t->decl || t->decl->kind != NodeKind::VariableDecl || Walker::alternativeOf(t, index))
    return std::nullopt;
  return ConstValue::integer(static_cast<VariableDecl*>(t->decl)->init ? 1 : 0, types.boolType());
}

auto GlobalScope::Impl::constReflectionSize(MemberExpr* m, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // `members(T).size`, `alternatives(U).size`: how many descriptors the list holds (design.md 8.3), a u64.
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "size")
    return std::nullopt;
  const Ty* cls = nullptr;
  ReflectionList which = ReflectionList::Members;
  std::vector<const Ty*> elements;
  if (!reflectionListType(m->base, ctx, cls, which, depth + 1) || !reflectedElementsOf(cls, which, elements, depth + 1))
    return std::nullopt;
  return ConstValue::integer(int64_t(elements.size()), types.sizeType());
}

auto GlobalScope::Impl::constDescriptorName(MemberExpr* m, const TypeContext& ctx) -> std::optional<ConstValue>
{
  // `m.name`: the member's, alternative's or function's name, the char array a string literal is (constString).
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "name")
    return std::nullopt;
  const Ty* t = descriptorTypeOf(m->base, ctx);
  t = t ? types.stripRef(t) : nullptr;
  if (!t || t->kind != TyKind::Member || !t->decl)
    return std::nullopt;
  std::string_view name;
  size_t index = 0;
  if (ClassDecl* u = Walker::alternativeOf(t, index))
  {
    // an alternative's: its tag's enumerator's, as the code generator names it
    if (!u->tagEnum || index >= static_cast<EnumDecl*>(u->tagEnum)->enumerators.size() ||
        static_cast<EnumDecl*>(u->tagEnum)->enumerators[index]->kind != NodeKind::EnumeratorDecl)
      return std::nullopt;
    name = symbols.name(static_cast<EnumeratorDecl*>(static_cast<EnumDecl*>(u->tagEnum)->enumerators[index])->name);
  }
  else if (t->decl->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(t->decl)->name.empty())
    name = symbols.name(static_cast<FunctionDecl*>(t->decl)->name.last().symbol);
  else if (t->decl->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(t->decl)->name.empty())
    name = symbols.name(static_cast<VariableDecl*>(t->decl)->name.last().symbol);
  else if (t->decl->kind == NodeKind::EnumeratorDecl)
    name = symbols.name(static_cast<EnumeratorDecl*>(t->decl)->name);
  else
    return std::nullopt;
  if (!constMayMake(name.size() + 1))
    return std::nullopt;
  const Ty* ch = types.charType(8, false);
  std::vector<ConstValue> chars;
  chars.reserve(name.size() + 1);
  for (char c : name)
    chars.push_back(ConstValue::integer(int64_t(static_cast<signed char>(c)), ch));
  chars.push_back(ConstValue::integer(0, ch));
  const Ty* type = types.array(types.qualified(ch, true, false), uint32_t(chars.size())); // (the type first: constString)
  return ConstValue::object(type, std::move(chars));
}

auto GlobalScope::Impl::constDescriptorIsNoDiscard(MemberExpr* m, const TypeContext& ctx) -> std::optional<ConstValue>
{
  // `f.isNoDiscard`: whether a methods(T) descriptor's function is declared [[nodiscard]] (design.md 8.3), a bool.
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "isNoDiscard")
    return std::nullopt;
  const Ty* t = descriptorTypeOf(m->base, ctx);
  t = t ? types.stripRef(t) : nullptr;
  if (!t || t->kind != TyKind::Member || !t->decl || t->decl->kind != NodeKind::FunctionDecl)
    return std::nullopt;
  return ConstValue::integer((t->decl->attributes & ATTR_NoDiscard) ? 1 : 0, types.boolType());
}

auto GlobalScope::Impl::constSteps() -> uint64_t&
{
  static thread_local uint64_t steps = 0;
  return steps;
}

auto GlobalScope::Impl::constStepBudget() -> uint64_t&
{
  static thread_local uint64_t budget = 1000000;
  return budget;
}

auto GlobalScope::Impl::constValueBudget() -> uint64_t&
{
  static thread_local uint64_t budget = 4000000;
  return budget;
}

auto GlobalScope::Impl::constBudgetWhy(uint64_t budget, const char* what) -> std::string
{
  std::string number = budget == 1000000 ? "a million" : budget == 4000000 ? "four million"
                     : budget % 1000000 == 0 ? std::to_string(budget / 1000000) + " million" : std::to_string(budget);
  return "an evaluation of more than " + number + " " + what;
}

auto GlobalScope::Impl::constCalls() -> int&
{
  static thread_local int calls = 0;
  return calls;
}

auto GlobalScope::Impl::constActive() -> int&
{
  static thread_local int active = 0;
  return active;
}

auto GlobalScope::Impl::constValue(Expr* e, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // (the innermost expression that has no value names the place a refusal without a reason of its own gives; one whose
  // failure the evaluation went on without is forgotten)
  const ConstWhere before = constUnevaluated();
  std::optional<ConstValue> v = constOutermost(
    [&]
    {
      std::optional<ConstValue> value = constValueIn(e, ctx, depth);
      // (`static_cast<const Shape&>(square)`: the object it is a part of, for a virtual call on it)
      if (value && value->basePart && !value->target && constPolymorphic(value->type))
        if (std::optional<ConstPlace> place = constObjectPlace(e, ctx, depth))
          value->target = std::make_shared<const ConstTarget>(constStorageTarget(*place));
      return value;
    },
    depth);
  if (v)
    constUnevaluated() = before;
  else if (e && constUnevaluated().file == before.file && constUnevaluated().token == before.token)
  {
    // (from its first token on: a call's own is its `(`, a cast's the type's)
    const Expr* first = e;
    while (first->kind == NodeKind::CallExpr && static_cast<const CallExpr*>(first)->callee)
      first = static_cast<const CallExpr*>(first)->callee;
    constUnevaluated() = constHere(first);
  }
  return v;
}

auto GlobalScope::Impl::constEvaluating() -> int&
{
  static thread_local int evaluating = 0;
  return evaluating;
}

auto GlobalScope::Impl::constGlobalValues() -> std::map<std::pair<Decl*, std::vector<const Ty*>>, ConstValue>&
{
  static thread_local std::map<std::pair<Decl*, std::vector<const Ty*>>, ConstValue> values;
  return values;
}

auto GlobalScope::Impl::constClosureMakers() -> std::unordered_map<const Ty*, LambdaExpr*>&
{
  static thread_local std::unordered_map<const Ty*, LambdaExpr*> makers;
  return makers;
}

auto GlobalScope::Impl::constNamedReturns() -> std::unordered_map<const Stmt*, VariableDecl*>&
{
  static thread_local std::unordered_map<const Stmt*, VariableDecl*> candidates;
  return candidates;
}

auto GlobalScope::Impl::byteLayouts() -> std::unordered_map<const Ty*, KeptByteLayout>&
{
  static thread_local std::unordered_map<const Ty*, KeptByteLayout> layouts;
  return layouts;
}

auto GlobalScope::Impl::constValueIn(Expr* e, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  if (!e || depth > 512)
    return std::nullopt;
  if (depth > 64 && !stackRoomLeft())
    return evaluationTrip("an evaluation nested deeper than the compiler's stack"), std::nullopt;
  struct Active
  {
    Active()
    {
      if (constActive()++ == 0)
      {
        constSteps() = 0;
        constValuesMade() = 0; // (per evaluation, as the steps: a thread's earlier ones count for nothing)
      }
    }
    ~Active() { --constActive(); }
  } active;
  if (++constSteps() > constStepBudget())
  {
    if (constWhy().empty())
      constWhy() = constBudgetWhy(constStepBudget(), "steps");
    return std::nullopt;
  }
  // An array of the run's own (a local, a part of one) where a value is wanted: the address of its
  // first element there (array-to-pointer conversion), as `&a[0]` is: also one of the object a
  // constructor builds, or a member function runs on (where that is a copy, the address dangles
  // once the call ends). One the run holds a copy of through a reference it could not bind is
  // still a pointer into that value.
  // (A cast to a reference to the array, `(T&&)c`, `static_cast<T&&>(c)`, designates it as its name does.)
  bool designates = e->kind == NodeKind::NameExpr || e->kind == NodeKind::MemberExpr || e->kind == NodeKind::IndexExpr || constReferenceCast(e).second ||
                    constNamedOperand(e, depth);
  if (const Ty* at = designates && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
      at && at->kind == TyKind::Array && at->inner && !constFrames().empty() && constPure(e))
    if (std::optional<ConstPlace> place = constPlaceOf(e, ctx, depth + 1))
      if (ConstPlace whole = constResolve(*place); constAddressable(whole))
      {
        const Ty* element = types.unqualified(types.stripRef(place->type ? place->type : at));
        if (element->kind == TyKind::Array && element->inner)
        {
          ConstTarget first = constStorageTarget(whole);
          first.path.push_back(0);
          return ConstValue::address(types.pointer(element->inner), std::move(first));
        }
      }
  // A named array of static storage where a value is wanted (`constexpr const Tile* first = tiles;`, `pick(tiles)` of a
  // pointer parameter): the address of its first element, as `&tiles[0]` is, the variable's own ([conv.array]; an address
  // constant, [expr.const] 13), whether or not a constant expression may read its elements (a const array of no
  // constexpr). Until 2026-12-02 it was the array's value, and the pointer one into a copy of it, which code generation
  // emitted beside the array: `first == &tiles[0]` was false, at compile time and at run time, silently; and of a const
  // array of no constexpr no constant. (Where the array itself is wanted, its place: a reference bound to it, a range-for,
  // a Span made from it, constStaticPlace. Not a function's static local, whose value is the array's as before: a
  // debugValue's rule reads std::snakeName's `return text.chars;` as text.)
  if (const Ty* at = designates && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
      at && at->kind == TyKind::Array && at->inner && constPure(e) && !constLocal(e, ctx))
    if (std::optional<ConstDesignated> a = constDesignated(e, ctx, depth + 1);
        a && !a->target.storage && a->target.decl && a->target.decl->kind == NodeKind::VariableDecl && !(a->target.decl->flags & DF_ThreadLocal) &&
        (constAutomatic(a->target.decl) || !(a->target.decl->parent && a->target.decl->parent->kind == NodeKind::FunctionDecl)) && a->type &&
        !a->type->isReference()) // (a thread_local's address is no constant, [expr.const] 11)
      if (const Ty* array = types.unqualified(a->type); array->kind == TyKind::Array && array->inner)
      {
        ConstTarget first = a->target;
        first.path.push_back(0);
        return ConstValue::address(types.pointer(array->inner), std::move(first));
      }
  // `item(1).m`, `rows()[1]`: a part of what a call's reference result refers to, the call run once: the array where it is.
  // (Its value was a copy's: `constexpr const int* m = item(1).m;` pointed into the copy, silently.) And one that an index
  // with a call or a side effect names, `grid[row++]`, `grid[std::size(grid) - 1]`: until 2026-12-23 no constant.
  if (const Ty* at = (e->kind == NodeKind::MemberExpr || e->kind == NodeKind::IndexExpr) && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
      at && at->kind == TyKind::Array && at->inner && (constPartOfCall(e) || !constPure(e)))
  {
    std::optional<ConstValue> ran;
    setCallPlaceRan(false);
    if (std::optional<ConstPlace> place = constPlaceOf(e, ctx, depth + 1, true, &ran))
    {
      ConstPlace whole = constResolve(*place);
      std::optional<ConstTarget> first = constAddressable(whole) ? std::optional<ConstTarget>(constStorageTarget(whole)) : std::nullopt;
      if (!first || (first->decl && first->decl->parent && first->decl->parent->kind == NodeKind::FunctionDecl))
        return constRead(whole); // (a function's static local's: its value, as above)
      first->path.push_back(0);
      return ConstValue::address(types.pointer(at->inner), std::move(*first));
    }
    if (ran)
      return ran;
    if (constCallPlaceRan)
      return std::nullopt; // (it ran, and gave no place: never run twice)
  }
  switch (e->kind)
  {
    case NodeKind::NameExpr: return constName(static_cast<NameExpr*>(e), ctx);
    case NodeKind::MemberExpr:
    {
      // `Enum::Value` is parsed as a name; `object.member` is a constant when the member is an
      // enumerator or a static constexpr variable (a trait object's value), read for the
      // object's class instance.
      auto* m = static_cast<MemberExpr*>(e);
      if (m->dynamicMember || m->member.parts.empty())
        return std::nullopt;
      if (std::optional<ConstValue> tag = constDescriptorTag(m, ctx, depth))
        return tag;
      if (std::optional<ConstValue> size = constReflectionSize(m, ctx, depth))
        return size;
      if (std::optional<ConstValue> noDiscard = constDescriptorIsNoDiscard(m, ctx))
        return noDiscard;
      if (std::optional<ConstValue> value = constDescriptorValue(m, ctx, depth))
        return value;
      if (std::optional<ConstValue> named = constDescriptorName(m, ctx))
        return named;
      if (std::optional<ConstValue> has = constDescriptorHasInitializer(m, ctx))
        return has;
      if (m->member.parts.size() != 1)
        return m->base && m->resolved && m->resolved->kind == NodeKind::VariableDecl && !(m->resolved->flags & (DF_Static | DF_Typedef))
                 ? constMemberRead(m, ctx, depth) // `b.A::v`: the data member of the base the qualifier names
                 : std::nullopt;
      Decl* d = m->resolved;
      if (d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Static))
        return constMemberRead(m, ctx, depth); // `point.x`, `this->count`
      if (!d && m->base)
        if (std::optional<ConstValue> field = constMemberRead(m, ctx, depth))
          return field; // in a body no walk has typed yet (constFieldNamed)
      auto isConstant = [](Decl* x) {
        return x && ((x->kind == NodeKind::VariableDecl && (x->flags & DF_Static)) || x->kind == NodeKind::EnumeratorDecl);
      };
      if (d && !isConstant(d))
        return std::nullopt;
      Scope* foundIn = d && d->parent ? d->parent->ownScope : nullptr;
      const Ty* object = m->base && (!d || d->kind == NodeKind::VariableDecl || d->kind == NodeKind::EnumeratorDecl) ? constObjectType(m->base, ctx, m->op == P::Arrow) : nullptr;
      if (!d && object)
        if (Lookup l = instanceMember(object, m->member.parts[0].symbol, depth); l.found != Found::No) // (`object.N`: a member, never the template's N)
        {
          d = l.decl;
          foundIn = l.foundIn;
        }
      if (!isConstant(d))
        return std::nullopt;
      if (d->kind == NodeKind::VariableDecl && object)
        if (Subst s = memberSubst(object, d, foundIn, depth + 1); !s.pairs.empty())
          return memberConstant(d, ctx, s);
      if (d->kind == NodeKind::EnumeratorDecl && object)
        if (Subst s = memberSubst(object, d, foundIn, depth + 1); !s.pairs.empty())
          return constValueOfDecl(d, ctx, depth + 1, &s); // `s.V`, an enumerator of the object's instance
      return constValueOfDecl(d, ctx, depth + 1);
    }
    case NodeKind::CallExpr: return constCall(static_cast<CallExpr*>(e), ctx, depth);
    case NodeKind::NewExpr: return constNew(static_cast<NewExpr*>(e), ctx, depth);
    case NodeKind::DeleteExpr: return constDelete(static_cast<DeleteExpr*>(e), ctx, depth);
    case NodeKind::ThisExpr:
    {
      // `this` as a pointer: the address of the object the function runs on; in a kpp enum's constructor, the value
      // it makes (design.md 8.4: `this` is the value; constEnumConstruct).
      std::optional<ConstPlace> self = constThisPlace(ctx);
      if (self && self->type && types.unqualified(types.stripRef(self->type))->kind == TyKind::Enum)
        return constRead(*self);
      if (!self || !self->type || !constAddressable(*self))
        return std::nullopt;
      return ConstValue::address(types.pointer(self->type), constStorageTarget(*self));
    }
    case NodeKind::CallerExpr:
      return constCallerLocation(static_cast<CallerExpr*>(e));
    case NodeKind::LiteralExpr:
    {
      auto* l = static_cast<LiteralExpr*>(e);
      if (l->literalKind == TokenKind::Keyword)
      {
        if (l->keyword == Kw::true_ || l->keyword == Kw::false_)
          return ConstValue::integer(l->keyword == Kw::true_, types.boolType());
        if (l->keyword == Kw::nullptr_) // the null pointer constant (`fold = nullptr` as a template argument)
          return ConstValue::integer(0, types.nullptrType());
        return std::nullopt;
      }
      if (l->literalKind == TokenKind::String)
        return constString(l, ctx); // an array of chars
      // Spelled by the tokens of the file it was parsed from: the context's may be another file's
      // (a template argument written in one file, typed in another's walk).
      const std::vector<Token>* toks = l->file && l->file->tokens ? l->file->tokens : ctx.tokens ? ctx.tokens : fallbackTokens;
      std::string_view text = l->file && l->file->tokens ? l->file->text : ctx.tokens ? ctx.text : fallbackText;
      if ((l->literalKind != TokenKind::Number && l->literalKind != TokenKind::Char) || !toks || l->token >= toks->size())
        return std::nullopt;
      const Token& t = (*toks)[l->token];
      if (t.getKind() != l->literalKind)
      {
        if (constWhy().empty())
          constWhy() = "a literal read with another file's tokens (a compiler bug)"; // never a wrong value
        return std::nullopt;
      }
      std::string spliced;
      return constArith().literal(l->literalKind, tokenSpelling(text, t, spliced));
    }
    case NodeKind::ParenExpr: return constKeeping(keeps, [&] { return constValue(static_cast<ParenExpr*>(e)->inner, ctx, depth + 1); });
    case NodeKind::CastExpr: return constCastValue(static_cast<CastExpr*>(e)->type, static_cast<CastExpr*>(e)->operand, ctx, depth, CastForm::C);
    case NodeKind::NamedCastExpr:
      if (static_cast<NamedCastExpr*>(e)->castKind == Kw::dynamic_cast_)
        return constDynamicCast(static_cast<NamedCastExpr*>(e), ctx, depth);
      return constCastValue(static_cast<NamedCastExpr*>(e)->type, static_cast<NamedCastExpr*>(e)->operand, ctx, depth,
                            static_cast<NamedCastExpr*>(e)->castKind == Kw::reinterpret_cast_ ? CastForm::Reinterpret : CastForm::Static);
    case NodeKind::FunctionalCastExpr:
    {
      auto* f = static_cast<FunctionalCastExpr*>(e);
      bool noValue = f->args.empty() || (f->args.size() == 1 && f->args[0] && f->args[0]->kind == NodeKind::BraceInitExpr &&
                                         static_cast<BraceInitExpr*>(f->args[0])->args.empty());
      const Ty* t = constCastType(f, ctx, depth);
      if (t && t->isReference())
      {
        // `T(x)`, `T{x}` with T a reference type: what a cast, or a variable of that type, names
        Expr* list = listByName(f, t);
        Expr* operand = list ? constNamedBy(list, t, depth) : castByName(f, t);
        if (operand)
          return constCastValue(t, operand, ctx, depth, list ? CastForm::Static : CastForm::C);
        if (!list || !(t->kind == TyKind::RRef || t->inner->isConst))
          return std::nullopt;
        if (!constTempList())
          return constListedFor(t, list, true, ctx, depth);
        const std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOf(f, ctx, depth + 1, true); });
        return at ? constRead(*at) : std::nullopt;
      }
      if (std::optional<std::optional<ConstValue>> made = constKeeping(keeps, [&] { return constClassCast(f, t, ctx, depth); }))
        return *made;
      if (enumWithConstructors(t) && (noValue || f->args.size() > 1))
      {
        // `Dir()`, `Dir(1, 2)` of a kpp enum with constructors: the one the arguments choose makes it (kovarex, 2026-11-11),
        // never the zero (`Dir(2)` of one number stays the conversion below).
        std::vector<ConstValue> values;
        if (!noValue && !constArguments(f->args, ctx, depth, values))
          return std::nullopt;
        return constEnumConstruct(t, values, depth + 1);
      }
      if (t && noValue && types.unqualified(t)->kind == TyKind::Lambda)
        return constEmpty(t, true, depth + 1); // `F{}` of a closure's type
      if (t && types.unqualified(t)->kind == TyKind::Vector)
      {
        // `__m128{x, y, z, w}`, `__m128{}`: the lanes, the rest zero (constVectorFrom); `__m128(v)` of a vector of the
        // type, that vector (a scalar's, a splat or a reinterpretation at run time, is no constant).
        bool list = f->braced || (f->args.size() == 1 && f->args[0] && f->args[0]->kind == NodeKind::BraceInitExpr);
        Span<Expr*> values = f->args.size() == 1 && f->args[0] && f->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(f->args[0])->args : f->args;
        std::vector<ConstValue> given;
        if (!constArguments(values, ctx, depth, given))
          return std::nullopt;
        if (!list && (given.size() != 1 || !constIsObjectOf(given[0], types.unqualified(t))))
          return std::nullopt;
        return constVectorFrom(t, given, depth + 1);
      }
      if (noValue)
        return constConverted(ConstValue::integer(0), t); // `int()`, `T{}`: zero
      Expr* arg = f->args.size() == 1 ? f->args[0] : nullptr;
      if (arg && arg->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(arg)->args.size() == 1)
        arg = static_cast<BraceInitExpr*>(arg)->args[0]; // `int{x}`
      return arg ? constCastOf(arg, t, ctx, depth) : std::nullopt;
    }
    case NodeKind::RequiresExpr:
      if (ctx.variableTemplate && ctx.subst)
      {
        // In `hasBegin<Vector<int>>`'s initializer: the requirements for these arguments.
        std::optional<bool> b = requirementsHold(static_cast<RequiresExpr*>(e), ctx.variableTemplate, *ctx.subst);
        return b ? std::optional<ConstValue>(ConstValue::integer(*b, types.boolType())) : std::nullopt;
      }
      if (std::optional<bool> met = requirementsMet(static_cast<RequiresExpr*>(e), ctx))
        return ConstValue::integer(*met, types.boolType());
      return std::nullopt;
    case NodeKind::HeldExpr:
      // (an object as it is now, a number as it was given)
      if (auto it = constHeldOperands().find(static_cast<HeldExpr*>(e)->holder); it != constHeldOperands().end())
        return it->second.at && constObjectClass(it->second.value) ? constRead(*it->second.at) : std::optional<ConstValue>(it->second.value);
      return std::nullopt;
    case NodeKind::DefaultValueExpr: // what `a?->b` gives where a is not set
    {
      const Ty* t = e->ty && e->ty->isKnown() && !types.isDependent(e->ty) ? types.unqualified(types.stripRef(e->ty)) : nullptr;
      if (t && t->kind == TyKind::Void)
        return ConstValue::integer(0, types.voidType());
      if (t && t->kind == TyKind::Pointer)
        return ConstValue::integer(0, t);
      if (t && (t->isArithmetic() || t->kind == TyKind::Enum))
        return constArith().convert(ConstValue::integer(0, types.intType()), t);
      return t && t->kind == TyKind::Class ? constConstructFrom(t, {}, ctx, depth) : std::nullopt; // (an empty Optional)
    }
    case NodeKind::ConditionalExpr:
    {
      // `isSigned<T> ? count - 1 : count`: only the branch taken has to be a constant. Its value
      // takes the type of the whole expression when the walk typed both branches with types
      // that hold for every instance (`flag ? -1 : 0u` is unsigned).
      // (one that no walk has typed yet, typed as a walk does: its type is what its operands are converted to. Until 2026-12-23
      // `Num<(wide ? 3 : 2.5) / 2 * 4>` of a data member's type, asked for by another file's walk before its own file's, was
      // Num<4>, silently: spec templates/constant_asked_for_before_its_declaration_is_walked)
      auto* c = static_cast<ConditionalExpr*>(constWalked(e, ctx));
      ConstObject operand;
      const std::optional<bool> holds = constConditionOf(c, ctx, depth, operand);
      if (!holds)
        return std::nullopt;
      if (!c->then) // `a ?: b` of C
      {
        if (!*holds)
          return constValue(c->else_, ctx, depth + 1);
        if (operand.at && operand.category == 0)
          operand.at->binding().owns = false; // (a itself is the result, no temporary)
        return operand.value;
      }
      const HeldConstant held(c->cond, operand); // `a ?: b`, `a?->b`: a evaluated once
      Expr* picked = *holds ? c->then : c->else_;
      if (const Ty* t = constConditionalValue(c))
        return constKeeping(keeps, [&] { return constInitialize(t, picked, ctx, depth + 1); }); // `c ? line : Line("a")`: an object of its own, copied from line
      if (constOperandConverts(picked, c))
      {
        std::optional<ConstPlace> at = constOperandPlace(picked, c->ty, ctx, depth + 1); // `first ? line : wrapper`
        return at ? constRead(*at) : std::nullopt;
      }
      // `first ? count : number` with `operator i32()`: an object's own value of the conditional's type
      const Ty* made = c->ty && c->ty->isKnown() && !types.isDependent(c->ty) ? types.unqualified(types.stripRef(c->ty)) : nullptr;
      if (made && (made->isArithmetic() || made->kind == TyKind::Enum || made->kind == TyKind::Pointer) && picked && picked->ty &&
          types.unqualified(types.stripRef(picked->ty))->kind == TyKind::Class)
        return constInitialize(made, picked, ctx, depth + 1);
      std::optional<ConstValue> v = constConditionalPart(constValue(picked, ctx, depth + 1), c, depth);
      auto scalar = [this](const Ty* t) {
        t = t ? types.unqualified(types.stripRef(t)) : nullptr;
        return t && (t->isArithmetic() || t->kind == TyKind::Enum) && !types.isDependent(t) ? t : nullptr;
      };
      if (const Ty* t = scalar(c->ty); v && t && scalar(c->then->ty) && c->else_ && scalar(c->else_->ty))
        return constArith().convert(*v, t);
      return v;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      std::optional<P> op = constOperator(u->op, u->isKeyword);
      if (op && u->operand && u->operand->ty && types.unqualified(types.stripRef(u->operand->ty))->kind == TyKind::Enum)
        if (std::optional<std::optional<ConstValue>> called = constEnumUnary(u, *op, ctx, depth))
          return *called;
      if (op && (*op == P::PlusPlus || *op == P::MinusMinus))
        return constIncrement(u, *op == P::PlusPlus, ctx, depth);
      if (op && *op == P::Star && !u->postfix)
      {
        if (u->operand && u->operand->kind == NodeKind::ThisExpr)
        {
          std::optional<ConstPlace> self = constThisPlace(ctx); // `*this` (a reference to the caller's object, in a place call)
          return self ? constRead(*self) : std::nullopt;
        }
        // (an object that a call gives by reference: where it is, which its operator* may change, as a named one)
        std::optional<ConstPlace> object;
        std::optional<std::optional<ConstValue>> placed = constPlacedOperand(u->operand, ctx, depth, object);
        if (!placed && constPure(u->operand))
          object = constPlaceOf(u->operand, ctx, depth + 1);
        std::optional<ConstValue> p = placed ? *placed : object ? constRead(*object) : constValue(u->operand, ctx, depth + 1);
        // (`**whole`, `*ref` of a reference to an array: the pointer the array converts to, not the array)
        if (const Ty* at = p && p->isObject() && p->type ? types.unqualified(types.stripRef(p->type)) : nullptr; at && at->kind == TyKind::Array && at->inner)
        {
          if (object)
            p = constValue(u->operand, ctx, depth + 1);
          if (p && p->isObject())
            p = constPointerTo(*p, types.pointer(at->inner));
        }
        if (p && p->isObject() && p->type && types.unqualified(p->type)->kind == TyKind::Class)
        {
          // `*optional`: the class's operator*, run on the object (where it is, when it has a place).
          if (!(u = constDecidedOperator(u, ctx)))
            return std::nullopt;
          const ConstOperand operand = constOperandOf(u->operand, *p, ctx, depth, placed.has_value(), object); // (a prvalue: a temporary of the full expression)
          if (u->call != OperatorCall::Builtin)
          {
            std::optional<std::optional<ConstValue>> called = constUnaryOperator(u, P::Star, *p, operand, ctx, depth);
            return called ? *called : std::nullopt;
          }
          p = constPointerOf(constOperandObject(*p, &operand, u->operand), false, depth); // `*scoped`: the pointer it converts to
        }
        // `*whole` of a pointer to an array, `*rows` of an array of arrays, where a value is wanted: the array's first
        // element's address ([conv.array]), as the array's name gives it. Its value was a copy's, so a pointer made from it
        // pointed into the copy: `constexpr const int* first = *whole;` was not the array's address, silently.
        if (const Ty* pt = p && p->isAddress() && p->type ? types.unqualified(types.stripRef(p->type)) : nullptr;
            pt && pt->kind == TyKind::Pointer && pt->inner && types.unqualified(pt->inner)->kind == TyKind::Array && types.unqualified(pt->inner)->inner)
        {
          if (!constAddressDereferenceable(*p, depth))
            return std::nullopt;
          ConstTarget first = *p->target;
          first.path.push_back(0);
          return ConstValue::address(types.pointer(types.unqualified(pt->inner)->inner), std::move(first));
        }
        if (p && p->isAddress())
          return p->target->decl && p->target->decl->kind == NodeKind::FunctionDecl ? p : constReadTarget(*p, depth + 1); // `(*f)(5)`: the function
        return p ? constDeref(*p) : std::nullopt;
      }
      if (op && *op == P::Amp && !u->postfix)
        return constAddressOf(u->operand, ctx, depth + 1); // of a global, a function, a member; no local's
      if (!op || u->postfix || (*op != P::Bang && *op != P::Minus && *op != P::Plus && *op != P::Tilde))
        return std::nullopt;
      std::optional<ConstPlace> place;
      const std::optional<std::optional<ConstValue>> placed = constPlacedOperand(u->operand, ctx, depth, place);
      std::optional<ConstValue> v = placed ? *placed : constValue(u->operand, ctx, depth + 1);
      // `+values`, `+&seven`, `+pointer`: the pointer the operand is or converts to ([expr.unary.op] 7), an array's to its
      // first element, a function's to it (Unreal's GetData of an array: `return +Container;`).
      if (*op == P::Plus && v)
      {
        const Ty* t = v->type ? types.unqualified(types.stripRef(v->type)) : nullptr;
        if (v->isPointer() || v->isAddress() || (t && t->kind == TyKind::Pointer))
          return v;
        if (v->isObject() && t && t->kind == TyKind::Array && t->inner)
          return constPointerTo(*v, types.pointer(t->inner)); // (a string literal's, a function's static array's)
        // (`+[](void* p) { ... }`: the pointer to the lambda's function, in a table that a constant holds: blenlib's Any)
        if (v->isObject() && t && t->kind == TyKind::Lambda)
          if (const Ty* pointer = closureFunctionPointer(t, ctx.subst))
            return constPointerTo(*v, pointer);
      }
      if (v && v->isObject())
      {
        if (!(u = constDecidedOperator(u, ctx)))
          return std::nullopt;
        // (the operand where it is, a prvalue a temporary of the full expression)
        const ConstOperand object = constOperandOf(u->operand, *v, ctx, depth, placed.has_value(), place);
        if (v->type)
          if (std::optional<std::optional<ConstValue>> called = constUnaryOperator(u, *op, *v, object, ctx, depth))
            return *called; // `-vector`
        if (*op == P::Bang)
        {
          std::optional<bool> t = constTruth(constOperandObject(*v, &object, u->operand), depth + 1); // `!optional`, by its conversion to bool
          return t ? std::optional<ConstValue>(ConstValue::integer(!*t, types.boolType())) : std::nullopt;
        }
        // `-token` of a class converting to a scalar, where the checker chose no operator function: the built-in
        // operator on the conversion it typed it by (Walker::builtinOperand, builtinOperandsOf), as codegen converts it.
        if (u->call == OperatorCall::Builtin && v->type && types.unqualified(types.stripRef(v->type))->kind == TyKind::Class)
        {
          const Ty* c = scalarConversionOf(v->type);
          if (!c && u->operand->ty && !builtinOperands(*op, conversionObject(argumentType(u->operand, u->operand->ty, types)), nullptr, &c, nullptr, nullptr))
            c = nullptr;
          std::optional<ConstValue> scalar = c ? constScalarFrom(constOperandObject(*v, &object, u->operand), types.unqualified(types.stripRef(c)), depth + 1) : std::nullopt;
          return scalar ? constArith().unary(*op, *scalar) : std::nullopt;
        }
        return std::nullopt;
      }
      if (v && u->call == OperatorCall::Undecided && !verifyInterpreterDecisions())
        if (std::optional<std::optional<ConstValue>> called = constUndecidedEnumOperator(*op, {*v}, ctx, depth))
          return *called; // (an enumeration's operator function, where no walk decided this one: `Value<-S>`)
      if (const std::optional<std::optional<ConstValue>> own = v && *op == P::Bang ? constEnumConversion(*v, types.boolType(), true, depth) : std::nullopt)
        return *own && (*own)->isScalar() ? std::optional<ConstValue>(ConstValue::integer(!(*own)->truthy(), types.boolType())) : std::nullopt; // (its `operator bool`)
      v = constOperandValue(u->operand, v, ctx, depth); // (`-u3` with an `unsigned u3 : 3`: an int)
      return v ? constArith().unary(*op, *v) : std::nullopt;
    }
    case NodeKind::BinaryExpr:
    {
      // `1 + 1 + ... + 0` (InputAction::inputActionCount, a term per action): the chain down the
      // left operands is evaluated in a loop, not nested once per term.
      if (auto* b = static_cast<BinaryExpr*>(e); !b->isKeyword && isAssignmentOperator(P(b->op)))
        return constAssign(b, ctx, depth);
      if (auto* b = static_cast<BinaryExpr*>(e); !b->isKeyword && (P(b->op) == P::DotStar || P(b->op) == P::ArrowStar))
        return constMemberPointerRead(b, ctx, depth);
      if (auto* b = static_cast<BinaryExpr*>(e); keeps && !b->isKeyword && P(b->op) == P::Comma && b->call == OperatorCall::Builtin)
      {
        // `Line line = (count(), Line{Text("a")});`: the object that the right operand makes
        std::optional<ConstValue> discarded = constValue(b->lhs, ctx, depth + 1);
        constTemporary(b->lhs, discarded);
        return discarded ? constKeeping(true, [&] { return constValue(b->rhs, ctx, depth + 1); }) : std::nullopt;
      }
      return constBinaryChain(static_cast<BinaryExpr*>(e), ctx, depth);
    }
    case NodeKind::ThrowExpr:
      constWhy() = constThrown(static_cast<ThrowExpr*>(e), ctx, depth); // (no constant: C++ rejects a throw in one)
      return std::nullopt;
    case NodeKind::LambdaExpr:
      return constKeeping(keeps, [&] { return constClosure(static_cast<LambdaExpr*>(e), e->ty, ctx, depth); }); // `auto twice = [k](int v) { ... };`
    case NodeKind::NoexceptExpr:
    {
      // The walk's answer (canThrow); its operand is not evaluated. A template's own walk left it to the
      // arguments at hand (`noexcept(noexcept(a = b))`): a copy typed under them says.
      // (So does one of a declaration that no walk has come to, asked for by another file's walk or a function above it. Until
      // 2026-12-23 it was no constant: an error, or a specialization not taken, silently, as the threads' timing had it.)
      int8_t value = static_cast<NoexceptExpr*>(e)->value;
      if (value < 0 && (ctx.subst || !e->ty))
      {
        Node* typed = nullptr;
        const Ty* t = typeUnder(e, ctx, OperandOf::None, &typed);
        value = t && t->isKnown() ? static_cast<NoexceptExpr*>(typed)->value : int8_t(-1);
      }
      if (value < 0)
        return std::nullopt;
      return ConstValue::integer(value, types.boolType());
    }
    case NodeKind::SizeofExpr:
    {
      auto* s = static_cast<SizeofExpr*>(e);
      // (`sizeof(long double)` and `alignof(long double)` in an imported C header, where C's is no double: no constant, never
      // those of kpp's)
      if (s->type && storesCLongDouble(s->type, ctx.scope, ctx.locals, depth + 1))
        return std::nullopt;
      if (s->isPack)
      {
        // `sizeof...(Renderers)` (a template argument: StaticVector<T, sizeof...(Renderers)>):
        // the number of elements the pack, a type pack or a function parameter pack, is bound to.
        const QualifiedName* name = s->type && s->type->kind == NodeKind::NamedType ? &static_cast<NamedType*>(s->type)->name
                                  : s->operand && s->operand->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(s->operand)->name : nullptr;
        if (!name || name->parts.size() != 1 || !ctx.subst)
          return std::nullopt;
        Lookup l = lookupQualified(*name, ctx, depth + 1);
        Decl* d = l.decl;
        if (!d) // `sizeof...(args)` where the context has no locals (the code generator's): what the walk found
          d = s->type && s->type->kind == NodeKind::NamedType ? static_cast<NamedType*>(s->type)->resolved
            : s->operand && s->operand->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(s->operand)->resolved : nullptr;
        const Ty* pack = nullptr;
        if (d && d->kind == NodeKind::TemplateParamDecl)
          pack = ctx.subst->findWhole(d); // (in an expansion's pattern too)
        else if (d && d->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(d)->isPack)
        {
          Subst whole;
          pack = declaredTypeOf(d, withPacksWhole(ctx, whole), depth + 1);
        }
        // (in the class template's own code its pack holds the parameter itself, no number of elements: until 2026-12-22 one, so
        // that `Num<sizeof...(Ts)>`, the result of a function which `using Alias = decltype(Holder::counted());` calls there, was
        // Num<1> in every instance, silently)
        if (!countedPack(pack))
          return std::nullopt;
        return ConstValue::integer(int64_t(pack->args.size()), types.sizeType());
      }
      const Ty* t = nullptr;
      // `sizeof(grid)`: the parser reads a lone name as a type; a variable's is its declared one, and
      // an enumerator's its enumeration (`sizeof(E::X)`: its underlying type's size, an unscoped
      // enumeration's int's). The name is what the walk found, or where it has not run yet what its lookup
      // finds (sizeofOperandDecl): a function parameter in a trailing requires clause (`requires (sizeof(v) <= 4)`,
      // pushFunctionParams) or in a trailing return type.
      Subst qualifier; // (the arguments of the class that the member is of: `sizeof(S<char>::a)`, whose bound is that instance's)
      Decl* named = s->type && s->type->kind == NodeKind::NamedType ? sizeofOperandDecl(static_cast<NamedType*>(s->type), ctx, depth, &qualifier) : nullptr;
      // `sizeof(copy)` in a class template's member, copy one of several `when` data members of the name (design.md 19):
      // the instance's own, whose condition holds under its arguments (none or two: no constant).
      if (named && named->kind == NodeKind::VariableDecl && named->when && named->whenKnown < 0 && ctx.subst && named->parent &&
          named->parent->kind == NodeKind::ClassDecl)
      {
        bool bound = true;
        for (Decl* p : effectiveParams(named->parent))
          bound = bound && ctx.subst->find(p);
        if (bound)
        {
          int holding = 0;
          bool undecided = false;
          named = whenMemberOf(named, *ctx.subst, holding, undecided, depth);
          if (!named)
            return std::nullopt;
        }
      }
      Expr* measured = s->operand;
      if (named && (((named->kind == NodeKind::VariableDecl || named->kind == NodeKind::ParamDecl) && !(named->flags & DF_Typedef)) ||
                    named->kind == NodeKind::EnumeratorDecl))
        t = sizeofOperandType(named, static_cast<NamedType*>(s->type), qualifier.pairs.empty() ? substOf(named, ctx) : &qualifier, ctx, depth + 1);
      else if (Expr* const subscript = expressionReading(s->type, ctx))
        measured = subscript;
      else if (s->type)
        t = convertType(s->type, ctx, depth + 1);
      Expr* operand = measured;
      while (operand && operand->kind == NodeKind::ParenExpr)
        operand = static_cast<ParenExpr*>(operand)->inner;
      if (!t && operand && operand->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(operand)->literalKind == TokenKind::String &&
          s->sizeofKind != Kw::alignof_)
      {
        // `sizeof("\033Lua")`: the literal is an array of its code units and the terminating null (typed as a pointer to them
        // elsewhere), so the array's size, not a pointer's.
        auto* literal = static_cast<LiteralExpr*>(operand);
        const ParsedFile* in = literal->file && literal->file->tokens ? literal->file : nullptr;
        const std::vector<Token>* toks = in ? in->tokens : ctx.tokens ? ctx.tokens : fallbackTokens;
        const std::string_view text = in ? in->text : ctx.tokens ? ctx.text : fallbackText;
        if (const auto units = toks ? stringLiteralUnits(types, text, *toks, literal->token) : std::nullopt)
          return ConstValue::integer(int64_t(units->size() + 1) * (units->unit->bits / 8), types.sizeType());
        return std::nullopt; // (a literal's size, never its pointer's)
      }
      // `sizeof(Resolve<C, Args...>(nullptr))` in a variable template under its arguments (Unreal's TModels_V): the operand
      // typed anew with them, as a decltype is; the walk's type is the generic one, its call the overload it could judge
      // without them (`Resolve(...)`, a char(&)[1]), so the trait was false for every concept, silently.
      // (and of a function's parameter pack in an expansion's pattern, `Numbers<sizeof(values + 1)...>`: the element's; and one
      // that the template's own walk left open, `sizeof(This::pick())` of a pick() for each kind of argument: Walker::choiceVaries)
      // (and one that no walk has typed yet: `template<> struct Count<sizeof(made())>`, `Num<sizeof(made())> result();`, asked for by
      // another file's walk or a function above it. Until 2026-12-23 it was no constant: an error, or the specialization not
      // taken, silently, as the threads' timing had it; spec templates/constant_asked_for_before_its_declaration_is_walked)
      const bool given = ctx.subst && !ctx.subst->empty();
      if (!t && measured &&
          (!measured->ty || (given && (mentionsBound(measured, *ctx.subst) || namesElement(measured, ctx) || namesInstanceMember(measured) ||
                                       !measured->ty->isKnown() || dependentPart(measured)))))
      {
        t = typeUnder(measured, ctx, OperandOf::Sizeof);
        if (!t || !t->isKnown() || types.isDependent(t))
          return std::nullopt; // (no constant, never the generic type)
      }
      if (!t && measured && measured->ty)
        t = measured->ty;
      // `sizeof(V)` of a value template parameter (the name read as a type, bound to a value): its type's (until
      // 2026-11-08 no constant: `int arr[sizeof(C) + 1]` in a class template was "no constant").
      if (t && types.stripRef(t)->kind == TyKind::Value && types.stripRef(t)->inner && types.stripRef(t)->inner->kind != TyKind::Value)
        t = types.stripRef(t)->inner;
      if (!t || !t->isKnown() || types.isDependent(t) || types.stripRef(t)->kind == TyKind::Pack) // (a pattern walked with its pack whole)
        return std::nullopt;
      std::optional<int64_t> n = s->sizeofKind == Kw::alignof_ ? constAlignOf(types.stripRef(t), depth + 1) : constSizeOf(types.stripRef(t), depth + 1);
      if (!n && constWhy().empty() && arrayWithoutLength(types.stripRef(t)))
        constWhy() = "an array without a length, or whose length is itself no constant, has no size";
      return n ? std::optional<ConstValue>(ConstValue::integer(*n, types.sizeType())) : std::nullopt;
    }
    case NodeKind::FoldExpr: return constFold(static_cast<FoldExpr*>(e), ctx, depth);
    case NodeKind::IndexExpr: return constIndex(static_cast<IndexExpr*>(e), ctx, depth);
    case NodeKind::BraceInitExpr:
      if (static_cast<BraceInitExpr*>(e)->text)
      {
        // A call's arguments packed for its Text parameter (design.md 14).
        std::vector<ConstValue> values;
        std::vector<std::optional<ConstPlace>> places;
        if (!constArguments(static_cast<BraceInitExpr*>(e)->args, ctx, depth, values, &places))
          return std::nullopt;
        return constTextOf(values, &places, 0, depth);
      }
      return constBraceList(static_cast<BraceInitExpr*>(e), ctx, depth); // its type decides later
    default:
      return std::nullopt;
  }
}

auto GlobalScope::Impl::packNamedIn(Node* n, const Subst& s, int depth, const LocalStack* locals, Scope* scope) -> Decl*
{
  if (!n || depth > maxNestedLevels)
    return nullptr;
  // (each call below passes locals and scope on)
  auto packNamedIn = [&](Node* x, const Subst& s2, int d) { return this->packNamedIn(x, s2, d, locals, scope); };
  auto named = [&](const QualifiedName& name) -> Decl* {
    // (`decltype(args)::size...`: until 2026-12-23 no pack, so `i32 sizes[] = {decltype(args)::size...};` had no length)
    if (name.typeQualifier)
      if (Decl* d = packNamedIn(name.typeQualifier, s, depth + 1))
        return d;
    // (`Ts` alone, or the qualifier of `Ts::value`: `(Ts::value && ...)`, which was no fold of the pack)
    if (!name.parts.empty() && !name.global && !name.typeQualifier)
    {
      const Decl* found = parameterCalled(name.parts[0].symbol, s, scope, locals, depth);
      for (const Subst::Pair& p : s.pairs)
        if (p.param && (!found || p.param == found) && p.param->kind == NodeKind::TemplateParamDecl &&
            static_cast<TemplateParamDecl*>(p.param)->isPack && p.type && p.type->kind == TyKind::Pack &&
            static_cast<TemplateParamDecl*>(p.param)->name == name.parts[0].symbol)
          return p.param;
    }
    for (const NamePart& part : name.parts)
      for (Node* a : part.templateArgs)
        if (Decl* d = packNamedIn(a, s, depth + 1))
          return d;
    return nullptr;
  };
  auto first = [&](std::initializer_list<Node*> nodes) -> Decl* {
    for (Node* x : nodes)
      if (Decl* d = packNamedIn(x, s, depth + 1))
        return d;
    return nullptr;
  };
  // `values` of `Ts&&... values` (`(sizeof(values) + ...)`): the pack its type expands.
  auto parameterPack = [&]() -> Decl* {
    Decl* d = parameterPackNamed(n, locals);
    return d ? packNamedIn(static_cast<ParamDecl*>(d)->type, s, depth + 1) : nullptr;
  };
  switch (n->kind)
  {
    case NodeKind::NamedType:
      if (Decl* d = named(static_cast<NamedType*>(n)->name))
        return d;
      return parameterPack();
    case NodeKind::NameExpr:
      if (Decl* d = named(static_cast<NameExpr*>(n)->name))
        return d;
      return parameterPack();
    case NodeKind::PointerType: return first({static_cast<PointerType*>(n)->pointee});
    case NodeKind::LRefType: return first({static_cast<LRefType*>(n)->referenced});
    case NodeKind::RRefType: return first({static_cast<RRefType*>(n)->referenced});
    case NodeKind::ConstType: return first({static_cast<ConstType*>(n)->inner});
    // (a pack parameter's type a decltype gives, `decltype(bind(declval<Ps>()))... in`: the packs its expression names; until
    // 2026-11-30 none, so `View views[] = {View(in)...}` had no length, "an array whose length is no constant")
    case NodeKind::DecltypeType: return first({static_cast<DecltypeType*>(n)->expr});
    case NodeKind::ParenExpr: return first({static_cast<ParenExpr*>(n)->inner});
    case NodeKind::UnaryExpr: return first({static_cast<UnaryExpr*>(n)->operand});
    case NodeKind::MemberExpr:
    {
      // (`row.get<Is>()...`: the member's template arguments name the pack too; until 2026-11-22 no pack, the expansion
      // "cannot be evaluated yet")
      auto* m = static_cast<MemberExpr*>(n);
      if (Decl* d = first({m->base}))
        return d;
      for (const NamePart& part : m->member.parts)
        for (Node* a : part.templateArgs)
          if (Decl* d = packNamedIn(a, s, depth + 1))
            return d;
      return nullptr;
    }
    case NodeKind::BinaryExpr: return first({static_cast<BinaryExpr*>(n)->lhs, static_cast<BinaryExpr*>(n)->rhs});
    case NodeKind::ConditionalExpr:
      return first({static_cast<ConditionalExpr*>(n)->cond, static_cast<ConditionalExpr*>(n)->then, static_cast<ConditionalExpr*>(n)->else_});
    case NodeKind::CastExpr: return first({static_cast<CastExpr*>(n)->type, static_cast<CastExpr*>(n)->operand});
    case NodeKind::NamedCastExpr: return first({static_cast<NamedCastExpr*>(n)->type, static_cast<NamedCastExpr*>(n)->operand});
    case NodeKind::SizeofExpr:
      // `sizeof...(Ts)` counts the pack, it expands nothing.
      return static_cast<SizeofExpr*>(n)->isPack ? nullptr : first({static_cast<SizeofExpr*>(n)->type, static_cast<SizeofExpr*>(n)->operand});
    case NodeKind::FunctionalCastExpr:
    {
      auto* c = static_cast<FunctionalCastExpr*>(n);
      if (Decl* d = first({c->type}))
        return d;
      for (Expr* a : c->args)
        if (Decl* d = first({a}))
          return d;
      return nullptr;
    }
    case NodeKind::CallExpr:
    {
      auto* c = static_cast<CallExpr*>(n);
      if (Decl* d = first({c->callee}))
        return d;
      for (Expr* a : c->args)
        if (Decl* d = first({a}))
          return d;
      return nullptr;
    }
    // `{ {I, I}... }`, `Two{I, I}...` (a braced functional cast's one argument is its brace list), `values[I]...`: the
    // packs the braces' elements and a subscript name. Until 2026-12-01 none, so such an expansion was no constant, with no
    // reason given (OpenTTD's network command dispatch table), and an array it initialized had no length.
    case NodeKind::BraceInitExpr:
      for (Expr* a : static_cast<BraceInitExpr*>(n)->args)
        if (Decl* d = first({a}))
          return d;
      return nullptr;
    case NodeKind::IndexExpr:
    {
      auto* i = static_cast<IndexExpr*>(n);
      if (Decl* d = first({i->base}))
        return d;
      for (Expr* a : i->args)
        if (Decl* d = first({a}))
          return d;
      return nullptr;
    }
    // Any other expression, by the names in it: `noexcept(Ts())`, `requires(Ts x) { x.f(); }`, `[] { return i32(sizeof(Ts)); }`.
    // Until 2026-12-22 none (in a lambda until 2026-12-25), so a fold over one was no constant.
    default:
    {
      Decl* pack = nullptr;
      forEachPatternName(n, [&](Node* name) { pack = pack ? pack : packNamedIn(name, s, depth + 1); });
      return pack;
    }
  }
}

// The operator a compound assignment applies (`+=`: `+`); none for another one.
static std::optional<P> compoundAssignmentBase(P op)
{
  static const std::pair<P, P> compound[] = {{P::PlusAssign, P::Plus}, {P::MinusAssign, P::Minus}, {P::StarAssign, P::Star},
                                             {P::SlashAssign, P::Slash}, {P::PercentAssign, P::Percent}, {P::AmpAssign, P::Amp},
                                             {P::PipeAssign, P::Pipe}, {P::CaretAssign, P::Caret}, {P::ShlAssign, P::Shl},
                                             {P::ShrAssign, P::Shr}};
  for (auto [assign, plain] : compound)
    if (assign == op)
      return plain;
  return std::nullopt;
}

auto GlobalScope::Impl::constNamesPack(Expr* e, const TypeContext& ctx) -> bool
{
  Subst whole; // (a fold in a pattern evaluated for one element of the pack: until 2026-12-22 no constant there)
  if (const Subst* packs = withPacksWhole(ctx, whole); e && packs && packNamedIn(e, *packs, 0, ctx.locals, ctx.scope))
    return true;
  if (!e || !ctx.env)
    return false;
  std::vector<uint32_t> names;
  constNamesIn(e, names);
  for (uint32_t name : names)
    for (size_t i = ctx.env->size(); i-- > 0;)
      if ((*ctx.env)[i].symbol == name && !(*ctx.env)[i].packElement)
      {
        if ((*ctx.env)[i].pack)
          return true;
        break;
      }
  return false;
}

auto GlobalScope::Impl::constFoldOfAssignments(FoldExpr* f, const TypeContext& ctx, int depth, ConstOperand* result) -> std::optional<ConstValue>
{
  // `(r += ... += next(i, a))`, `(place(a) *= ...)`: an assignment's right operand is sequenced before its left ([expr.ass]
  // 1), so the operands are evaluated from the last one back, each once, a left fold's init last and a right fold's first,
  // and the assignments made from the innermost out.
  P op = P(f->op);
  bool right = f->lhs && constNamesPack(f->lhs, ctx);
  Expr* pattern = right ? f->lhs : f->rhs;
  Expr* init = right ? f->rhs : f->lhs;
  if (!pattern || !constNamesPack(pattern, ctx))
    return std::nullopt;
  auto assign = [&](const ConstPlace& place, const ConstValue& value) -> std::optional<ConstValue>
  {
    const Ty* target = place.type ? types.unqualified(types.stripRef(place.type)) : nullptr;
    if (!place.writable() || place.bits || value.isObject() || !target || target->kind == TyKind::Class || (target->kind == TyKind::Enum && op != P::Assign))
      return std::nullopt;
    std::optional<ConstValue> result = value;
    if (op != P::Assign)
    {
      std::optional<ConstValue> old = constRead(place);
      std::optional<P> base = compoundAssignmentBase(op);
      if (!old || !base || old->isObject())
        return std::nullopt;
      result = old->isPointer() ? constPointerArith(*base, *old, value) : old->isAddress() ? constAddressArith(*base, *old, value, depth) : constArith().binary(*base, *old, value);
    }
    result = result ? constConvertTo(result, place.type, depth + 1) : std::nullopt;
    return result && constWrite(place, *result) ? result : std::nullopt;
  };
  std::optional<ConstValue> value;
  if (right && init && !(value = constValue(init, ctx, depth + 1)))
    return std::nullopt;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  std::optional<std::vector<ConstValue>> expanded = constExpand(pattern, ctx, depth, &places, &categories, nullptr, true);
  if (!expanded)
    return std::nullopt;
  size_t count = expanded->size();
  if (right)
  {
    if (count == 0 && !init)
      return std::nullopt;
    size_t k = count;
    if (!init)
      value = (*expanded)[--k];
    while (k-- > 0)
    {
      if (!places[k] || !(value = assign(*places[k], *value)))
        return std::nullopt;
      if (result)
        *result = ConstOperand{places[k], 1};
    }
    return value;
  }
  if (!init && count == 0)
    return std::nullopt;
  std::optional<ConstPlace> place = init ? constPlaceOf(init, ctx, depth + 1, true) : places[0];
  if (!place)
    return std::nullopt;
  for (size_t k = init ? 0 : 1; k < count; ++k)
    if (!(value = assign(*place, (*expanded)[k])))
      return std::nullopt;
  if (result)
    *result = ConstOperand{place, 1};
  return value ? value : constRead(*place);
}

auto GlobalScope::Impl::constFold(FoldExpr* f, const TypeContext& ctx, int depth, ConstOperand* result) -> std::optional<ConstValue>
{
  if (result)
    *result = ConstOperand{std::nullopt, 0};
  if (isAssignmentOperator(P(f->op)))
    return constFoldOfAssignments(f, ctx, depth, result);
  std::optional<P> op = constOperator(f->op, false);
  if (!op || !isConstBinaryOperator(*op))
    return std::nullopt;
  bool right = f->lhs && constNamesPack(f->lhs, ctx);
  Expr* pattern = right ? f->lhs : f->rhs;
  Expr* init = right ? f->rhs : f->lhs;
  if (!pattern || !constNamesPack(pattern, ctx))
    return std::nullopt;
  std::optional<ConstPacks> packs = constPacksIn(pattern, ctx);
  if (!packs)
    return std::nullopt;
  const bool logical = *op == P::AndAnd || *op == P::OrOr;
  const size_t operandCount = packs->count + (init ? 1 : 0);
  if (operandCount == 0) // (an empty fold of another operator is ill-formed, but a comma's, void())
    return logical ? std::optional<ConstValue>(ConstValue::integer(*op == P::AndAnd, types.boolType())) : std::nullopt;
  if (operandCount == 1) // (the fold is that operand, not its truth, [temp.variadic] 10)
  {
    if (init)
      return result ? constOperand(init, ctx, depth, *result) : constValue(init, ctx, depth + 1);
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    std::optional<std::vector<ConstValue>> one = constExpand(pattern, ctx, depth, result ? &places : nullptr, result ? &categories : nullptr);
    if (one && result)
      *result = ConstOperand{places.front(), categories.front()};
    return one ? std::optional<ConstValue>(one->front()) : std::nullopt;
  }
  // Whether each step's operator is the built-in one: the walk decided it, or, where none did (code walked once for all the
  // instances of a template), no operand is of a class or an enumeration by the types it gave them (every element's of a pack).
  auto plain = [&](const Ty* t) {
    t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    return t && t->isKnown() && !types.isDependent(t) && t->kind != TyKind::Class && t->kind != TyKind::Enum;
  };
  auto each = [&](Expr* side, auto&& is) {
    const Ty* t = side ? side->ty : nullptr;
    return !side || (t && t->kind == TyKind::Pack ? std::all_of(t->args.begin(), t->args.end(), is) : is(t));
  };
  const bool builtin = f->call == OperatorCall::Undecided ? each(pattern, plain) && each(init, plain) : f->call != OperatorCall::Function;
  auto scalar = [&](const Ty* t) {
    t = t ? types.unqualified(types.stripRef(t)) : nullptr;
    return t && t->isKnown() && !types.isDependent(t) && !isObjectType(t);
  };
  // (some steps the built-in `&&`, which evaluates no more operands than it needs, some a class's own, which takes both)
  if (f->mixed && logical && ctx.env)
    return std::nullopt;
  // Each step is `a op b` of two operands evaluated already: its node has no expressions for them.
  BinaryExpr step{};
  step.kind = NodeKind::BinaryExpr;
  step.token = f->token;
  step.op = f->op;
  step.call = builtin ? OperatorCall::Builtin : OperatorCall::Undecided;
  struct Operand
  {
    ConstValue value;
    ConstOperand at;
  };
  auto operand = [&](const ConstValue& v, const std::optional<ConstPlace>& place, uint8_t category) -> Operand {
    Operand o{v, {place, category}};
    if (v.isObject() && v.type && !v.type->isBraceList() && types.unqualified(types.stripRef(v.type))->kind == TyKind::Class)
    {
      if (category == 0)
        o.at.place = constMaterialize(v, v.type);
      if (!o.at.place)
        o.at.place = constReferredPlace(v, depth);
    }
    return o;
  };
  auto stepped = [&](const Operand& l, const Operand& r) -> std::optional<Operand> {
    if (*op == P::Comma && (builtin || (plain(l.value.type) && plain(r.value.type))))
      return r;
    ConstOperand given{std::nullopt, 0}; // (a reference refers to an object, which the next step takes)
    std::optional<ConstValue> v = constBinaryValues(*op, l.value, r.value, ctx, depth, &l.at, &r.at, &given, &step);
    return v ? std::optional<Operand>(operand(*v, given.place, given.category)) : std::nullopt;
  };
  auto initial = [&]() -> std::optional<Operand> {
    std::optional<ConstPlace> place;
    std::optional<std::optional<ConstValue>> placed = constPlacedOperand(init, ctx, depth, place);
    std::optional<ConstValue> v = constOperandValue(init, placed ? *placed : constValue(init, ctx, depth + 1), ctx, depth);
    if (!v)
      return std::nullopt;
    return Operand{*v, constOperandOf(init, *v, ctx, depth, placed.has_value(), place)};
  };
  // The built-in `&&` and `||` stop at the operand that decides, in a run, where evaluating the others could be seen: each is
  // converted to bool once it is evaluated.
  bool decided = false, failed = false;
  auto decides = [&](Operand& o) {
    if (!logical || !ctx.env || !builtin)
      return false;
    const std::optional<bool> t = constTruth(constOperandObject(o.value, &o.at), depth + 1);
    failed = failed || (!t && constObjectClass(o.value));
    decided = t && *t == (*op == P::OrOr);
    if (t)
      o = Operand{ConstValue::integer(*t, types.boolType()), ConstOperand{std::nullopt, 0}};
    return decided;
  };
  // Another built-in operator converts its left operand before the right one, the pattern's element i, is evaluated.
  auto convertLeft = [&](Operand& o, size_t i) {
    const Ty* own = builtin && !logical && *op != P::Comma ? constObjectClass(o.value) : nullptr;
    if (!own || own->kind != TyKind::Class)
      return true;
    const Ty* next = pattern->ty && pattern->ty->kind == TyKind::Pack ? i < pattern->ty->args.size() ? pattern->ty->args[i] : nullptr : pattern->ty;
    if (!next || !next->isKnown() || types.isDependent(next))
    {
      if (constWhy().empty())
        constWhy() = "a fold over objects whose operands' types the evaluator does not know";
      return false;
    }
    const Ty* to = constBuiltinTypes(*op, constOperandType(o.value, &o.at), next, depth).first;
    const std::optional<ConstValue> v = to ? constScalarFrom(constOperandObject(o.value, &o.at), types.unqualified(types.stripRef(to)), depth + 1) : std::nullopt;
    if (v)
      o = Operand{*v, ConstOperand{std::nullopt, 0}};
    return v || !to; // (none: the == that a struct implies)
  };
  // The operands are evaluated as C++ writes them out: a left fold `((E1 op E2) op ...) op En`, its init first, takes each
  // step once its right operand is, a right one `E1 op (E2 op (... op En))`, its init last, all of them after the last.
  std::optional<Operand> value;
  if (init && !right && !(value = initial()))
    return std::nullopt;
  std::vector<Operand> lefts;
  if (!value || !decides(*value))
  {
    if (failed || (value && !convertLeft(*value, 0)))
      return std::nullopt;
    size_t evaluated = 0;
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    const bool placed = result || !builtin || !each(pattern, scalar); // (an operator or a conversion function takes an object where it is)
    const std::function<bool(const ConstValue&)> element = [&](const ConstValue& v) {
      std::optional<ConstValue> given = constOperandValue(pattern, v, ctx, depth);
      if (!given)
        return !(failed = true);
      Operand o = placed ? operand(*given, places.back(), categories.back()) : operand(*given, std::nullopt, 0);
      ++evaluated;
      if (right)
        lefts.push_back(o);
      else
        value = value ? stepped(*value, o) : o;
      failed = !right && !value;
      if (failed || decides(right ? lefts.back() : *value))
        return false;
      failed = failed || (!right && evaluated < packs->count && !convertLeft(*value, evaluated));
      return !failed;
    };
    if (!constExpand(pattern, ctx, depth, placed ? &places : nullptr, placed ? &categories : nullptr, nullptr, false, &element) || failed)
      return std::nullopt;
  }
  if (right && init && !decided)
  {
    if (!(value = initial()))
      return std::nullopt;
    decides(*value);
    if (failed)
      return std::nullopt;
  }
  if (decided)
    return ConstValue::integer(*op == P::OrOr, types.boolType());
  if (right && !init)
  {
    value = lefts.back();
    lefts.pop_back();
  }
  for (; value && !lefts.empty(); lefts.pop_back())
    value = stepped(lefts.back(), *value);
  if (value && result)
    *result = value->at;
  return value ? std::optional<ConstValue>(value->value) : std::nullopt;
}

auto GlobalScope::Impl::constOfUsingDeclaredMember(const QualifiedName& name, const Lookup& l, const TypeContext& ctx, int depth,
                                                   std::optional<ConstValue>& out) -> bool
{
  // `This::Degree` through the class's `using Base::Degree;` (`using Base = TBSpline<ValueType, 3>;`): the base's static
  // member under the arguments of the instance that the using-declaration's qualifier names for the qualifier's, as
  // `Base::Degree` is (Unreal's TPolyBezierSpline, `constexpr int32 EndMult = Degree + 1;`, written This::Degree: until
  // 2026-12-02 no constant, the base template's parameters unbound), in an expression (constName) and in a template
  // argument (templateArgument). And `Cols` alone in the class's own code, or a derived class's (a static_assert of the
  // class template's instance, a member function's body): the instance the code is in for the qualifier (Eigen's
  // PlainObjectBase, `using Base::MaxRowsAtCompileTime;` read by its static_asserts). Until 2026-12-19 the base template's
  // enumerator without the instance's arguments: no constant where its value depends on them ("a static assertion whose
  // condition the compiler cannot evaluate yet", 16 of Blender's Eigen), and the primary's value where it does not, also
  // where the arguments pick a partial specialization with another (`using DenseBase<D>::Rows;` of P<i8*> 3, not 9, silently).
  const Ty* named = nullptr;
  const Lookup member = usingDeclaredMember(name, l, ctx, depth, named);
  if (!named)
    return false;
  // (Where the qualifier is a class only the arguments pick, the target the using-declaration finds without them is none:
  // Eigen's PlainObjectBase, `typedef internal::dense_xpr_base<Derived>::type Base; using Base::RowsAtCompileTime;`, its
  // Base a partial specialization's typedef that a default argument from traits<Derived> chooses. The member the lookup
  // under the arguments found is the answer then; until 2026-12-20 the name was no constant, "a static assertion
  // whose condition the compiler cannot evaluate yet", 16 of Blender's.)
  const Lookup target =
    usingTarget(l.decl->kind == NodeKind::UsingNameDecl ? static_cast<UsingNameDecl*>(l.decl) : usingDeclarationOf(l.foundIn, functionSymbol(name)), depth);
  const bool targetKnown = target.decl && target.foundIn;
  // (through a further using-declaration, `using Pair::Count;` with Pair's `using Base<i64>::Count;`: until 2026-12-25 no constant)
  if (const Decl* names = targetKnown ? throughUsing(target.decl, depth) : nullptr;
      names && names->kind != NodeKind::VariableDecl && names->kind != NodeKind::EnumeratorDecl)
    return false;
  out = std::nullopt;
  if (!member.decl || !member.foundIn || (member.decl->kind != NodeKind::VariableDecl && member.decl->kind != NodeKind::EnumeratorDecl))
    return targetKnown;
  if (Subst ms = memberSubst(named, member.foundIn, depth); !ms.pairs.empty())
  {
    out = memberConstant(member.decl, ctx, ms);
    return true;
  }
  // (An explicit specialization's, and that of a class that is no template, which the caller finds itself unless the name
  // found the using-declaration, `Opened::count` of `class Opened : Base { public: using Base::count; }`: no parameters to
  // bind. Until 2026-12-22 the latter was no constant, so that a member detection by `Size<T::count>` missed it, silently.)
  if (l.decl->kind == NodeKind::UsingNameDecl ||
      (member.foundIn->owner && (member.foundIn->owner->flags & DF_Specialization) && member.foundIn->owner->templateParams.empty()))
  {
    out = memberConstant(member.decl, ctx, Subst{});
    return true;
  }
  return false;
}

auto GlobalScope::Impl::constName(NameExpr* n, const TypeContext& ctx) -> std::optional<ConstValue>
{
  if (n->name.empty())
  {
    // A tuple-like binding's `get<i>(object)`: the hidden object of its declaration (no name).
    if (std::optional<ConstPlace> hidden = constLocal(n, ctx))
      return constRead(*hidden);
    return std::nullopt; // `int` read as a name (`v < int > ...`): no part to look up
  }
  if (ctx.env && n->name.alone()) // (not `decltype(h)::value` where a local is called value: its value until 2026-12-22, silently)
    for (size_t i = ctx.env->size(); i-- > 0;)
      if ((*ctx.env)[i].symbol == n->name.parts[0].symbol)
      {
        if ((*ctx.env)[i].pack)
          return std::nullopt; // a parameter pack outside an expansion
        if ((*ctx.env)[i].aliasEnv || (*ctx.env)[i].ended)
          return constRead(ConstPlace{ctx.env, i, {}, (*ctx.env)[i].type}); // a reference: what it refers to now
        const ConstValue& v = (*ctx.env)[i].value; // a parameter or a local of the function being run
        return v.isUnset() ? std::nullopt : std::optional<ConstValue>(v);
      }
  // `count` alone in a member function: the member of the object it runs on (found by name in a
  // body no walk has typed yet, constFieldNamed).
  if (Decl* d = n->resolved; d && d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::ClassDecl &&
                             !(d->flags & DF_Static) && constThis(ctx))
  {
    std::optional<ConstPlace> place = constPlaceOf(n, ctx, 0);
    return place ? constRead(*place) : std::nullopt;
  }
  if (!n->resolved && !n->name.requiresThis && constThis(ctx)) // (a name required `this.` covers is never a member by its bare name)
    if (std::optional<ConstPlace> place = constPlaceOf(n, ctx, 0))
      return constRead(*place);
  // `pin[Hub]`: a lone name the walk took for the typed union's alternative before any lookup (design.md 8.5),
  // which a lookup by name here would take for whatever else is called Hub in scope (a class, another enum's).
  if (Decl* d = n->resolved; d && d->kind == NodeKind::EnumeratorDecl && n->name.parts.size() == 1 && d->parent && d->parent->parent &&
                             d->parent->parent->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d->parent->parent)->tagEnum == d->parent)
  {
    std::optional<int64_t> v = constOfDecl(d, ctx, 1);
    return v && n->ty && n->ty->isKnown() ? std::optional<ConstValue>(ConstValue::integer(*v, n->ty)) : std::nullopt;
  }
  NameEvaluation nested; // the calls below start at depth 0 (see nameEvaluations)
  if (!nested.ok)
    return std::nullopt;
  auto boolean = [this](std::optional<bool> b) {
    return b ? std::optional<ConstValue>(ConstValue::integer(*b, types.boolType())) : std::nullopt;
  };
  // (a constant that a namespace has by `using lib::Limit;`: lib's. Until 2026-12-22 the using-declaration, which has no value:
  // "a static assertion whose condition the compiler cannot evaluate yet", OpenImageIO's TypeFloat in Cycles' namespace ccl)
  Lookup l = throughNamespaceUsing(lookupQualified(n->name, ctx, 1), 1);
  // A constant a function's body declares (a local constant, an enumerator of a local enumeration, a static member of a local
  // class), which the walk bound the name to where it is written, is what the name reads, whatever this context's lookup
  // finds instead: the context of a body run here has none of the locals of the functions around it (a member function of a
  // class the function declares, its data member's initializer, a lambda's body), so its lookup finds the program's
  // declaration of the name where there is one. (Until 2026-12-14 that one's value, silently: `i32(Step::One)` in a local
  // class's member function was the program's Step::One, 10 where the function's own enumeration has 1.)
  // (A name with template arguments or a decltype qualifier is the instance's they name: the reads below.)
  if (Decl* r = n->resolved; r && r != l.decl && l.found != Found::Local && !n->name.typeQualifier &&
                             std::none_of(n->name.parts.begin(), n->name.parts.end(), [](const NamePart& p) { return p.hasTemplateArgs; }) &&
                             declaredInFunction(r) &&
                             (r->kind == NodeKind::EnumeratorDecl ||
                              (r->kind == NodeKind::VariableDecl && !(r->parent && r->parent->kind == NodeKind::ClassDecl && !(r->flags & DF_Static)))))
    return constValueOfDecl(r, ctx, 0);
  if (const NamePart* trait = l.found == Found::No && !n->resolved ? boolTraitPart(n->name, ctx.scope, ctx.locals, 1) : nullptr)
  {
    // `isSame<T, int>` as a constant (an if constexpr condition under the substitution).
    std::vector<const Ty*> a = traitArgs(*trait, ctx, 1);
    if (a.empty())
      return std::nullopt;
    return boolean(traitValue(symbols.name(trait->symbol), a));
  }
  // `if constexpr (has_get_entity<OwnerType>)`: a concept for these arguments, not the value its
  // requires-expression was last typed to.
  if (n->name.parts.size() == 1 && n->name.parts[0].hasTemplateArgs)
    if (VariableDecl* concept_ = conceptOf(l.decl))
      return boolean(conceptValue(concept_, n->name, n->token, nullptr, ctx, 1));
  // `hasBegin<Vector<int>>`, `bytes<T>` under an instantiation: a variable template for these
  // arguments, not its initializer as written.
  if (n->name.last().hasTemplateArgs)
    if (VariableDecl* primary = primaryVariableTemplate(l))
    {
      // (a member of a class template's instance: `Wrapper<1>::val<2>` the qualifier's arguments, and nothing else when the
      // qualifier names none; `val<2>` in the class's own code the instance's, through a derived class the base's)
      Subst outer, whole;
      const Span<Decl*> own = classParamsOf(primary);
      if (n->name.parts.size() > 1 || n->name.typeQualifier)
        outer = qualifierSubst(n->name, ctx, 1, l.foundIn);
      else if ((outer = baseSubstForUnqualified(l, ctx, 1)).pairs.empty() && ctx.subst)
        outer = *withPacksWhole(ctx, whole, &own);
      return variableTemplateValue(primary, n->name.last(), ctx, 1, outer.pairs.empty() ? nullptr : &outer);
    }
  if (n->name.last().hasTemplateArgs && l.decl && l.decl->kind == NodeKind::UsingNameDecl)
  {
    // `Both::pair<i16>` by `using Base<i64>::pair;`: that base's (until 2026-12-25 no constant)
    const Ty* named = nullptr;
    const Lookup member = usingDeclaredMember(n->name, l, ctx, 1, named);
    if (VariableDecl* brought = named ? primaryVariableTemplate(member) : nullptr)
    {
      const Subst outer = memberSubst(named, member.foundIn, 1);
      return variableTemplateValue(brought, n->name.last(), ctx, 1, outer.pairs.empty() ? nullptr : &outer);
    }
  }
  {
    std::optional<ConstValue> member;
    if (constOfUsingDeclaredMember(n->name, l, ctx, 1, member))
      return member;
  }
  // `Bits<uint64_t>::count`: a static member of a class template, under that instantiation's
  // arguments; `decltype(check<T>(nullptr))::value` one of the class the decltype names (or of its base), as an enumerator
  // is (until 2026-12-22 `decltype(other)::Count` was that of the instance it is written in, silently).
  if (n->name.qualified() && l.decl && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::EnumeratorDecl))
  {
    const Ty* qualifier = nullptr;
    Subst qs = qualifierSubst(n->name, ctx, 1, l.foundIn, &qualifier);
    if (!qs.pairs.empty())
      return memberConstant(l.decl, ctx, qs);
    // Found in a class that is no template, through a qualifier whose arguments still depend on a parameter: no value yet, as
    // templateArgument has a written argument's, for the class they pick is not known (`IsPtr<A>::Value`, found in FalseType,
    // the base of IsPtr's primary, where A = i32* picks IsPtr<T*> and its TrueType). Until 2026-12-02 the primary's false
    // whatever A: a class template's base `BoolType<(IsPtr<A>::Value)>` was BoolType<false> in every instance, silently
    // (RapidJSON's internal/meta.h, whose `IsMoreConst` is such a base).
    if (qualifier && (!qualifier->isKnown() || types.isDependent(qualifier) || mentionsUnknown(qualifier)))
      return std::nullopt;
  }
  // `S<3>::V`, `S<3>::E::A`: an enumerator of a class template's, under that instance's arguments.
  if (n->name.qualified() && l.decl && l.decl->kind == NodeKind::EnumeratorDecl)
    if (Subst qs = qualifierSubst(n->name, ctx, 1, l.foundIn); !qs.pairs.empty())
      return constValueOfDecl(l.decl, ctx, 0, &qs);
  // `SIZE_TO_POOL_INDEX_NUM` alone in a class derived from an instance of a class template: the base's static member under
  // that instance's arguments, as `This::SIZE_TO_POOL_INDEX_NUM` is (until 2026-11-29 no constant, the base template's
  // parameters unbound: Unreal's FMallocBinned3, `static uint8 MemSizeToPoolIndex[SIZE_TO_POOL_INDEX_NUM];`)
  if (n->name.parts.size() == 1 && !n->name.typeQualifier && l.decl && (l.decl->kind == NodeKind::VariableDecl || l.decl->kind == NodeKind::EnumeratorDecl))
    if (Subst bs = baseSubstForUnqualified(l, ctx, 1); !bs.pairs.empty())
      return memberConstant(l.decl, ctx, bs);
  // A qualified name read under a template's arguments in the template's own text (a function template's requires clause
  // as a call chooses among its overloads, a class template's static_assert for an instance) is what the lookup under those
  // arguments finds: where it finds nothing (`Holder<F>::Value` of an F whose Holder is a partial specialization that
  // declares no Value), the name is no constant, whatever the walk of the template's own text bound it to (the primary's
  // Value, in n->resolved, which the reads below take for a name the context cannot see). Until 2026-12-14 that Value was
  // the answer once the template's declarations had been walked: a call in an instance's body, or one a compile server
  // checked again, took the overload whose constraint the primary's Value satisfied, and a class template's static_assert
  // passed for such an instance, silently (found by the edit fuzzer, seed 117, where a build from scratch reported the call).
  if (!l.decl && ctx.subst && !ctx.subst->pairs.empty() && (n->name.parts.size() > 1 || n->name.typeQualifier))
    return std::nullopt;
  // A name the context cannot see (a for constexpr variable in `int buffer[i + 1]`, a function's
  // local where the code generator asks without the function's locals): the declaration the
  // type checker bound where the name is written.
  Decl* local = n->resolved && n->resolved->kind == NodeKind::VariableDecl && n->resolved->parent &&
                n->resolved->parent->kind == NodeKind::FunctionDecl ? n->resolved : nullptr;
  if (local && l.found != Found::Local)
    return constValueOfDecl(local, ctx, 0);
  std::vector<Entry> brought; // (`T::made` of a class that has it by `using Base::made;`)
  if (!n->resolved)
    l = namedThroughUsings(n->name, l, ctx, 1, brought);
  // `thrice` where a pointer is wanted (`Fn ops[] = {&twice, thrice}`): the function's address,
  // the overload the walk chose when the name has several.
  if (Decl* f = n->resolved && n->resolved->kind == NodeKind::FunctionDecl ? n->resolved : l.decl; f && f->kind == NodeKind::FunctionDecl)
  {
    if (!n->resolved)
    {
      bool several = false;
      return constFunctionOf(functionsNamed(l), n->name, nullptr, ctx, 1, nullptr, false, false, several);
    }
    return calledOnObject(f) ? std::nullopt : constFunctionAddress(static_cast<FunctionDecl*>(f), n->name, ctx, 1, recordedFunctionType(n));
  }
  return constantNamedAlone(l.decl ? l.decl : n->resolved, ctx, 0);
}

auto GlobalScope::Impl::constIsExpansion(const Expr* e) -> bool
{
  return e && e->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(e)->isKeyword && P(static_cast<const UnaryExpr*>(e)->op) == P::Ellipsis &&
         static_cast<const UnaryExpr*>(e)->postfix;
}

auto GlobalScope::Impl::constNamesIn(Node* n, std::vector<uint32_t>& out, int depth) -> void
{
  if (!n || depth > maxNestedLevels)
    return;
  switch (n->kind)
  {
    case NodeKind::NameExpr:
      if (auto* x = static_cast<NameExpr*>(n); x->name.alone())
        out.push_back(x->name.parts[0].symbol);
      return;
    case NodeKind::ParenExpr: constNamesIn(static_cast<ParenExpr*>(n)->inner, out, depth + 1); return;
    case NodeKind::UnaryExpr: constNamesIn(static_cast<UnaryExpr*>(n)->operand, out, depth + 1); return;
    case NodeKind::BinaryExpr:
      constNamesIn(static_cast<BinaryExpr*>(n)->lhs, out, depth + 1);
      constNamesIn(static_cast<BinaryExpr*>(n)->rhs, out, depth + 1);
      return;
    case NodeKind::MemberExpr: constNamesIn(static_cast<MemberExpr*>(n)->base, out, depth + 1); return;
    case NodeKind::IndexExpr:
      constNamesIn(static_cast<IndexExpr*>(n)->base, out, depth + 1);
      for (Expr* a : static_cast<IndexExpr*>(n)->args)
        constNamesIn(a, out, depth + 1);
      return;
    case NodeKind::CallExpr:
      constNamesIn(static_cast<CallExpr*>(n)->callee, out, depth + 1);
      for (Expr* a : static_cast<CallExpr*>(n)->args)
        constNamesIn(a, out, depth + 1);
      return;
    case NodeKind::CastExpr: constNamesIn(static_cast<CastExpr*>(n)->operand, out, depth + 1); return;
    case NodeKind::NamedCastExpr: constNamesIn(static_cast<NamedCastExpr*>(n)->operand, out, depth + 1); return;
    case NodeKind::FunctionalCastExpr:
      for (Expr* a : static_cast<FunctionalCastExpr*>(n)->args)
        constNamesIn(a, out, depth + 1);
      return;
    case NodeKind::ConditionalExpr:
      constNamesIn(static_cast<ConditionalExpr*>(n)->cond, out, depth + 1);
      constNamesIn(static_cast<ConditionalExpr*>(n)->then, out, depth + 1);
      constNamesIn(static_cast<ConditionalExpr*>(n)->else_, out, depth + 1);
      return;
    default:
      forEachPatternName(n, [&](Node* name) {
        if (name->kind == NodeKind::NameExpr)
          constNamesIn(name, out, depth + 1);
      });
      return;
  }
}

auto GlobalScope::Impl::constPacksIn(Expr* pattern, const TypeContext& ctx) -> std::optional<ConstPacks>
{
  std::optional<size_t> count;
  ConstPacks packs;
  if (ctx.subst)
  {
    // Inside a pattern typed or run for one element of another expansion (ctx.subst binds its packs to that element,
    // Subst::Pair::pack): this expansion expands the packs it names whole, as C++ expands a pack by the innermost expansion
    // naming it ([temp.variadic] 5), as the walk's typeOfExpansion does. Until 2026-11-30 it found no pack there, so a
    // local `constexpr usize sizes[] = { sizeOf<Args>... };` read in a fold's or an expansion's template argument
    // (`args.get<sizes[0]>()...`) was no constant: Unreal's TVariant VisitApplyEncoded, whose decltype(auto) result
    // was never deduced.
    Subst whole;
    Subst probe = *withPacksWhole(ctx, whole);
    for (int guard = 0; guard < 8; ++guard)
    {
      Decl* pack = packNamedIn(pattern, probe, 0, ctx.locals, ctx.scope);
      const Ty* bound = pack ? probe.find(pack) : nullptr;
      if (!bound || bound->kind != TyKind::Pack)
        break;
      if ((count && *count != bound->args.size()) || !countedPack(bound))
        return std::nullopt;
      count = bound->args.size();
      packs.types.push_back({pack, bound});
      for (Subst::Pair& q : probe.pairs)
        if (q.param == pack)
          q.type = types.unknown(); // looked at: the next one, if any
    }
  }
  if (ctx.env)
  {
    std::vector<uint32_t> names;
    constNamesIn(pattern, names);
    for (uint32_t name : names)
      for (size_t i = ctx.env->size(); i-- > 0;)
        if ((*ctx.env)[i].symbol == name)
        {
          // (`sumAll(args, args...)...`: an enclosing expansion's element is over the pack, which this one expands)
          if ((*ctx.env)[i].packElement)
            continue;
          if ((*ctx.env)[i].pack && std::find(packs.values.begin(), packs.values.end(), i) == packs.values.end())
          {
            size_t n = (*ctx.env)[i].value.parts ? (*ctx.env)[i].value.parts->size() : 0;
            if (count && *count != n)
              return std::nullopt;
            count = n;
            packs.values.push_back(i);
          }
          break; // the innermost binding of the name
        }
  }
  if (!count)
    return std::nullopt;
  packs.count = *count;
  return packs;
}

auto GlobalScope::Impl::constExpand(Expr* pattern, const TypeContext& ctx, int depth, std::vector<std::optional<ConstPlace>>* places, std::vector<uint8_t>* categories, std::vector<const Ty*>* elementTypes, bool backwards, const std::function<bool(const ConstValue&)>* each,
                                    const std::vector<const Ty*>* parameters, size_t firstParameter, size_t first)
  -> std::optional<std::vector<ConstValue>>
{
  if (!pattern || depth > 512)
    return std::nullopt;
  std::optional<ConstPacks> packs = constPacksIn(pattern, ctx);
  if (!packs || !constMayMake(packs->count))
    return std::nullopt;
  const size_t count = packs->count;
  // The pattern typed for each element, as the code generator retypes it (forEachPackElement): a call's overload, a
  // constructor, a member function chosen by that element's types. The walk typed the pattern once with the whole pack,
  // each argument a Pack of every element's type, and recorded one choice for every element: `code(forward<Args>(args))...`
  // ran code(int&&) for each (3333 at compile time, 1323 at run time, until 2026-11-09). The run's parameters and locals
  // are in scope for it, the pack's among them.
  std::vector<Decl*> elementPacks;
  bool own = false; // (an element of a class or an enumeration: an operator of the pattern may be its own function)
  auto ownOperators = [&](const Ty* pack) {
    own = own || std::any_of(pack->args.begin(), pack->args.end(), [&](const Ty* t) {
      t = t ? types.unqualified(types.stripRef(t)) : nullptr;
      return t && (t->kind == TyKind::Class || t->kind == TyKind::Enum);
    });
  };
  for (const auto& [pack, bound] : packs->types)
  {
    elementPacks.push_back(pack);
    ownOperators(bound);
  }
  // An init-capture's pack (`[...w = args]`), which names no template parameter: its local is typed as the element, as the walk
  // types it (typeOfExpansion).
  auto initCaptured = [&](const ConstBinding& b) {
    return b.pack && b.decl && b.decl->kind == NodeKind::VariableDecl && b.type && b.type->kind == TyKind::Pack && b.type->args.size() == count;
  };
  bool captured = false;
  for (size_t i : packs->values)
    if (const ConstBinding& b = (*ctx.env)[i]; initCaptured(b))
    {
      captured = true;
      ownOperators(b.type);
    }
  bool retype = (captured || !elementPacks.empty()) && ctx.subst && constChoosesPerElement(pattern, own);
  LocalStack runLocals = LocalStack::unknown();
  std::vector<std::pair<size_t, const Ty*>> capturedItems;
  if (retype)
  {
    runLocals = constNames(ctx);
    for (size_t i : packs->values)
      if (const ConstBinding& b = (*ctx.env)[i]; initCaptured(b))
        for (size_t item = runLocals.items.size(); item-- > 0;)
          if (runLocals.items[item].decl == b.decl)
          {
            capturedItems.push_back({item, b.type});
            break;
          }
  }
  Expr* const written = pattern;
  std::vector<ConstValue> out;
  size_t placesFrom = places ? places->size() : 0, categoriesFrom = categories ? categories->size() : 0, typesFrom = elementTypes ? elementTypes->size() : 0;
  for (size_t step = first; step < count; ++step)
  {
    size_t k = backwards ? count - 1 - step : step;
    if (parameters && places && categories && !backwards && step > 0 && firstParameter + step - 1 < parameters->size() &&
        !constMakeParameter((*parameters)[firstParameter + step - 1], out.back(), places->back(), categories->back(), ctx, depth))
      return std::nullopt;
    for (const auto& [item, pack] : capturedItems)
      runLocals.items[item].type = pack->args[k];
    pattern = retype ? constPatternFor(written, ctx, runLocals, elementPacks, uint32_t(k)) : written;
    if (!pattern)
      return std::nullopt;
    Subst one = ctx.subst ? *ctx.subst : Subst{};
    for (const auto& [pack, bound] : packs->types)
      for (Subst::Pair& q : one.pairs)
        if (q.param == pack)
          q = {pack, bound->args[k], bound};
    TypeContext ectx = ctx;
    ectx.subst = one.empty() ? nullptr : &one;
    size_t mark = ctx.env ? ctx.env->size() : 0;
    const Ty* elementType = nullptr;
    for (size_t i : packs->values)
    {
      const ConstBinding& b = (*ctx.env)[i];
      ConstBinding element{b.symbol, (*b.value.parts)[k]};
      element.type = b.type && b.type->kind == TyKind::Pack && k < b.type->args.size() ? b.type->args[k] : (*b.value.parts)[k].type;
      element.writable = false;
      element.packElement = true;
      elementType = elementType ? elementType : element.type;
      if (k < b.packPlaces.size() && b.packPlaces[k].env)
      {
        // A reference element: the argument's object itself (a move empties it).
        const ConstPlace& at = b.packPlaces[k];
        element.value = ConstValue::unset(element.type);
        constAliasTo(element, at, element.type && element.type->inner && element.type->inner->isConst);
        element.type = at.type;
      }
      else if (element.type && (!element.type->isReference() || (element.value.isObject() && constObjectClass(element.value))))
      {
        // A by-value element: the object the parameter pack holds, which outlives the pattern, so that `&args...` gives
        // addresses a callee can read through and `((args = args + 1), ...)` changes it. A reference element's temporary, which
        // the pack holds as well, is where it is too: what forward gives of it is moved from there.
        element.type = types.stripRef(element.type);
        element.value = ConstValue::unset(element.type);
        element.writable = !element.type->isConst;
        element.aliasEnv = ctx.env;
        element.aliasIndex = i;
        element.aliasPath = {k};
      }
      ctx.env->push_back(std::move(element)); // the element, over the pack while the pattern runs
    }
    Expr* source = nullptr;
    uint8_t category = constCategory(pattern, source);
    // `fwd<U>(a)...`: a call's reference result, run once for its place too, as constArguments runs one
    // (move and forward name their argument: source).
    std::optional<ConstPlace> called;
    std::optional<ConstValue> calledValue;
    bool referenceCall = places && source && source == pattern && pattern->kind == NodeKind::CallExpr && pattern->ty && pattern->ty->isReference() &&
                         static_cast<CallExpr*>(pattern)->callee &&
                         (static_cast<CallExpr*>(pattern)->callee->kind == NodeKind::MemberExpr || static_cast<CallExpr*>(pattern)->callee->kind == NodeKind::NameExpr);
    if (referenceCall)
    {
      setCallPlaceRan(false);
      called = constPlaceOf(pattern, ectx, depth + 1, true, &calledValue);
      if (ectx.subst)
        if (const Ty* result = substitute(pattern->ty, *ectx.subst); result && result->kind == TyKind::LRef)
          category = 1; // (`U&&` of U = T&)
    }
    bool ranForNothing = referenceCall && !called && !calledValue && constCallPlaceRan;
    std::optional<ConstValue> v = ranForNothing ? std::nullopt : called ? constPartOrUnset(*called) : calledValue ? calledValue : constValue(pattern, ectx, depth + 1);
    if (v && (places || categories))
    {
      // `forward<Args>(args)...`: an rvalue (moved from) unless Args is an lvalue reference;
      // `move(args)...` an rvalue; `args...` an lvalue. Its place: its argument's, if any.
      if (category == 2 && pattern->kind == NodeKind::CallExpr && elementType && elementType->kind == TyKind::LRef &&
          constIntrinsicCall(static_cast<CallExpr*>(pattern)) == CallIntrinsic::Forward)
        category = 1;
      std::optional<ConstPlace> at;
      if (category != 0 && (called || constPure(source)))
        if (std::optional<ConstPlace> p = called ? called : constPlaceOf(source, ectx, depth + 1))
          if (ConstPlace resolved = constResolve(*p); resolved.env != ctx.env || resolved.index < mark)
            at = resolved; // (an element's own binding ends with the pattern: no place)
      if (places)
        places->push_back(at);
      if (categories)
        categories->push_back(category);
    }
    if (ctx.env)
      ctx.env->resize(mark);
    if (!v)
      return std::nullopt;
    out.push_back(*v);
    if (elementTypes)
    {
      // What this element presents to deduction: the pattern as typed for it (`forward<U>(x)`: U&& collapsed), a
      // parameter pack's name an lvalue of its element's type.
      const Ty* t = nullptr;
      if (pattern != written && pattern->ty && pattern->ty->isKnown() && !types.isDependent(pattern->ty))
        t = argumentType(pattern, pattern->ty, types);
      else if (pattern->kind == NodeKind::NameExpr && elementType && elementType->isKnown() && !types.isDependent(elementType))
        t = types.lref(types.stripRef(elementType));
      elementTypes->push_back(t);
    }
    if (each && !(*each)(out.back()))
      break;
  }
  if (backwards)
  {
    std::reverse(out.begin(), out.end());
    if (places)
      std::reverse(places->begin() + placesFrom, places->end());
    if (categories)
      std::reverse(categories->begin() + categoriesFrom, categories->end());
    if (elementTypes)
      std::reverse(elementTypes->begin() + typesFrom, elementTypes->end());
  }
  return out;
}

auto GlobalScope::Impl::constElement(Expr* pattern, const TypeContext& ctx, size_t k) -> std::optional<ConstValue>
{
  auto element = [&]() -> std::optional<ConstValue>
  {
    if (!constPacksIn(pattern, ctx))
      return constValue(pattern, ctx);
    const std::function<bool(const ConstValue&)> alone = [](const ConstValue&) { return false; };
    auto values = constExpand(pattern, ctx, 0, nullptr, nullptr, nullptr, false, &alone, nullptr, 0, k);
    return values && !values->empty() ? std::optional<ConstValue>(std::move(values->front())) : std::nullopt;
  };
  return constOutermost(element, 0);
}

auto GlobalScope::Impl::constCallerArgumentStays(const Decl* param, const FunctionDecl* f) -> bool
{
  for (const Decl* d = f; d; d = d->parent)
    if (std::find(d->templateParams.begin(), d->templateParams.end(), param) != d->templateParams.end())
      return true;
  return false;
}

auto GlobalScope::Impl::constChoosesPerElement(Expr* pattern, bool operators) -> bool
{
  bool chooses = false;
  forEachNode(pattern, [&](Node* n)
  {
    chooses = chooses || n->kind == NodeKind::CallExpr || n->kind == NodeKind::FunctionalCastExpr || n->kind == NodeKind::BraceInitExpr ||
              n->kind == NodeKind::RequiresExpr || n->kind == NodeKind::NoexceptExpr || n->kind == NodeKind::LambdaExpr ||
              (operators && (n->kind == NodeKind::UnaryExpr || n->kind == NodeKind::BinaryExpr));
  });
  return chooses;
}

auto GlobalScope::Impl::constNames(const TypeContext& ctx) -> LocalStack
{
  LocalStack names = localsOf(ctx);
  if (ctx.env)
    for (const ConstBinding& b : *ctx.env)
      if (const size_t before = names.mark(); b.decl && b.symbol != constOutOfSightSymbol)
      {
        names.push(b.symbol, b.decl);
        if (names.mark() == before)
          continue; // (a parameter without a name)
        names.items.back().constCopies = b.constCopies;
        names.items.back().type = b.seenAs;
      }
  return names;
}

auto GlobalScope::Impl::constPatternFor(Expr* pattern, const TypeContext& ctx, const LocalStack& runLocals, const std::vector<Decl*>& elementPacks, uint32_t k) -> Expr*
{
  TypeContext pctx = ctx;
  pctx.locals = &runLocals;
  pctx.elementPacks = &elementPacks;
  pctx.elementIndex = k;
  // In the pattern of another expansion, whose element ctx.subst binds them to, this one's packs whole again. (Until 2026-12-22
  // they stayed the outer element: `total((pick(Ts(one)) * total(pick(Ts(one))...))...)` in a constant called the outer
  // element's pick for each inner one, silently; at run time the code generator's typing had them right.)
  Subst whole;
  const Span<Decl*> inner{const_cast<Decl**>(elementPacks.data()), uint32_t(elementPacks.size())};
  pctx.subst = withPacksWhole(ctx, whole, &inner);
  // (`put(forward<Args>(args))` in a member function: `this` the running object, a const one's const)
  const Ty* object = nullptr;
  if (std::optional<ConstPlace> self = constThisPlace(ctx); self && self->type)
    object = self->readOnly ? types.qualified(self->type, true, self->type->isVolatile) : self->type;
  Expr* typed = nullptr;
  const Ty* t = typeOfSignatureExpression(pattern, pctx, &typed, object);
  // (Braces have no type of their own: `Pair all[] = {{P::made(), 7}...}`. Until 2026-12-24 they were then taken as the walk
  // had left them, with the function of one element's P for every element, silently.)
  if (typed && (pattern->kind == NodeKind::BraceInitExpr || (t && t->isKnown())))
    return typed;
  if (constWhy().empty())
    constWhy() = "the pattern of an expansion has no known type for one of its elements";
  return nullptr;
}

auto GlobalScope::Impl::constOrderTells(Span<Expr*> args) -> bool
{
  auto fixed = [](const Expr* a) // (a value that nothing changes)
  {
    while (a && a->kind == NodeKind::ParenExpr)
      a = static_cast<const ParenExpr*>(a)->inner;
    const Decl* named = a && a->kind == NodeKind::NameExpr ? static_cast<const NameExpr*>(a)->resolved : nullptr;
    return !a || a->kind == NodeKind::LiteralExpr || a->kind == NodeKind::DefaultArgumentExpr ||
           (named && (named->kind == NodeKind::EnumeratorDecl || named->kind == NodeKind::FunctionDecl || named->kind == NodeKind::TemplateParamDecl));
  };
  for (size_t i = 0; i < args.size(); ++i)
    if (i > 0 ? !fixed(args[i]) : constIsExpansion(args[i]))
      return true;
  return false;
}

auto GlobalScope::Impl::constParameterTypes(FunctionDecl* f, const Subst& s, int depth) -> ConstParameters
{
  const Subst* own = s.empty() ? nullptr : &s;
  const bool pack = std::any_of(f->params.begin(), f->params.end(), [](const Decl* p) { return static_cast<const ParamDecl*>(p)->isPack; });
  if (const Ty* t = pack ? nullptr : declaredTypeOf(f, own, depth + 1); t && t->kind == TyKind::Function)
    return ConstParameters(t->args.begin(), t->args.end());
  ConstParameters parameters;
  for (Decl* p : f->params)
    if (const Ty* t = declaredTypeOf(p, own, depth + 1); t && t->kind == TyKind::Pack)
      parameters.insert(parameters.end(), t->args.begin(), t->args.end());
    else
      parameters.push_back(t && (t->kind == TyKind::Array || t->kind == TyKind::Function) ? types.decay(t) : t);
  return parameters;
}

auto GlobalScope::Impl::constParametersOf(const CallExpr* c, FunctionDecl* f, const Subst& bound, int depth) -> ConstParameters
{
  if (!constOrderTells(c->args))
    return {};
  Subst own = bound;
  if (const Span<const Ty*> recorded = c->templateArgs(); recorded.size() == f->templateParams.size())
    for (size_t i = 0; i < recorded.size(); ++i)
      own.pairs.push_back({f->templateParams[i], recorded[i]}); // (as the walk deduced them)
  else if (c->callOperator == f)
  {
    // (an operator() template's, which the walk does not record: as the arguments deduce them)
    std::vector<const Ty*> given;
    for (Expr* a : c->args)
      given.push_back(constOperandGivenType(a));
    if (std::find(given.begin(), given.end(), nullptr) != given.end())
      return {};
    deduceCall(f, declaredTypeOf(f, own.empty() ? nullptr : &own, 0), given, own);
    if (!fillDefaultTemplateArgs(f, own))
      return {};
  }
  else
    return {};
  return constParameterTypes(f, own, depth);
}

auto GlobalScope::Impl::constOperandGivenType(Expr* e) -> const Ty*
{
  return e && e->kind == NodeKind::BraceInitExpr ? braceListType(static_cast<BraceInitExpr*>(e), initializerListDecl(), types) : constGivenType(e);
}

auto GlobalScope::Impl::constOperatorCallee(const BinaryExpr* b, Subst& args, int depth) -> FunctionDecl*
{
  FunctionDecl* f = b->call == OperatorCall::Function || b->call == OperatorCall::Rewritten ? b->callee : nullptr;
  if (f && b->call == OperatorCall::Rewritten && (constDefaulted(f) || !constDefinition(f)))
    return nullptr;
  // (in the order in which the function takes them)
  const Ty* lhs = f ? constOperandGivenType(b->rewrittenReversed ? b->rhs : b->lhs) : nullptr;
  const Ty* rhs = f ? constOperandGivenType(b->rewrittenReversed ? b->lhs : b->rhs) : nullptr;
  if (!lhs || !rhs)
    return nullptr;
  args = Subst{};
  auto ofTemplate = [&]
  {
    for (Decl* p = f->parent; p; p = p->parent)
      if (!p->templateParams.empty())
        return true;
    return false;
  };
  if (b->calleeMember)
  {
    if (!f->parent || f->parent->kind != NodeKind::ClassDecl || !f->parent->ownScope)
      return nullptr;
    const Ty* in = memberInstance(lhs, f, {rhs}, lhs);
    if (!in)
      return nullptr;
    args = memberSubst(in, f->parent->ownScope, depth + 1);
  }
  else if ((f->flags & DF_Friend) && ofTemplate())
  {
    // (a friend of a class template's instance: under the arguments that the operands' classes give it; its own beside them: not told)
    const Lookup friends = hiddenFriendLookup(functionSymbol(f->name), {lhs, rhs}, args);
    const bool among = friends.overloads ? std::any_of(friends.overloads->begin(), friends.overloads->end(), [&](const Entry& e) { return e.decl == f; })
                                         : friends.decl == f;
    if (!among || !f->templateParams.empty())
      return nullptr;
  }
  if (!f->templateParams.empty())
  {
    deduceCall(f, declaredTypeOf(f, args.empty() ? nullptr : &args, 0), b->calleeMember ? std::vector<const Ty*>{rhs} : std::vector<const Ty*>{lhs, rhs}, args);
    if (!fillDefaultTemplateArgs(f, args))
      return nullptr;
  }
  return f;
}

auto GlobalScope::Impl::constOperatorParameter(const BinaryExpr* b, bool right, int depth) -> const Ty*
{
  const bool second = right != b->rewrittenReversed; // (of the two that the function takes)
  Subst args;
  FunctionDecl* f = second || !b->calleeMember ? constOperatorCallee(b, args, depth) : nullptr;
  if (!f)
    return nullptr;
  const ConstParameters parameters = constParameterTypes(f, args, depth);
  const size_t i = second && !b->calleeMember;
  return i < parameters.size() ? parameters[i] : nullptr;
}

auto GlobalScope::Impl::constChosenFor(const Ty* t, Span<Expr*> args, bool braced, int depth) -> ConstChosen
{
  ConstChosen chosen;
  t = types.unqualified(types.stripRef(t));
  const ConstClassLayout* layout = args.size() > 1 && t->kind == TyKind::Class && constOrderTells(args) && depth <= maxNestedLevels ? constLayoutOf(t, depth) : nullptr;
  if (!layout || !layout->decl || layout->decl->isTypedUnion)
    return chosen;
  // (as constConstruct chooses: an object, a number and an enumerator by its value category, another value as what it decays to, then
  // each as it is written)
  std::vector<const Ty*> written;
  for (Expr* a : args)
  {
    const Ty* given = constOperandGivenType(a);
    const Ty* own = given ? types.unqualified(types.stripRef(given)) : nullptr;
    if (!own)
      return chosen;
    written.push_back(given);
    chosen.types.push_back(own->kind == TyKind::Class || own->isArithmetic() || own->kind == TyKind::Enum ? given : types.decay(types.stripRef(given)));
  }
  if (braced)
  {
    BraceInitExpr b{};
    b.kind = NodeKind::BraceInitExpr;
    b.args = args;
    const Ty* element = nullptr;
    bool ambiguous = false;
    if (chooseListConstructor(t, braceListType(&b, initializerListDecl(), types), nullptr, &ambiguous, &element) || ambiguous)
    {
      if (!ambiguous)
        chosen.parameters.assign(args.size(), element);
      return chosen;
    }
  }
  if (layout->constructors.empty() && !constInheritsConstructors(*layout))
    return chosen;
  bool ambiguous = false;
  FunctionDecl* f = chooseConstructor(t, chosen.types, nullptr, &chosen.inheritedFrom, false, &ambiguous);
  if (!f || ambiguous)
  {
    chosen.types = std::move(written);
    f = chooseConstructor(t, chosen.types, nullptr, &chosen.inheritedFrom, false, &ambiguous);
  }
  chosen.members = !f && !ambiguous && !constInheritsConstructors(*layout) && memberwiseTakes(t, layout->decl, chosen.types);
  if (!f || ambiguous || (f->flags & DF_Delete))
    return chosen;
  Subst own = chosen.inheritedFrom ? substFor(chosen.inheritedFrom) : layout->subst;
  if (!f->templateParams.empty())
  {
    deduceCall(f, declaredTypeOf(f, own.empty() ? nullptr : &own, 0), chosen.types, own);
    if (!fillDefaultTemplateArgs(f, own))
      return chosen;
  }
  chosen.constructor = f;
  chosen.parameters = constParameterTypes(f, own, depth);
  return chosen;
}

auto GlobalScope::Impl::constMakeParameter(const Ty* type, ConstValue& value, std::optional<ConstPlace>& place, uint8_t& category, const TypeContext& ctx, int depth) -> bool
{
  if (!type || !type->isKnown() || types.isDependent(type) || mentionsUnknown(type) || value.isUnset())
    return true;
  const Ty* target = types.unqualified(types.stripRef(type));
  const Ty* own = constObjectClass(value);
  const bool same = own && (own == target || constSameLambda(own, target));
  // Nothing to make: what the reference refers to as it is, the object itself, a number for a number. (A Text's pieces: constRun.)
  const bool taken = constIsBraceList(value) ? false
                   : !own                    ? !isObjectType(target)
                   : type->isReference()     ? category != 0 && (same || (own->kind == TyKind::Class && target->kind == TyKind::Class && isBaseClass(target, own)))
                                             : same && category == 0;
  if (taken || isText(target))
    return true;
  const std::vector<std::optional<ConstPlace>> places{place};
  const std::vector<uint8_t> categories{category};
  std::vector<ConstBinding> made;
  if (!constBindParameter(nullptr, type, 0, {value}, nullptr, ctx, depth, &places, &categories, made))
    return false;
  ConstBinding& parameter = made.back();
  place.reset();
  category = 0;
  if (!parameter.aliasEnv)
  {
    value = std::move(parameter.value);
    return true;
  }
  place = ConstPlace{parameter.aliasEnv, parameter.aliasIndex, parameter.aliasPath, parameter.type};
  place->readOnly = !parameter.writable;
  place->mutablePart = parameter.aliasMutable;
  place->bits = parameter.aliasBits;
  category = type->kind == TyKind::RRef ? 2 : 1;
  const std::optional<ConstValue> now = constPartOrUnset(*place);
  value = now ? *now : ConstValue::unset(parameter.type);
  return true;
}

auto GlobalScope::Impl::constListParameter(const Ty* type, BraceInitExpr* list, const TypeContext& ctx, int depth, ConstOperand& operand)
  -> std::optional<std::optional<ConstValue>>
{
  const Ty* object = !list->text && type && type->isKnown() && !types.isDependent(type) && !mentionsUnknown(type) ? types.unqualified(types.stripRef(type)) : nullptr;
  if (!object || !(isObjectType(object) || object->kind == TyKind::Array) || isText(object))
    return std::nullopt;
  std::optional<ConstValue> made = constInitialize(object, list, ctx, depth + 1, nullptr, true);
  operand.place = made && type->isReference() ? constMaterialize(*made, type->inner) : std::nullopt;
  operand.category = operand.place ? 2 : 0;
  return std::optional<std::optional<ConstValue>>(std::move(made));
}

auto GlobalScope::Impl::constArguments(Span<Expr*> args, const TypeContext& ctx, int depth, std::vector<ConstValue>& values, std::vector<std::optional<ConstPlace>>* places, std::vector<uint8_t>* categories, std::vector<const Ty*>* elementTypes,
                                       const ConstParameters* parameters) -> bool
{
  if (!places || !categories || !constOrderTells(args))
    parameters = nullptr;
  values.reserve(values.size() + args.size());
  if (places)
    places->reserve(places->size() + args.size());
  if (categories)
    categories->reserve(categories->size() + args.size());
  size_t made = 0; // (the values whose parameters are made)
  for (Expr* a : args)
  {
    for (; parameters && made < values.size(); ++made)
      if (made < parameters->size() && !constMakeParameter((*parameters)[made], values[made], (*places)[made], (*categories)[made], ctx, depth))
        return false;
    if (a && a->kind == NodeKind::DefaultArgumentExpr)
    {
      // A default before an argument given by type (design.md 32): the parameter's own, bound by the callee
      // (constBindParameter) as one left out at the end is.
      values.push_back(defaultArgumentMark());
      if (places)
        places->push_back(std::nullopt);
      if (categories)
        categories->push_back(0);
      if (elementTypes)
        elementTypes->push_back(nullptr);
      continue;
    }
    if (a && a->kind == NodeKind::PackElementExpr)
    {
      // One element of a pack expansion a match by type moved apart (design.md 32): its pattern only forwards, moves or
      // names the pack (Walker::simplePackPattern), so the whole expansion evaluated gives it without a side effect.
      auto* element = static_cast<PackElementExpr*>(a);
      std::vector<std::optional<ConstPlace>> elementPlaces;
      std::vector<uint8_t> elementCategories;
      std::vector<const Ty*> expandedTypes;
      std::optional<std::vector<ConstValue>> expanded = constExpand(element->pattern, ctx, depth, &elementPlaces, &elementCategories, &expandedTypes);
      size_t k = element->index;
      if (!expanded || k >= expanded->size())
        return false;
      values.push_back((*expanded)[k]);
      if (places)
        places->push_back(k < elementPlaces.size() ? elementPlaces[k] : std::nullopt);
      if (categories)
        categories->push_back(k < elementCategories.size() ? elementCategories[k] : 0);
      if (elementTypes)
        elementTypes->push_back(k < expandedTypes.size() ? expandedTypes[k] : nullptr);
      continue;
    }
    if (constIsExpansion(a))
    {
      std::vector<std::optional<ConstPlace>> elementPlaces;
      std::vector<uint8_t> elementCategories;
      std::vector<const Ty*> expandedTypes;
      std::optional<std::vector<ConstValue>> expanded = constExpand(static_cast<UnaryExpr*>(a)->operand, ctx, depth, &elementPlaces, &elementCategories, &expandedTypes,
                                                                    false, nullptr, parameters, values.size());
      if (!expanded)
        return false;
      for (size_t k = 0; k < expanded->size(); ++k)
      {
        values.push_back((*expanded)[k]);
        if (places)
          places->push_back(k < elementPlaces.size() ? elementPlaces[k] : std::nullopt);
        if (categories)
          categories->push_back(k < elementCategories.size() ? elementCategories[k] : 0);
        if (elementTypes)
          elementTypes->push_back(k < expandedTypes.size() ? expandedTypes[k] : nullptr);
      }
      continue;
    }
    // A list whose elements tell their order: the parameter's own list, each part made before the next element is evaluated.
    if (auto* list = parameters && a && a->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(a) : nullptr;
        list && list->args.size() > 1 && constOrderTells(list->args) && values.size() < parameters->size())
    {
      ConstOperand made;
      if (std::optional<std::optional<ConstValue>> v = constListParameter((*parameters)[values.size()], list, ctx, depth, made))
      {
        if (!*v)
          return false;
        values.push_back(std::move(**v));
        places->push_back(std::move(made.place));
        categories->push_back(made.category);
        if (elementTypes)
          elementTypes->push_back(nullptr);
        continue;
      }
    }
    if (auto* list = places && a && a->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(a) : nullptr;
        list && !list->text && list->args.size() == 1 && !constIsExpansion(list->args[0]))
    {
      // `{name}`: with the element's place, which a reference parameter refers to where it may (constBindParameter).
      std::vector<std::optional<ConstPlace>> elementPlaces;
      std::vector<uint8_t> elementCategories;
      std::optional<ConstValue> v = constBraceList(list, ctx, depth + 1, &elementPlaces, &elementCategories);
      if (!v)
        return false;
      values.push_back(std::move(*v));
      places->push_back(elementPlaces.size() == 1 ? elementPlaces[0] : std::nullopt);
      if (categories)
        categories->push_back(0); // (the list is no lvalue)
      if (elementTypes)
        elementTypes->push_back(nullptr);
      continue;
    }
    // `fill(v.emplace_back())`, `Ref(max(a, b))`: a function's reference result run once for its
    // place, which a reference parameter then refers to (the new element, the object a const
    // reference result refers to: not a copy of it, which a reference member kept stale).
    std::optional<ConstPlace> called;
    std::optional<ConstValue> calledValue;
    Expr* bare = a;
    while (bare && bare->kind == NodeKind::ParenExpr)
      bare = static_cast<ParenExpr*>(bare)->inner;
    if (places && constCallsForReference(bare))
    {
      setCallPlaceRan(false);
      called = constPlaceOf(bare, ctx, depth + 1, true, &calledValue);
      if (!called && !calledValue && constCallPlaceRan)
        return false; // it ran, and its result is no place the run holds: never run twice
    }
    // An argument with a side effect (`inc(values[i++])`, `swap(values[i++], values[j++])`) is evaluated once: its place
    // where it designates an object (`move(x)` and `static_cast<T&&>(x)` designate x), which a reference parameter refers
    // to and its value is read from, else its value alone. Evaluated for its value and again for its place, its side
    // effect happened twice: i was 2 after the call and the parameter referred to values[1], at run time 1 and values[0]
    // (until 2026-11-09, a silent wrong answer).
    if (elementTypes)
      elementTypes->push_back(nullptr); // (written alone: its own type, constBindTemplate's)
    Expr* source = nullptr;
    uint8_t category = places || categories ? constCategory(a, source) : 0;
    bool once = places && !called && !calledValue && !constPure(a);
    if (once)
    {
      setCallPlaceRan(false);
      // (`*it++`, `(++at, one)`, `(a = b)`, `++count`, of `step(state) ? a : b` the one picked; a prvalue is no place)
      called = constPlaceOf(category == 2 && source && source != a ? source : a, ctx, depth + 1, category != 0, &calledValue);
      if (!called && !calledValue && constCallPlaceRan)
        return false; // evaluated, and its result is no place the run holds: never a second time
    }
    std::optional<ConstValue> v = called ? constPartOrUnset(*called) : calledValue ? calledValue : constValue(a, ctx, depth + 1);
    if (!v && places && constPure(a))
      if (std::optional<ConstPlace> at = constPlaceOf(a, ctx, depth + 1); at && !constRead(*at))
        v = ConstValue::unset(at->type); // `appendSlot(grown)` of `T* grown;`: a reference to it reads nothing
    // A variable no constant expression reads (a global or a local array of no constexpr: `const char* names[2]`, or one
    // outside the run, a static assertion's in a function), named as the argument: a reference parameter refers to it and
    // reads nothing of it (`std::size(names)`), as in C++; unset, so that a read of it is no constant. Until 2026-11-22
    // the call was no constant: "static assertion whose condition the compiler cannot evaluate yet" for Unreal's
    // `static_assert(std::size(GetIoErrorText_ErrorCodeTextArray) == static_cast<uint32>(EIoErrorCode::Last))`.
    if (!v && places && category == 1 && constPure(a))
    {
      Expr* named = a;
      while (named && named->kind == NodeKind::ParenExpr)
        named = static_cast<ParenExpr*>(named)->inner;
      Decl* d = named && named->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(named)->resolved : nullptr;
      const Ty* declared = d && d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->cachedType.load(std::memory_order_acquire) : nullptr;
      // (a local of a template's instance, whose type its arguments give and no cache holds: `T items[5];` in
      // `static_assert(std::size(items) == 5)`, until 2026-12-02 "a condition the compiler cannot evaluate yet")
      if (!declared && d && d->kind == NodeKind::VariableDecl && ctx.subst && !ctx.subst->empty())
        declared = declaredTypeOf(d, substOf(d, ctx), depth + 1);
      if (declared && declared->isKnown() && !(d->flags & DF_Typedef) && !declared->isReference() && a->ty && a->ty->isKnown() &&
          !types.isDependent(a->ty))
        v = ConstValue::unset(a->ty); // (not a reference variable's, whose referent is read to bind it)
      // (a part of one, `std::size(table.rows)`: until 2026-12-22 no constant)
      if (!v && named && (named->kind == NodeKind::MemberExpr || named->kind == NodeKind::IndexExpr))
        if (std::optional<ConstDesignated> part = constDesignated(named, ctx, depth + 1);
            part && !part->target.storage && part->target.decl && part->target.decl->kind == NodeKind::VariableDecl && part->type &&
            part->type->isKnown() && !part->type->isReference() && !types.isDependent(part->type))
          v = ConstValue::unset(part->type);
    }
    if (!v)
      return false;
    values.push_back(*v);
    if (places)
    {
      places->push_back(called ? called : once ? constReferredPlace(*v, depth) : constPlaceOf(a, ctx, depth + 1));
      // `addr(FIRST)`: a variable of static storage duration, which a reference parameter refers to there (`&r` is FIRST's
      // address, as in C++). It held a copy of the value, whose address was the evaluation's: no constant.
      if (!places->back() && !called && !calledValue && !once && category == 1)
        places->back() = constStaticPlace(a, ctx, depth + 1);
    }
    if (categories)
    {
      categories->push_back(category);
      // `move(x)`: x (a call's own place is already x's; one with a side effect has run)
      if (places && !called && !calledValue && source != a && category == 2 && constPure(source))
        places->back() = constPlaceOf(source, ctx, depth + 1);
    }
    // A const object that ends (`first ? Line(1) : fixed`, `static_cast<const Line&&>(line)`): a by-value parameter of one of its
    // bases copies that part. A value has no place that says so: it is a temporary of the full expression.
    if (places && category != 1 && a && a->ty && types.stripRef(a->ty)->isConst && types.stripRef(a->ty)->kind == TyKind::Class)
    {
      if (category == 0 && !places->back() && v->isObject() && v->type && !v->type->isBraceList() && constCopyRunsCode(a->ty))
        places->back() = constMaterialize(*v, a->ty);
      if (places->back())
        places->back()->readOnly = true;
    }
  }
  for (size_t i = 0; i + 1 < values.size(); ++i)
    if (values[i].type && values[i].type->isBraceList())
      constAsEvaluated(values[i], depth);
  if (places && args.size() > 1 && std::any_of(args.begin() + 1, args.end(), [this](Expr* a) { return !constPure(a); }))
    for (size_t i = 0; i < values.size() && i < places->size(); ++i)
      if ((*places)[i] && values[i].isObject())
        (*places)[i]->changed = constChangedSince(*(*places)[i], values[i]);
  return true;
}

auto GlobalScope::Impl::constChangedSince(const ConstPlace& at, const ConstValue& v) -> bool
{
  const std::optional<ConstValue> now = constRead(at);
  return now && now->isObject() && now->parts != v.parts; // (a write makes new parts)
}

auto GlobalScope::Impl::constBindTemplate(FunctionDecl* f, const std::vector<const Ty*>& given, CallExpr* c, const std::vector<ConstValue>& values, const TypeContext& ctx, int depth, Subst& bound, LocalStack& params,
                                          const std::vector<uint8_t>* categories, const std::vector<const Ty*>* elementTypes) -> bool
{
  bool variadic = std::any_of(f->params.begin(), f->params.end(), [](Decl* p) { return static_cast<ParamDecl*>(p)->isPack; });
  // The first pack takes the written arguments from its position on: the parameters after it are deduced or their defaults
  // (`all<i32, bool>()` of `template<typename... Ts, typename F = Call<Ts...>>`).
  size_t n = f->templateParams.size(), packAt = paramOfWritten(f->templateParams, n);
  Subst fromArgs; // `max(sizeof(Key) + 1u, 2 * sizeof(void*) - 1)`: the parameters not written, deduced from the arguments' types
  if (given.size() < n || packAt + 1 < n || (variadic && packAt < n)) // (a pack written may take more, deduced)
  {
    // The elements written for a pack: a function parameter pack before other parameters takes as many arguments, and
    // those parameters the arguments after them (deduceParams).
    if (given.size() > packAt)
    {
      std::vector<const Ty*> written(given.begin() + packAt, given.end());
      fromArgs.pairs.push_back({f->templateParams[packAt], types.pack(Span<const Ty*>{written.data(), uint32_t(written.size())})});
    }
    LocalStack own(f);
    for (Decl* p : f->templateParams)
      own.push(static_cast<TemplateParamDecl*>(p)->name, p);
    TypeContext pctx = contextOf(f, own, nullptr);
    // The arguments' types: as the walk types an argument written alone, else (`Math::isNaN(d)`
    // in a function being run, d a binding of the run; an expanded pack's elements) the value's.
    // The run's own locals and parameters are in scope for it, over anything of their names the
    // context's scope declares: a local `long long g2` beside a global `int g2` deduced int from
    // the global (D, 2026-11-06: `sizeOf(g2)` was 4 at compile time and 8 at run time, a silent
    // wrong answer). A name the run binds with no declaration recorded is typed by its value.
    const LocalStack runLocals = constNames(ctx);
    TypeContext actx = ctx;
    actx.locals = &runLocals;
    auto boundWithoutDecl = [&](Expr* a) {
      while (a && a->kind == NodeKind::ParenExpr)
        a = static_cast<ParenExpr*>(a)->inner;
      if (!a || a->kind != NodeKind::NameExpr || !static_cast<NameExpr*>(a)->name.alone() || !ctx.env)
        return false;
      uint32_t symbol = static_cast<NameExpr*>(a)->name.parts[0].symbol;
      // (what a lambda captured: as the walk bound the name)
      Decl* bound = static_cast<NameExpr*>(a)->resolved;
      if (bound && (bound->kind == NodeKind::VariableDecl || bound->kind == NodeKind::ParamDecl))
        return false;
      for (size_t i = ctx.env->size(); i-- > 0;)
        if ((*ctx.env)[i].symbol == symbol)
          return !(*ctx.env)[i].decl;
      return false;
    };
    // A function's name, or its address: of the function that the value is, which the walk chose where the name has several.
    auto functionGiven = [](Expr* a, const ConstValue& value) -> const Ty*
    {
      Expr* address = nullptr;
      if (!a || !functionNamed(a, address) || !value.type || !value.target || !value.target->decl || value.target->decl->kind != NodeKind::FunctionDecl)
        return nullptr;
      return address ? value.type : value.type->inner;
    };
    std::vector<const Ty*> argTypes;
    bool expansions = false;
    for (Expr* a : c->args)
      expansions = expansions || constIsExpansion(a);
    for (size_t i = 0; i < values.size(); ++i)
    {
      Expr* a = !expansions && i < c->args.size() ? c->args[i] : nullptr;
      const Ty* argTy = functionGiven(a, values[i]);
      if (!argTy && a && !boundWithoutDecl(a))
        argTy = typeOfSignatureExpression(a, actx);
      // (A brace list as the walk deduces from it, each element's type: `count({'a', 'b'})` of a `const C (&)[N]` is C char,
      // N 2, [temp.deduct.call] 1; until 2026-11-29 it deduced nothing here, so the call was no constant.)
      if (a && a->kind == NodeKind::BraceInitExpr)
        argTy = braceListType(a, initializerListDecl(), types);
      if ((!argTy || !argTy->isKnown() || types.isDependent(argTy)) && values[i].type && !values[i].type->isBraceList())
        argTy = values[i].type;
      // A lambda written as the argument: its closure's type, as the walk typed it (typing it again
      // makes another closure type, which the closure made from it is not of).
      if (values[i].isObject() && values[i].type && types.unqualified(values[i].type)->kind == TyKind::Lambda)
        argTy = values[i].type;
      // An expansion's element as its pattern was typed for it (`forward<Args>(args)...`: an lvalue of a scalar deduced
      // the scalar, so `forward<Args>` made every element an rvalue: until 2026-11-09, at compile time only).
      if (!a && elementTypes && i < elementTypes->size() && (*elementTypes)[i])
        argTy = (*elementTypes)[i];
      // An expansion's element (`forward<Args>(args)...`) by its value category: a class object
      // that is an lvalue deduces a reference, so that forward copies it (Map's emplace moved the
      // caller's key out of it, at compile time only).
      if (!a && argTy && argTy->isKnown() && !argTy->isReference() && categories && i < categories->size() && (*categories)[i] == 1 &&
          types.unqualified(argTy)->kind == TyKind::Class)
        argTy = types.lref(argTy);
      argTypes.push_back(argTy && argTy->isKnown() ? (a ? argumentType(a, argTy, types) : argTy) : nullptr);
    }
    std::vector<const Ty*> declared, made;
    for (Decl* p : f->params)
      declared.push_back(convertType(static_cast<ParamDecl*>(p)->type, pctx, depth + 1));
    Subst written; // (what they name of a class that the arguments written decide, as deducesCall has it)
    for (size_t i = 0; i < given.size() && i < packAt; ++i)
      written.pairs.push_back({f->templateParams[i], given[i]});
    const Span<const Ty*> patterns = patternsUnder(written, f->templateParams, Span<const Ty*>{declared.data(), uint32_t(declared.size())}, made);
    if (variadic)
    {
      // `sum(Ts... values)`: the pack takes the arguments from its position on; one before other parameters, as many as
      // were written for it.
      bool known = true;
      for (const Ty* t : argTypes)
        known = known && t;
      for (const Ty* t : patterns)
        known = known && t && t->isKnown();
      if (known)
        deduceParams(f->templateParams, f->params, patterns, argTypes, fromArgs);
    }
    else
      for (size_t i = 0; i < argTypes.size() && i < patterns.size(); ++i)
        if (argTypes[i] && patterns[i] && patterns[i]->isKnown())
          deduce(patterns[i], argTypes[i], fromArgs);
  }
  for (size_t i = 0; i < f->templateParams.size(); ++i)
  {
    auto* param = static_cast<TemplateParamDecl*>(f->templateParams[i]);
    const Ty* t = i < given.size() && i < packAt ? given[i] : fromArgs.find(param);
    if (param->isPack && ((i == packAt && i < given.size()) || (!t && (c->args.empty() || !packDeducible(f, param)))))
    {
      // The pack takes the written arguments from its position on (none: `typeIndex<T>()` of
      // `template<class T, class... Tail>`), as bindExplicitArgs has it, and the call's further arguments as deduced
      // elements after them ([temp.arg.explicit] 9: `count<i32, i64>(1, 2, 3.5, 'x')` has four, as deduceParams has it).
      std::vector<const Ty*> rest(i == packAt ? given.begin() + std::min(i, given.size()) : given.end(), given.end());
      if (const Ty* deduced = fromArgs.find(param); deduced && deduced->kind == TyKind::Pack && deduced->args.size() > rest.size())
        rest.insert(rest.end(), deduced->args.begin() + rest.size(), deduced->args.end());
      t = types.pack(Span<const Ty*>{rest.data(), uint32_t(rest.size())});
    }
    if (!t && !param->isPack && param->defaultArg)
    {
      // Neither written nor deduced: its default (`template<typename Unused = void>`, a value's
      // `template<class T, int N = 3>`, which `times(4)` was no constant without), which may name
      // the parameters before it.
      TypeContext dctx = contextOf(f, params, bound.empty() ? nullptr : &bound);
      t = param->isType ? convertType(static_cast<Type*>(param->defaultArg), dctx, depth + 1) : templateArgument(param->defaultArg, param, dctx, depth + 1);
    }
    if (!t || !t->isKnown() || types.isDependent(t))
      return false;
    bound.pairs.push_back({f->templateParams[i], t});
    params.push(static_cast<TemplateParamDecl*>(f->templateParams[i])->name, f->templateParams[i]);
  }
  normalizeValueSubst(f->templateParams, bound, depth + 1); // (`typed<u8, 1>()` of `template<class T, T V>`: V a u8)
  return true;
}

auto GlobalScope::Impl::constCallerLocation(CallerExpr* e) -> std::optional<ConstValue>
{
  const ConstDefaultRun* run = constDefaultRun;
  if (!e || !run || !run->call || !run->call->callee || !run->ctx || !run->ctx->tokens)
    return std::nullopt;
  Expr* callee = run->call->callee;
  while (callee->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(callee)->inner)
    callee = static_cast<ParenExpr*>(callee)->inner;
  Decl* called = callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(callee)->resolved
               : callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee)->resolved : nullptr;
  // (the function itself or its instance: the same declaration, the same name token in the same file)
  if (!called || !run->function || (called != run->function && (called->token != run->function->token || called->file != run->function->file)))
    return std::nullopt;
  const FunctionDecl* in = run->in;
  Decl* location = libraryDecl("CallerLocation", NodeKind::ClassDecl);
  uint32_t token = callee->token;
  if (!in || !in->file || !location || token >= run->ctx->tokens->size())
    return std::nullopt;
  static thread_local std::unordered_map<const char*, LineStarts> lineStarts; // (the file's line starts, once)
  const LineStarts& starts = lineStarts.try_emplace(run->ctx->text.data(), run->ctx->text).first->second;
  uint32_t offset = (*run->ctx->tokens)[token].offset;
  auto text = [&](const std::string& s)
  {
    const Ty* ch = types.charType(8, false);
    std::vector<ConstValue> chars;
    for (char c : s)
      chars.push_back(ConstValue::integer(int64_t(static_cast<signed char>(c)), ch));
    chars.push_back(ConstValue::integer(0, ch));
    const Ty* array = types.array(types.qualified(ch, true, false), uint32_t(chars.size()));
    ConstValue whole = ConstValue::object(array, std::move(chars));
    return ConstValue::pointer(types.pointer(types.qualified(ch, true, false)), whole.parts, 0);
  };
  std::vector<ConstValue> fields;
  fields.push_back(text(programPath(in->file->path)));
  fields.push_back(ConstValue::integer(int64_t(starts.line(offset)), types.intType(32, true)));
  fields.push_back(ConstValue::integer(int64_t(starts.column(offset)), types.intType(32, true)));
  fields.push_back(text(outer->writtenName(const_cast<FunctionDecl*>(in))));
  return ConstValue::object(types.classType(location, {}), std::move(fields));
}

auto GlobalScope::Impl::constOfInstance(Expr* e, const TypeContext& ctx) -> Expr*
{
  if (!ctx.subst || ctx.subst->empty())
  {
    // What a lambda's body names is what a walk finds there. One that no walk has met yet, in a function template's default
    // argument (`template<i32 N = [] { i8 small = 9; return i32(sizeof(small)); }()> i32 f()`), is typed first.
    auto unmet = [](Expr* x) {
      while (x && x->kind == NodeKind::ParenExpr)
        x = static_cast<ParenExpr*>(x)->inner;
      return x && x->kind == NodeKind::LambdaExpr && !x->ty;
    };
    auto* c = e->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(e) : nullptr;
    return c && (unmet(c->callee) || std::any_of(c->args.begin(), c->args.end(), unmet)) ? constTyped(e, ctx) : e;
  }
  // What the walk without the arguments could not type depends on them too, without naming a parameter: `Own()` of a class's
  // `using Own = T;`, `Table::first` of its static members.
  auto untold = [&](Expr* x) { return x && (!x->ty || !x->ty->isKnown() || types.isDependent(x->ty)); };
  bool depends = untold(e);
  if (e->kind == NodeKind::CallExpr)
  {
    auto* c = static_cast<CallExpr*>(e);
    depends = depends || std::any_of(c->args.begin(), c->args.end(), untold) ||
              (c->callee && c->callee->kind == NodeKind::MemberExpr && untold(static_cast<MemberExpr*>(c->callee)->base));
  }
  else if (e->kind == NodeKind::BinaryExpr)
    depends = depends || untold(static_cast<BinaryExpr*>(e)->lhs) || untold(static_cast<BinaryExpr*>(e)->rhs);
  else if (e->kind == NodeKind::UnaryExpr)
    depends = depends || untold(static_cast<UnaryExpr*>(e)->operand);
  return depends || mentionsBound(e, *ctx.subst) || namesElement(e, ctx) || namesInstanceMember(e) ? constTyped(e, ctx) : e;
}

auto GlobalScope::Impl::typeUnder(Expr* e, const TypeContext& ctx, OperandOf of, Node** typed) -> const Ty*
{
  const bool given = ctx.subst && !ctx.subst->empty();
  Node* copy = nullptr;
  bool refused = false;
  std::string words;
  const Ty* t = walkInSignature(e, ctx, copy, nullptr, given, nullptr, of, refused, given ? &words : nullptr);
  if (typed)
    *typed = copy;
  if (!refused && words.empty())
    return t;
  if (constWhy().empty())
    constWhy() = words;
  return nullptr;
}

auto GlobalScope::Impl::constWalked(Expr* e, const TypeContext& ctx) -> Expr*
{
  if (e->ty)
    return e;
  Expr* typed = nullptr;
  typeOfSignatureExpression(e, ctx, &typed, nullptr, ctx.subst && !ctx.subst->empty());
  return typed && typed->kind == e->kind ? typed : e;
}

auto GlobalScope::Impl::constTyped(Expr* e, const TypeContext& ctx) -> Expr*
{
  Expr* typed = nullptr;
  const Ty* t = typeOfSignatureExpression(e, ctx, &typed, nullptr, true);
  return t && t->isKnown() && !types.isDependent(t) && typed->kind == e->kind ? typed : nullptr;
}

auto GlobalScope::Impl::constDecidedOperator(UnaryExpr* e, const TypeContext& ctx) -> UnaryExpr*
{
  return e->call == OperatorCall::Undecided ? static_cast<UnaryExpr*>(constTyped(e, ctx)) : e;
}

auto GlobalScope::Impl::constDecidedOperator(BinaryExpr* e, const TypeContext& ctx) -> BinaryExpr*
{
  return e->call == OperatorCall::Undecided ? static_cast<BinaryExpr*>(constTyped(e, ctx)) : e;
}

auto GlobalScope::Impl::constCall(CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  if (c->literalForms == 1)
    chooseLiteralForm(c, ctx.scope, ctx.locals, depth); // (`"ab"_id` no walk met: its form, as a walk chooses it)
  if (!c->ofInstance)
  {
    Expr* typed = constOfInstance(c, ctx);
    if (!typed)
      return std::nullopt;
    if (typed != c)
    {
      c = static_cast<CallExpr*>(typed);
      c->ofInstance = true;
    }
  }
  // (the call a `caller` default of it names: constCallerLocation)
  struct Site
  {
    CallExpr* call = constSiteCall;
    const TypeContext* ctx = constSiteCtx;
    ~Site()
    {
      constSiteCall = call;
      constSiteCtx = ctx;
    }
  } site;
  constSiteCall = c;
  constSiteCtx = &ctx;
  if (Expr* operand = castByName(c); operand && c->ty->isKnown() && !types.isDependent(c->ty))
  {
    // `T(x)` with T naming a reference type: a cast, which names x (until 2026-12-23 no constant)
    if (!returnPlace)
      return constCastValue(c->ty, operand, ctx, depth, CastForm::C);
    std::optional<ConstValue> ran;
    *returnPlace = constPlaceOf(c, ctx, depth + 1, true, &ran); // (a template's own call: its instance's)
    setCallPlaceRan(true);
    return *returnPlace ? constPartOrUnset(**returnPlace) : ran;
  }
  if (!returnPlace && constCallsAssignment(c, ctx))
    return constCalledAssignment(c, ctx, depth);
  if (returnPlace)
  {
    auto* named = c->callee && c->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(c->callee) : nullptr;
    if ((!named || !named->resolved || named->resolved->kind != NodeKind::FunctionDecl || constLocal(named, ctx)) && !constCallsValue(c, ctx))
      return std::nullopt;
  }
  // Set again however the call ends (an evaluation inside it clears it for its own calls): the
  // caller runs it no second time for its value.
  struct Ran
  {
    ~Ran()
    {
      if (on)
        setCallPlaceRan(true);
    }

    bool on;
  } ran{returnPlace != nullptr};
  if (c->callee && c->callee->kind == NodeKind::MemberExpr)
  {
    // `piece.append(piece.object, out)`: through the function pointer a data member holds.
    auto* m = static_cast<MemberExpr*>(c->callee);
    if (m->resolved && m->resolved->kind == NodeKind::VariableDecl && !(m->resolved->flags & DF_Typedef) && m->ty &&
        types.unqualified(types.stripRef(m->ty))->kind == TyKind::Pointer)
    {
      std::optional<ConstValue> fn = constValue(m, ctx, depth + 1);
      return fn ? constCallThrough(*fn, c, ctx, depth, returnPlace) : std::nullopt;
    }
    return constMemberCall(c, ctx, depth, returnPlace);
  }
  if (!c->callee)
    return std::nullopt;
  Expr* called = c->callee;
  while (called->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(called)->inner)
    called = static_cast<ParenExpr*>(called)->inner;
  if (auto* b = called->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(called) : nullptr;
      b && !b->isKeyword && (P(b->op) == P::DotStar || P(b->op) == P::ArrowStar))
  {
    // `(holder.*data)(x)` of a pointer to a data member: that member's operator()
    if (const Ty* pointer = b->rhs && b->rhs->ty ? types.unqualified(types.stripRef(b->rhs->ty)) : nullptr;
        pointer && pointer->kind == TyKind::MemberPointer && pointer->inner && pointer->inner->isKnown() && pointer->inner->kind != TyKind::Function)
      return constCallObject(called, c, ctx, depth, returnPlace);
    // `(s.*fn)()`, `(p->*fn)(x)`: the member function the pointer names, its final overrider when virtual, run on the
    // object (until 2026-11-10 no constant; thread A's battery).
    std::optional<ConstPlace> base;
    std::optional<ConstValue> object;
    if (!constCalledOn(b->lhs, P(b->op) == P::ArrowStar, std::nullopt, ctx, depth, base, object))
      return std::nullopt;
    if (!base && object)
      base = constReferredPlace(*object, depth);
    std::optional<ConstValue> member = base ? constValue(b->rhs, ctx, depth + 1) : std::nullopt;
    if (!member || !member->isMemberPointer() || !member->target->decl || member->target->decl->kind != NodeKind::FunctionDecl)
      return std::nullopt;
    object = constRead(*base);
    if (!object || !object->isObject() || !object->type || object->type->isBraceList())
      return std::nullopt;
    auto* f = static_cast<FunctionDecl*>(member->target->decl);
    Subst subst = memberSubst(member->target->owner ? member->target->owner : types.unqualified(object->type), f->parent ? f->parent->ownScope : nullptr, 0);
    bool unknown = false;
    if (std::optional<ConstOverride> g = constOverride(f, &subst, *base, depth, unknown))
    {
      f = g->function;
      subst = std::move(g->subst);
      base = std::move(g->place);
      object = constRead(*base);
    }
    for (const auto& [param, arg] : member->target->args)
      subst.pairs.push_back({param, arg}); // (a member function template's instance)
    if (unknown || !object || !constDefinition(f))
      return std::nullopt;
    const ConstParameters parameters = constParametersOf(c, f, subst, depth);
    std::vector<ConstValue> args;
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    if (!constArguments(c->args, ctx, depth, args, &places, &categories, nullptr, &parameters))
      return std::nullopt;
    object = constRead(*base); // (which the arguments may have changed)
    return constCallOn(f, subst, args, &object, depth + 1, &*base, &places, &categories, returnPlace);
  }
  if (called->kind == NodeKind::LambdaExpr)
  {
    auto* l = static_cast<LambdaExpr*>(called);
    if (l->captures.empty() && !l->defaultCapture && l->templateParams.empty())
      return constCallLambda(l, c, ctx, depth, returnPlace); // `[]() -> Shape { ... }()`
    // `[&]() { ... }()`, and a generic one, `[](auto x) { ... }(5)`, whose body is run typed for the arguments' types: its closure
    // made here, then called. (Until 2026-12-23 a generic one without captures was no constant.)
    // (a temporary of the full expression, which destroys its captures by copy, and where a lambda inside captures them by reference)
    std::optional<ConstValue> closure = constClosure(l, called->ty, ctx, depth);
    std::optional<ConstPlace> made = closure && closure->parts && !closure->parts->empty() ? constMaterialize(*closure, closure->type) : std::nullopt;
    return closure ? constCallClosure(l, *closure, c, ctx, depth, made ? &*made : nullptr, returnPlace) : std::nullopt;
  }
  if (c->callee->kind != NodeKind::NameExpr)
  {
    // `ops[0](5)`, `(*f)(5)`: through the function pointer the callee evaluates to; `D()(held)`
    // (UniquePtr's deleter, which made a UniquePtr no constant): the object's operator().
    std::optional<ConstPlace> place;
    std::optional<ConstValue> fn = constCallee(c->callee, ctx, depth, place);
    if (fn && fn->isObject())
      return constCallObjectValue(*fn, place, c, ctx, depth, returnPlace);
    return fn ? constCallThrough(*fn, c, ctx, depth, returnPlace) : std::nullopt;
  }
  auto* callee = static_cast<NameExpr*>(c->callee);
  Decl* d = callee->resolved;
  // `f(v)` with f a parameter, local or constant holding a function's address, or a constant template parameter given a
  // function (`make()` of `template<i32 (*make)()>`, its value the function's address: until 2026-12-01 no constant, so that
  // `template<i32 (*make)()> constexpr i32 made = make();` was "a variable template whose value is not a constant").
  if (constCallsValue(c, ctx))
  {
    std::optional<ConstValue> fn = constValue(callee, ctx, depth + 1);
    if (fn && fn->isObject())
      return constCallObject(callee, c, ctx, depth, returnPlace); // `compare(a, b)`: an object's operator()
    return fn ? constCallThrough(*fn, c, ctx, depth, returnPlace) : std::nullopt;
  }
  // `UnderlyingType<E>(value)`, `Conditional<isSigned<U>, int64_t, uint64_t>(value)`: a functional cast to the type the
  // built-in trait gives, as the walk types the call (typeOfCall), which converts as `T(value)` does below. The name is
  // no function (or the library's struct of the name, which the trait is not).
  if (const NamePart* traitPart = d ? nullptr : typeTraitPart(callee->name, ctx.scope, ctx.locals, depth + 1))
  {
    const Ty* to = typeTrait(*traitPart, ctx, depth + 1);
    to = to && to->isKnown() ? types.unqualified(to) : nullptr;
    if (to && (to->isArithmetic() || to->kind == TyKind::Enum) && c->args.size() <= 1 && !(c->args.empty() && enumWithConstructors(to)))
      return c->args.empty() ? constConverted(ConstValue::integer(0), to) : constCastOf(c->args[0], to, ctx, depth);
    if (to && to->kind == TyKind::Class && !isUndeducedClassTemplate(to))
    {
      // `Conditional<wide, Size, Small>(3, 4)`: the object the constructor the arguments choose makes, as below.
      return constConstructFrom(to, c->args, ctx, depth);
    }
    return std::nullopt; // (a pointer the trait gives: not evaluated yet)
  }
  // clang's type-generic builtins (gcc_atomics.hpp), which no declaration names: __builtin_clzg, __builtin_ctzg and
  // __builtin_popcountg of an unsigned integer, the code generator's answers (a zero's clz and ctz the second argument,
  // and without one no constant, as clang's), and __builtin_assume, nothing, its condition not evaluated.
  if (GccGeneric generic = !d && callee->name.parts.size() == 1 ? gccGeneric(symbols.name(callee->name.parts[0].symbol)) : GccGeneric::None;
      generic != GccGeneric::None)
  {
    if (generic == GccGeneric::Void)
      return c->args.size() == 1 ? std::optional<ConstValue>(ConstValue::integer(0, types.voidType())) : std::nullopt;
    std::vector<ConstValue> values;
    if (c->args.empty() || c->args.size() > 2 || !constArguments(c->args, ctx, depth, values))
      return std::nullopt;
    const Ty* operand = values[0].type ? types.unqualified(types.stripRef(values[0].type)) : nullptr;
    if (values[0].kind != ConstValue::Kind::Int || !operand || !(operand->kind == TyKind::Int || operand->kind == TyKind::Char) ||
        !operand->isUnsigned || operand->bits > 64 || (values.size() == 2 && values[1].kind != ConstValue::Kind::Int))
      return std::nullopt;
    std::string_view name = symbols.name(callee->name.parts[0].symbol);
    int width = operand->bits;
    uint64_t x = uint64_t(values[0].i) & (width == 64 ? ~uint64_t(0) : (uint64_t(1) << width) - 1);
    if (name == "__builtin_popcountg")
      return values.size() == 1 ? std::optional<ConstValue>(ConstValue::integer(std::popcount(x), types.intType(32))) : std::nullopt;
    if (x == 0)
      return values.size() == 2 ? std::optional<ConstValue>(ConstValue::integer(int32_t(values[1].i), types.intType(32))) : std::nullopt;
    int64_t r = name == "__builtin_clzg" ? std::countl_zero(x) - (64 - width) : std::countr_zero(x);
    return ConstValue::integer(r, types.intType(32));
  }
  if (!d || d->kind == NodeKind::TemplateParamDecl)
  {
    d = throughNamespaceUsing(lookupQualified(callee->name, ctx, depth + 1), depth).decl;
    // A function where no walk has been yet (a template argument asked for before it): the one a walk now chooses.
    if (d && d->kind == NodeKind::FunctionDecl)
    {
      auto* typed = static_cast<CallExpr*>(constTyped(c, ctx));
      if (!typed || typed->callee->kind != NodeKind::NameExpr)
        return std::nullopt;
      c = typed;
      callee = static_cast<NameExpr*>(c->callee);
      if (!(d = callee->resolved))
        return std::nullopt;
    }
    // (and an object's operator(), or what a constant function pointer points at. Until 2026-12-23 no constant there)
    else if (d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !c->ty)
      if (Expr* typed = constTyped(c, ctx); typed && static_cast<CallExpr*>(typed)->callee->kind == NodeKind::NameExpr &&
                                            static_cast<NameExpr*>(static_cast<CallExpr*>(typed)->callee)->resolved)
        return constCall(static_cast<CallExpr*>(typed), ctx, depth, returnPlace);
  }
  if (d && d->kind == NodeKind::UsingNameDecl)
  {
    // `Both::Value(x)` by the class's `using B::Value;`: the type that it names (until 2026-12-25 no constant)
    const Ty* named = nullptr;
    const Lookup member = usingDeclaredMember(callee->name, lookupQualified(callee->name, ctx, depth + 1), ctx, depth + 1, named);
    if (named && member.decl && member.decl->kind != NodeKind::FunctionDecl)
      d = member.decl;
  }
  // `size_t(5)`, `uint8_t(x)`, `RenderLayer::LayerType(RenderLayer::LAST)`, `Tag(0)`, `U(2 * limit)`:
  // a type's name called with one value converts it, with none makes a zero; an alias template's too,
  // `MakeUnsigned<T>(value)`.
  if (c->args.size() <= 1 && (!callee->name.last().hasTemplateArgs || (d && d->kind == NodeKind::UsingAliasDecl)))
  {
    const Ty* to = !d && callee->name.parts.size() == 1 ? builtinByName(callee->name.parts[0].symbol) : nullptr;
    if (d && (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::EnumDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
              (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType)))
    {
      // (an alias local to the function, `using C = typename Same<M>::Type;`, as the walk found it:
      // convertType reads its type under the context's arguments, where a lookup finds no local alias)
      NamedType named = typeNamedBy(callee);
      to = types.unqualified(convertType(&named, ctx, depth + 1));
    }
    if (to && c->args.empty() && enumWithConstructors(to))
      return constEnumConstruct(to, {}, depth + 1); // `Dir()` of a kpp enum with constructors: its default one (kovarex, 2026-11-11)
    // `Data()` of an alias of a (member) pointer type is the null one, `Data(p)` the cast of p, as `T(x)` of a number's type is
    if (to && (to->isArithmetic() || to->kind == TyKind::Enum || to->kind == TyKind::Pointer || to->kind == TyKind::MemberPointer))
      return c->args.empty() ? constConverted(ConstValue::integer(0), to) : constCastOf(c->args[0], to, ctx, depth);
    if (d && d->kind == NodeKind::EnumDecl)
      return std::nullopt; // an enumeration the checker cannot convert
  }
  // `Dir(1, 2)`: the constructor of a kpp enum its arguments choose (kovarex, 2026-11-11).
  if (d && d->kind == NodeKind::EnumDecl && c->args.size() > 1)
    if (const Ty* made = c->ty ? types.unqualified(types.stripRef(c->ty)) : nullptr; made && enumWithConstructors(made))
    {
      std::vector<ConstValue> values;
      if (!constArguments(c->args, ctx, depth, values))
        return std::nullopt;
      return constEnumConstruct(made, values, depth + 1);
    }
  if (!d)
  {
    // (an SSE operation a C header leaves to the compiler: the walk leaves its name undeclared, the code generator's)
    if (callee->name.parts.size() == 1 && callee->name.parts[0].symbol != UINT32_MAX)
      return constSseOperation(symbols.name(callee->name.parts[0].symbol));
    return std::nullopt;
  }
  if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)) ||
      (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->isType))
  {
    // `BoundingBox(a, b)`, `V(x, y)` with V a type parameter (a CRTP base's derived class): the
    // object the constructor the arguments choose makes. An alias template's with its arguments too,
    // `std::MakeIndexSequence<3>()`, `Pairs<i32>(3, 4)` (until 2026-12-02 no constant).
    NamedType named = typeNamedBy(callee);
    const Ty* t = convertType(&named, ctx, depth + 1);
    t = t ? types.unqualified(t) : nullptr;
    // `Pair(1, "one")`: a class template named without its arguments, the ones the walk deduced
    // (class template argument deduction), as for `Pair { 1, "one" }`.
    if ((!t || !t->isKnown() || isUndeducedClassTemplate(t)) && c->ty)
      if (const Ty* deduced = types.unqualified(types.stripRef(c->ty));
          deduced->kind == TyKind::Class && deduced->isKnown() && !types.isDependent(deduced) && !mentionsUnknown(deduced))
        t = deduced;
    if (t && t->kind == TyKind::Lambda && c->args.empty())
      return constEmpty(t, true, depth + 1); // `F()` of a closure's type
    if (!isObjectType(t) || isUndeducedClassTemplate(t))
      return std::nullopt;
    // `Point()`: value-initialized, `T()` and an alias's too (until 2026-12-22 those chose among the constructors the class
    // declares, and were no constant where it declares others and no default one: spec
    // kpp/default_construction_of_a_type_parameter_beside_other_constructors_is_a_constant)
    if (c->args.empty())
      return constEmpty(t, true, depth + 1);
    return constConstructFrom(t, c->args, ctx, depth);
  }
  if (d->kind != NodeKind::FunctionDecl)
    return std::nullopt;
  auto* f = static_cast<FunctionDecl*>(d);
  // The written template arguments, an expansion among them by its elements (`typeIndex<T,
  // Renderers...>()`), and of the functions of the name the one whose template parameters
  // they fill: the walk chose where the pack's length was not known.
  const NamePart& written = callee->name.last();
  // (the instance the walk chose among the functions of several instances of one class template, CallExpr::calleeClass:
  // `Overloads<i32, f64>::size(2.5)` of `using Base<Ts>::size...;` is Base<f64>'s, where the qualifier's first base
  // instance gave Base<i32>'s)
  const Ty* instance = c->calleeClass && !types.isDependent(c->calleeClass) ? c->calleeClass : nullptr;
  // What the class that the call names g in binds, else its qualifier.
  auto classArguments = [&](FunctionDecl* g)
  {
    if (instance && g->parent)
      return memberSubst(instance, g->parent->ownScope, depth + 1);
    // (`decltype(x)::size()` too: until 2026-12-22 under the caller's arguments, silently)
    return callee->name.qualified() ? qualifierSubst(callee->name, ctx, depth + 1, lexicalScopeOf(g)) : Subst{};
  };
  auto explicitFor = [&](FunctionDecl* g, std::vector<const Ty*>& out)
  {
    out.clear();
    size_t n = g->templateParams.size();
    // (Of the class's parameters a member template's constant parameter may take its type, `template<T Value> static
    // constexpr bool contains()` of `Seq<usize, 1, 2>`: until 2026-12-22 `Seq<usize, 1, 2>::contains<J>()` was no constant
    // in a type's argument or a static member of a template's instance, blenlib's make_two_value_sequence.)
    Subst around;
    if (std::any_of(g->templateParams.begin(), g->templateParams.end(), [](Decl* p) { return static_cast<TemplateParamDecl*>(p)->valueType != nullptr; }))
      around = instance || callee->name.qualified() || !ctx.subst ? classArguments(g) : *ctx.subst;
    EarlierArguments earlier = EarlierArguments::of({}, {}, &around);
    for (Node* w : written.templateArgs)
    {
      size_t before = out.size(), at = paramOfWritten(g->templateParams, before);
      Decl* param = n ? g->templateParams[std::min(at, n - 1)] : nullptr;
      const Ty* t = templateArgument(w, param, ctx, depth + 1, earlier.get());
      bool expansion = w && w->kind == NodeKind::PackType;
      if (expansion && t && t->kind == TyKind::Pack)
        out.insert(out.end(), t->args.begin(), t->args.end());
      else
        out.push_back(t);
      earlier.add(at == before && before < n && !expansion ? param : nullptr, t);
    }
  };
  auto fillsTemplate = [&](FunctionDecl* g, const std::vector<const Ty*>& given)
  {
    size_t n = g->templateParams.size(), packAt = paramOfWritten(g->templateParams, n);
    if (given.size() > n && packAt == n)
      return false;
    if (c->args.empty())
      for (size_t i = std::min(given.size(), packAt); i < n; ++i)
        if (auto* p = static_cast<TemplateParamDecl*>(g->templateParams[i]); !p->isPack && !p->defaultArg)
          return false; // no argument to deduce it from
    return true;
  };
  std::vector<const Ty*> given;
  if (!written.templateArgs.empty())
  {
    explicitFor(f, given);
    if (!fillsTemplate(f, given))
    {
      Lookup l = throughNamespaceUsing(lookupQualified(callee->name, ctx, depth + 1), depth);
      FunctionDecl* fits = nullptr;
      int fitting = 0;
      std::vector<const Ty*> candidateArgs;
      if (l.overloads)
        for (const Entry& entry : *l.overloads)
          if (entry.decl && entry.decl->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(entry.decl)->params.size() == c->args.size())
          {
            auto* g = static_cast<FunctionDecl*>(entry.decl);
            explicitFor(g, candidateArgs);
            if (fillsTemplate(g, candidateArgs))
            {
              fits = g;
              ++fitting;
            }
          }
      if (fitting != 1)
        return std::nullopt;
      f = fits;
      explicitFor(f, given);
    }
  }
  if (!f->body && (c->args.size() == 1 || c->args.size() == 2) && f->params.size() == c->args.size() && !f->name.empty())
    if (std::string_view name = symbols.name(f->name.last().symbol); name == "malloc" || name == "calloc" || name == "realloc" || name == "free")
    {
      std::vector<ConstValue> values;
      if (!constArguments(c->args, ctx, depth, values))
        return std::nullopt;
      return constCAllocation(name, values, c, depth);
    }
  if (!f->body && c->args.size() == 3 && f->params.size() == 3 && !f->name.empty())
    if (std::string_view name = symbols.name(f->name.last().symbol); name == "memcpy" || name == "memmove" || name == "memset" || name == "memcmp" || name == "memchr")
    {
      std::vector<ConstValue> values;
      if (!constArguments(c->args, ctx, depth, values))
        return std::nullopt;
      return name == "memset"   ? constMemset(values[0], values[1], values[2], depth)
           : name == "memcmp"   ? constMemcmp(values[0], values[1], values[2], depth)
           : name == "memchr"   ? constMemchr(values[0], values[1], values[2], depth)
                                : constMemcpy(values[0], values[1], values[2], depth);
    }
  if (!f->body && c->args.size() == 2 && f->params.size() == 2 && !f->name.empty() && symbols.name(f->name.last().symbol) == "strcmp")
  {
    std::vector<ConstValue> values;
    if (!constArguments(c->args, ctx, depth, values))
      return std::nullopt;
    return constStrcmp(values[0], values[1], depth);
  }
  if (!f->body && c->args.size() == 1 && f->params.size() == 1 && !f->name.empty() && symbols.name(f->name.last().symbol) == "strlen")
  {
    std::optional<ConstValue> text = constValue(c->args[0], ctx, depth + 1);
    if (text && text->isObject())
      text = constPointerTo(*text, types.pointer(types.qualified(types.charType(8, false), true, false)));
    return text ? constStrlen(*text) : std::nullopt;
  }
  // GCC's bit builtins, which the C import declares and the code generator builds (gccBuiltin): clang evaluates them in a
  // constant expression, and so does kpp, with the code generator's answers (a zero's clz and ctz are its width). Unreal's
  // FMath::CountLeadingZeros64 under clang, `constexpr uint32 MaxBitsForPoolIndex = 64 - __builtin_clzll(...)`, was "a call
  // to __builtin_clzll, a C function, which has no body to run at compile time" until 2026-12-07. clang's bit reversals
  // too, of their declared type, and the quiet NaN __builtin_nanf and __builtin_nan make of a narrow string literal.
  if (!f->body && c->args.size() == 1 && !f->name.empty() && ((f->file && f->file->isImported) || (f->flags & DF_ExternC)))
    if (std::string_view name = symbols.name(functionSymbol(f->name)); name.starts_with("__builtin_"))
    {
      std::string_view base = name.substr(10), op;
      for (std::string_view p : {"clz", "ctz", "popcount", "ffs", "bswap", "bitreverse"})
        if (base.starts_with(p))
          op = p;
      std::string_view suffix = base.substr(op.size());
      int width = op.empty() ? 0
                  : op == "bswap" || op == "bitreverse"
                    ? (suffix == "8" && op == "bitreverse" ? 8 : suffix == "16" ? 16 : suffix == "32" ? 32 : suffix == "64" ? 64 : 0)
                  : suffix.empty() ? 32 : suffix == "l" ? int(types.longType(true)->bits) : suffix == "ll" ? 64 : 0;
      if (width)
      {
        std::vector<ConstValue> values;
        if (!constArguments(c->args, ctx, depth, values))
          return std::nullopt;
        if (values.size() != 1 || values[0].kind != ConstValue::Kind::Int)
          return std::nullopt;
        uint64_t x = uint64_t(values[0].i) & (width == 64 ? ~uint64_t(0) : (uint64_t(1) << width) - 1);
        if (op == "bswap")
        {
          uint64_t swapped = 0;
          for (int b = 0; b < width; b += 8)
            swapped |= ((x >> b) & 0xff) << (width - 8 - b);
          return ConstValue::integer(int64_t(swapped), types.intType(uint8_t(width), true));
        }
        if (op == "bitreverse")
        {
          uint64_t reversed = 0;
          for (int b = 0; b < width; ++b)
            reversed |= ((x >> b) & 1) << (width - 1 - b);
          const Ty* declared = f->returnType ? convertType(f->returnType, ctx, depth + 1) : nullptr;
          return ConstValue::integer(int64_t(reversed), declared ? declared : types.intType(uint8_t(width), true));
        }
        int64_t r = op == "clz"        ? (x == 0 ? width : std::countl_zero(x) - (64 - width))
                    : op == "ctz"      ? (x == 0 ? width : std::countr_zero(x))
                    : op == "popcount" ? std::popcount(x)
                                       : (x == 0 ? 0 : std::countr_zero(x) + 1);
        return ConstValue::integer(r, types.intType(32));
      }
      Expr* argument = c->args[0];
      while (argument->kind == NodeKind::ParenExpr)
        argument = static_cast<ParenExpr*>(argument)->inner;
      if ((base == "nanf" || base == "nan") && argument->kind == NodeKind::LiteralExpr &&
          static_cast<LiteralExpr*>(argument)->literalKind == TokenKind::String)
      {
        // (nanBuiltinBits, as the code generator's; any other argument is no constant, as clang's)
        auto* l = static_cast<LiteralExpr*>(argument);
        const std::vector<Token>* toks = l->file && l->file->tokens ? l->file->tokens : ctx.tokens ? ctx.tokens : fallbackTokens;
        std::string_view text = l->file && l->file->tokens ? l->file->text : ctx.tokens ? ctx.text : fallbackText;
        const auto units = toks ? stringLiteralUnits(types, text, *toks, l->token) : std::nullopt;
        int bits = base == "nanf" ? 32 : 64;
        if (std::optional<uint64_t> nan = units && units->unit->bits == 8 ? nanBuiltinBits(units->narrow, bits) : std::nullopt)
        {
          // (a float's value as the double of it: its significand in the double's top bits)
          uint64_t raw = bits == 32 ? (uint64_t(0x7FF) << 52) | (uint64_t(*nan & 0x7FFFFF) << 29) : *nan;
          double value;
          memcpy(&value, &raw, sizeof value);
          return ConstValue::floating(value, types.floatType(uint8_t(bits)));
        }
      }
    }
  if (int which = intrinsicOf(f))
  {
    // The library's enum intrinsics (Text.kpp): E written, or the type the checker deduced.
    std::vector<ConstValue> values;
    if (!constArguments(c->args, ctx, depth, values))
      return std::nullopt;
    const Span<const Ty*> recorded = c->templateArgs();
    const Ty* e = !recorded.empty() ? recorded[0] : !given.empty() ? given[0] : nullptr;
    if (e && ctx.subst && types.isDependent(e))
      e = substitute(e, *ctx.subst);
    Subst bound;
    if (e && !f->templateParams.empty())
      bound.pairs.push_back({f->templateParams[0], e});
    return constIntrinsic(which, f, values, &bound, depth);
  }
  // An SSE operation is the code generator's by its name, whatever body a C header gives it (clang's inline ones).
  if (((f->file && f->file->isImported) || (f->flags & DF_ExternC)) && !f->name.empty() && symbols.name(functionSymbol(f->name)).starts_with("_mm_"))
    return constSseOperation(symbols.name(functionSymbol(f->name)));
  if (FunctionDecl* def = constDefinition(f); !def || !constRunnableBody(def->body))
    return constNoBody(f);
  // The arguments of the class whose member or friend f is.
  Subst bound = classArguments(f);
  const bool ofArguments = !(instance && f->parent) && !callee->name.qualified() && (f->flags & DF_Friend);
  auto friendOf = [&](const std::vector<const Ty*>& argTypes)
  {
    // A hidden friend of a class template's instance (`twice(y)` of `friend constexpr TBaseType twice(const TType& t)` in
    // the mixin y's class derives from): that instance's arguments, as the arguments' classes give them (the walk's
    // friend lookup); until 2026-12-02 none, "a member of a class template named with no instance".
    Subst friendArgs;
    Lookup friends = hiddenFriendLookup(functionSymbol(f->name), argTypes, friendArgs);
    bool among = friends.overloads ? std::any_of(friends.overloads->begin(), friends.overloads->end(), [&](const Entry& e) { return e.decl == f; })
                                   : friends.decl == f;
    if (among)
      bound = friendArgs;
  };
  auto callersStay = [&] // called from inside an instance: its class's arguments stay
  {
    // (`count()` in an expansion's pattern: the class's with its packs whole. Until 2026-12-22 one element's, silently. Bound
    // before f's own, whose default arguments may name them.)
    Subst whole;
    const Span<Decl*> own = classParamsOf(f);
    for (const Subst::Pair& p : ctx.subst ? withPacksWhole(ctx, whole, &own)->pairs : whole.pairs)
      if (!bound.find(p.param) && constCallerArgumentStays(p.param, f) &&
          std::find(f->templateParams.begin(), f->templateParams.end(), p.param) == f->templateParams.end())
        bound.pairs.push_back(p);
  };
  bool told = !ofArguments;
  if (ofArguments && constOrderTells(c->args)) // (as written, for its parameters)
  {
    std::vector<const Ty*> argTypes;
    for (Expr* a : c->args)
      if (const Ty* t = constGivenType(a))
        argTypes.push_back(types.unqualified(types.stripRef(t)));
    told = argTypes.size() == c->args.size();
    if (told)
      friendOf(argTypes);
  }
  if (told)
    callersStay();
  const ConstParameters parameters = told ? constParametersOf(c, f, bound, depth) : ConstParameters();
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places; // what reference parameters refer to
  std::vector<uint8_t> categories;               // how by-value parameters are initialised
  std::vector<const Ty*> elementTypes;           // what an expansion's elements present to deduction
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, &elementTypes, &parameters))
    return std::nullopt;
  bool variadic = !f->params.empty() && static_cast<ParamDecl*>(f->params[f->params.size() - 1])->isPack;
  if (values.size() > f->params.size() && !variadic)
  {
    // C's `...` (`constexpr bool IsUObjectPtr(...) { return false; }`, a detection overload): the arguments it takes are
    // evaluated and not passed on (a body reading them, through va_arg, is no constant anyway)
    if (!(f->flags & DF_Variadic))
      return std::nullopt;
    values.resize(f->params.size());
    if (places.size() > f->params.size())
      places.resize(f->params.size());
    if (categories.size() > f->params.size())
      categories.resize(f->params.size());
  }
  // `AreCreatedInOrder<EntityPrototypeList, AchievementPrototypeList>()`: a template's body
  // with its parameters bound to the written arguments (and a class template member's to the
  // instance it is named through); a parameter left unbound decides nothing.
  if (!told)
  {
    std::vector<const Ty*> argTypes;
    for (const ConstValue& v : values)
      argTypes.push_back(constTypeOfValue(v));
    friendOf(argTypes);
    callersStay();
  }
  // (with what the functions around f declare, where a function's body declares f's class: until 2026-12-23 `Table::count` in a
  // member function run at compile time was the program's Table's, beside the function's own `using Table = ...;`, silently;
  // so in the calls below, a constructor and a lambda. spec templates/body_run_at_compile_time_names_the_types_of_the_function_around_it)
  LocalStack params = namesAround(f);
  pushInstanceParams(params, bound);
  if (!constBindTemplate(f, given, c, values, ctx, depth, bound, params, &categories, &elementTypes))
    return std::nullopt;
  for (Decl* p : effectiveParams(f->parent && f->parent->kind == NodeKind::ClassDecl ? f->parent : nullptr))
    if (!bound.find(p))
      return std::nullopt; // a member of a class template named with no instance
  TypeContext fctx = contextOf(f, params, bound.empty() ? nullptr : &bound);
  // `size()` called in a member function: on the same object, whose changes stay.
  std::optional<ConstPlace> self = f->parent && f->parent->kind == NodeKind::ClassDecl && !(f->flags & (DF_Static | DF_Constructor)) ? constThisPlace(ctx)
                                                                                                                                      : std::nullopt;
  // `A::f()`, `super::update()` (named with its class): that function, run on the object's part of
  // its class, no virtual call ([class.virtual] 16).
  bool qualified = callee->name.qualified();
  if (!self)
    return qualified || constRunsOnUnknown(f, fctx.subst) ? constRun(f, values, fctx, depth, nullptr, &places, &categories, nullptr, returnPlace) : std::nullopt;
  std::optional<ConstValue> object = constRead(*self);
  if ((qualified || instance) && object && object->isObject() && object->type && f->parent)
  {
    const Ty* holder = object->type;
    ConstPath path;
    if (instance)
    {
      std::optional<ConstPath> to = constBasePath(holder, instance, depth + 1);
      if (!to)
        return std::nullopt;
      path = std::move(*to);
      holder = instance;
    }
    else
      path = constQualifierPath(holder, callee->name, ctx, depth);
    ConstPath rest;
    const Ty* owner = constBaseDeclaring(holder, f->parent, rest, 0);
    path.append(rest.begin(), rest.end());
    if (owner && !path.empty())
    {
      self->path.append(path.begin(), path.end());
      self->type = owner;
      self->bits = 0;
      object = constRead(*self);
    }
  }
  if (!object)
    return std::nullopt;
  // (in its place, where a virtual call in it runs the whole object's class's function: `super::area()`)
  constQualifiedCall() = qualified;
  return constRun(f, values, fctx, depth, &object, &places, &categories, &*self, returnPlace);
}

auto GlobalScope::Impl::constMemberCall(CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  // (the call a `caller` default of it names: constCallerLocation)
  struct Site
  {
    CallExpr* call = constSiteCall;
    const TypeContext* ctx = constSiteCtx;
    ~Site()
    {
      constSiteCall = call;
      constSiteCtx = ctx;
    }
  } site;
  constSiteCall = c;
  constSiteCtx = &ctx;
  auto* m = static_cast<MemberExpr*>(c->callee);
  // `object.A::f()` (named with its class): the function the walk chose, run on the object's part of
  // its class, no virtual call ([class.virtual] 16).
  bool qualified = m->member.parts.size() > 1;
  if (!m->base || m->dynamicMember || m->member.parts.empty() || (qualified && !(m->resolved && m->resolved->kind == NodeKind::FunctionDecl)))
    return std::nullopt;
  if (!qualified && m->op == P::Arrow && m->resolved && m->resolved->kind == NodeKind::VariableDecl && !(m->resolved->flags & (DF_Static | DF_Typedef)))
    return constCallObject(m, c, ctx, depth, returnPlace); // `handle->hasher(key)`
  if (!qualified && m->member.parts[0].special == 1 && c->args.empty())
  {
    // `slots[i].~Text()`, `p->~T()`: the object destroyed where it is, its lifetime ended there
    // (what is left is no value: reading it is no constant).
    std::optional<ConstPlace> place;
    if (m->op == P::Dot)
      place = constPlaceOf(m->base, ctx, depth + 1);
    else if (std::optional<ConstValue> p = constValue(m->base, ctx, depth + 1))
      place = constStoragePlace(*p, "a destruction of", depth);
    std::optional<ConstValue> value = place ? constRead(*place) : std::nullopt;
    if (!value || !constDestroy(value->type ? value->type : place->type, *value, depth + 1, &*place) || !constWrite(*place, ConstValue::unset(value->type)))
      return std::nullopt;
    return ConstValue::integer(0, types.voidType());
  }
  // `d.turn()`, `Dir::East.turned()`: a kpp enum's method on a value (constEnumMethod). One that is not const changes
  // the value where it was called on (a temporary's for a value, its change dropped).
  auto calledOnEnum = [&](FunctionDecl* f) -> std::optional<ConstValue> {
    ConstOperand object, result;
    std::vector<ConstValue> args;
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    std::optional<ConstValue> self;
    if (m->op == P::Arrow) // (`it++->turn()`: what the pointer points at)
    {
      object.category = 1;
      if (std::optional<ConstValue> p = constValue(m->base, ctx, depth + 1))
      {
        object.place = constPointeePlace(*p, depth);
        self = object.place ? constRead(*object.place) : p->isAddress() ? constReadTarget(*p, depth + 1) : constDeref(*p);
      }
    }
    else
      self = constScalarOperand(m->base, ctx, depth, object);
    const ConstParameters parameters = constParametersOf(c, f, {}, depth);
    if (!self || !constArguments(c->args, ctx, depth, args, &places, &categories, nullptr, &parameters))
      return std::nullopt;
    if (object.place) // (its arguments may have changed it)
      self = constRead(*object.place);
    std::optional<ConstValue> given = self ? constEnumMethod(f, *self, args, depth + 1, &object, &places, &categories, &result) : std::nullopt;
    if (given && returnPlace)
      *returnPlace = result.place;
    return given;
  };
  const Ty* of = m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
  if (of && m->op == P::Arrow)
    of = of->kind == TyKind::Pointer && of->inner ? types.unqualified(of->inner) : nullptr;
  if (of && of->kind == TyKind::Enum && m->resolved && m->resolved->kind == NodeKind::FunctionDecl && !(m->resolved->flags & DF_Static))
    return calledOnEnum(static_cast<FunctionDecl*>(m->resolved));
  // The same in a body no walk has typed yet, whose names name nothing: an enum's method written below the constant that runs
  // it (`constexpr Dir turnedEast = Dir::East.turned();` above `enum class Dir`, whose turned() calls `copy.turn()` or
  // `this.after()`). The method is the one of its name in the enum of the value the base holds, a base read with no side
  // effect, whose parameters the call's arguments fill. Until 2026-12-13 such a call was no constant, while the enum written
  // above the constant built (kpp's names are seen in any order).
  if (!qualified && m->op == P::Dot && (!m->base->ty || !m->resolved) && constPure(m->base))
    if (std::optional<ConstValue> peek = constValue(m->base, ctx, depth + 1))
      if (const Ty* et = peek->type ? types.unqualified(types.stripRef(peek->type)) : nullptr;
          et && et->kind == TyKind::Enum && et->decl)
      {
        Decl* def = et->decl;
        if (!def->ownScope)
        {
          Entry entry{def, nullptr};
          if (Scope* s = scopeOfEntry(entry, 0))
            def = s->owner;
        }
        auto fills = [&](Decl* d)
        {
          if (!d || d->kind != NodeKind::FunctionDecl || (d->flags & DF_Static))
            return false;
          auto* fd = static_cast<FunctionDecl*>(d);
          if (c->args.size() > fd->params.size())
            return false;
          for (size_t i = c->args.size(); i < fd->params.size(); ++i)
            if (fd->params[i]->kind != NodeKind::ParamDecl || !static_cast<ParamDecl*>(fd->params[i])->defaultValue)
              return false;
          return true;
        };
        Lookup l;
        FunctionDecl* f = nullptr;
        if (def && def->ownScope && lookupMember(def->ownScope, functionSymbol(m->member), l, depth + 1))
        {
          if (l.overloads)
          {
            int fitting = 0;
            for (const Entry& entry : *l.overloads)
              if (fills(entry.decl))
              {
                f = static_cast<FunctionDecl*>(entry.decl);
                ++fitting;
              }
            if (fitting != 1)
              f = nullptr;
          }
          else if (fills(l.decl))
            f = static_cast<FunctionDecl*>(l.decl);
        }
        return f ? calledOnEnum(f) : std::nullopt;
      }
  // `o->size()` of an Optional, an iterator, a handle (a class with operator->): the call on what
  // its operator-> points at, run before the arguments are evaluated, as the call's postfix
  // expression is ([expr.call] 8); its object the class that pointer's type names. (It was no
  // constant: the object's type was looked for as a pointer's only.)
  bool classArrow = m->op == P::Arrow && m->base->kind != NodeKind::ThisExpr && constObjectType(m->base, ctx, false);
  std::optional<ConstPlace> arrowAt;
  std::optional<std::optional<ConstValue>> placed = classArrow ? constPlacedOperand(m->base, ctx, depth, arrowAt) : std::nullopt;
  std::optional<ConstValue> through = classArrow ? constArrowPointer(m->base, placed ? *placed : constValue(m->base, ctx, depth + 1), ctx, depth, arrowAt) : std::nullopt;
  if (classArrow && (!through || !(through->isAddress() || through->isPointer())))
    return std::nullopt; // (a class object whose operator-> gave no pointer)
  const Ty* pointee = through ? types.unqualified(types.unqualified(through->type)->inner) : nullptr;
  const Ty* object = !through ? constObjectType(m->base, ctx, m->op == P::Arrow)
                   : pointee && pointee->kind == TyKind::Class && !types.isDependent(pointee) && !mentionsUnknown(pointee) ? pointee : nullptr;
  Scope* s = object ? classScopeOf(object) : nullptr;
  Lookup l;
  // (`a.operator<(b)`: an operator by its symbol, functionSymbol's; until 2026-12-01 by the part's, none, "cannot evaluate yet")
  if (!s)
    return std::nullopt;
  if (!qualified && (l = instanceMember(object, functionSymbol(m->member), depth)).found == Found::No)
    return std::nullopt;
  if (!qualified && l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & (DF_Static | DF_Typedef)))
    return through ? std::nullopt : constCallObject(m, c, ctx, depth, returnPlace); // `this->hasher(key)`: a member object's operator()
  // Of the functions of the name, the one the call's arguments fill.
  FunctionDecl* f = nullptr;
  auto fills = [&](Decl* d) {
    if (!d || d->kind != NodeKind::FunctionDecl || !constDefinition(static_cast<FunctionDecl*>(d)))
      return false;
    // As many arguments as parameters, or fewer and defaults for the rest (`moveToBlock(n)` of
    // `moveToBlock(int, bool strong = true)`), in the declaration or the definition; a trailing
    // parameter pack takes any number (`emplace_back(Args&&... args)`).
    auto* fd = static_cast<FunctionDecl*>(d);
    FunctionDecl* def = constDefinition(fd);
    bool pack = !fd->params.empty() && static_cast<ParamDecl*>(fd->params[fd->params.size() - 1])->isPack;
    if (c->args.size() > fd->params.size() && !pack)
      return false;
    for (size_t i = c->args.size(); i < fd->params.size(); ++i)
      if (!static_cast<ParamDecl*>(fd->params[i])->defaultValue && !static_cast<ParamDecl*>(fd->params[i])->isPack &&
          !(def && i < def->params.size() && static_cast<ParamDecl*>(def->params[i])->defaultValue))
        return false;
    return true;
  };
  if (m->resolved && m->resolved->kind == NodeKind::FunctionDecl)
    f = fills(m->resolved) ? static_cast<FunctionDecl*>(m->resolved) : nullptr;
  else if (l.overloads)
  {
    int fitting = 0;
    for (const Entry& entry : *l.overloads)
      if (fills(entry.decl))
      {
        f = static_cast<FunctionDecl*>(entry.decl);
        ++fitting;
      }
    if (fitting != 1)
      f = nullptr; // `size() const` and `size()` alike: either computes the same here, but which is not decided
  }
  else if (fills(l.decl))
    f = static_cast<FunctionDecl*>(l.decl);
  if (!f || !constRunnableBody(constDefinition(f)->body))
    return std::nullopt;
  // The object is found before the arguments are evaluated ([expr.call] 8) and read after them, which may change it. (Until
  // 2026-12-23 the arguments were evaluated first, silently.)
  std::optional<ConstPlace> place;
  std::optional<ConstValue> held;
  if (!constCalledOn(m->base, m->op == P::Arrow, through, ctx, depth, place, held))
    return std::nullopt;
  // `object.Pair<2, short>::make()` with the bases Pair<2, char> and Pair<2, short>: the instance the qualifier is or
  // derives from, its arguments and its part of the object (the object's first base instance of the template ran,
  // silently, as codegen's call did until 2026-11-22).
  const Ty* qualifierTy = nullptr;
  if (qualified)
  {
    NamedType written{};
    written.kind = NodeKind::NamedType;
    written.token = m->token;
    written.name = m->member;
    written.name.parts.count -= 1;
    const Ty* q = memberQualifier(&written, held && held->type ? held->type : object, ctx, depth + 1); // (as the walk that chose f took it)
    if (q && q->kind == TyKind::Class && q->isKnown() && !types.isDependent(q) && !mentionsUnknown(q))
      qualifierTy = q;
  }
  // (`o.width(2.5)` of `using Base<Ts>::width...;`: the instance the walk chose, CallExpr::calleeClass, as a qualifier)
  const Ty* instance = !qualifierTy && c->calleeClass && !types.isDependent(c->calleeClass) ? c->calleeClass : nullptr;
  if (instance)
    qualifierTy = instance;
  // (one that the object's class has by `using Base<i8>::get;`: its class's arguments, as a qualifier's)
  auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl; };
  const bool brought = isUsing(l.decl) || (l.overloads && std::any_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& e) { return isUsing(e.decl); }));
  Subst bound = memberSubst(qualifierTy ? qualifierTy : object, qualified || instance || brought ? (f->parent ? f->parent->ownScope : nullptr) : l.foundIn, depth + 1);
  const ConstParameters parameters = constParametersOf(c, f, bound, depth);
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places; // what reference parameters refer to
  std::vector<uint8_t> categories;               // how by-value parameters are initialised
  std::vector<const Ty*> elementTypes;           // what an expansion's elements present to deduction
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, &elementTypes, &parameters))
    return std::nullopt;
  if (place)
    held = constRead(*place);
  LocalStack params = namesAround(f);
  pushInstanceParams(params, bound);
  for (Decl* p : effectiveParams(f->parent && f->parent->kind == NodeKind::ClassDecl ? f->parent : nullptr))
    if (!bound.find(p))
      return std::nullopt;
  // A member function template's arguments written (`object.get<0>()`, a tuple-like structured
  // binding's), as a free one's are.
  std::vector<const Ty*> given;
  if (const NamePart& part = m->member.last(); part.hasTemplateArgs && !f->templateParams.empty())
    for (Node* w : part.templateArgs)
    {
      size_t n = f->templateParams.size();
      EarlierArguments earlier = EarlierArguments::of(f->templateParams, Span<const Ty* const>{given.data(), uint32_t(given.size())}, &bound);
      const Ty* t = templateArgument(w, f->templateParams[std::min(paramOfWritten(f->templateParams, given.size()), n - 1)], ctx, depth + 1, earlier.get());
      if (w && w->kind == NodeKind::PackType && t && t->kind == TyKind::Pack)
        given.insert(given.end(), t->args.begin(), t->args.end());
      else
        given.push_back(t);
    }
  if (!f->templateParams.empty() && !constBindTemplate(f, given, c, values, ctx, depth, bound, params, &categories, &elementTypes))
    return std::nullopt; // a member function template (`emplace_back(Args&&...)`, `value_or(U&&)`): its own parameters deduced
  TypeContext fctx = contextOf(f, params, bound.empty() ? nullptr : &bound);
  if (held && !held->isObject())
    held.reset();
  if (!held) // what the object's type decides (Array::size of a run-time array)
    return qualified || (m->op == P::Dot && constWholeObject(m->base, ctx)) || constRunsOnUnknown(f, fctx.subst)
             ? constRun(f, values, fctx, depth, nullptr, &places, &categories) : std::nullopt;
  if ((qualified || instance) && held->type && f->parent)
  {
    // (the qualifier's part first, the part declaring f within it: `object.Pair<2, short>::own()`)
    ConstPath path;
    const Ty* from = held->type;
    std::function<bool(const Ty*, int)> toQualifier = [&](const Ty* t, int level) -> bool
    {
      if (types.unqualified(t) == qualifierTy)
        return true;
      const ConstClassLayout* layout = t && level <= 16 ? constLayoutOf(t, level) : nullptr;
      for (size_t b = 0; layout && b < layout->bases.size(); ++b)
      {
        path.push_back(b);
        if (toQualifier(layout->bases[b], level + 1))
          return true;
        path.pop_back();
      }
      return false;
    };
    if (qualifierTy && toQualifier(held->type, 0))
      from = qualifierTy;
    else
      path.clear();
    if (const Ty* owner = constBaseDeclaring(from, f->parent, path, 0); owner && !path.empty())
    {
      if (place)
      {
        place->path.append(path.begin(), path.end());
        place->type = owner;
        place->bits = 0;
        held = constRead(*place);
      }
      else
        held = constPart(*held, path);
      if (!held)
        return std::nullopt;
    }
  }
  constQualifiedCall() = qualified;
  std::optional<ConstValue> r = constRun(f, values, fctx, depth, &held, &places, &categories, place ? &*place : nullptr);
  return r;
}

auto GlobalScope::Impl::constCalledOn(Expr* base, bool arrow, const std::optional<ConstValue>& through, const TypeContext& ctx, int depth, std::optional<ConstPlace>& place,
                                      std::optional<ConstValue>& held) -> bool
{
  const bool self = base->kind == NodeKind::ThisExpr;
  std::optional<ConstValue> ran; // (what a call giving the object by reference refers to, where the run holds no place of it)
  if (self && arrow)
    place = constThisPlace(ctx);
  else if (!arrow)
  {
    setCallPlaceRan(false);
    place = constPlaceOf(base, ctx, depth + 1, true, &ran);
    Expr* object = base;
    while (object->kind == NodeKind::ParenExpr)
      object = static_cast<ParenExpr*>(object)->inner;
    if (!place && !ran && constCallPlaceRan && base->ty && (base->ty->kind == TyKind::LRef || object->kind == NodeKind::ConditionalExpr) && !constPure(base))
      return false; // (it ran, and gave nothing: never run twice)
  }
  if (!place && !ran && !arrow && constPure(base))
    place = constStaticPlace(base, ctx, depth + 1); // `FIRST.self()`: on FIRST, `&this` its address
  std::optional<ConstValue> pointer = through; // `o->size()`: on the object operator-> points at
  if (!place && !through && arrow && !self)
  {
    // `log->add(3)`, `log->self()->add(3)`, `(*next++)->add(3)`: the pointer, once. (Until 2026-12-23 the function ran on a
    // copy of what a pointer that more than a name gives points at, silently: `log?->add(3)` changed nothing.)
    pointer = constValue(base, ctx, depth + 1);
    if (!pointer && (constPointsIntoStorage(base) || !constPure(base)))
      return false;
    if (const Ty* t = pointer && pointer->isObject() && pointer->type ? types.unqualified(types.stripRef(pointer->type)) : nullptr;
        t && t->kind == TyKind::Array && t->inner)
      pointer = constPointerTo(*pointer, types.pointer(t->inner)); // `several->add(3)`: the array's first element
  }
  if (pointer && pointer->isAddress() && pointer->target && pointer->target->storage)
    if (!(place = constStoragePlace(*pointer, "a use of", depth))) // (an object of the evaluation: run on it there)
      return false;
  if (!place && !pointer && !ran && !arrow && !self)
  {
    // `make().size()`: the object is a temporary of the full expression, which the function
    // runs on there (and which ends with it).
    Expr* source = nullptr;
    if (constCategory(base, source) == 0)
      if (std::optional<ConstValue> made = constValue(base, ctx, depth + 1))
      {
        if (made->isObject() && made->type && types.unqualified(made->type)->kind == TyKind::Class)
          place = constMaterialize(*made, made->type);
        if (!place)
          pointer = made; // (no full expression to hold it: run on the value, as before)
      }
  }
  if (place)
    return true;
  held = pointer ? pointer : ran ? ran : arrow && !self ? std::nullopt : constValue(base, ctx, depth + 1);
  if (held && arrow)
    held = held->isAddress() ? constReadTarget(*held, depth + 1) : held->isPointer() ? constDeref(*held) : std::nullopt;
  return true;
}

auto GlobalScope::Impl::constBasePath(const Ty* from, const Ty* to, int depth) -> std::optional<ConstPath>
{
  from = types.unqualified(types.stripRef(from));
  to = types.unqualified(types.stripRef(to));
  if (from == to)
    return ConstPath{};
  const ConstClassLayout* layout = constLayoutOf(from, depth);
  if (!layout || depth > maxNestedLevels)
    return std::nullopt;
  // (A base there twice, Left's and Right's: no one path, so no constant unless a qualified name
  // chooses one (constQualifierPath), rather than the first one's value.)
  std::optional<ConstPath> found;
  for (size_t b = 0; b < layout->bases.size(); ++b)
    if (std::optional<ConstPath> inner = constBasePath(layout->bases[b], to, depth + 1))
    {
      if (found)
        return std::nullopt;
      inner->prepend(b);
      found = std::move(inner);
    }
  return found;
}

auto GlobalScope::Impl::constPartPath(const Ty* have, const Ty* want, int depth) -> std::optional<ConstPath>
{
  return have && have->kind == TyKind::Class && isObjectType(want) ? constBasePath(have, want, depth) : std::nullopt;
}

auto GlobalScope::Impl::constQualifierPath(const Ty*& objectType, const QualifiedName& name, const TypeContext& ctx, int depth, bool throughObject)
  -> ConstPath
{
  if (!name.qualified())
    return {};
  NamedType written{};
  Type* qualifier = writtenQualifier(name, 0, written);
  const Ty* q = throughObject && qualifier == &written ? memberQualifier(&written, objectType, ctx, depth + 1) : convertType(qualifier, ctx, depth + 1);
  q = q ? types.unqualified(types.stripRef(q)) : nullptr;
  if (!q || q->kind != TyKind::Class)
    return {};
  std::optional<ConstPath> path = constBasePath(objectType, q, depth + 1);
  if (!path)
    return {};
  objectType = q;
  return *path;
}

auto GlobalScope::Impl::constMembersNamed(const Ty* t, uint32_t symbol, int depth, bool templates) -> MemberFunctions
{
  MemberFunctions out;
  // (Until 2026-12-23 a static lookup's: an operator called in a constant on a class derived from a template that derives from a
  // specialization was the general template's.)
  Lookup l = instanceMember(t, symbol, depth);
  if (l.found == Found::No)
    return out;
  const auto isUsing = [](const Decl* d) { return d && d->kind == NodeKind::UsingNameDecl && !static_cast<const UsingNameDecl*>(d)->isEnum; };
  if (l.overloads ? std::any_of(l.overloads->begin(), l.overloads->end(), [&](const Entry& entry) { return isUsing(entry.decl); }) : isUsing(l.decl))
    out = memberFunctions(t, symbol); // (what a using-declaration brings in, each under its own class's arguments, as the walk has it)
  else
  {
    out.shared = memberSubst(types.unqualified(types.stripRef(t)), l.foundIn, depth + 1);
    if (l.overloads)
    {
      for (const Entry& entry : *l.overloads)
        if (entry.decl && entry.decl->kind == NodeKind::FunctionDecl)
          out.functions.push_back(static_cast<FunctionDecl*>(entry.decl));
    }
    else if (l.decl && l.decl->kind == NodeKind::FunctionDecl)
      out.functions.push_back(static_cast<FunctionDecl*>(l.decl));
  }
  if (!templates)
    out.filter([](const FunctionDecl* f) { return f->templateParams.empty(); });
  return out;
}

auto GlobalScope::Impl::constFreeFunction(uint32_t symbol, const std::vector<const Ty*>& argTypes, const TypeContext& ctx, bool templates, Subst* classArgs,
                                          std::vector<FunctionDecl*>* tiedOut) -> FunctionDecl*
{
  // The arguments' classes' friend functions are candidates too; those of a class template's instance ranked under its
  // arguments, as the walk ranks them (Walker's friend lookup: the call's class arguments), and classArgs gets them when
  // one is chosen, for the caller to run it with (`END - 1` of StrongType's `friend constexpr TType operator-(const TType&
  // lhs, const TBaseType& rhs)` in Integer::mixin<Year, i32>; until 2026-12-02 none was chosen, "the constexpr variable
  // DEF_END is no constant"). A caller passing no classArgs, and a friend template of an instance (its own arguments and
  // its class's, not bound here), get none.
  if (classArgs)
    *classArgs = Subst{};
  Subst friendArgs;
  Lookup friends = hiddenFriendLookup(symbol, argTypes, friendArgs);
  if (!friendArgs.empty() && !classArgs)
    return nullptr;
  auto choose = [&](const Lookup& look) -> FunctionDecl*
  {
    std::vector<FunctionDecl*> candidates;
    if (look.overloads)
    {
      for (const Entry& e : *look.overloads)
        if (e.decl && e.decl->kind == NodeKind::FunctionDecl && (templates || e.decl->templateParams.empty()))
          candidates.push_back(static_cast<FunctionDecl*>(e.decl));
    }
    else if (look.decl && look.decl->kind == NodeKind::FunctionDecl && (templates || look.decl->templateParams.empty()))
      candidates.push_back(static_cast<FunctionDecl*>(look.decl));
    bool ambiguous = false;
    std::vector<FunctionDecl*> tied;
    FunctionDecl* f = candidates.empty() ? nullptr
                                         : chooseAmong(candidates, argTypes, friendArgs.empty() ? nullptr : &friendArgs, nullptr, ambiguous, nullptr, nullptr,
                                                       tiedOut ? &tied : nullptr);
    if (f && ambiguous && tiedOut)
      *tiedOut = std::move(tied);
    return f && !ambiguous ? f : nullptr;
  };
  auto ofFriends = [&](FunctionDecl* f) -> bool
  {
    if (friends.overloads)
      return std::any_of(friends.overloads->begin(), friends.overloads->end(), [&](const Entry& e) { return e.decl == f; });
    return friends.decl == f;
  };
  std::vector<Entry> all = constFreeCandidates(symbol, argTypes, ctx, friends);
  if (all.empty())
    return nullptr;
  Lookup merged;
  merged.decl = all[0].decl;
  merged.overloads = &all;
  FunctionDecl* chosen = choose(merged);
  if (!chosen || friendArgs.empty() || !ofFriends(chosen))
    return chosen;
  if (!chosen->templateParams.empty())
    return nullptr;
  *classArgs = friendArgs;
  return chosen;
}

auto GlobalScope::Impl::constFreeCandidates(uint32_t symbol, const std::vector<const Ty*>& argTypes, const TypeContext& ctx, const Lookup& friends) -> std::vector<Entry>
{
  FreeCandidates found = freeCandidates(symbol, argTypes, ctx.scope, ctx.locals);
  if (friends.decl)
    found.add(friends);
  return std::move(found.all);
}

auto GlobalScope::Impl::constOperatorDeclared(P op, const Ty* t, const TypeContext& ctx, int depth) -> bool
{
  const uint32_t symbol = opSymbols[uint32_t(op)];
  if (t->kind == TyKind::Class && !constMembersNamed(t, symbol, depth + 1, true).functions.empty())
    return true;
  Lookup members;
  if (t->kind == TyKind::Enum && t->decl && t->decl->ownScope && lookupInScope(t->decl->ownScope, symbol, members, depth + 1) && members.foundIn == t->decl->ownScope)
    return true;
  Subst friendArgs;
  return !constFreeCandidates(symbol, {t}, ctx, hiddenFriendLookup(symbol, {t}, friendArgs)).empty();
}

auto GlobalScope::Impl::constCallPlace(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, const ConstPlace& self, int depth, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::optional<ConstValue>* ran, const Ty* callType) -> std::optional<ConstPlace>
{
  // Run as any call (constRun: parameter packs, defaults, the arguments' places), on the object
  // where it is, its reference result kept as a place.
  if (!constDefinition(f) || depth > 512)
    return std::nullopt;
  LocalStack params = namesAround(f);
  pushInstanceParams(params, subst);
  TypeContext fctx = contextOf(f, params, subst.empty() ? nullptr : &subst);
  const Ty* returns = constWrittenResult(f, fctx, 1);
  // `decltype(auto) get() { return (value); }` (Tuple's get): a reference result as the walk deduced
  // it for this call (it was no place, so `get<0>(t) = 7` and `tie(a, b) = t` were no constants).
  if (returns == types.decltypeAutoType() && callType && callType->isReference() && callType->inner &&
      callType->inner->isKnown() && !types.isDependent(callType->inner))
    returns = callType;
  else if (returns && containsAuto(returns))
    returns = constResultType(f, subst); // (an operator function's, which no call names)
  if (!returns || !returns->isReference() || !returns->inner)
    return std::nullopt;
  std::optional<ConstValue> object = constRead(self);
  std::optional<ConstPlace> out;
  ++placeRanReads; // (keptCalls)
  setCallPlaceRan(constCallPlaceRan || object);
  if (!object)
    return std::nullopt;
  std::optional<ConstValue> value = constRun(f, args, fctx, depth, &object, places, categories, &self, &out);
  setCallPlaceRan(true); // (an evaluation inside the run clears it for its own calls)
  if (!value)
    return std::nullopt;
  if (!out)
  {
    if (ran)
      *ran = value; // (a reference the run holds no place of: what it refers to, as a value)
    return std::nullopt;
  }
  out->type = returns->inner;
  out->readOnly = out->readOnly || self.readOnly || returns->inner->isConst;
  return out;
}

auto GlobalScope::Impl::constPlaceMember(const Ty* t, uint32_t symbol, size_t args, bool writable, Subst& subst, int depth, Decl* preferred, const std::vector<const Ty*>* argTypes) -> FunctionDecl*
{
  FunctionDecl* found = nullptr;
  auto fills = [&](FunctionDecl* c) {
    bool pack = !c->params.empty() && static_cast<ParamDecl*>(c->params[c->params.size() - 1])->isPack;
    if (args > c->params.size() && !pack)
      return false;
    for (size_t i = args; i < c->params.size(); ++i)
      if (!static_cast<ParamDecl*>(c->params[i])->defaultValue && !static_cast<ParamDecl*>(c->params[i])->isPack)
        return false;
    return true;
  };
  MemberFunctions members = constMembersNamed(t, symbol, depth, true);
  members.filter([&](FunctionDecl* c) { return fills(c) && constDefinition(c) && !(c->flags & DF_Static); });
  const std::vector<FunctionDecl*>& fitting = members.functions;
  subst = members.shared;
  if (!members.instances.empty())
  {
    // (functions of two instances of one class template: the arguments' types and the object choose, each under its own class's
    // arguments; of those that the walk chose for this call, where it did)
    if (preferred)
      members.filter([&](FunctionDecl* c) { return c == preferred || constDefinition(c) == constDefinition(static_cast<FunctionDecl*>(preferred)); });
    bool ambiguous = false;
    std::vector<const Ty*> given = argTypes ? *argTypes : std::vector<const Ty*>(args, nullptr);
    FunctionDecl* chosen = chooseMember(members, given, types.lref(writable ? types.unqualified(t) : types.qualified(types.unqualified(t), true, false)), ambiguous);
    subst = members.shared;
    return chosen && !ambiguous ? chosen : nullptr;
  }
  for (FunctionDecl* c : fitting)
    if (preferred && (c == preferred || constDefinition(c) == constDefinition(static_cast<FunctionDecl*>(preferred))))
      return c;
  // Whether every fitting one takes the same parameters (`front()` and `front() const`).
  const Subst* in = subst.empty() ? nullptr : &subst;
  const Ty* first = fitting.empty() ? nullptr : declaredTypeOf(fitting[0], in, depth + 1);
  bool alike = true;
  for (FunctionDecl* c : fitting)
  {
    const Ty* ft = declaredTypeOf(c, in, depth + 1);
    alike = alike && first && ft && first->kind == TyKind::Function && ft->kind == TyKind::Function && ft->args.size() == first->args.size() &&
            std::equal(ft->args.begin(), ft->args.end(), first->args.begin());
  }
  if (!alike)
  {
    bool known = argTypes != nullptr;
    for (size_t i = 0; known && i < argTypes->size(); ++i)
      known = (*argTypes)[i] && (*argTypes)[i]->isKnown() && !types.isDependent((*argTypes)[i]);
    if (!known)
      return nullptr;
    bool ambiguous = false;
    const Ty* objectTy = writable ? types.unqualified(t) : types.qualified(types.unqualified(t), true, false);
    FunctionDecl* chosen = chooseAmong(fitting, *argTypes, in, objectTy, ambiguous);
    return chosen && !ambiguous ? chosen : nullptr;
  }
  for (FunctionDecl* c : fitting)
    if (!found || bool(c->flags & DF_Const) != writable)
      found = c;
  return found;
}

auto GlobalScope::Impl::constSseOperation(std::string_view name) -> std::optional<ConstValue>
{
  // `_mm_set1_ps(1.0f)`: the code generator builds an SSE operation by its name (SseBuiltins), so none runs at compile
  // time (design.md "Compile-time evaluation"), as C++'s intrinsics are not constexpr (MSVC's, clang 19's).
  if (constWhy().empty() && name.starts_with("_mm_"))
    constWhy() = "a call to " + std::string(name) + ", an SSE operation, which has no body to run at compile time";
  return std::nullopt;
}

auto GlobalScope::Impl::constNoBody(FunctionDecl* f) -> std::optional<ConstValue>
{
  if (constWhy().empty() && f && !f->name.empty())
    constWhy() = "a call to " + std::string(symbols.name(functionSymbol(f->name))) +
                 ((f->file && f->file->isImported) || (f->flags & DF_ExternC) ? ", a C function, which has no body to run at compile time"
                  : f->flags & DF_Delete                                      ? ", which is deleted"
                                                                              : ", whose body the program does not have");
  return std::nullopt;
}

auto GlobalScope::Impl::constDefinition(FunctionDecl* f) -> FunctionDecl*
{
  if (!f || f->body)
    return f;
  Decl* cls = f->parent && f->parent->kind == NodeKind::ClassDecl ? f->parent : nullptr;
  if (f->name.empty() || (f->flags & DF_Delete) || (f->file && f->file->isImported))
    return nullptr;
  const uint32_t symbol = functionSymbol(f->name);
  if (!cls)
  {
    // A free function declared before the declaration with its body (abseil's `constexpr Duration FromInt64(int64_t v,
    // std::ratio<60>);`; until 2026-12-22 a call of one was no constant, "whose body the program does not have").
    Decl* def = outer->definitionOf(f);
    if (def && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body)
      return static_cast<FunctionDecl*>(def);
  }
  else if (cls->ownScope)
  {
    const Ty* ft = matchedType(f);
    for (FunctionDecl* candidate : cls->ownScope->outOfLineMembers)
      if (candidate->body && functionSymbol(candidate->name) == symbol && !isMemberSpecialization(candidate) &&
          isFunctionSpecialization(candidate) == isFunctionSpecialization(f) && typeAs(candidate, f) == ft && definesDeclaration(candidate, f, cls))
        return candidate;
  }
  // Defined by explicit specializations alone, each for its arguments: `static constexpr i32 bits();` of a class template beside
  // `template<> constexpr i32 Format<f32>::bits() { return 23; }`. Until 2026-12-23 a call of one was no constant (fast_float's
  // binary_format: "a call to mantissa_explicit_bits, whose body the program does not have").
  FunctionDecl* specialized = nullptr;
  auto consider = [&](Decl* d)
  {
    auto* g = d && d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr;
    if (!specialized && g && g->body && functionSymbol(g->name) == symbol && withinAudienceOf(f, g) &&
        (f->templateParams.empty() ? isMemberSpecialization(g) : isFunctionSpecialization(g)))
      specialized = g;
  };
  if (!isExplicitSpecialization(f))
  {
    if (!f->templateParams.empty())
      forEachDeclarationOf(f, symbol, consider);
    if (cls && cls->ownScope)
      for (FunctionDecl* m : cls->ownScope->outOfLineMembers)
        consider(m);
  }
  return specialized;
}

auto GlobalScope::Impl::constNameDefinitionParameters(FunctionDecl* f, FunctionDecl* def, TypeContext& fctx, std::optional<LocalStack>& locals, Subst& arguments) -> void
{
  if (def == f || def->templateParams.empty() || !fctx.subst)
    return;
  Span<Decl*> ofClass = f->parent && f->parent->kind == NodeKind::ClassDecl ? effectiveParams(f->parent) : Span<Decl*>{};
  const size_t classCount = def->templateParams.size() > f->templateParams.size() ? def->templateParams.size() - f->templateParams.size() : 0;
  if (classCount > ofClass.size() || classCount + f->templateParams.size() != def->templateParams.size())
    return;
  arguments = *fctx.subst;
  if (!locals)
    locals = localsOf(fctx);
  for (size_t i = 0; i < def->templateParams.size(); ++i)
  {
    Decl* p = def->templateParams[i];
    if (const Ty* t = arguments.find(i < classCount ? ofClass[i] : f->templateParams[i - classCount]); t && !arguments.find(p))
      arguments.pairs.push_back({p, t});
    locals->push(static_cast<TemplateParamDecl*>(p)->name, p);
  }
  fctx.locals = &*locals;
  fctx.subst = &arguments;
}

auto GlobalScope::Impl::constNamesOfSpecialization(FunctionDecl* spec, TypeContext& fctx, std::optional<LocalStack>& locals) -> void
{
  locals = namesAround(spec);
  fctx.locals = &*locals;
  if (spec->file)
  {
    fctx.tokens = spec->file->tokens;
    fctx.text = spec->file->text;
  }
}

auto GlobalScope::Impl::constCallOn(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, std::optional<ConstValue>* self, int depth, const ConstPlace* selfPlace, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  if (!constDefinition(f))
    return std::nullopt;
  LocalStack params = namesAround(f);
  pushInstanceParams(params, subst);
  TypeContext fctx = contextOf(f, params, subst.empty() ? nullptr : &subst);
  return constRun(f, args, fctx, depth, self, places, categories, selfPlace, returnPlace);
}

auto GlobalScope::Impl::constPolymorphic(const Ty* t, int depth) -> bool
{
  const ConstClassLayout* layout = depth <= maxNestedLevels ? constLayoutOf(t, depth) : nullptr;
  return layout && (layout->declaresVirtual ||
                    std::any_of(layout->bases.begin(), layout->bases.end(), [&](const Ty* base) { return constPolymorphic(base, depth + 1); }));
}

auto GlobalScope::Impl::constWholeObject(Expr* e, const TypeContext& ctx) -> bool
{
  Expr* source = nullptr;
  if (!e || constCategory(e, source) == 0)
    return e && source->kind != NodeKind::ThisExpr;
  if (source->kind == NodeKind::IndexExpr)
  {
    const Ty* of = static_cast<IndexExpr*>(source)->base->ty;
    return of && types.unqualified(types.stripRef(of))->kind == TyKind::Array;
  }
  Decl* d = source->kind == NodeKind::NameExpr   ? static_cast<NameExpr*>(source)->resolved
          : source->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(source)->resolved
                                                 : nullptr;
  const Ty* t = d && (d->kind == NodeKind::ParamDecl || d->kind == NodeKind::VariableDecl) ? typeOfNamed(d, substOf(d, ctx), 0) : nullptr;
  return t && t->kind == TyKind::Class && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t);
}

auto GlobalScope::Impl::constCallsVirtual(FunctionDecl* f, const Subst* subst) -> bool
{
  if (!(f->flags & (DF_Virtual | DF_Override)) || saysVirtual(f))
    return (f->flags & (DF_Virtual | DF_Override)) != 0;
  Decl* cls = owningClassOf(f);
  const Ty* self = cls ? selfType(cls) : nullptr;
  return !self || virtualIn(f, subst ? substitute(self, *subst) : self);
}

auto GlobalScope::Impl::constRunsOnUnknown(FunctionDecl* f, const Subst* subst) -> bool
{
  if (!constCallsVirtual(f, subst))
    return true;
  if (constWhy().empty())
    constWhy() = "a virtual call on an object whose own class the evaluator does not know there";
  return false;
}

auto GlobalScope::Impl::constObjectPlace(Expr* e, const TypeContext& ctx, int depth) -> std::optional<ConstPlace>
{
  if (!constPure(e))
    return std::nullopt;
  std::optional<ConstPlace> place = constPlaceOf(e, ctx, depth + 1, true);
  if (!place)
    place = constStaticPlace(e, ctx, depth + 1);
  if (std::optional<ConstValue> address = place ? std::nullopt : constAddressOf(e, ctx, depth + 1)) // (`owner.shape`, a reference member's)
    place = constPointeePlace(*address, depth);
  return place ? std::optional<ConstPlace>(constResolve(*place)) : std::nullopt;
}

auto GlobalScope::Impl::constDerivedPlace(const ConstPlace& base, const Ty* reference, int depth) -> std::optional<ConstPlace>
{
  const Ty* have = base.type ? types.unqualified(types.stripRef(base.type)) : nullptr;
  const Ty* want = types.unqualified(types.stripRef(reference));
  if (!have || have->kind != TyKind::Class || want->kind != TyKind::Class)
    return std::nullopt;
  const ConstPlace part = constResolve(base);
  if (!constAddressable(part))
    return std::nullopt;
  const std::optional<ConstValue> whole = constPointerTo(ConstValue::address(types.pointer(have), constStorageTarget(part)), types.pointer(want));
  std::optional<ConstPlace> derived = whole && whole->isAddress() ? constStoragePlace(*whole, "a use of", depth) : std::nullopt;
  if (derived)
  {
    derived->type = types.stripRef(reference);
    derived->readOnly = derived->readOnly || part.readOnly || derived->type->isConst;
  }
  return derived;
}

auto GlobalScope::Impl::constReferredPlace(const ConstValue& v, int depth) -> std::optional<ConstPlace>
{
  return v.isObject() && v.target && v.type ? constPointeePlace(ConstValue::address(types.pointer(v.type), *v.target), depth) : std::nullopt;
}

auto GlobalScope::Impl::constHeldOperands() -> std::unordered_map<const ParenExpr*, ConstObject>&
{
  static thread_local std::unordered_map<const ParenExpr*, ConstObject> held;
  return held;
}

GlobalScope::Impl::HeldConstant::HeldConstant(const Expr* cond, const ConstObject& operand)
{
  if (cond->kind != NodeKind::ParenExpr || !static_cast<const ParenExpr*>(cond)->holds)
    return;
  holder = static_cast<const ParenExpr*>(cond);
  if (auto it = constHeldOperands().find(holder); it != constHeldOperands().end())
    saved = it->second;
  constHeldOperands().insert_or_assign(holder, operand);
}

GlobalScope::Impl::HeldConstant::~HeldConstant()
{
  if (holder && saved)
    constHeldOperands().insert_or_assign(holder, *saved);
  else if (holder)
    constHeldOperands().erase(holder);
}

auto GlobalScope::Impl::constConditionOf(ConditionalExpr* c, const TypeContext& ctx, int depth, ConstObject& held) -> std::optional<bool>
{
  // (`a ?: b`: a, evaluated for its place too, which the conditional may name)
  const bool holds = !c->then || (c->cond->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(c->cond)->holds);
  Expr* source = nullptr;
  bool ran = false;
  std::optional<ConstObject> given = holds && !constPure(c->cond) && constCategory(c->cond, source) != 0 ? constGivenObject(c->cond, ctx, depth + 1, ran)
                                                                                                           : constGiven(c->cond, ctx, depth + 1);
  if (!given)
    return std::nullopt;
  const Ty* own = constObjectClass(given->value);
  if (holds && own && given->category == 0 && !given->at)
    given->at = constMaterialize(given->value, own);
  const std::optional<bool> truth = constTruth(*given, depth + 1);
  if (own && given->at)
    if (const std::optional<ConstValue> left = constPartOrUnset(*given->at))
      given->value = *left;
  held = std::move(*given);
  return truth;
}

auto GlobalScope::Impl::constTruthOf(Expr* e, const TypeContext& ctx, int depth) -> std::optional<bool>
{
  auto truth = [&]() -> std::optional<bool> {
    const std::optional<ConstObject> given = constGiven(e, ctx, depth);
    return given ? constTruth(*given, depth) : std::nullopt;
  };
  if (constEvaluating() > 0)
    return truth();
  // (what the condition makes lives until its conversion is done)
  const std::optional<ConstValue> value = constOutermost([&]() -> std::optional<ConstValue> {
    const std::optional<bool> t = truth();
    return t ? std::optional<ConstValue>(ConstValue::integer(*t, types.boolType())) : std::nullopt;
  }, depth);
  return value ? std::optional<bool>(value->i != 0) : std::nullopt;
}

auto GlobalScope::Impl::constTruth(const ConstValue& v, int depth) -> std::optional<bool>
{
  const bool object = constObjectClass(v);
  return constTruth(ConstObject{v, object && !v.target ? std::optional<uint8_t>(0) : std::nullopt, object ? constReferredPlace(v, depth) : std::nullopt}, depth);
}

auto GlobalScope::Impl::constTruth(const ConstObject& o, int depth) -> std::optional<bool>
{
  const ConstValue& v = o.value;
  if (!v.truthKnown())
  {
    if (constWhy().empty())
      constWhy() = ConstValue::unknownTruth;
    return std::nullopt;
  }
  if (const std::optional<std::optional<ConstValue>> own = constEnumConversion(v, types.boolType(), true, depth))
    return *own && (*own)->isScalar() ? std::optional<bool>((*own)->truthy()) : std::nullopt;
  if (v.isScalar() || v.isPointer() || v.isAddress() || v.isMemberPointer())
    return v.truthy();
  if (!v.isObject() || !v.type || v.type->isBraceList() || depth > maxNestedLevels)
    return std::nullopt;
  // An array is the address of its first element, never null: the message of `assert(valid(n) && "not a capacity")`
  // (abseil's, in every constexpr function of its hash tables, no constants until 2026-12-22).
  if (types.unqualified(types.stripRef(v.type))->kind == TyKind::Array)
    return true;
  if (types.unqualified(types.stripRef(v.type))->kind != TyKind::Class)
    return std::nullopt;
  const std::optional<ConstValue> r = constScalarFrom(o, types.boolType(), depth, false, true);
  return r && r->isScalar() ? std::optional<bool>(r->truthy()) : std::nullopt;
}

auto GlobalScope::Impl::constScalarFrom(const ConstObject& o, const Ty* t, int depth, bool explicitCast, bool contextualBool) -> std::optional<ConstValue>
{
  const Ty* own = constObjectClass(o.value);
  if (!own || own->kind != TyKind::Class || depth > maxNestedLevels)
    return std::nullopt;
  // (a switch's condition: the one integer or enumeration type the class converts to)
  const ConversionKind kind = t ? ConversionKind::ToType : ConversionKind::ToIntegral;
  const std::vector<const Ty*> integers = t ? std::vector<const Ty*>() : contextualTypes(own, kind);
  const Ty* to = t ? types.unqualified(types.stripRef(t)) : integers.size() == 1 ? integers.front() : nullptr;
  auto choose = [&](const Ty* given) {
    bool ambiguous = false;
    const std::vector<ConversionFunction> functions = conversionFunctions(conversionObject(given), to, kind, explicitCast, contextualBool);
    const ConversionFunction* best = bestConversion(functions, ambiguous);
    return best ? objectOf(*best) : GlobalScope::ObjectFrom{};
  };
  // What overload resolution sees the object as: where that is not known, each type it may be of, which must choose alike.
  std::vector<const Ty*> seen;
  if (const Ty* written = o.type ? types.unqualified(types.stripRef(o.type)) : nullptr; o.category || written == own)
  {
    const auto [given, other] = constGivenTypes(o);
    seen.push_back(given);
    if (other)
      seen.push_back(other);
  }
  else
    for (const bool constant : {false, true})
      if (!o.at || o.at->isConstant() == constant)
        for (const Ty* object = types.qualified(own, constant, false); const Ty* given : {object, types.lref(object)})
          seen.push_back(given);
  const GlobalScope::ObjectFrom from = choose(seen.front());
  for (size_t i = 1; i < seen.size(); ++i)
    if (choose(seen[i]).function != from.function)
    {
      if (constWhy().empty())
        constWhy() = "a conversion of a " + types.toString(own, &symbols) + " that the evaluator does not know to be const or not, or an lvalue or not";
      return std::nullopt;
    }
  if (!from.function)
  {
    if (constWhy().empty())
      constWhy() = "a conversion of " + types.toString(own, &symbols) + " to " + (to ? types.toString(to, &symbols) : std::string("one integer type")) +
                   " by no conversion operator the evaluator can run";
    return std::nullopt;
  }
  const std::optional<ConstObject> r = constRunConversion(o, from, depth + 1);
  if (!r)
    return std::nullopt;
  if (to->kind == TyKind::Bool && (r->value.isPointer() || r->value.isAddress() || r->value.isMemberPointer()))
    return ConstValue::integer(r->value.truthy(), to);
  return constAsDeclared(r->value, t ? t : to); // (then the standard conversion to it)
}

auto GlobalScope::Impl::constMayBeObject(Expr* e) -> bool
{
  if (e && e->ty && types.stripRef(e->ty)->isScalar() && !constIsExpansion(e))
    return false;
  const Ty* t = constGivenType(e);
  return !t || types.unqualified(types.stripRef(t))->kind == TyKind::Class;
}

auto GlobalScope::Impl::constGiven(Expr* e, const TypeContext& ctx, int depth) -> std::optional<ConstObject>
{
  if (!e)
    return std::nullopt;
  if (!constMayBeObject(e))
  {
    std::optional<ConstValue> v = constValue(e, ctx, depth + 1);
    return v ? std::optional<ConstObject>(ConstObject{std::move(*v), std::nullopt, std::nullopt}) : std::nullopt;
  }
  bool ran = false;
  std::optional<ConstObject> given = constGivenObject(e, ctx, depth, ran);
  if (!given || given->category != 0 || given->type)
    return given;
  return constObjectGiven(e, given->value, ctx, depth); // (code that no walk typed for these arguments: `find(key) ? 1 : 2` of a call that gives a reference)
}

auto GlobalScope::Impl::constObjectGiven(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth) -> ConstObject
{
  ConstObject o{v, std::nullopt, std::nullopt};
  if (!constObjectClass(v))
    return o;
  Expr* source = nullptr;
  o.category = constCategory(e, source);
  o.type = constGivenType(e);
  if (o.category == 0 && !o.type)
  {
    const Ty* t = typeOfSignatureExpression(e, ctx);
    if (!t || !t->isKnown() || types.isDependent(t))
      o.category.reset();
    else if (t->isReference())
    {
      o.category = uint8_t(t->kind == TyKind::RRef ? 2 : 1);
      o.type = t;
    }
  }
  if (o.category != 0)
    o.at = constPure(source) ? constPlaceOf(source, ctx, depth + 1) : std::nullopt;
  if (o.category != 0 && !o.at)
    o.at = constReferredPlace(v, depth);
  return o;
}

auto GlobalScope::Impl::constOperandObject(const ConstValue& v, const ConstOperand* o, Expr* e) -> ConstObject
{
  return ConstObject{v, o ? std::optional<uint8_t>(o->category) : std::nullopt, o ? o->place : std::nullopt, e ? constGivenType(e) : nullptr};
}

auto GlobalScope::Impl::constBuiltinTypes(P op, const Ty* l, const Ty* r, int depth) -> std::pair<const Ty*, const Ty*>
{
  if (!l || !r)
    return {nullptr, nullptr};
  auto classOf = [&](const Ty* t) {
    t = types.unqualified(types.stripRef(t));
    return t->kind == TyKind::Class ? t : nullptr;
  };
  if (op == P::EqEq || op == P::NotEq)
    for (const auto& [a, b] : {std::pair(l, r), std::pair(r, l)})
      if (const Ty* cls = classOf(a))
      {
        Subst subst;
        if ((cls == classOf(b) && hasImplicitEquality(cls)) || constDefaulted(constClassOperator(cls, P::Spaceship, {b}, subst, depth)))
          return {nullptr, nullptr};
      }
  const Ty* lc = classOf(l) ? scalarConversionOf(l) : l;
  const Ty* rc = classOf(r) ? scalarConversionOf(r) : r;
  if ((!lc || !rc) && !builtinOperands(op, conversionObject(l), conversionObject(r), &lc, &rc, nullptr))
    return {nullptr, nullptr};
  return {lc, rc};
}

auto GlobalScope::Impl::constCastOf(Expr* e, const Ty* t, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // `Fn(&T::over)`, `static_cast<Fn>(T::over)`: the function of the type, asked before what an object converts to, for where no walk has
  // typed the name of several functions, in a requires clause, it might be an object's (until 2026-12-28 no constant there).
  bool address = false;
  if (NameExpr* const function = castFunctionName(t, e, address); function && !t->isReference())
    if (const std::optional<std::optional<ConstValue>> chosen = constOverloadOfType(function, types.unqualified(t), ctx, depth + 1, address); chosen && *chosen)
      return constConverted(**chosen, t);
  const std::optional<ConstObject> given = constGiven(e, ctx, depth);
  if (!given)
    return std::nullopt;
  const Ty* own = constObjectClass(given->value);
  if (own && own->kind == TyKind::Class && t && !t->isReference() && types.unqualified(t)->isScalar())
    return constScalarFrom(*given, t, depth, true);
  constTemporary(e, given->value);
  if (const std::optional<std::optional<ConstValue>> own = constEnumConversion(given->value, t, true, depth, true))
    return *own;
  std::optional<ConstValue> made = constConverted(given->value, t);
  return made ? made : constCastPointer(given->value, t);
}

auto GlobalScope::Impl::constScalarInit(const Ty* t, Expr* init, bool direct, const TypeContext& ctx, int depth) -> std::optional<std::optional<ConstValue>>
{
  using Made = std::optional<std::optional<ConstValue>>;
  const Ty* u = t && (!t->isReference() || !direct) ? types.unqualified(types.stripRef(t)) : nullptr;
  if (auto* list = init && init->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(init) : nullptr)
  {
    direct = direct || (list->direct && u && !t->isReference()); // (`const bool& r{flag};` binds what `= {flag}` makes, [dcl.init.list] 3.10)
    init = list->args.size() == 1 && list->designators.empty() ? list->args[0] : nullptr;
  }
  const Ty* given = init && init->kind != NodeKind::BraceInitExpr && u && u->isScalar() ? constGivenType(init) : nullptr;
  given = given ? types.unqualified(types.stripRef(given)) : nullptr;
  if (given && given->kind == TyKind::Enum && direct && enumConversion(given, u, true))
  {
    const std::optional<ConstValue> value = constValue(init, ctx, depth + 1);
    const std::optional<std::optional<ConstValue>> own = value ? constEnumConversion(*value, u, true, depth) : std::nullopt;
    return !value || own ? Made(value ? *own : value) : std::nullopt;
  }
  if (!given || given->kind != TyKind::Class || given->isBraceList())
    return std::nullopt;
  const std::optional<ConstObject> object = constGiven(init, ctx, depth);
  return Made(object ? constScalarFrom(*object, t, depth, direct) : std::optional<ConstValue>());
}

auto GlobalScope::Impl::constPointerOf(const ConstObject& o, bool subscript, int depth) -> std::optional<ConstValue>
{
  const Ty* own = constObjectClass(o.value);
  if (!own || own->kind != TyKind::Class)
    return std::nullopt;
  const Ty* only = subscript ? nullptr : scalarConversionOf(own);
  const Ty* pointer = only;
  if (!only || only->kind != TyKind::Pointer)
    pointer = subscriptPointerOf(conversionObject(constGivenTypes(o).first), nullptr, !subscript);
  return pointer ? constScalarFrom(o, pointer, depth + 1) : std::nullopt;
}

auto GlobalScope::Impl::constIndexValue(Expr* e, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  std::optional<ConstObject> given = constGiven(e, ctx, depth);
  const Ty* own = given ? constObjectClass(given->value) : nullptr;
  if (own && own->kind == TyKind::Class)
    return constScalarFrom(*given, types.intType(64), depth);
  return given ? std::optional<ConstValue>(std::move(given->value)) : std::nullopt;
}

auto GlobalScope::Impl::constTemporary(Expr* e, const std::optional<ConstValue>& v) -> std::optional<ConstPlace>
{
  Expr* source = nullptr;
  if (!v || !v->isObject() || !v->type || v->type->isBraceList() || types.unqualified(types.stripRef(v->type))->kind != TyKind::Class ||
      constCategory(e, source) != 0 || (!constDestroyRunsCode(v->type) && !constUnsettled(*v)))
    return std::nullopt;
  return constMaterialize(*v, v->type);
}

auto GlobalScope::Impl::constNamedValue(Expr* operand, const ConstValue& v) -> ConstValue
{
  const std::optional<ConstPlace> made = constTemporary(operand, v);
  if (!constUnsettled(v))
    return v;
  if (!made)
    return constCopied(v);
  ConstValue named = made->binding().value;
  named.target = std::make_shared<const ConstTarget>(constStorageTarget(*made));
  return named;
}

auto GlobalScope::Impl::constClassOperator(const Ty* t, P op, const std::vector<const Ty*>& argTypes, Subst& subst, int depth, bool templates, const Ty* object,
                                           bool userDefined) -> FunctionDecl*
{
  MemberFunctions members = constMembersNamed(t, opSymbols[uint32_t(op)], depth, templates);
  bool ambiguous = false;
  // (Until 2026-12-22 a const object was taken for one that is not, unless a candidate was ref-qualified: `*fixed` ran
  // `operator*()` where run time runs the `operator*() const` beside it, silently.)
  FunctionDecl* f = chooseMember(members, argTypes, object ? object : types.unqualified(t), ambiguous, nullptr, userDefined);
  subst = std::move(members.shared);
  return f && !ambiguous ? f : nullptr;
}

auto GlobalScope::Impl::constFreeBeatingInherited(P op, FunctionDecl* member, const Subst& memberSubst, const std::vector<const Ty*>& operandTypes,
                                                  const TypeContext& ctx, Subst& args) -> FunctionDecl*
{
  if (!member || operandTypes.empty())
    return nullptr;
  FunctionDecl* free = constFreeFunction(opSymbols[uint32_t(op)], operandTypes, ctx, true, &args);
  const Ty* right = operandTypes.size() == 2 ? operandTypes[1] : nullptr;
  return free && freeOperatorBeatsMember(free, args, member, memberSubst, operandTypes[0], right) ? free : nullptr;
}

auto GlobalScope::Impl::constFreeOverInherited(P op, FunctionDecl* member, const Subst& memberSubst, const std::vector<const Ty*>& operandTypes,
                                               const std::vector<ConstValue>& operands, const std::vector<ConstOperand>& at, const TypeContext& ctx,
                                               int depth, ConstOperand* result) -> std::optional<std::optional<ConstValue>>
{
  Subst args; // (a friend's class arguments, then a template's own as the operands deduce them)
  FunctionDecl* free = member ? constFreeBeatingInherited(op, member, memberSubst, operandTypes, ctx, args)
                              : constFreeFunction(opSymbols[uint32_t(op)], operandTypes, ctx, true, &args);
  if (!free)
    return std::nullopt;
  size_t arity = operandTypes.size();
  if (!free->templateParams.empty())
  {
    deduceCall(free, declaredTypeOf(free, args.empty() ? nullptr : &args, 0), operandTypes, args);
    fillDefaultTemplateArgs(free, args);
  }
  if (!constDefinition(free))
    return std::optional<ConstValue>();
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  for (size_t i = 0; i < arity; ++i)
  {
    places.push_back(at[i].place);
    categories.push_back(at[i].category);
  }
  return constCallOperator(free, args, operands, nullptr, depth + 1, nullptr, &places, &categories, result);
}

auto GlobalScope::Impl::constUnaryOperator(UnaryExpr* u, P op, const ConstValue& v, const ConstOperand& operand, const TypeContext& ctx, int depth, ConstOperand* result)
  -> std::optional<std::optional<ConstValue>>
{
  const Ty* object = constObjectOf(u->operand, v, operand.place);
  Subst subst;
  FunctionDecl* f = constClassOperator(v.type, op, {}, subst, depth, false, object);
  // (what a reference refers to may be a part of the object: one whose place the run does not hold is copied for it)
  ConstOperand at = operand;
  if (result && !at.place && (f || constMayCallFree(u)))
    at.place = constMaterialize(v, v.type);
  if (f || constMayCallFree(u))
    if (std::optional<std::optional<ConstValue>> called = constFreeOverInherited(op, f, subst, {object}, {v}, {at}, ctx, depth, result))
      return called;
  if (!f)
    return std::nullopt;
  if (!constDefinition(f) || constChangesCopy(f, operand.category, operand.place))
    return std::optional<ConstValue>();
  std::optional<ConstValue> self = v;
  return constCallOperator(f, subst, {}, &self, depth + 1, at.place ? &*at.place : nullptr, nullptr, nullptr, result);
}

auto GlobalScope::Impl::constObjectOf(Expr* e, const ConstValue& v, const std::optional<ConstPlace>& place) -> const Ty*
{
  if (!e || !v.type)
    return nullptr;
  Expr* source = nullptr;
  bool lvalue = constCategory(e, source) == 1;
  const Ty* typed = e->ty && e->ty->isKnown() && !types.isDependent(e->ty) ? types.stripRef(e->ty) : nullptr;
  bool readOnly = (place && place->isConstant()) || (typed && typed->isConst); // (of a const rvalue too: `move(constant)()` takes `const&&`)
  const Ty* object = types.unqualified(types.stripRef(v.type));
  object = readOnly ? types.qualified(object, true, false) : object;
  return lvalue ? types.lref(object) : types.rref(object);
}

auto GlobalScope::Impl::constComparedAs(FunctionDecl* f, const Subst& subst, ConstValue& a, ConstValue& b, int depth) -> bool
{
  const Ty* cls = f->parent && f->parent->kind == NodeKind::ClassDecl ? substitute(selfType(f->parent), subst) : nullptr;
  if (!cls || !cls->isKnown() || types.isDependent(cls))
    return false;
  for (ConstValue* v : {&a, &b})
  {
    std::optional<ConstValue> taken = constConvertTo(*v, types.lref(cls), depth + 1);
    if (!taken || !taken->isObject())
      return false;
    *v = *taken;
  }
  return true;
}

auto GlobalScope::Impl::constMemberwiseEqual(const ConstValue& l, const ConstValue& r, const TypeContext& ctx, int depth) -> std::optional<bool>
{
  if (!l.isObject() || !r.isObject() || l.parts->size() != r.parts->size() || depth > maxNestedLevels)
    return std::nullopt;
  for (size_t i = 0; i < l.parts->size(); ++i)
  {
    const ConstValue lp = constPartAt(l, i), rp = constPartAt(r, i);
    std::optional<bool> b;
    if (lp.isObject() && lp.type && types.unqualified(lp.type)->kind == TyKind::Array)
      b = constMemberwiseEqual(lp, rp, ctx, depth + 1); // (its elements in order; until 2026-12-22 no constant)
    else if (std::optional<ConstValue> same = constBinaryValues(P::EqEq, lp, rp, ctx, depth + 1))
      b = constTruth(*same, depth + 1);
    if (!b)
      return std::nullopt;
    if (!*b)
      return false;
  }
  return true;
}

auto GlobalScope::Impl::constScalarOrder(const ConstValue& l, const ConstValue& r) -> std::optional<int>
{
  std::optional<ConstValue> less = constArith().binary(P::Less, l, r), greater = constArith().binary(P::Greater, l, r);
  std::optional<ConstValue> equal = constArith().binary(P::EqEq, l, r);
  if (!less || !greater || !equal)
    return std::nullopt;
  return less->i ? -1 : greater->i ? 1 : equal->i ? 0 : 2; // (neither: a NaN, unordered)
}

auto GlobalScope::Impl::constMemberwiseOrder(const ConstValue& l, const ConstValue& r, const TypeContext& ctx, int depth) -> std::optional<int>
{
  if (depth > maxNestedLevels)
    return std::nullopt;
  if (l.isScalar() && r.isScalar())
    return constScalarOrder(l, r);
  if (!l.isObject())
    return std::nullopt;
  ConstValue a = l, b = r; // (what the defaulted <=> takes, below)
  if (l.type && types.unqualified(l.type)->kind == TyKind::Class)
  {
    Subst subst;
    FunctionDecl* spaceship = constClassOperator(l.type, P::Spaceship, {r.type}, subst, depth);
    if (Subst freeArgs; constFreeBeatingInherited(P::Spaceship, spaceship, subst, {l.type, r.type}, ctx, freeArgs))
      return std::nullopt;
    if (!spaceship)
    {
      // No <=> of its own: C++'s synthesized three-way comparison, equal by ==, else less by <.
      std::optional<ConstValue> equal = constBinaryValues(P::EqEq, l, r, ctx, depth + 1);
      std::optional<ConstValue> less = equal ? constBinaryValues(P::Less, l, r, ctx, depth + 1) : std::nullopt;
      std::optional<bool> e = equal ? constTruth(*equal, depth + 1) : std::nullopt, s = less ? constTruth(*less, depth + 1) : std::nullopt;
      if (!e || !s)
        return std::nullopt;
      return *e ? 0 : *s ? -1 : 1;
    }
    if (!constDefaulted(spaceship) || !constComparedAs(spaceship, subst, a, b, depth))
      return std::nullopt;
  }
  if (!b.isObject() || a.parts->size() != b.parts->size())
    return std::nullopt;
  for (size_t i = 0; i < a.parts->size(); ++i)
  {
    std::optional<int> o = constMemberwiseOrder(constPartAt(a, i), constPartAt(b, i), ctx, depth + 1);
    if (!o || *o != 0)
      return o;
  }
  return 0;
}

auto GlobalScope::Impl::constWrittenResult(FunctionDecl* f, const TypeContext& ctx, int depth) -> const Ty*
{
  if (f->returnType || !(f->flags & DF_Conversion))
    return f->returnType ? convertType(f->returnType, ctx, depth) : nullptr;
  const Ty* ft = declaredTypeOf(f, ctx.subst, 0);
  const Ty* named = ft && ft->kind == TyKind::Function ? ft->inner : nullptr;
  return named && named->isKnown() && !containsAuto(named) ? named : nullptr;
}

auto GlobalScope::Impl::constResultType(FunctionDecl* f, const Subst& subst) -> const Ty*
{
  const Ty* ft = declaredTypeOf(f, subst.empty() ? nullptr : &subst, 0);
  const Ty* returned = ft && ft->kind == TyKind::Function ? ft->inner : nullptr;
  if (returned && containsAuto(returned))
    returned = deducedReturnOf(f, subst);
  return returned && returned->isKnown() && !containsAuto(returned) && !types.isDependent(returned) ? returned : nullptr;
}

auto GlobalScope::Impl::constCallOperator(FunctionDecl* f, const Subst& subst, const std::vector<ConstValue>& args, std::optional<ConstValue>* self, int depth,
                                          const ConstPlace* selfPlace, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories,
                                          ConstOperand* result) -> std::optional<ConstValue>
{
  const Ty* returned = result ? constResultType(f, subst) : nullptr;
  if (result)
    *result = ConstOperand{std::nullopt, 0};
  if (!returned || !returned->isReference() || !returned->inner)
    return constCallOn(f, subst, args, self, depth, selfPlace, places, categories);
  result->category = returned->kind == TyKind::RRef ? 2 : 1;
  std::optional<ConstPlace> at;
  std::optional<ConstValue> value = constCallOn(f, subst, args, self, depth, selfPlace, places, categories, &at);
  if (!value || !at)
    return value; // (a reference the run holds no place of: what it refers to, as a value)
  at->type = returned->inner;
  at->readOnly = at->readOnly || returned->inner->isConst;
  result->place = std::move(at);
  return constRead(*result->place);
}

auto GlobalScope::Impl::constBinaryChain(BinaryExpr* e, const TypeContext& ctx, int depth, std::optional<ConstPlace>* place) -> std::optional<ConstValue>
{
  auto turned = [](const BinaryExpr* b) { return b->call == OperatorCall::Rewritten && b->rewrittenReversed && b->callee; };
  if (turned(e) && !e->isKeyword)
    if (std::optional<std::optional<ConstValue>> compared = constTurnedComparison(e, P(e->op), ctx, depth))
      return *compared;
  auto chained = [&](Expr* x) {
    if (!x || x->kind != NodeKind::BinaryExpr || (x != e && turned(static_cast<BinaryExpr*>(x)))) // (one of its own: its right operand comes first)
      return false;
    std::optional<P> op = constOperator(static_cast<BinaryExpr*>(x)->op, static_cast<BinaryExpr*>(x)->isKeyword);
    return op && (isConstBinaryOperator(*op) || *op == P::Spaceship); // (`<=>`: constBinaryValues makes its ordering)
  };
  InlineVector<BinaryExpr*, 8> chain;
  Expr* first = e;
  for (; chained(first); first = static_cast<BinaryExpr*>(first)->lhs)
    chain.push_back(static_cast<BinaryExpr*>(first));
  if (chain.empty())
    return std::nullopt; // an operator that computes no value of scalars (`.*`)
  // `(DWORD)-11` from a C header, parsed as a subtraction from a parenthesized type name:
  // the cast of the negated value.
  const Ty* castTo = nullptr;
  if (first && first->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(first)->inner &&
      static_cast<ParenExpr*>(first)->inner->kind == NodeKind::NameExpr && !chain.back()->isKeyword &&
      (P(chain.back()->op) == P::Minus || P(chain.back()->op) == P::Plus))
  {
    auto* name = static_cast<NameExpr*>(static_cast<ParenExpr*>(first)->inner);
    Decl* d = name->resolved ? name->resolved : lookupQualified(name->name, ctx, depth + 1).decl;
    if (d && (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::EnumDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
    {
      NamedType named = typeNamedBy(name);
      castTo = convertType(&named, ctx, depth + 1);
    }
  }
  // A class operand's operator runs where the operand is: an lvalue's place, a prvalue (an operator's result too) as a
  // temporary of the full expression from where it is evaluated, before the operands after it (`make(1) + take(make(2))`:
  // the second one ends first).
  std::optional<ConstValue> value;
  ConstOperand left;
  ConstOperand result{std::nullopt, 0}; // the last operator's
  auto calls = [](const BinaryExpr* node) { return node->call == OperatorCall::Function || (node->call == OperatorCall::Rewritten && node->callee); };
  auto given = [&](const BinaryExpr* node, const Expr* x) { return calls(node) && constIsScalarOperand(x); };
  if (castTo)
  {
    std::optional<ConstValue> r = constValue(chain.back()->rhs, ctx, depth + 1);
    value = r ? constConverted(constArith().unary(P(chain.back()->op), *r), castTo) : std::nullopt;
    chain.pop_back();
  }
  else if (given(chain.back(), first))
    value = constScalarOperand(first, ctx, depth, left);
  else
    value = constOperandValue(first, constOperand(first, ctx, depth, left), ctx, depth); // (`u3 - 2`: an int, u3 a bit-field)
  bool failed = !value;
  // An operand for which an operator no walk decided may be a function: an object of a class, or, where one is declared, a
  // class's or an enumeration's value given to `&&`, `||` or `,` (an enumeration's others: constUndecidedEnumOperator).
  auto chooses = [&](const BinaryExpr* node, const std::optional<ConstValue>& v, std::optional<P> op) {
    const Ty* t = op && node->call == OperatorCall::Undecided && v && v->type && !v->type->isBraceList() ? types.unqualified(types.stripRef(v->type)) : nullptr;
    if (!t || (t->kind != TyKind::Enum && (t->kind != TyKind::Class || !v->isObject())))
      return false;
    return *op == P::AndAnd || *op == P::OrOr || *op == P::Comma ? constOperatorDeclared(*op, t, ctx, depth) : t->kind == TyKind::Class;
  };
  for (size_t i = chain.size(); i-- > 0;)
  {
    BinaryExpr* node = chain[i];
    std::optional<P> op = constOperator(node->op, node->isKeyword);
    if (!failed && chooses(node, value, op))
      failed = !(node = constDecidedOperator(node, ctx));
    if (failed)
    {
      // (After an operand that is no constant only a static_assert's others are evaluated: a class's size that one of them needs defers it
      // to the code generator's layouts, `sizeof(grid) == 18 && sizeof(TileID) == 2`, layoutNeeded.)
      if (!exactLayoutOnly || layoutNeeded)
        return std::nullopt;
      node = chain[i];
    }
    // A class's own operator&& or operator||, which takes both operands, and its operator,.
    bool own = node->call == OperatorCall::Function;
    // Short-circuit: `true || <unknown>` is true, `false && <unknown>` is false.
    bool leftConverted = false;
    if (!failed && !own && op && (*op == P::OrOr || *op == P::AndAnd))
    {
      const std::optional<bool> t = constTruth(constOperandObject(*value, &left, node->lhs), depth);
      if (t && *t == (*op == P::OrOr))
      {
        value = ConstValue::integer(*op == P::OrOr, types.boolType());
        left = result = ConstOperand{std::nullopt, 0};
        continue;
      }
      if (constObjectClass(*value))
      {
        leftConverted = t.has_value();
        failed = !t && node->call == OperatorCall::Builtin; // (its conversion function is not to run again)
        if (t)
        {
          value = ConstValue::integer(*t, types.boolType());
          left = ConstOperand{std::nullopt, 0};
        }
      }
    }
    if (!op || !(isConstBinaryOperator(*op) || *op == P::Spaceship))
      return std::nullopt;
    // Another built-in operator's operands are converted to the types it takes, the left one before the right one is evaluated.
    auto converts = [&](std::optional<ConstValue>& v, ConstOperand& o, Expr* x, const Ty* to) {
      const Ty* cls = to ? constObjectClass(*v) : nullptr;
      if (!cls || cls->kind != TyKind::Class)
        return true;
      v = constScalarFrom(constOperandObject(*v, &o, x), types.unqualified(types.stripRef(to)), depth + 1);
      o = ConstOperand{std::nullopt, 0};
      return v.has_value();
    };
    std::pair<const Ty*, const Ty*> to{nullptr, nullptr};
    if (!failed && node->call == OperatorCall::Builtin && *op != P::OrOr && *op != P::AndAnd && *op != P::Comma && (constObjectClass(*value) || constMayBeObject(node->rhs)))
    {
      const Ty* lt = constGivenType(node->lhs);
      to = constBuiltinTypes(*op, lt ? lt : constOperandType(*value, &left), constGivenType(node->rhs), depth);
      failed = !converts(value, left, node->lhs, to.first);
    }
    // A function's parameter for the left operand is made before the right one is evaluated.
    if (Expr* operands[2] = {node->lhs, node->rhs}; !failed && calls(node) && constOrderTells(Span<Expr*>{operands, 2}))
      failed = !constMakeParameter(constOperatorParameter(node, false, depth), *value, left.place, left.category, ctx, depth);
    std::optional<ConstPlace> rightPlace;
    ConstOperand right;
    const bool scalar = given(node, node->rhs);
    std::optional<std::optional<ConstValue>> placed = scalar ? std::optional<std::optional<ConstValue>>(constScalarOperand(node->rhs, ctx, depth, right))
                                                             : constPlacedOperand(node->rhs, ctx, depth, rightPlace);
    std::optional<ConstValue> r = scalar ? *placed : constOperandValue(node->rhs, placed ? *placed : constValue(node->rhs, ctx, depth + 1), ctx, depth);
    if (!failed && chooses(node, r, op))
    {
      failed = !(node = constDecidedOperator(node, ctx));
      own = node && node->call == OperatorCall::Function;
      if (own && leftConverted)
      {
        failed = true;
        if (constWhy().empty())
          constWhy() = "an operator" + std::string(punctuatorSpelling(*op)) + " that takes an object on its right, which the evaluator learnt after it converted the left one";
      }
    }
    if (failed || !r)
    {
      failed = true;
      continue;
    }
    if (!scalar && (*op != P::Comma || own)) // (a built-in comma's is the result, no operand)
      right = constOperandOf(node->rhs, *r, ctx, depth, placed.has_value(), rightPlace);
    if (!converts(r, right, node->rhs, to.second))
    {
      failed = true;
      continue;
    }
    if (left.place && value->isObject() && !constPure(node->rhs))
      left.place->changed = constChangedSince(*left.place, *value);
    result = ConstOperand{std::nullopt, 0};
    value = *op == P::Comma && !own ? r : constBinaryValues(*op, *value, *r, ctx, depth, &left, &right, &result, node);
    failed = !value;
    if (!failed && i > 0) // (what the next operator takes: the object a reference result refers to, `out << a << b`, else a temporary)
      left = *op == P::Comma && !own ? constOperandOf(node->rhs, *value, ctx, depth, placed.has_value(), rightPlace)
           : result.category != 0    ? result
                                     : constOperandOf(nullptr, *value, ctx, depth);
  }
  if (place && !failed)
    *place = result.place;
  return failed ? std::nullopt : value;
}

auto GlobalScope::Impl::constBinaryValues(P op, const ConstValue& l, const ConstValue& r, const TypeContext& ctx, int depth, const ConstOperand* lo, const ConstOperand* ro, ConstOperand* result, const BinaryExpr* node) -> std::optional<ConstValue>
{
  if (l.isUnset() || r.isUnset() || depth > 512)
    return std::nullopt;
  // An object of a class on either side: its operators (`name == "release"` by StringView's).
  auto classObject = [this](const ConstValue& v) {
    return v.isObject() && v.type && !v.type->isBraceList() && types.unqualified(types.stripRef(v.type))->kind == TyKind::Class;
  };
  bool objects = classObject(l) || classObject(r);
  // A class's or an enumeration's `&&`, `||` and `,` are called as any other operator function: the one the walk chose, or
  // for a fold's step (its node has no operands), whose function no node records, the one that is found here.
  const bool logical = op == P::AndAnd || op == P::OrOr;
  const bool own = node && node->call == OperatorCall::Function && node->callee;
  const bool step = node && !node->lhs;
  const bool found = step && node->call == OperatorCall::Undecided;
  auto truths = [&]() -> std::optional<ConstValue> {
    const std::optional<bool> a = constTruth(constOperandObject(l, lo, node ? node->lhs : nullptr), depth + 1);
    const std::optional<bool> b = constTruth(constOperandObject(r, ro, node ? node->rhs : nullptr), depth + 1);
    if (!a || !b)
      return std::nullopt;
    return ConstValue::integer(op == P::AndAnd ? *a && *b : *a || *b, types.boolType());
  };
  auto enumeration = [this](const ConstValue& v) { return v.type && types.unqualified(types.stripRef(v.type))->kind == TyKind::Enum; };
  if (logical && !own && !(found && objects) && (l.isObject() || r.isObject() || l.isAddress() || r.isAddress() || l.isMemberPointer() || r.isMemberPointer() ||
                                                 (!found && ((enumeration(l) && enumConversion(l.type, types.boolType(), true)) ||
                                                             (enumeration(r) && enumConversion(r.type, types.boolType(), true))))))
    return truths();
  // `"de" + p`: two C texts the checker joins by the library's kppJoinCText (design.md 14), called as codegen calls
  // it, an array (a string literal's chars) given as the pointer to its first char.
  if (node && op == P::Plus && node->call == OperatorCall::Function && node->callee && !node->calleeMember &&
      node->callee == libraryDecl("kppJoinCText", NodeKind::FunctionDecl))
  {
    auto text = [this](const ConstValue& v) -> std::optional<ConstValue> {
      const Ty* t = v.isObject() && v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
      return t && t->kind == TyKind::Array && t->inner ? constPointerTo(v, types.pointer(t->inner)) : std::optional<ConstValue>(v);
    };
    std::optional<ConstValue> a = text(l), b = text(r);
    if (!a || !b)
      return std::nullopt;
    return constCallOn(node->callee, {}, {*a, *b}, nullptr, depth + 1);
  }
  if (!objects && (l.isAddress() || r.isAddress() || l.isMemberPointer() || r.isMemberPointer()))
    return constAddressArith(op, l, r, depth);
  if (!objects && (l.isPointer() || r.isPointer()))
    return constPointerArith(op, l, r);
  // An enumeration operand of the node's operator (`P1 + P2` with an operator+(Plain, Plain)): the
  // operator function the checker chose for it (Walker::enumOperator) as codegen calls it, the
  // built-in operator only where it chose that (language/enum_operand_calls_user_defined_operator).
  bool enums = node && !l.isObject() && !r.isObject() && (enumeration(l) || enumeration(r)) && (own || found || !logical);
  if (enums && node->call == OperatorCall::Undecided && !verifyInterpreterDecisions())
    if (std::optional<std::optional<ConstValue>> called = constUndecidedEnumOperator(op, {l, r}, ctx, depth))
      return *called; // (an enumeration's operator function, where no walk decided this one: `Flags<A | B>`)
  // (what a defaulted comparison reads: an operand as it is after both, `one == bump(one)`)
  auto now = [&](const ConstValue& v) -> ConstValue {
    const ConstOperand* of = &v == &l ? lo : &v == &r ? ro : nullptr;
    std::optional<ConstValue> read = of && of->place && of->place->changed ? constRead(*of->place) : std::nullopt;
    return read ? *read : v;
  };
  // A kpp enum's own member operator the checker chose (`Dir operator+(const Dir&) const`), run on the left value, as
  // codegen calls it; one that is not const (`a += b`) writes the value it left where the left operand is.
  if (enums && enumeration(l) && node->call == OperatorCall::Function && node->callee && node->calleeMember && !verifyInterpreterDecisions())
  {
    ConstValue self = l;
    const ConstOperand unknown{std::nullopt, 1};
    const std::vector<std::optional<ConstPlace>> places{ro ? ro->place : std::nullopt};
    const std::vector<uint8_t> categories{ro ? ro->category : uint8_t(0)};
    return constEnumMethod(node->callee, self, {r}, depth + 1, lo ? lo : &unknown, &places, &categories, result);
  }
  // `O1 == P0` through `operator==(Plain, Other)`, its operands reversed, `a != b` as `!(a == b)`, `P0 < O1` as `(P0 <=> O1) <
  // 0` and `O1 <=> P0` as `0 <=> (P0 <=> O1)`: the operator the checker chose (Walker::enumComparison), given them in the order
  // it takes them, as codegen calls it (until 2026-12-13 the built-in operator).
  if (enums && (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship) &&
      node->call == OperatorCall::Rewritten && node->callee)
  {
    const ConstValue& a = node->rewrittenReversed ? r : l;
    const ConstValue& b = node->rewrittenReversed ? l : r;
    std::optional<ConstValue> result;
    if (node->calleeMember)
    {
      ConstValue self = a;
      result = constEnumMethod(node->callee, self, {b}, depth + 1);
    }
    else
    {
      std::vector<const Ty*> operandTypes;
      for (const ConstValue* v : {&a, &b})
        operandTypes.push_back(v->type ? types.unqualified(types.stripRef(v->type)) : nullptr);
      Subst fnArgs;
      if (operandTypes[0] && operandTypes[1] && constEnumOperatorArgs(node->callee, operandTypes, fnArgs))
        result = constCallOn(node->callee, fnArgs, {a, b}, nullptr, depth + 1);
    }
    if (!result)
      return std::nullopt;
    return constRewrittenComparison(op, *result, node->rewrittenReversed, ctx, depth);
  }
  // A class's comparison that the checker rewrote, through the operator== or operator<=> that it chose.
  if (objects && node && node->lhs && node->call == OperatorCall::Rewritten && !verifyInterpreterDecisions())
    if (Subst args; FunctionDecl* f = constOperatorCallee(node, args, depth))
      return constRewrittenThrough(node, op, f, args, l, r, lo, ro, ctx, depth);
  // An explicit type beside another type compares as what its implicit conversion gives (design.md 33), as code generation has it.
  if (!objects && (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Spaceship) &&
      (enumeration(l) || enumeration(r)) && !(node && node->call == OperatorCall::Function))
  {
    auto conversionOf = [&](const ConstValue& v) -> std::optional<std::optional<ConstValue>> {
      const Ty* to = enumeration(v) ? implicitConversionOfExplicitType(types.unqualified(types.stripRef(v.type))) : nullptr;
      return to ? constEnumConversion(v, to, false, depth) : std::nullopt;
    };
    if (!l.type || !r.type || types.unqualified(types.stripRef(l.type)) != types.unqualified(types.stripRef(r.type)))
      if (const std::optional<std::optional<ConstValue>> a = conversionOf(l), b = conversionOf(r); a || b)
        return (a && !*a) || (b && !*b) ? std::nullopt : constBinaryValues(op, a ? **a : l, b ? **b : r, ctx, depth + 1);
  }
  // `this->items + N`: an array an operator meets is a pointer to its first element.
  auto decayed = [this](const ConstValue& v) -> std::optional<ConstValue> {
    const Ty* t = v.isObject() && v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
    return t && t->kind == TyKind::Array && t->inner ? constPointerTo(v, types.pointer(t->inner)) : std::nullopt;
  };
  if (!objects && (op == P::Plus || op == P::Minus || op == P::EqEq || op == P::NotEq))
    if (std::optional<ConstValue> a = decayed(l), b = decayed(r); a || b)
      return constPointerArith(op, a ? *a : l, b ? *b : r);
  // `a <=> b` of two scalars: the library's strong_ordering (less, equal or greater, unordered
  // where one is a NaN, C++'s partial_ordering), made by its constructor as codegen makes it.
  if (op == P::Spaceship && l.isScalar() && r.isScalar() && (!enums || node->call != OperatorCall::Function))
  {
    std::optional<int> order = constScalarOrder(l, r);
    const Ty* ordering = orderingType();
    if (!order || !ordering || ordering->kind != TyKind::Class)
      return std::nullopt;
    return constConstruct(ordering, {ConstValue::integer(*order, types.intType(8))}, false, depth + 1);
  }
  if (!l.isObject() && !r.isObject() && (!enums || (node->call != OperatorCall::Function && !verifyInterpreterDecisions())))
    return op == P::Comma ? std::optional<ConstValue>(r) : constArith().binary(op, l, r);
  auto boolean = [this](bool b) { return ConstValue::integer(b, types.boolType()); };
  // `u == U::A`, `U::A != u` of a typed union (design.md 8.5): the tag it holds against the enumerator, as codegen
  // compares them (compareTag; until 2026-12-01 no constant).
  if ((op == P::EqEq || op == P::NotEq) && classObject(l) != classObject(r))
  {
    const ConstValue& given = classObject(l) ? r : l;
    const Ty* gt = given.kind == ConstValue::Kind::Int && given.type ? types.unqualified(types.stripRef(given.type)) : nullptr;
    if (std::optional<ConstValue> tag = gt && gt->kind == TyKind::Enum ? constUnionTag(classObject(l) ? l : r, depth + 1) : std::nullopt)
      return boolean((tag->i == given.i) == (op == P::EqEq));
  }
  bool comparison = op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq;
  // The class's own operator, run on the left object; then a free one. With the operands' places
  // (ao, bo): run where they are.
  // KPP_VERIFY_DECISIONS: the operator function chosen here, against the one the checker recorded
  // on the node (the node's own operator on its own operands only; a rewritten one is never recorded).
  auto verify = [&](P o, FunctionDecl* chosen, bool member) {
    if (!node || o != op || node->call != OperatorCall::Function || !verifyInterpreterDecisions())
      return;
    if (chosen && member == node->calleeMember && constDefinition(chosen) == constDefinition(node->callee))
      return;
    auto name = [&](FunctionDecl* f) {
      if (!f)
        return std::string("the built-in operator");
      const NamePart& n = f->name.last();
      return (n.special == 2 ? "operator" + std::string(punctuatorSpelling(P(n.opToken))) : debugName(n.symbol)) + " (" + locationOf(f->file, f->token) + ")";
    };
    fprintf(stderr, "%s: error: decision check (interpreter): it calls %s, the checker chose %s%s\n",
            ctx.function && ctx.function->file ? locationOf(ctx.function->file, node->token).c_str() : "<interpreter>", name(chosen).c_str(),
            name(node->callee).c_str(), node->calleeMember ? " (a member)" : "");
  };
  // The operator function the checker recorded on the node (design.md 24), for the node's own
  // operator on its own operands: the one rule for which function `a op b` calls, which ranks a
  // class's member and the free ones together (C++'s [over.match.oper]; this interpreter's own
  // lookup below, for a rewritten or unrecorded operator, ranks them alike). Not a free template's (the
  // arguments it was deduced with are not recorded: bindFree deduces them again for the one looked up), a member
  // template's only with its own arguments deduced again from the operand (direct's binding), nor a friend of a
  // class template's instance (its class's arguments neither).
  auto recorded = [&](P o, const ConstOperand* ao, const ConstOperand* bo, Subst& args) -> FunctionDecl* {
    if (!node || o != op || ao != lo || bo != ro || node->call != OperatorCall::Function || !node->callee || verifyInterpreterDecisions())
      return nullptr;
    FunctionDecl* f = node->callee;
    if (node->calleeMember)
      return f->parent && f->parent->kind == NodeKind::ClassDecl && f->parent->ownScope ? f : nullptr;
    if (FunctionDecl* told = node->lhs ? constOperatorCallee(node, args, depth) : nullptr)
      return told;
    args = Subst{};
    if (!f->templateParams.empty())
      return nullptr;
    if (f->flags & DF_Friend)
      for (Decl* p = f->parent; p; p = p->parent)
        if (!p->templateParams.empty())
          return nullptr;
    return f;
  };
  // A free operator function template's arguments, as the operands deduce them (the rewritten relation's way
  // below): a call of the two operands' expressions, in the order the operator takes them (`b == a` for `a != b`
  // reversed), bound by constBindTemplate; a fold's step has no expressions for them, but their types. False where it does
  // not deduce, or where the operands are an evaluation's own comparison's (no node). A function takes none: true.
  auto bindFree = [&](FunctionDecl* free, const ConstValue& a, const ConstValue& b, const ConstOperand* ao, const ConstOperand* bo, Subst& deduced) -> bool {
    if (free->templateParams.empty())
      return true;
    if (!node || !lo || !ro || lo == ro || !((ao == lo && bo == ro) || (ao == ro && bo == lo)))
      return false;
    CallExpr call{};
    call.kind = NodeKind::CallExpr;
    call.token = node->token;
    Expr* operands[2] = {ao == lo ? node->lhs : node->rhs, ao == lo ? node->rhs : node->lhs};
    call.args = Span<Expr*>{operands, step ? 0u : 2u};
    LocalStack own(free);
    std::vector<uint8_t> categories{ao->category, bo->category};
    const std::vector<const Ty*> operandTypes{constOperandType(a, ao), constOperandType(b, bo)};
    return constBindTemplate(free, {}, &call, {a, b}, ctx, depth, deduced, own, &categories, &operandTypes);
  };
  auto direct = [&](P o, const ConstValue& a, const ConstValue& b, const ConstOperand* ao = nullptr,
                    const ConstOperand* bo = nullptr) -> std::optional<std::optional<ConstValue>> {
    Subst freeArgs; // a free operator function template's, as the operands deduce them (bindFree)
    FunctionDecl* chosen = recorded(o, ao, bo, freeArgs);
    bool chosenFree = chosen && !node->calleeMember;
    FunctionDecl* ranked = nullptr; // a free operator taking the operands better than the class's member
    if (!chosenFree && a.isObject() && a.type && types.unqualified(a.type)->kind == TyKind::Class)
    {
      Subst subst;
      FunctionDecl* f = chosen;
      if (f)
      {
        const Ty* in = memberInstance(a.type, f, {constOperandType(b, bo)}, constOperandType(a, ao));
        if (!in)
          return std::optional<ConstValue>();
        subst = memberSubst(in, f->parent->ownScope, depth + 1);
      }
      // (a member operator template where the class has no function of the operator: `!(a == b)` for `a != b`, which the
      // checker records no function of, over `template<class U> bool operator==(const U&) const`; its own arguments bound
      // below)
      else if ((f = constClassOperator(a.type, o, {constOperandType(b, bo)}, subst, depth)) ||
               (f = constClassOperator(a.type, o, {constOperandType(b, bo)}, subst, depth, true)))
      {
        // The member and the free operators ranked together, as the checker ranks them
        // (freeOperatorBeatsMember): a free one taking the operands strictly better is called.
        const Ty* at = constOperandType(a, ao);
        const Ty* bt = constOperandType(b, bo);
        Subst deduced; // (a friend's class arguments, or a template's own as bindFree deduces them)
        if (FunctionDecl* free = constFreeFunction(opSymbols[uint32_t(o)], {at, bt}, ctx, true, &deduced);
            free && bindFree(free, a, b, ao, bo, deduced) && freeOperatorBeatsMember(free, deduced, f, subst, at, bt))
        {
          ranked = free;
          freeArgs = deduced;
          f = nullptr;
        }
      }
      if (f)
      {
        if (ao == lo && bo == ro)
          verify(o, f, true);
        if (constDefaulted(f))
        {
          if (o == P::EqEq || o == P::NotEq)
          {
            ConstValue x = now(a), y = now(b);
            std::optional<bool> same = constComparedAs(f, subst, x, y, depth) ? constMemberwiseEqual(x, y, ctx, depth + 1) : std::nullopt;
            return same ? std::optional<ConstValue>(boolean(o == P::EqEq ? *same : !*same)) : std::optional<ConstValue>();
          }
          // A defaulted <=> as a value: the member-by-member order as the library's ordering, made by its constructor as
          // codegen makes it (orderingObject). Until 2026-12-15 no constant: `constexpr bool less = (a <=> b) < 0;`.
          std::optional<int> order = o == P::Spaceship ? constMemberwiseOrder(now(a), now(b), ctx, depth + 1) : std::nullopt;
          const Ty* ordering = orderingType();
          if (!order || !ordering || ordering->kind != TyKind::Class)
            return std::optional<ConstValue>();
          return constConstruct(ordering, {ConstValue::integer(*order, types.intType(8))}, false, depth + 1);
        }
        if (!f->templateParams.empty())
        {
          // A member operator template's own parameters, as the other operand's expression deduces them (`d1 < d2` of
          // Duration's `template<class Rep2, class Period2> bool operator<(const Duration<Rep2, Period2>&) const`),
          // bound as the rewritten relation's below binds them: until 2026-12-01 its body was run with them unbound,
          // "cannot evaluate yet". Without the operands' expressions (an evaluation's own comparison) it is not run.
          if (!node || !ao || !bo || !((ao == lo && bo == ro) || (ao == ro && bo == lo)))
            return std::optional<ConstValue>();
          CallExpr call{};
          call.kind = NodeKind::CallExpr;
          call.token = node->token;
          Expr* operand = bo == ro ? node->rhs : node->lhs;
          call.args = Span<Expr*>{&operand, step ? 0u : 1u};
          LocalStack own(f);
          std::vector<uint8_t> categories{bo->category};
          const std::vector<const Ty*> operandTypes{constOperandType(b, bo)};
          if (!constBindTemplate(f, {}, &call, {b}, ctx, depth, subst, own, &categories, &operandTypes))
            return std::optional<ConstValue>();
        }
        std::optional<ConstValue> self = a;
        if (ao && bo)
        {
          std::vector<std::optional<ConstPlace>> places{bo->place};
          std::vector<uint8_t> categories{bo->category};
          if (constChangesCopy(f, ao->category, ao->place))
            return std::optional<ConstValue>();
          return constCallOperator(f, subst, {b}, &self, depth + 1, ao->place ? &*ao->place : nullptr, &places, &categories, result);
        }
        return constCallOn(f, subst, {b}, &self, depth + 1);
      }
    }
    // A free operator, a function template's under what the operands deduce (`Box<int>{1} == Box<int>{1}` for
    // `template<class T> bool operator==(const Box<T>&, const Box<T>&)`; until 2026-11-08 only a function was
    // looked up here, a template's never called but in a rewritten relation); one that does not deduce here, the
    // functions alone as before.
    FunctionDecl* free = chosenFree ? chosen : ranked;
    if (!free)
    {
      // (a hidden friend of a class template's instance with its class's arguments, which recorded() does not give)
      std::vector<const Ty*> operandTypes{constOperandType(a, ao), constOperandType(b, bo)};
      free = constFreeFunction(opSymbols[uint32_t(o)], operandTypes, ctx, true, &freeArgs);
      if (free && !bindFree(free, a, b, ao, bo, freeArgs))
        free = constFreeFunction(opSymbols[uint32_t(o)], operandTypes, ctx, false, &freeArgs);
    }
    if (ao == lo && bo == ro)
      verify(o, free, false);
    if (FunctionDecl* f = free)
    {
      if (ao && bo)
      {
        std::vector<std::optional<ConstPlace>> places{ao->place, bo->place};
        std::vector<uint8_t> categories{ao->category, bo->category};
        return constCallOperator(f, freeArgs, {a, b}, nullptr, depth + 1, nullptr, &places, &categories, result);
      }
      return constCallOn(f, freeArgs, {a, b}, nullptr, depth + 1);
    }
    return std::nullopt; // no such operator
  };
  // `one < 1.5` that the checker rewrote as `(one <=> 1.5) < 0` over the class's own operator<, a
  // better match (Walker::rewrittenBeats): that operator<=>'s ordering against 0, or the
  // reversed `0 < (1.5 <=> one)`'s, never the operator< (it compared 1 with 1 at compile time).
  bool relation = op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq;
  // (the operands the other way round first where the checker chose that: `m < two` as `0 < (two <=> m)`, two's
  // operator<=> taking them better than m's own, Walker::overloadedOperator; `id != n` as `!(n == id)` below)
  int firstOrder = node && node->call == OperatorCall::Rewritten && node->rewrittenReversed ? 1 : 0;
  // A defaulted <=>'s order of the operands: the right one's class's, turned, where the checker chose that or the left one is
  // of no class (`3 < level`).
  auto defaultedOrder = [&]() -> std::optional<int> {
    const bool turned = firstOrder == 1 || !classObject(l);
    std::optional<int> order = turned ? constMemberwiseOrder(now(r), now(l), ctx, depth + 1) : constMemberwiseOrder(now(l), now(r), ctx, depth + 1);
    return order && turned && *order != 2 ? std::optional<int>(-*order) : order;
  };
  if (relation && node && node->call == OperatorCall::Rewritten && !verifyInterpreterDecisions())
  {
    const ConstValue zero = ConstValue::integer(0, types.intType(32));
    for (int reversed = firstOrder; reversed < 2; ++reversed)
    {
      const ConstValue& a = reversed ? r : l;
      const ConstValue& b = reversed ? l : r;
      P mirrored = op == P::Less ? P::Greater : op == P::Greater ? P::Less : op == P::LessEq ? P::GreaterEq : P::LessEq;
      Subst subst;
      bool ofClass = a.isObject() && a.type && types.unqualified(types.stripRef(a.type))->kind == TyKind::Class;
      FunctionDecl* f = ofClass ? constClassOperator(a.type, P::Spaceship, {constOperandType(b, reversed ? lo : ro)}, subst, depth, true) : nullptr;
      // (a template beside a function that ties with it, its constraint not asked here: the function)
      if (!f && ofClass)
        f = constClassOperator(a.type, P::Spaceship, {constOperandType(b, reversed ? lo : ro)}, subst, depth);
      if (Subst freeArgs; constFreeBeatingInherited(P::Spaceship, f, subst, {constOperandType(a, reversed ? ro : lo), constOperandType(b, reversed ? lo : ro)}, ctx, freeArgs))
        f = nullptr;
      if (!f)
      {
        // A free operator<=>, a function template's under what the operands deduce, a friend of a class template's
        // instance under its class's arguments.
        Subst deduced;
        FunctionDecl* free = constFreeFunction(opSymbols[uint32_t(P::Spaceship)], {constOperandType(a, reversed ? ro : lo), constOperandType(b, reversed ? lo : ro)}, ctx, true, &deduced);
        if (!free || constDefaulted(free) || !constDefinition(free))
          continue;
        if (!free->templateParams.empty())
        {
          CallExpr call{};
          call.kind = NodeKind::CallExpr;
          call.token = node->token;
          Expr* operands[2] = {reversed ? node->rhs : node->lhs, reversed ? node->lhs : node->rhs};
          call.args = Span<Expr*>{operands, 2};
          LocalStack own(free);
          std::vector<uint8_t> categories{(reversed ? ro : lo) ? (reversed ? ro : lo)->category : uint8_t(0), (reversed ? lo : ro) ? (reversed ? lo : ro)->category : uint8_t(0)};
          if (!constBindTemplate(free, {}, &call, {a, b}, ctx, depth, deduced, own, &categories))
            return std::nullopt;
        }
        // (the operands as the objects they are, their places and categories, as direct() and the member's branch
        // below pass them: an operator reading their addresses, the stdlib's List and Map reaching their nodes; until
        // 2026-11-08 their values alone, "cannot evaluate")
        const ConstOperand* ao = reversed ? ro : lo;
        const ConstOperand* bo = reversed ? lo : ro;
        std::optional<ConstValue> ordering;
        if (ao && bo)
        {
          std::vector<std::optional<ConstPlace>> places{ao->place, bo->place};
          std::vector<uint8_t> categories{ao->category, bo->category};
          ordering = constCallOn(free, deduced, {a, b}, nullptr, depth + 1, nullptr, &places, &categories);
        }
        else
          ordering = constCallOn(free, deduced, {a, b}, nullptr, depth + 1);
        if (!ordering)
          return std::nullopt;
        return constBinaryValues(reversed ? mirrored : op, *ordering, zero, ctx, depth + 1);
      }
      if (constDefaulted(f) || !constDefinition(f))
        continue;
      if (!f->templateParams.empty())
      {
        CallExpr call{};
        call.kind = NodeKind::CallExpr;
        call.token = node->token;
        Expr* operand = reversed ? node->lhs : node->rhs;
        call.args = Span<Expr*>{&operand, 1};
        LocalStack own(f);
        std::vector<uint8_t> categories{(reversed ? lo : ro) ? (reversed ? lo : ro)->category : uint8_t(0)};
        if (!constBindTemplate(f, {}, &call, {b}, ctx, depth, subst, own, &categories))
          return std::nullopt;
      }
      std::optional<ConstValue> self = a;
      // (the operands' places, as a direct call has them: Optional's slot() reads through `this`)
      const ConstOperand* ao = reversed ? ro : lo;
      const ConstOperand* bo = reversed ? lo : ro;
      std::vector<std::optional<ConstPlace>> places{bo ? bo->place : std::optional<ConstPlace>()};
      std::vector<uint8_t> categories{bo ? bo->category : uint8_t(0)};
      std::optional<ConstValue> ordering = ao && bo ? constCallOn(f, subst, {b}, &self, depth + 1, ao->place ? &*ao->place : nullptr, &places, &categories)
                                                    : constCallOn(f, subst, {b}, &self, depth + 1);
      if (!ordering)
        return std::nullopt;
      return constBinaryValues(reversed ? mirrored : op, *ordering, zero, ctx, depth + 1);
    }
    // (a defaulted <=>: the member-by-member order, as below; never the class's own operator<)
    std::optional<int> order = defaultedOrder();
    if (!order)
      return std::nullopt;
    return boolean(*order != 2 && (op == P::Less ? *order < 0 : op == P::Greater ? *order > 0 : op == P::LessEq ? *order <= 0 : *order >= 0));
  }
  // `0 <=> b` of a class's b that the checker rewrote as `0 <=> (b <=> 0)` (Walker::overloadedOperator): the operator<=> that
  // takes the operands reversed, its order turned (constRewrittenComparison; until 2026-12-13 no constant).
  if (op == P::Spaceship && objects && node && node->call == OperatorCall::Rewritten && node->rewrittenReversed && !verifyInterpreterDecisions())
  {
    std::optional<std::optional<ConstValue>> ordering = direct(P::Spaceship, r, l, ro, lo);
    if (!ordering || !*ordering)
      return std::nullopt;
    return constRewrittenComparison(op, **ordering, true, ctx, depth);
  }
  // (`w != x` rewritten as `!(w == x)` over the class's own operator!=, a template's: the
  // rewritten equality below, never that operator)
  bool rewrittenEquality = (op == P::EqEq || op == P::NotEq) && node && node->call == OperatorCall::Rewritten && !verifyInterpreterDecisions();
  if (!rewrittenEquality && (!step || found))
    if (std::optional<std::optional<ConstValue>> called = direct(op, l, r, lo, ro))
      return *called;
  if (enums)
    return constArith().binary(op, l, r); // (KPP_VERIFY_DECISIONS: no operator function takes them)
  if (logical)
    return truths();
  if (op == P::Comma)
    return r;
  // No operator function, where the checker chose none: C++'s built-in operator on the operands' conversions to scalars
  // ([over.match.oper] 3.3, [over.built]), the types the checker typed it by (Walker::builtinOperand, builtinOperandsOf),
  // each class operand converted by the conversion operator the one rule chooses, as codegen converts it (design.md 24).
  // VerseCompiler's `if constexpr (PostfixToken == SToken(u8","))` of a token converting to u8 was "not a constant
  // expression" until 2026-12-02. A struct's implicit ==, a typed union's comparison and a defaulted <=> (below) are of
  // classes converting to no scalar.
  if (node && node->call == OperatorCall::Builtin && objects && !isAssignmentOperator(op) && op != P::Comma)
    if (const auto [lc, rc] = constBuiltinTypes(op, constOperandType(l, lo), constOperandType(r, ro), depth); lc && rc)
    {
      // (an operand of no class as it is: the operator's own conversions below)
      auto converted = [&](const ConstValue& v, const ConstOperand* o, Expr* e, const Ty* to) {
        return classObject(v) ? constScalarFrom(constOperandObject(v, o, e), types.unqualified(types.stripRef(to)), depth + 1) : std::optional<ConstValue>(v);
      };
      const std::optional<ConstValue> a = converted(l, lo, node->lhs, lc);
      const std::optional<ConstValue> b = a ? converted(r, ro, node->rhs, rc) : std::nullopt;
      return b ? constBinaryValues(op, *a, *b, ctx, depth + 1) : std::nullopt;
    }
  if (op == P::EqEq || op == P::NotEq)
  {
    // `b == a` for `a == b`, `!(a == b)` for `a != b`, memberwise where `<=>` is defaulted.
    for (int reversed = firstOrder; reversed < 2; ++reversed)
    {
      const ConstValue& a = reversed ? r : l;
      const ConstValue& b = reversed ? l : r;
      if (op == P::NotEq || reversed)
        if (std::optional<std::optional<ConstValue>> eq = direct(P::EqEq, a, b, reversed ? ro : lo, reversed ? lo : ro))
        {
          const std::optional<bool> t = !*eq ? std::nullopt : result ? constTruth(constOperandObject(**eq, result), depth + 1) : constTruth(**eq, depth + 1);
          if (result)
            *result = ConstOperand{std::nullopt, 0};
          return t ? std::optional<ConstValue>(boolean(op == P::EqEq ? *t : !*t)) : std::nullopt;
        }
      if (a.isObject() && a.type && types.unqualified(a.type)->kind == TyKind::Class)
      {
        Subst subst;
        FunctionDecl* order = constClassOperator(a.type, P::Spaceship, {constTypeOfValue(b)}, subst, depth);
        const bool implied = constDefaulted(order);
        if (implied || (b.isObject() && b.type && types.unqualified(b.type) == types.unqualified(a.type) && hasImplicitEquality(a.type))) // design.md 31
        {
          ConstValue x = now(a), y = now(b);
          std::optional<bool> same = !implied || constComparedAs(order, subst, x, y, depth) ? constMemberwiseEqual(x, y, ctx, depth + 1) : std::nullopt;
          return same ? std::optional<ConstValue>(boolean(op == P::EqEq ? *same : !*same)) : std::nullopt;
        }
      }
    }
    return std::nullopt;
  }
  if (comparison)
  {
    std::optional<int> order = defaultedOrder(); // a defaulted `<=>`
    if (!order)
      return std::nullopt;
    // (unordered, 2: no relation holds)
    bool c = *order != 2 && (op == P::Less ? *order < 0 : op == P::Greater ? *order > 0 : op == P::LessEq ? *order <= 0 : *order >= 0);
    return boolean(c);
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constSelfPart(FunctionDecl* f, const Subst* subst, const Ty* t) -> std::optional<ConstPath>
{
  if (!f->parent || f->parent->kind != NodeKind::ClassDecl)
    return std::nullopt;
  ConstPath path;
  std::function<bool(const Ty*, int)> toInstance = [&](const Ty* at, int depth) -> bool
  {
    const ConstClassLayout* layout = depth <= maxNestedLevels ? constLayoutOf(at, depth) : nullptr;
    if (!layout)
      return false;
    if (layout->decl == f->parent && std::all_of(layout->subst.pairs.begin(), layout->subst.pairs.end(), [&](const Subst::Pair& own) {
          const Ty* bound = subst ? subst->find(own.param) : nullptr;
          return !bound || bound == own.type;
        }))
      return true;
    for (size_t b = 0; b < layout->bases.size(); ++b)
    {
      path.push_back(b);
      if (toInstance(layout->bases[b], depth + 1))
        return true;
      path.pop_back();
    }
    return false;
  };
  if (toInstance(t, 0) || constBaseDeclaring(t, f->parent, path, 0))
    return path;
  return std::nullopt;
}

auto GlobalScope::Impl::constPointeePlace(const ConstValue& p, int depth) -> std::optional<ConstPlace>
{
  if (!p.isAddress() || !p.target)
    return std::nullopt;
  if (p.target->storage)
    return constStoragePlace(p, "a use of", depth);
  return p.target->decl && p.target->decl->kind == NodeKind::VariableDecl && constAddressDereferenceable(p, depth)
           ? constStaticTargetPlace(*p.target, constPointedType(p, depth), depth) : std::nullopt;
}

auto GlobalScope::Impl::constOverride(FunctionDecl* f, const Subst* subst, const ConstPlace& at, int depth, bool& unknown) -> std::optional<ConstOverride>
{
  unknown = false;
  if (!constCallsVirtual(f, subst) || (f->flags & DF_Destructor) || f->name.empty())
    return std::nullopt;
  const ConstPlace part = constResolve(at);
  bool followed = false;
  ConstPlace place = constDynamicPlace(part, depth, &followed);
  std::optional<ConstValue> object = constRead(place);
  if (!object || !object->isObject() || !object->type || object->type->isBraceList())
    return std::nullopt;
  if (object->basePart && (place.path.empty() || !followed))
  {
    unknown = !constRunsOnUnknown(f, subst);
    return std::nullopt;
  }
  // The steps from the whole object to its part of f's class, each into a base, and the classes they lead through.
  ConstPath steps(part.path.begin() + place.path.size(), part.path.end());
  std::vector<const Ty*> classes{types.unqualified(object->type)};
  auto lead = [&](size_t from)
  {
    for (size_t k = from; k < steps.size(); ++k)
    {
      const ConstClassLayout* layout = constLayoutOf(classes.back(), 0);
      if (!layout || steps[k] >= layout->bases.size())
        return false;
      classes.push_back(types.unqualified(layout->bases[steps[k]]));
    }
    return true;
  };
  if (!lead(0))
    return std::nullopt;
  const size_t given = steps.size();
  if (std::optional<ConstPath> own = constSelfPart(f, subst, classes.back()))
    steps.append(own->begin(), own->end());
  if (steps.empty() || !lead(given))
    return std::nullopt;
  const std::string name = overrideName(f), key = overrideKey(f, classes.back());
  for (size_t k = 0; k < steps.size(); ++k)
  {
    const ConstClassLayout* layout = constLayoutOf(classes[k], 0);
    for (Decl* m : membersRead(layout->decl))
    {
      // (not a member function template of its name and parameters: an instance of it overrides nothing, [temp.mem] 4)
      auto* g = m->kind == NodeKind::FunctionDecl && m->templateParams.empty() ? static_cast<FunctionDecl*>(m) : nullptr;
      if (!g || (g->flags & (DF_Static | DF_Constructor | DF_Destructor)) || g->name.empty() || overrideName(g) != name || overrideKey(g, classes[k]) != key)
        continue;
      place.type = classes[k];
      return ConstOverride{g, layout->subst, std::move(place)};
    }
    place.path.push_back(steps[k]);
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constDyingPlaces() -> std::vector<ConstPlace>&
{
  static thread_local std::vector<ConstPlace> places;
  return places;
}

auto GlobalScope::Impl::constQualifiedCall() -> bool&
{
  static thread_local bool qualified = false;
  return qualified;
}

auto GlobalScope::Impl::constDynamicPlace(const ConstPlace& place, int depth, bool* followed) -> ConstPlace
{
  if (followed)
    *followed = true;
  ConstPlace p = constResolve(place);
  if (p.path.empty() || !p.env || p.index >= p.env->size())
    return p;
  // Which of the path's steps are into a base part: the types along it from the binding's object.
  const ConstBinding& b = p.binding();
  const Ty* t = b.value.isObject() && b.value.type ? b.value.type : b.type;
  const ConstValue* at = &b.value;
  std::vector<bool> intoBase;
  for (size_t k = 0; k < p.path.size() && t; ++k)
  {
    t = types.unqualified(types.stripRef(t));
    at = at && at->isObject() && p.path[k] < at->parts->size() ? &(*at->parts)[p.path[k]] : nullptr;
    if (t->kind == TyKind::Array)
    {
      intoBase.push_back(false);
      t = t->inner;
      continue;
    }
    if (at && (t->kind == TyKind::Lambda || t->kind == TyKind::Pack)) // (a closure's captured copy, a parameter pack's element)
    {
      intoBase.push_back(false);
      t = at->type;
      continue;
    }
    const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth + 1) : nullptr;
    if (!layout)
      break;
    size_t i = p.path[k], nb = layout->bases.size();
    intoBase.push_back(i < nb);
    t = i < nb ? layout->bases[i] : i - nb < layout->fieldTypes.size() ? layout->fieldTypes[i - nb] : nullptr;
  }
  if (intoBase.size() != p.path.size())
  {
    if (followed)
      *followed = false;
    return p; // (a path the layouts do not lead along: as it is)
  }
  auto dying = [&](size_t length) {
    for (const ConstPlace& d : constDyingPlaces())
      if (d.env == p.env && d.index == p.index && d.path.size() == length && std::equal(d.path.begin(), d.path.end(), p.path.begin()))
        return true;
    return false;
  };
  size_t keep = p.path.size();
  while (keep > 0 && intoBase[keep - 1] && !dying(keep))
    --keep;
  p.path.truncate(keep);
  p.bits = 0;
  return p;
}

auto GlobalScope::Impl::constBaseDeclaring(const Ty* t, const Decl* cls, ConstPath& path, int depth) -> const Ty*
{
  const ConstClassLayout* layout = t && depth <= maxNestedLevels ? constLayoutOf(t, depth) : nullptr;
  if (!layout)
    return nullptr;
  if (layout->decl == cls)
    return t;
  for (size_t b = 0; b < layout->bases.size(); ++b)
  {
    path.push_back(b);
    if (const Ty* found = constBaseDeclaring(layout->bases[b], cls, path, depth + 1))
      return found;
    path.pop_back();
  }
  return nullptr;
}

auto GlobalScope::Impl::constValuesMade() -> uint64_t&
{
  static thread_local uint64_t made = 0;
  return made;
}

auto GlobalScope::Impl::constMayMake(size_t n) -> bool
{
  if ((constValuesMade() += n) <= constValueBudget())
    return true;
  if (constWhy().empty())
    constWhy() = constBudgetWhy(constValueBudget(), "values");
  return false;
}

auto GlobalScope::Impl::constInheritsConstructors(const ConstClassLayout& layout) -> bool
{
  // (`using BaseType::TFutureBase;` through an alias too: inheritsConstructors, as chooseConstructor has it)
  for (Decl* m : membersRead(layout.decl))
    if (m->kind == NodeKind::UsingNameDecl && inheritsConstructors(static_cast<UsingNameDecl*>(m), layout.decl))
      return true;
  return false;
}

auto GlobalScope::Impl::constFitBits(ConstValue v, const Ty* fieldType, unsigned bits) -> ConstValue
{
  if (v.kind != ConstValue::Kind::Int || bits == 0 || bits >= 64)
    return v;
  const Ty* t = fieldType ? types.unqualified(types.stripRef(fieldType)) : nullptr;
  std::optional<bool> enumSigned;
  if (t && t->kind == TyKind::Enum && t->decl && t->decl->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(t->decl)->underlying)
  {
    // An enumeration without a fixed underlying type: int on Windows (MSVC sign-extends its
    // fields), elsewhere int only when an enumerator is negative, unsigned otherwise (the Itanium
    // ABI's), as the code generator's loadBitfield reads the field.
    std::optional<std::pair<int64_t, int64_t>> range = enumValueRange(t);
    enumSigned = types.longBits() == 32 || (range && range->first < 0);
  }
  if (t && t->kind == TyKind::Enum)
    t = constArith().underlying ? constArith().underlying(t) : nullptr;
  bool isSigned = enumSigned ? *enumSigned : !t || ((t->kind == TyKind::Int || t->kind == TyKind::Char) && !t->isUnsigned);
  uint64_t mask = (uint64_t(1) << bits) - 1, u = uint64_t(v.i) & mask;
  v.i = isSigned && (u >> (bits - 1)) ? int64_t(u | ~mask) : int64_t(u);
  return v;
}

auto GlobalScope::Impl::constFitBitFields(const ConstClassLayout& layout, std::vector<ConstValue>& parts) -> void
{
  size_t nb = layout.bases.size();
  for (size_t i = 0; i < layout.fields.size() && nb + i < parts.size(); ++i)
    if (layout.fieldBits[i])
      parts[nb + i] = constFitBits(parts[nb + i], layout.fieldTypes[i], layout.fieldBits[i]);
}

// (whoever asks, from how deep: computed as if asked from the top, CachedEvaluation; a layout a deep
// asker computed first failed for every later asker, its members' types past that asker's bounds)
auto GlobalScope::Impl::constLayoutOf(const Ty* t, int /*depth*/) -> const ConstClassLayout*
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Class)
    return nullptr;
  static thread_local KnownConstLayout known[256];
  KnownConstLayout& last = known[(uint64_t(reinterpret_cast<uintptr_t>(t)) >> 4) * 0x9E3779B97F4A7C15ull >> 56];
  const ConstClassLayout* kept = last.type == t && last.number == constLayoutsNumber ? last.layout : nullptr;
  if (!kept && (types.isDependent(t) || mentionsUnknown(t)))
    return nullptr;
  ClassDecl* def = !kept || recordingDependencies ? classDefinition(t) : nullptr; // (what finding it reads is each asker's)
  // An `inline(N)` typed union keeping an alternative on the heap is made at run time (design.md 8.5).
  const bool limited = !kept && def && def->isTypedUnion && def->inlineLimit;
  if (limited && boxesAnyAlternative(t, def) != std::optional<bool>(false))
    return nullptr;
  ConstLayoutShard& shard = constLayoutShardOf(t);
  if (!kept)
  {
    // (its reads replayed after the lock is let go, as memberConstants' are)
    std::shared_lock lock(shard.mutex);
    if (auto it = shard.layouts.find(t); it != shard.layouts.end())
      kept = it->second.get();
    if (kept && !limited)
      last = {constLayoutsNumber, t, kept};
  }
  if (kept)
  {
    replayUses(kept->uses);
    return kept->ok && cachedNestingFits(kept->needed) ? kept : nullptr;
  }
  auto layout = std::make_shared<ConstClassLayout>();
  CollectUses collected;
  CachedEvaluation evaluation;
  if (!evaluation.ok)
    return nullptr;
  Scope* s = classScopeOf(t);
  if (s && s->owner && s->owner->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(s->owner)->isDefinition)
  {
    auto* cls = static_cast<ClassDecl*>(s->owner);
    layout->decl = cls;
    layout->subst = substFor(t);
    const Subst* sp = layout->subst.empty() ? nullptr : &layout->subst;
    layout->ok = true;
    DeclContext dc;
    declContextFor(cls, dc);
    TypeContext bctx{dc.scope, &dc.params, sp, cls->file ? cls->file->tokens : nullptr, cls->file ? cls->file->text : std::string_view()};
    for (const ClassDecl::Base& b : cls->bases)
      for (const Ty* bt : baseInstances(b.type, bctx, 1)) // (a pack of bases: each element)
      {
        bt = bt ? types.unqualified(bt) : nullptr;
        if (!isObjectType(bt) || types.isDependent(bt)) // (a closure: `struct Overload : Ts...`)
          layout->ok = false;
        layout->bases.push_back(bt);
      }
    for (Decl* m : membersRead(cls))
    {
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor))
        layout->constructors.push_back(static_cast<FunctionDecl*>(m));
      if (m->kind == NodeKind::FunctionDecl && (saysVirtual(m) || (m->flags & DF_Pure)))
        layout->declaresVirtual = true;
      if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
      {
        // An anonymous struct or union member: one part, its own class's object.
        const Ty* at = selfType(m);
        if (at && sp)
          at = substitute(at, *sp);
        if (!at || !at->isKnown() || types.isDependent(at))
          layout->ok = false;
        layout->anonymous = true;
        layout->fields.push_back(nullptr);
        layout->fieldTypes.push_back(at);
        layout->fieldBits.push_back(0);
        continue;
      }
      if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef | DF_Friend)) || absentMember(m, layout->subst))
        continue;
      const Ty* ft = declaredTypeOf(m, sp, 1);
      if (!ft || !ft->isKnown() || types.isDependent(ft))
        layout->ok = false;
      uint8_t bits = 0;
      if (Expr* width = static_cast<VariableDecl*>(m)->bitfield)
      {
        std::optional<int64_t> w = constEval(width, bctx, 1);
        if (w && *w >= 0 && *w <= 64)
          bits = uint8_t(*w);
        else
          layout->ok = false;
      }
      layout->fields.push_back(static_cast<VariableDecl*>(m));
      if (Expr* init = static_cast<VariableDecl*>(m)->init)
      {
        const bool bare = cls->file && !cls->file->thisReference; // (C++'s, where a member is named without `this`)
        forEachNode(init, [&](Node* n) { layout->readsItself |= n->kind == NodeKind::ThisExpr || (bare && n->kind == NodeKind::NameExpr); });
      }
      layout->fieldTypes.push_back(ft);
      layout->fieldBits.push_back(bits);
    }
  }
  layout->uses = collected.uses;
  layout->needed = evaluation.needed();
  if (evaluation.tripped())
    return nullptr;
  if (evaluation.cutFromOutside())
  {
    std::lock_guard lock(constLayoutsMutex);
    uncachedConstLayouts.push_back(layout);
    return layout->ok ? layout.get() : nullptr;
  }
  std::unique_lock lock(shard.mutex);
  auto it = shard.layouts.emplace(t, layout).first;
  return it->second->ok ? it->second.get() : nullptr;
}

auto GlobalScope::Impl::constFieldPath(const Ty* t, Decl* field, int depth) -> std::optional<ConstPath>
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || depth > maxNestedLevels)
    return std::nullopt;
  for (size_t i = 0; i < layout->fields.size(); ++i)
    if (layout->fields[i] == field)
      return ConstPath{layout->bases.size() + i};
  for (size_t i = 0; i < layout->fields.size(); ++i)
    if (!layout->fields[i])
      if (std::optional<ConstPath> inner = constFieldPath(layout->fieldTypes[i], field, depth + 1))
      {
        inner->prepend(layout->bases.size() + i); // through the anonymous member
        return inner;
      }
  // (In a base there twice: no one path, as constBasePath.)
  std::optional<ConstPath> found;
  for (size_t b = 0; b < layout->bases.size(); ++b)
    if (std::optional<ConstPath> inner = constFieldPath(layout->bases[b], field, depth + 1))
    {
      if (found)
        return std::nullopt;
      inner->prepend(b);
      found = std::move(inner);
    }
  return found;
}

auto GlobalScope::Impl::constFieldPath(const Ty* t, const ConstTarget& member) -> std::optional<ConstPath>
{
  std::optional<ConstPath> path = member.owner && member.owner->kind == TyKind::Class ? constBasePath(t, member.owner, 0) : std::nullopt;
  std::optional<ConstPath> field = constFieldPath(path ? member.owner : t, member.decl, 0);
  if (path && field)
    field->prepend(path->begin(), path->end());
  return field;
}

auto GlobalScope::Impl::constNamedField(const Ty*& t, Decl* field, ConstPath& through) -> std::optional<ConstPath>
{
  if (std::optional<ConstPath> path = constFieldPath(t, field, 0))
    return path;
  const Ty* in = memberInstance(t, field);
  const std::optional<ConstPath> base = in && in != types.unqualified(t) ? constBasePath(t, in, 0) : std::nullopt;
  if (!base)
    return std::nullopt;
  through.append(base->begin(), base->end());
  t = in;
  return constFieldPath(t, field, 0);
}

auto GlobalScope::Impl::constPart(const ConstValue& v, const ConstPath& path) -> std::optional<ConstValue>
{
  const ConstValue* at = &v;
  const ConstValue* of = nullptr;
  for (size_t index : path)
  {
    if (!at->isObject() || index >= at->parts->size())
      return std::nullopt;
    of = at;
    at = &(*at->parts)[index];
  }
  if (at->isChangeable())
    refuseChangeable("read", at->type);
  if (at->isUnset())
    return std::nullopt;
  if (!of)
    return *at;
  ConstValue part = constCopied(constPartAt(*of, path.back()));
  if (part.basePart && v.target)
  {
    ConstTarget there = *v.target;
    there.path.append(path.begin(), path.end());
    part.target = std::make_shared<const ConstTarget>(std::move(there));
  }
  return part;
}

auto GlobalScope::Impl::constPartAt(const ConstValue& v, size_t index) -> ConstValue
{
  ConstValue part = (*v.parts)[index];
  if (!part.isObject())
    return part;
  part.target = nullptr;
  const ConstClassLayout* layout = constLayoutOf(v.type, 0);
  const size_t bases = layout ? layout->bases.size() : 0;
  if (layout && index >= bases && index - bases < layout->fieldTypes.size() && layout->fieldTypes[index - bases]->isReference())
    return part; // (what a reference member refers to, held as its value)
  part.basePart = index < bases;
  if (part.basePart && v.target)
  {
    ConstTarget at = *v.target;
    at.path.push_back(index);
    part.target = std::make_shared<const ConstTarget>(std::move(at));
  }
  return part;
}

auto GlobalScope::Impl::constSliced(const ConstValue& v, const ConstPath& path) -> std::optional<ConstValue>
{
  std::optional<ConstValue> part = constPart(v, path);
  if (part && part->isObject())
  {
    part->basePart = false;
    part->target = nullptr;
  }
  return part;
}

auto GlobalScope::Impl::constSetPart(ConstValue& v, const ConstPath& path, size_t from, const ConstValue& part) -> bool
{
  if (from == path.size())
  {
    const bool basePart = v.basePart;
    v = part;
    v.basePart = basePart; // (the object written is where it was)
    if (v.isObject())
      v.target = nullptr;
    return true;
  }
  if (!v.isObject() || path[from] >= v.parts->size())
    return false;
  std::vector<ConstValue> copy;
  std::vector<ConstValue>* written = nullptr;
  if (v.parts.use_count() == 1)
    written = const_cast<std::vector<ConstValue>*>(v.parts.get()); // ours alone: nobody else sees it change
  else
  {
    copy = *v.parts;
    written = &copy;
  }
  std::vector<ConstValue>& parts = *written;
  if (!constSetPart(parts[path[from]], path, from + 1, part))
    return false;
  // A union holds one member: writing one ends the others' lifetimes, so reading them is no
  // constant (C++20 [class.union]), never what was there.
  if (const Ty* u = v.type ? v.type : nullptr; u && u->kind == TyKind::Class && u->decl && u->decl->kind == NodeKind::ClassDecl &&
                                                static_cast<ClassDecl*>(u->decl)->keyword == Kw::union_)
    for (size_t i = 0; i < parts.size(); ++i)
      if (i != path[from])
        parts[i] = ConstValue::unset(parts[i].type);
  if (written == &copy)
    v.parts = std::make_shared<const std::vector<ConstValue>>(std::move(copy));
  return true;
}

auto GlobalScope::Impl::constTypeOfValue(const ConstValue& v) -> const Ty*
{
  if (v.type)
    return v.type;
  if (v.isObject())
    return nullptr; // `{}`: a brace list of no type, which decides no overload
  return v.isFloat() ? types.floatType(64) : types.intType(64, false);
}

auto GlobalScope::Impl::literalBytes(LiteralExpr* l, const ParsedFile* in, std::string& bytes) -> bool
{
  const ParsedFile* pf = l->file && l->file->tokens ? l->file : in;
  if (!pf || !pf->tokens)
    return false;
  const auto units = stringLiteralUnits(types, pf->text, *pf->tokens, l->token);
  if (!units || units->unit->bits != 8)
    return false;
  bytes += units->narrow;
  return true;
}

auto GlobalScope::Impl::constString(LiteralExpr* l, const TypeContext& ctx) -> std::optional<ConstValue>
{
  const std::vector<Token>* toks = l->file && l->file->tokens ? l->file->tokens : ctx.tokens ? ctx.tokens : fallbackTokens;
  std::string_view text = l->file && l->file->tokens ? l->file->text : ctx.tokens ? ctx.text : fallbackText;
  const auto units = toks ? stringLiteralUnits(types, text, *toks, l->token, constWhy().empty() ? &constWhy() : nullptr) : std::nullopt;
  if (!units)
    return std::nullopt;
  if (!constMayMake(units->size() + 1))
    return std::nullopt;
  const Ty* ch = units->unit;
  std::vector<ConstValue> chars;
  chars.reserve(units->size() + 1);
  const bool isChar = ch == types.charType(8, false); // (signed; a char8_t is not: until 2026-12-23 `u8"\xC3"[0]` was -61 here)
  for (char c : units->narrow)
    chars.push_back(ConstValue::integer(isChar ? int64_t(static_cast<signed char>(c)) : int64_t(uint8_t(c)), ch));
  for (uint32_t u : units->wide)
    chars.push_back(ConstValue::integer(ch->isUnsigned || ch->bits == 16 ? int64_t(u) : int64_t(int32_t(u)), ch));
  chars.push_back(ConstValue::integer(0, ch));
  // (The type first: an argument moving chars may be evaluated before one reading its size, as
  // clang-cl evaluates them, right to left. Until 2026-11-05 every literal was a `const char[]`
  // on Windows, its length 0: a `const char (&)[4]` parameter took none.)
  const Ty* type = types.array(types.qualified(ch, true, false), uint32_t(chars.size()));
  return ConstValue::object(type, std::move(chars));
}

auto GlobalScope::Impl::constEmpty(const Ty* t, bool zero, int depth, const ConstPlace* target, bool defaulted) -> std::optional<ConstValue>
{
  const bool told = constTakeKeeps();
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || depth > maxNestedLevels)
    return std::nullopt;
  if (t->kind == TyKind::Enum && enumWithConstructors(t))
    return constEnumConstruct(t, {}, depth + 1); // a kpp enum's default constructor makes it (kovarex, 2026-11-11), never the zero
  if (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer || t->kind == TyKind::MemberPointer)
    return zero ? constConverted(ConstValue::integer(0), t) : std::optional<ConstValue>(ConstValue::unset(t));
  if (t->kind == TyKind::Vector)
    return zero ? constVectorFrom(t, {}, depth + 1) : std::optional<ConstValue>(ConstValue::unset(t)); // `__m128{}`: its lanes zero
  // The closure of a lambda that captures nothing, which has a default constructor ([expr.prim.lambda.closure] 15). (Until
  // 2026-12-29 no constant made one from nothing.)
  if (t->kind == TyKind::Lambda)
    return closureWithCaptures(t) ? std::nullopt : std::optional<ConstValue>(ConstValue::object(t, {}));
  if (t->kind == TyKind::Array)
  {
    if (t->count == 0)
      return ConstValue::object(t, {}); // a flexible array member's: no elements, every index past the end
    if (!constMayMake(t->count))
      return std::nullopt;
    const size_t temporaries = constTempCount();
    std::optional<ConstValue> element = constKeeping(told, [&] { return constEmpty(t->inner, zero, depth + 1); });
    if (!element)
      return std::nullopt;
    std::vector<ConstValue> elements(t->count, *element);
    // (one run makes them all, but where an element holds memory of the evaluation or has temporaries that its members refer
    // to, which are each one's own: until 2026-12-23 the elements of `String names[2];` shared one block, "memory freed twice";
    // `Holder list[2]{};` of a `const Text& text = Text(1);`)
    const bool eachOwn = constTempCount() != temporaries || constHeldStorage(*element);
    for (size_t i = 1; eachOwn && i < elements.size(); ++i)
    {
      element = constKeeping(told, [&] { return constEmpty(t->inner, zero, depth + 1); });
      if (!element)
        return std::nullopt;
      elements[i] = *element;
    }
    return ConstValue::object(t, std::move(elements));
  }
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout)
    return std::nullopt;
  // A user-provided default constructor (none visible: no constant): one without parameters, or
  // whose parameters all have default arguments (`Style(const Style* parent = nullptr, int width =
  // 7)`, in the declaration or in the definition after the class), which `T()` and `T x;` run with
  // those arguments, where the members' defaults were taken (a silent wrong answer: width 0, found
  // by thread B); two such are ambiguous, as in C++. Where one has a requires clause, is a template or takes a pack, the one
  // rule chooses among them all (chooseConstructor), a defaulted one's members from their defaults. Until 2026-12-22 a clause
  // was not asked and a template or a pack passed over, silently: `Box<i8> b;` in a constexpr function ran the constructor
  // whose clause Box<i8> does not meet where the other one is `= default`, and `template<typename U = T> constexpr Box() :
  // x(4) {}` gave x its default (Unreal's `constexpr TOptional() requires (!bUsingIntrusiveUnsetState)` beside one that
  // requires it: "which more than one constructor takes without arguments").
  FunctionDecl* defaultConstructor = nullptr;
  int defaultConstructors = 0;
  bool byRule = false;
  for (FunctionDecl* c : layout->constructors)
  {
    if (defaulted || c->builtin)
      continue;
    FunctionDecl* def = constDefinition(c);
    bool takesNone = true, pack = false;
    for (size_t i = 0; i < c->params.size() && takesNone; ++i)
    {
      auto* p = static_cast<ParamDecl*>(c->params[i]);
      pack = pack || p->isPack;
      takesNone = p->isPack || p->defaultValue || (def && i < def->params.size() && static_cast<ParamDecl*>(def->params[i])->defaultValue);
    }
    if (!takesNone)
      continue;
    byRule = byRule || pack || c->requiresClause || !c->templateParams.empty();
    if (c->flags & (DF_Default | DF_Delete))
      continue;
    defaultConstructor = c;
    ++defaultConstructors;
  }
  if (byRule)
  {
    bool ambiguous = false;
    FunctionDecl* chosen = chooseConstructor(t, {}, nullptr, nullptr, false, &ambiguous);
    if (chosen && (chosen->flags & DF_Delete))
      return std::nullopt;
    defaultConstructor = chosen && !(chosen->flags & DF_Default) ? chosen : nullptr;
    defaultConstructors = ambiguous ? 2 : defaultConstructor ? 1 : 0;
  }
  if (defaultConstructors > 1)
  {
    if (constWhy().empty())
      constWhy() = "a default-initialization of " + types.toString(t, &symbols) + ", which more than one constructor takes without arguments";
    return std::nullopt;
  }
  if (defaultConstructor)
    return constRunChosen(defaultConstructor, t, *layout, {}, {}, false, depth, nullptr, target, nullptr);
  std::vector<ConstValue> parts;
  if (!constMayMake(layout->bases.size() + layout->fields.size()))
    return std::nullopt;
  const bool keeps = told && constIsAggregate(t, depth, true); // (any other class's constructor makes its parts)
  if (layout->readsItself)
    return constKeeping(keeps, [&] { return constEmptyInPlace(t, *layout, zero, depth, target); });
  for (const Ty* b : layout->bases)
  {
    std::optional<ConstValue> part = constKeeping(keeps, [&] { return constEmpty(b, zero, depth + 1); });
    if (!part)
      return std::nullopt;
    parts.push_back(*part);
  }
  for (size_t i = 0; i < layout->fields.size(); ++i)
  {
    std::optional<ConstValue> part = constKeeping(keeps, [&] { return constFieldDefault(*layout, i, zero, depth); });
    if (!part)
      return std::nullopt;
    parts.push_back(*part);
  }
  constFitBitFields(*layout, parts);
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::constEmptyInPlace(const Ty* t, const ConstClassLayout& layout, bool zero, int depth, const ConstPlace* target, size_t made,
                                          const std::function<std::optional<ConstValue>(const ConstPlace&)>* make) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  size_t nb = layout.bases.size(), nf = layout.fields.size();
  std::vector<ConstValue> unset;
  for (size_t b = 0; b < nb; ++b)
    unset.push_back(ConstValue::unset(layout.bases[b]));
  for (size_t i = 0; i < nf; ++i)
    unset.push_back(ConstValue::unset(layout.fieldTypes[i]));
  std::vector<ConstBinding> own;
  ConstFrame frame(&own);
  ConstPlace home;
  if (target)
  {
    if (!constWrite(*target, ConstValue::object(t, std::move(unset))))
      return std::nullopt;
    home = constResolve(*target);
  }
  else
  {
    own.push_back(constBinding(constThisSymbol, ConstValue::object(t, std::move(unset)), t));
    own.back().writable = true;
    home = ConstPlace{&own, 0, {}, t};
  }
  bool union_ = layout.decl && layout.decl->keyword == Kw::union_;
  for (size_t k = 0; k < nb + nf; ++k)
  {
    bool base = k < nb;
    if (union_ && !base && !(layout.fields[k - nb] && layout.fields[k - nb]->init))
      continue; // (a union's member without an initializer is none it holds: nothing made, not a String that was never destroyed)
    ConstPlace at = home;
    at.path.push_back(k);
    at.type = base ? layout.bases[k] : layout.fieldTypes[k - nb];
    at.bits = base ? 0 : layout.fieldBits[k - nb];
    // (what an initializer before its turn wrote into a part that nothing initializes stays)
    const bool left = base ? k != made : !(layout.fields[k - nb] && layout.fields[k - nb]->init);
    const ConstValue* now = left ? constHeldAt(at) : nullptr;
    const std::optional<ConstValue> before = now ? std::optional<ConstValue>(*now) : std::nullopt;
    std::optional<ConstValue> part = constKeeping(keeps, [&] {
      return k == made ? (*make)(at) : base ? constEmpty(layout.bases[k], zero, depth + 1, &at) : constFieldDefaultOn(layout, k - nb, zero, home, depth);
    });
    if (part && before)
      part = constKeepWritten(at.type, *part, &*before, depth + 1);
    if (!part || (!(union_ && !(layout.fields[k - nb] && layout.fields[k - nb]->init)) && !constMakeAt(at, *part)))
      return std::nullopt; // (a union's member without an initializer is none it holds)
  }
  std::optional<ConstValue> built = constRead(home);
  if (!built || !built->isObject() || !built->parts || built->parts->size() != nb + nf)
    return std::nullopt;
  std::vector<ConstValue> parts(built->parts->begin(), built->parts->end());
  constFitBitFields(layout, parts);
  ConstValue whole = ConstValue::object(t, std::move(parts));
  if (!target)
    constMadeIn(whole, own.back());
  return whole;
}

auto GlobalScope::Impl::constHeldAt(const ConstPlace& place) -> const ConstValue*
{
  const ConstPlace at = constResolve(place);
  const ConstValue* now = &at.binding().value;
  for (size_t step : at.path)
    now = now && now->isObject() && step < now->parts->size() ? &(*now->parts)[step] : nullptr;
  return now && !now->isUnset() ? now : nullptr;
}

bool GlobalScope::Impl::constWritesDefaultConstructor(const ConstClassLayout& layout)
{
  auto takesNone = [](const FunctionDecl* c)
  { return std::all_of(c->params.begin(), c->params.end(), [](Decl* p) { return static_cast<ParamDecl*>(p)->isPack || static_cast<ParamDecl*>(p)->defaultValue; }); };
  return std::any_of(layout.constructors.begin(), layout.constructors.end(),
                     [&](const FunctionDecl* c) { return !c->builtin && !(c->flags & (DF_Default | DF_Delete)) && takesNone(c); });
}

bool GlobalScope::Impl::constLeftAlone(const Ty* t, int depth)
{
  t = types.unqualified(t);
  while (t->kind == TyKind::Array)
    t = types.unqualified(t->inner);
  if (t->kind != TyKind::Class)
    return !(t->kind == TyKind::Enum && enumWithConstructors(t));
  const ConstClassLayout* layout = depth > maxNestedLevels ? nullptr : constLayoutOf(t, depth);
  return layout && !constWritesDefaultConstructor(*layout) &&
         std::none_of(layout->fields.begin(), layout->fields.end(), [](const VariableDecl* f) { return f && f->init; }) &&
         std::all_of(layout->bases.begin(), layout->bases.end(), [&](const Ty* b) { return constLeftAlone(b, depth + 1); }) &&
         std::all_of(layout->fieldTypes.begin(), layout->fieldTypes.end(), [&](const Ty* f) { return constLeftAlone(f, depth + 1); });
}

auto GlobalScope::Impl::constKeepWritten(const Ty* t, const ConstValue& made, const ConstValue* held, int depth) -> ConstValue
{
  t = types.unqualified(t);
  const ConstClassLayout* layout = t->kind == TyKind::Class && depth <= maxNestedLevels ? constLayoutOf(t, depth) : nullptr;
  const bool union_ = layout && layout->decl && layout->decl->keyword == Kw::union_;
  if (!held || held->isUnset() || (layout && !union_ ? constWritesDefaultConstructor(*layout) : !constLeftAlone(t, depth)))
    return made;
  if (!made.isObject() || union_)
    return *held; // (made: a scalar's, unset or a value-initialization's zero)
  if (!held->isObject() || held->parts->size() != made.parts->size())
    return made;
  std::vector<ConstValue> kept(made.parts->begin(), made.parts->end());
  const size_t nb = layout ? layout->bases.size() : 0;
  for (size_t i = 0; i < kept.size(); ++i)
    if (!layout || i < nb || !(layout->fields[i - nb] && layout->fields[i - nb]->init))
      kept[i] = constKeepWritten(!layout ? t->inner : i < nb ? layout->bases[i] : layout->fieldTypes[i - nb], kept[i], &(*held->parts)[i], depth + 1);
  return ConstValue::object(made.type, std::move(kept));
}

auto GlobalScope::Impl::constFieldNames(const ConstClassLayout& layout, VariableDecl* f) -> LocalStack
{
  LocalStack params = namesAround(f); // (`struct S { i32 at = Actual::stride; };` with the function's `using Actual = T;`)
  for (Decl* p : effectiveParams(layout.decl))
    params.push(static_cast<TemplateParamDecl*>(p)->name, p);
  return params;
}

auto GlobalScope::Impl::constFieldDefault(const ConstClassLayout& layout, size_t i, bool zero, int depth) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  VariableDecl* f = layout.fields[i];
  if (constHoldsAlternative(layout, i))
    return constFirstAlternative(layout, i, zero, depth);
  if (!f || !f->init)
    return constKeeping(keeps, [&] { return constEmpty(layout.fieldTypes[i], zero, depth + 1); });
  // (what is made of it holds what it gives, though its own walk names nothing of it: `Entry ENTRY;` with `i32 size = i32(Kind::Last);`
  // in Entry. Until 2026-12-23 it kept the value it had after an edit of Kind in another file, SILENT: spec
  // kpp/server_object_made_by_its_members_default_initializers_follows_what_they_read)
  readInitializer(f);
  LocalStack params = constFieldNames(layout, f);
  TypeContext fctx{layout.decl->ownScope ? layout.decl->ownScope : lexicalScopeOf(f), &params, layout.subst.empty() ? nullptr : &layout.subst,
                   f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view()};
  // In a run, what the initializer makes are objects of the run, which a reference member refers to: until 2026-12-23
  // `const Text& text = Text(1);` kept a copy, whose destructor never ran, silently.
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  if (constTempsOfRun())
    fctx.env = &env;
  readInstanceInitializer(f, &layout.subst);
  Expr* init = constInitializerOf(f, layout.subst.empty() ? nullptr : &layout.subst);
  return constKeeping(keeps, [&] { return constMemberFrom(layout.fieldTypes[i], init, fctx, depth + 1, !f->bracedInit); });
}

auto GlobalScope::Impl::constHoldsAlternative(const ConstClassLayout& layout, size_t i) -> bool
{
  const ClassDecl* def = layout.decl;
  if (!def || !def->isTypedUnion || !layout.fieldTypes[i])
    return false;
  return layout.fields[i] ? layout.fields[i] == def->tagField : !def->alternatives.empty() && layout.fieldTypes[i]->decl == def->alternatives[0]->parent;
}

auto GlobalScope::Impl::constFirstAlternative(const ConstClassLayout& layout, size_t i, bool zero, int depth) -> std::optional<ConstValue>
{
  const Ty* t = layout.fieldTypes[i];
  if (layout.fields[i])
    return constArith().convert(ConstValue::integer(0), types.unqualified(t));
  const ConstClassLayout* storage = constLayoutOf(t, depth + 1);
  if (!storage || layout.decl->alternatives.empty())
    return std::nullopt;
  std::vector<ConstValue> held;
  for (size_t k = 0; k < storage->fields.size(); ++k)
  {
    const Ty* type = storage->fieldTypes[k];
    if (storage->fields[k] != layout.decl->alternatives[0])
    {
      held.push_back(ConstValue::unset(type));
      continue;
    }
    // (one kept on the heap: at run time, as constTypedUnion)
    const Subst* subst = layout.subst.empty() ? nullptr : &layout.subst;
    const bool boxed = layout.decl->inlineLimit && constBoxedAlternative(layout.decl, type, subst, depth + 1) != std::optional<bool>(false);
    std::optional<ConstValue> first = boxed ? std::nullopt : constEmpty(type, zero, depth + 1);
    if (!first)
      return std::nullopt;
    held.push_back(std::move(*first));
  }
  return ConstValue::object(t, std::move(held));
}

auto GlobalScope::Impl::constFieldDefaultOn(const ConstClassLayout& layout, size_t i, bool zero, const ConstPlace& self, int depth) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  VariableDecl* f = layout.fields[i];
  if (constHoldsAlternative(layout, i))
    return constFirstAlternative(layout, i, zero, depth);
  // (a member of a class is made where it stands: what its constructor points at in it is there)
  ConstPlace at = self;
  at.path.push_back(layout.bases.size() + i);
  at.type = layout.fieldTypes[i];
  at.bits = layout.fieldBits[i];
  const ConstPlace* const target = types.unqualified(at.type)->kind == TyKind::Class ? &at : nullptr;
  if (!f || !f->init)
    return constKeeping(keeps, [&] { return constEmpty(layout.fieldTypes[i], zero, depth + 1, target); });
  readInitializer(f); // (as constFieldDefault)
  LocalStack params = constFieldNames(layout, f);
  std::vector<ConstBinding> env;
  ConstBinding alias{constThisSymbol, ConstValue::unset(self.type)};
  alias.type = self.type;
  alias.aliasEnv = self.env;
  alias.aliasIndex = self.index;
  alias.aliasPath = self.path;
  env.push_back(std::move(alias));
  ConstFrame frame(&env);
  TypeContext fctx{layout.decl->ownScope ? layout.decl->ownScope : lexicalScopeOf(f), &params, layout.subst.empty() ? nullptr : &layout.subst,
                   f->file ? f->file->tokens : nullptr, f->file ? f->file->text : std::string_view()};
  fctx.env = &env;
  readInstanceInitializer(f, &layout.subst);
  Expr* init = constInitializerOf(f, layout.subst.empty() ? nullptr : &layout.subst);
  return constKeeping(keeps, [&] { return constMemberFrom(layout.fieldTypes[i], init, fctx, depth + 1, !f->bracedInit, target); });
}

auto GlobalScope::Impl::constAnswer(ConstAnswers& of, const Ty* t, const std::function<std::optional<bool>()>& compute) -> bool
{
  static thread_local KnownConstAnswer known[256];
  const uint64_t hash = ((uint64_t(reinterpret_cast<uintptr_t>(t)) >> 4) + (uint64_t(reinterpret_cast<uintptr_t>(&of)) >> 4)) * 0x9E3779B97F4A7C15ull;
  KnownConstAnswer& last = known[hash >> 56];
  const ConstAnswer* answer = last.type == t && last.of == &of && last.number == constLayoutsNumber ? last.answer : nullptr;
  ConstAnswerShard& shard = of.shards[(hash >> 52) % std::size(of.shards)];
  if (!answer)
  {
    std::shared_lock lock(shard.mutex);
    if (auto it = shard.answers.find(t); it != shard.answers.end())
      answer = &it->second;
  }
  if (answer)
  {
    last = {constLayoutsNumber, &of, t, answer};
    replayUses(answer->uses);
    return !cachedNestingFits(answer->needed) || answer->value;
  }
  CollectUses collected;
  CachedEvaluation evaluation;
  const std::optional<bool> value = evaluation.ok ? compute() : std::nullopt;
  if (!value || evaluation.tripped())
    return true;
  if (!evaluation.cutFromOutside())
  {
    std::unique_lock lock(shard.mutex);
    shard.answers.try_emplace(t, ConstAnswer{*value, evaluation.needed(), collected.uses});
  }
  return *value;
}

auto GlobalScope::Impl::constCopyRunsCode(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  while (t && t->kind == TyKind::Array)
    t = t->inner ? types.unqualified(t->inner) : nullptr;
  if (!t || (t->kind != TyKind::Class && t->kind != TyKind::Lambda) || !t->isKnown() || types.isDependent(t))
    return false;
  return constAnswer(copyRunsCode, t, [&]() -> std::optional<bool>
  {
    if (t->kind == TyKind::Lambda)
    {
      // (a closure: its implicit constructors, which copy or move what it holds by value; where that is not known here, the
      // parts of the value itself tell, constCopyClosure)
      std::optional<std::vector<ClosureSlot>> slots = closureSlots(t);
      if (!slots)
        return std::nullopt;
      return std::any_of(slots->begin(), slots->end(), [&](const ClosureSlot& s) { return !s.byRef && constCopyRunsCode(s.type); });
    }
    std::optional<bool> copy = constructibleFromSelf(t, false, TraitForm::Trivially);
    std::optional<bool> move = constructibleFromSelf(t, true, TraitForm::Trivially);
    if ((copy && !*copy) || (move && !*move))
      return true;
    // (`T(T&)` beside a `T(const T&) = default`, and a `T(const T&&)`: neither question above is about them)
    if (ClassDecl* def = classDefinition(t))
      if (const SpecialMembers special = specialMembersOf(def, t); special.copyCtorNonConst || special.moveCtorConst)
        return true;
    if (!constHasConstructorTemplate(t))
      return false;
    const Ty* constant = types.qualified(t, true, false);
    const Ty* forms[] = {types.lref(constant), types.lref(t), types.rref(t), types.rref(constant)};
    return std::any_of(std::begin(forms), std::end(forms), [&](const Ty* given) { return objectFrom(t, given, false).by != GlobalScope::ObjectFrom::By::Object; });
  });
}

auto GlobalScope::Impl::constHasConstructorTemplate(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
    return false;
  return constAnswer(hasConstructorTemplate, t, [&]() -> std::optional<bool>
  {
    ClassDecl* def = classDefinition(t);
    if (!def || def->isTypedUnion)
      return false;
    for (Decl* m : membersRead(def))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Constructor) && !static_cast<FunctionDecl*>(m)->templateParams.empty())
        return true;
    return false;
  });
}

auto GlobalScope::Impl::constHoldsMutable(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  while (t && t->kind == TyKind::Array)
    t = t->inner ? types.unqualified(t->inner) : nullptr;
  if (!t || (t->kind != TyKind::Class && t->kind != TyKind::Lambda) || t->isBraceList() || !t->isKnown() || types.isDependent(t))
    return false;
  return constAnswer(holdsMutable, t, [&]() -> std::optional<bool>
  {
    if (t->kind == TyKind::Lambda)
    {
      std::optional<std::vector<ClosureSlot>> slots = closureSlots(t);
      if (!slots)
        return std::nullopt;
      auto holds = [&](const ClosureSlot& slot) { return !slot.byRef && constHoldsMutable(slot.type); };
      return std::any_of(slots->begin(), slots->end(), holds);
    }
    const ConstClassLayout* layout = constLayoutOf(t, 0);
    if (!layout)
      return std::nullopt;
    // (an object that a reference member refers to may be another t: the value tells)
    auto mayHold = [&](const Ty* part)
    { return part->isReference() ? !types.unqualified(types.stripRef(part))->isScalar() : constHoldsMutable(part); };
    auto isMutable = [](const VariableDecl* field) { return field && (field->flags & DF_Mutable); };
    return std::any_of(layout->fields.begin(), layout->fields.end(), isMutable) ||
           std::any_of(layout->fieldTypes.begin(), layout->fieldTypes.end(), isVolatileObject) ||
           std::any_of(layout->fieldTypes.begin(), layout->fieldTypes.end(), mayHold) ||
           std::any_of(layout->bases.begin(), layout->bases.end(), mayHold);
  });
}

auto GlobalScope::Impl::constPartsOf(const Ty* t, size_t count, int depth) -> std::vector<ConstPartOf>
{
  std::vector<ConstPartOf> parts(count);
  t = types.unqualified(types.stripRef(t));
  if (t->kind == TyKind::Lambda)
  {
    if (std::optional<std::vector<ClosureSlot>> slots = closureSlots(t))
      for (size_t i = 0; i < count && i < slots->size(); ++i)
        parts[i].refers = (*slots)[i].byRef;
    return parts;
  }
  const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth) : nullptr;
  if (!layout)
    return parts;
  for (size_t i = 0, at = layout->bases.size(); i < layout->fields.size() && at < count; ++i, ++at)
  {
    const VariableDecl* field = layout->fields[i];
    const Ty* type = layout->fieldTypes[i];
    parts[at].changes = (field && (field->flags & DF_Mutable)) || isVolatileObject(type) ? type : nullptr;
    parts[at].refers = type->isReference();
  }
  return parts;
}

// Until 2026-12-29 a mutable member of a const object was the constant it had been initialized with, silently: after
// `shared.count = 16;` of a `const Counted shared;` a function's `static const i32 number = shared.count;` was made 5.
auto GlobalScope::Impl::constAsRead(const ConstValue& v, int depth) -> ConstValue
{
  if (!v.isObject() || !v.parts || depth > maxNestedLevels || !constHoldsMutable(v.type))
    return v;
  const std::vector<ConstPartOf> of = constPartsOf(v.type, v.parts->size(), depth);
  std::vector<ConstValue> parts;
  parts.reserve(v.parts->size());
  for (size_t i = 0; i < v.parts->size(); ++i)
    parts.push_back(of[i].changes ? ConstValue::changeable(of[i].changes) : constAsRead((*v.parts)[i], depth + 1));
  ConstValue read = v;
  read.parts = std::make_shared<const std::vector<ConstValue>>(std::move(parts));
  return read;
}

auto GlobalScope::Impl::asRead(std::optional<ConstValue> v, bool reference, int depth) -> std::optional<ConstValue>
{
  if (!v || !v->isObject())
    return v;
  if (!reference && constChangeablePart(*v))
    return std::nullopt;
  return constAsRead(*v, depth);
}

auto GlobalScope::Impl::constChangeablePart(const ConstValue& v, int depth) -> const ConstValue*
{
  if (v.isChangeable())
    return &v;
  if (!v.isObject() || !v.parts || depth > maxNestedLevels || !constHoldsMutable(v.type))
    return nullptr;
  const std::vector<ConstPartOf> of = constPartsOf(v.type, v.parts->size(), depth);
  for (size_t i = 0; i < v.parts->size(); ++i)
    if (const ConstValue* changes = of[i].refers ? nullptr : constChangeablePart((*v.parts)[i], depth + 1))
      return changes;
  return nullptr;
}

auto GlobalScope::Impl::withoutChangeable(std::optional<ConstValue> value) -> std::optional<ConstValue>
{
  const ConstValue* changes = value ? constChangeablePart(*value) : nullptr;
  if (!changes)
    return value;
  refuseChangeable("copy", changes->type);
  return std::nullopt;
}

auto GlobalScope::Impl::refuseChangeable(const char* use, const Ty* type) -> void
{
  if (!constWhy().empty())
    return;
  const bool isVolatile = type && isVolatileObject(type);
  constWhy() = std::string("a ") + use + " of a " +
               (isVolatile ? "volatile object, which is made where the program runs ([expr.const] 5.9)"
                           : "mutable member, which the program may have written since its object was made ([expr.const] 5.9)");
}

auto GlobalScope::Impl::constObjectClass(const ConstValue& v) -> const Ty*
{
  const Ty* t = v.isObject() && v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
  return isObjectType(t) ? t : nullptr;
}

auto GlobalScope::Impl::constGivenType(Expr* e) -> const Ty*
{
  const bool typed = e && e->ty && e->ty->isKnown() && !types.isDependent(e->ty) && !mentionsUnknown(e->ty) && !constIsExpansion(e);
  return typed ? argumentType(e, e->ty, types) : nullptr;
}

auto GlobalScope::Impl::constGivenTypes(const ConstObject& o) -> std::pair<const Ty*, const Ty*>
{
  const Ty* own = constObjectClass(o.value);
  auto given = [&](bool constant)
  {
    const Ty* object = types.qualified(own, constant, false);
    return !o.category || *o.category == 0 ? object : *o.category == 2 ? types.rref(object) : types.lref(object);
  };
  if (const Ty* written = o.type ? types.unqualified(types.stripRef(o.type)) : nullptr; written && (written == own || constSameLambda(written, own)))
  {
    const uint8_t category = o.type->kind == TyKind::LRef ? 1 : o.type->kind == TyKind::RRef ? 2 : 0;
    return {!o.category || *o.category == category ? o.type : given(types.stripRef(o.type)->isConst), nullptr};
  }
  if (o.at || !o.category || *o.category == 0)
    return {given(o.at && o.at->isConstant()), nullptr};
  return {given(true), given(false)};
}

auto GlobalScope::Impl::constObjectFrom(const Ty* t, ConstObject& o, bool copyInit) -> std::optional<GlobalScope::ObjectFrom>
{
  auto choose = [&](const Ty* given) { return t->isReference() ? referenceFrom(t, given, !copyInit) : objectFrom(t, given, copyInit); };
  const auto [given, other] = constGivenTypes(o);
  const GlobalScope::ObjectFrom from = choose(given);
  if (!other)
  {
    o.type = given;
    return from;
  }
  const GlobalScope::ObjectFrom second = choose(other);
  if (from.by == second.by && from.function == second.function && from.in == second.in && (!from.function || from.function->templateParams.empty()))
    return from;
  if (constWhy().empty())
    constWhy() = "what makes a " + types.toString(types.unqualified(types.stripRef(t)), &symbols) + " of a " + types.toString(constObjectClass(o.value), &symbols) +
                 " that the evaluator does not know to be const or not";
  return std::nullopt;
}

auto GlobalScope::Impl::constMakeFrom(const Ty* t, const ConstObject& o, bool copyInit, int depth, const ConstPlace* target)
  -> std::optional<std::optional<ConstValue>>
{
  using Made = std::optional<std::optional<ConstValue>>;
  t = types.unqualified(types.stripRef(t));
  const Ty* own = constObjectClass(o.value);
  if (!own || !isObjectType(t))
    return std::nullopt;
  if (constSameLambda(own, t))
    t = own;
  if (own == t && o.category == 0)
  {
    if (o.at)
      o.at->binding().owns = false; // (a temporary already, a const one's in constArguments: it is the object made now)
    return Made(o.value);
  }
  if (own == t && !(constHasConstructorTemplate(t) && constCopyRunsCode(t)))
    return Made(constCopyObject(t, o, depth, target));
  if (own->kind == TyKind::Class && t->kind == TyKind::Lambda && constBasePath(own, t, depth + 1))
    return Made(constCopyObject(t, o, depth, target)); // (the closure that its class derives from)
  if (own->kind != TyKind::Class || t->kind != TyKind::Class)
    return std::nullopt;
  if (depth > maxNestedLevels)
    return Made(std::optional<ConstValue>());
  ConstObject given = o;
  const std::optional<GlobalScope::ObjectFrom> from = constObjectFrom(t, given, copyInit);
  if (from && from->by == GlobalScope::ObjectFrom::By::Nothing)
  {
    // A typed union of it: the alternative of its class, copied or moved (`U u = std::move(text);`, design.md 8.5).
    size_t found = 0;
    if (const std::optional<ConstUnion> u = o.category ? constUnion(t, depth) : std::nullopt)
      constAlternativeFor(*u, own, found);
    if (!found)
      return std::nullopt;
    const std::vector<std::optional<ConstPlace>> places{o.at};
    const std::vector<uint8_t> categories{*o.category};
    return Made(constConstruct(t, {o.value}, copyInit, depth + 1, nullptr, target, &places, &categories));
  }
  return Made(from ? constMadeBy(t, given, *from, copyInit, depth, target) : std::nullopt);
}

auto GlobalScope::Impl::constMadeBy(const Ty* t, const ConstObject& o, const GlobalScope::ObjectFrom& from, bool copyInit, int depth, const ConstPlace* target)
  -> std::optional<ConstValue>
{
  switch (from.by)
  {
    case GlobalScope::ObjectFrom::By::Nothing:
    case GlobalScope::ObjectFrom::By::Ambiguous: return std::nullopt; // (an error of the checker's or of code generation)
    case GlobalScope::ObjectFrom::By::Object: return constCopyObject(t, o, depth + 1, target);
    case GlobalScope::ObjectFrom::By::Constructor: return constRunTaking(t, o, from, depth + 1, target);
    case GlobalScope::ObjectFrom::By::Conversion: break;
  }
  const std::optional<ConstObject> given = depth <= maxNestedLevels ? constRunConversion(o, from, depth + 1) : std::nullopt;
  const Ty* own = given ? constObjectClass(given->value) : nullptr;
  if (!own || (own == t && given->category == 0))
    return own ? std::optional<ConstValue>(given->value) : std::nullopt;
  return constMadeBy(t, *given, conversionResultFrom(t, from.result, copyInit), false, depth + 1, target);
}

auto GlobalScope::Impl::constCopyObject(const Ty* t, const ConstObject& o, int depth, const ConstPlace* target) -> std::optional<ConstValue>
{
  const Ty* own = constObjectClass(o.value);
  const std::optional<ConstPath> base = own == t ? ConstPath{} : constBasePath(own, t, depth + 1);
  if (!base)
    return std::nullopt;
  std::optional<ConstPlace> at = o.at;
  if (!at && own != t && o.category == 0 && constDestroyRunsCode(own))
    at = constMaterialize(o.value, own); // (`B b = makeD();`: the D ends with the full expression)
  if (!constCopyRunsCode(t))
    return constSliced(o.category == 0 ? o.value : constCopied(o.value), *base);
  const std::optional<ConstValue> part = constPart(o.value, *base);
  if (!part || !o.category || (*o.category == 2 && !at))
    return std::nullopt; // (whether it is copied or moved is not known; its move would leave the object it names as it was)
  if (at && !base->empty())
  {
    at->path.append(base->begin(), base->end());
    at->type = t;
    at->bits = 0;
  }
  const auto [type, other] = constGivenTypes(o);
  const GlobalScope::Given given = GlobalScope::givenAs(type);
  if (other)
    if (const GlobalScope::ObjectCopy one = objectCopy(t, given), two = objectCopy(t, GlobalScope::givenAs(other)); one.by != two.by || one.constructor != two.constructor)
      return std::nullopt;
  return constCopyGiven(t, *part, at, given, depth + 1, target);
}

auto GlobalScope::Impl::constRunTaking(const Ty* t, const ConstObject& o, const GlobalScope::ObjectFrom& from, int depth, const ConstPlace* target)
  -> std::optional<ConstValue>
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || !from.function || (from.function->flags & DF_Delete))
    return std::nullopt; // (a deleted one: an error of code generation)
  const std::vector<ConstValue> args{o.value};
  const std::vector<const Ty*> argTypes{constGivenTypes(o).first};
  const std::vector<std::optional<ConstPlace>> places{o.at};
  const std::vector<uint8_t> categories{o.category.value_or(0)};
  const std::vector<uint8_t>* known = o.category ? &categories : nullptr;
  return from.in ? constRunInherited(from.function, from.in, t, args, argTypes, depth, &places, known, target)
                 : constRunChosen(from.function, t, *layout, args, argTypes, false, depth, &places, target, known);
}

auto GlobalScope::Impl::constRunInherited(FunctionDecl* ctor, const Ty* in, const Ty* t, const std::vector<ConstValue>& args, const std::vector<const Ty*>& argTypes,
                                          int depth, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* target)
  -> std::optional<ConstValue>
{
  return constInherited(t, in, depth, target, [&](const ConstClassLayout& layout, const ConstPlace* at)
                        { return constRunChosen(ctor, in, layout, args, argTypes, false, depth, places, at, categories); });
}

auto GlobalScope::Impl::constInherited(const Ty* t, const Ty* in, int depth, const ConstPlace* target,
                                       const std::function<std::optional<ConstValue>(const ConstClassLayout&, const ConstPlace*)>& make) -> std::optional<ConstValue>
{
  const ConstClassLayout* layout = depth <= maxNestedLevels ? constLayoutOf(t, depth) : nullptr;
  if (!layout || !constMayMake(layout->bases.size() + layout->fields.size()))
    return std::nullopt;
  if (t == in)
    return make(*layout, target);
  const Ty* named = inheritingBase(t, in);
  for (size_t b = 0; named && b < layout->bases.size(); ++b)
    if (const Ty* base = layout->bases[b] ? types.unqualified(layout->bases[b]) : nullptr; base == named)
    {
      const std::function<std::optional<ConstValue>(const ConstPlace&)> part = [&](const ConstPlace& at) { return constInherited(base, in, depth + 1, &at, make); };
      return constEmptyInPlace(t, *layout, false, depth, target, b, &part);
    }
  return std::nullopt;
}

auto GlobalScope::Impl::constRunConversion(const ConstObject& o, const GlobalScope::ObjectFrom& from, int depth) -> std::optional<ConstObject>
{
  FunctionDecl* f = from.function;
  const Ty* own = constObjectClass(o.value);
  const bool refers = from.result && from.result->isReference();
  std::optional<ConstPlace> at = o.at ? o.at : constReferredPlace(o.value, depth);
  if (!at && o.category == 0)
    at = constMaterialize(o.value, own); // (`Text t = wrapper();`: the wrapper ends with the full expression)
  // (one that may change the object, run on a copy of it: the object would stay as it was)
  if (!f || !constDefinition(f) || (!at && o.category != 0 && !(f->flags & DF_Const)))
  {
    if (constWhy().empty())
      constWhy() = "a conversion of " + types.toString(own, &symbols) + " to " + types.toString(types.unqualified(types.stripRef(from.result)), &symbols) +
                   " by no conversion operator the evaluator can run";
    return std::nullopt;
  }
  const Subst args = toSubst(from.args);
  ConstObject given{ConstValue{}, uint8_t(!refers ? 0 : from.result->kind == TyKind::RRef ? 2 : 1), std::nullopt, from.result};
  std::optional<ConstValue> value;
  if (refers && at)
  {
    given.at = constCallPlace(f, args, {}, *at, depth + 1, nullptr, nullptr, &value);
    if (given.at)
      value = constRead(*given.at);
  }
  else
  {
    std::optional<ConstValue> self = o.value;
    value = constCallOn(f, args, {}, &self, depth + 1, at ? &*at : nullptr);
  }
  if (!value)
    return std::nullopt;
  if (refers && !given.at)
    given.at = constReferredPlace(*value, depth);
  given.value = std::move(*value);
  return given;
}

auto GlobalScope::Impl::constBoundFrom(const Ty* reference, const ConstObject& o, bool direct, int depth) -> std::optional<ConstBound>
{
  const Ty* t = types.unqualified(reference->inner);
  ConstObject given = o;
  const std::optional<GlobalScope::ObjectFrom> from = depth <= maxNestedLevels ? constObjectFrom(reference, given, !direct) : std::nullopt;
  if (from && from->by == GlobalScope::ObjectFrom::By::Nothing)
    return std::nullopt;
  ConstBound bound;
  if (from && from->by == GlobalScope::ObjectFrom::By::Constructor)
    bound.made = constRunTaking(t, given, *from, depth + 1);
  if (!from || from->by != GlobalScope::ObjectFrom::By::Conversion)
    return bound;
  std::optional<ConstObject> object = constRunConversion(given, *from, depth + 1);
  if (object && t->kind != TyKind::Class)
  {
    if (!GlobalScope::refersTo(reference, from->result, types))
      bound.made = constAsDeclared(object->value, t);
    else if ((bound.place = object->at))
      bound.place->readOnly = bound.place->readOnly || reference->inner->isConst;
    return bound;
  }
  const Ty* own = object ? constObjectClass(object->value) : nullptr;
  const std::optional<ConstPath> base = !own ? std::nullopt : own == t ? ConstPath{} : constBasePath(own, t, depth + 1);
  if (!base)
    return bound;
  if (object->category == 0 && own == t)
  {
    bound.made = std::move(object->value);
    return bound;
  }
  if (object->category == 0)
  {
    object->at = constMaterialize(object->value, own);
    bound.temporary = true;
  }
  bound.place = object->at;
  if (!bound.place)
    return bound;
  if (!base->empty())
  {
    bound.place->path.append(base->begin(), base->end());
    bound.place->type = t;
    bound.place->bits = 0;
  }
  bound.place->readOnly = bound.place->readOnly || reference->inner->isConst;
  return bound;
}

auto GlobalScope::Impl::constOtherClass(const Ty* have, const Ty* want) -> bool
{
  have = have ? types.unqualified(types.stripRef(have)) : nullptr;
  want = want ? types.unqualified(types.stripRef(want)) : nullptr;
  auto known = [&](const Ty* t) { return t && t->isKnown() && !t->isBraceList() && !types.isDependent(t) && !mentionsUnknown(t); };
  if (!known(have) || !known(want) || have->kind != TyKind::Class || want->kind == TyKind::Lambda || want->kind == TyKind::Void)
    return false;
  if (want->kind == TyKind::Class)
    return have != want && !constBasePath(have, want, 0) && !constBasePath(want, have, 0);
  // (an enumeration's own constructor may take the object)
  bool ambiguous = false;
  return !enumWithConstructors(want) || chooseConversion(have, want, GlobalScope::ConversionKind::ToType, true, nullptr, nullptr, false, &ambiguous) || ambiguous;
}

auto GlobalScope::Impl::constBoundOrMade(const Ty* reference, const ConstObject& o, bool direct, int depth) -> ConstBound
{
  if (std::optional<ConstBound> bound = constBoundFrom(reference, o, direct, depth + 1))
    return *bound;
  // (nothing converts it: the alternative of a typed union)
  ConstBound bound;
  if (o.category && types.unqualified(reference->inner)->kind == TyKind::Class && (reference->kind == TyKind::RRef || reference->inner->isConst))
  {
    const std::vector<std::optional<ConstPlace>> places{o.at};
    const std::vector<uint8_t> categories{*o.category};
    bound.made = constConstruct(types.unqualified(reference->inner), {o.value}, true, depth + 1, nullptr, nullptr, &places, &categories);
  }
  return bound;
}

auto GlobalScope::Impl::constScalarFor(const ConstPlace& at, const Ty* reference, int depth) -> std::optional<std::optional<ConstValue>>
{
  const Ty* referenced = types.stripRef(reference);
  const Ty* want = types.unqualified(referenced);
  const Ty* have = at.type ? types.unqualified(types.stripRef(at.type)) : nullptr;
  if (!at.givesValue() && !(have && have->isScalar() && want->isScalar() && !types.referenceCompatible(have, referenced)))
    return std::nullopt;
  const bool binds = at.givesValue() ? constBindsBitField(reference) : reference->kind == TyKind::RRef || referenced->isConst;
  if (!binds && constWhy().empty())
    constWhy() = "a reference of type " + types.toString(reference, &symbols) + " given an object of type " + types.toString(have, &symbols) +
                 ": a non-const lvalue reference binds no temporary";
  const std::optional<ConstValue> value = binds ? constRead(at) : std::nullopt;
  return std::optional<std::optional<ConstValue>>(value ? constConvertTo(value, want, depth + 1) : std::nullopt);
}

auto GlobalScope::Impl::constBoundOf(Expr* x, const Ty* reference, bool direct, const TypeContext& ctx, int depth, bool& other) -> std::optional<ConstBound>
{
  other = false;
  const Ty* want = x && x->kind != NodeKind::BraceInitExpr && reference && reference->isReference() && reference->inner ? types.unqualified(reference->inner) : nullptr;
  if (!want)
    return std::nullopt;
  const Ty* have = constGivenType(x);
  if (!have && constPure(x)) // (of a template's own code: the object's type is this instance's)
    if (const std::optional<ConstPlace> at = constPlaceOf(x, ctx, depth + 1))
      have = at->type;
  other = constOtherClass(have, want);
  if (!other)
    return std::nullopt;
  bool ran = false;
  const std::optional<ConstObject> given = constGivenObject(x, ctx, depth, ran);
  return given && given->category ? std::optional<ConstBound>(constBoundOrMade(reference, *given, direct, depth)) : std::nullopt;
}

auto GlobalScope::Impl::constBoundAt(const ConstPlace& at, Expr* x, const Ty* reference, bool direct, int depth) -> std::optional<ConstBound>
{
  if (!at.type || !reference || !reference->isReference() || !constOtherClass(at.type, reference->inner))
    return std::nullopt;
  Expr* source = nullptr;
  const std::optional<ConstValue> object = constPartOrUnset(at);
  return object && constObjectClass(*object) ? constBoundOrMade(reference, ConstObject{*object, constCategory(x, source), at}, direct, depth) : ConstBound{};
}

auto GlobalScope::Impl::constIntrinsicCall(CallExpr* c) -> CallIntrinsic
{
  if (!c || c->args.size() != 1 || !c->callee || c->callee->kind != NodeKind::NameExpr)
    return CallIntrinsic::None;
  auto* n = static_cast<NameExpr*>(c->callee);
  if (n->resolved)
    return n->resolved->kind == NodeKind::FunctionDecl ? callIntrinsicOf(static_cast<FunctionDecl*>(n->resolved)) : CallIntrinsic::None;
  std::string_view name = n->name.empty() ? std::string_view() : symbols.name(n->name.last().symbol);
  return name == "move" ? CallIntrinsic::Move : name == "forward" ? CallIntrinsic::Forward : CallIntrinsic::None;
}

auto GlobalScope::Impl::constCastOfCall(Expr* e) -> Expr*
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (listByName(e) && !constNamedOperand(e, 0))
    return e; // (`T{x}`: the temporary that the list makes)
  Expr* operand = constReferenceCast(e).second;
  if (!operand)
    operand = constNamedOperand(e, 0);
  const Ty* have = operand && operand->ty ? types.unqualified(types.stripRef(operand->ty)) : nullptr;
  if (!have || !e->ty || !e->ty->isReference() || !e->ty->inner)
    return nullptr;
  const Ty* want = types.unqualified(e->ty->inner);
  if (have->kind != TyKind::Class)
    return want->kind == TyKind::Class && !isObjectType(have) && !have->isBraceList() && have->isKnown() && !types.isDependent(have) ? e : nullptr; // (a constructor runs)
  if (have != want && !constPartPath(have, want, 0))
    return constOtherClass(have, want) ? e : nullptr; // (its class's conversion function runs; a number may be made an object)
  Expr* source = nullptr;
  return constCategory(operand, source) == 0 || constCallsForReference(operand) ? e : nullptr;
}

auto GlobalScope::Impl::constCallsForReference(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (constCastOfCall(e))
    return true;
  if (Expr* source = nullptr; isXvalueMember(e) || (e && e->kind == NodeKind::ConditionalExpr && constCategory(e, source) == 2))
    return true; // (`make().text`: a part of what the call gives)
  if (!e || !e->ty || !e->ty->isReference() || !e->ty->inner)
    return false;
  auto object = [&](Expr* x) {
    const Ty* t = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
    return t && (t->kind == TyKind::Class || t->kind == TyKind::Enum); // (an enumeration's operator gives a reference where a function does)
  };
  switch (e->kind)
  {
    case NodeKind::CallExpr:
      return true;
    case NodeKind::UnaryExpr:
      return !static_cast<UnaryExpr*>(e)->isKeyword && object(static_cast<UnaryExpr*>(e)->operand);
    case NodeKind::IndexExpr:
      return e->ty->kind == TyKind::RRef || object(static_cast<IndexExpr*>(e)->base); // (`make().items[1]`: isXvalueArray)
    case NodeKind::BinaryExpr:
      return !static_cast<BinaryExpr*>(e)->isKeyword && !isAssignmentOperator(P(static_cast<BinaryExpr*>(e)->op)) &&
             (object(static_cast<BinaryExpr*>(e)->lhs) || object(static_cast<BinaryExpr*>(e)->rhs));
    default:
      return false;
  }
}

auto GlobalScope::Impl::constPlaceOfObject(Expr* e, const TypeContext& ctx, int depth, bool calls, std::optional<ConstValue>* ran) -> std::optional<ConstPlace>
{
  const bool keeps = constTakeKeeps();
  std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOf(e, ctx, depth + 1, calls, ran); });
  const Ty* t = e && e->ty && e->ty->isKnown() ? types.unqualified(types.stripRef(e->ty)) : nullptr;
  Expr* source = nullptr;
  if (at || !calls || !constTempList() || (t && t->kind != TyKind::Class) || constCategory(e, source) != 0)
    return at;
  std::optional<ConstValue> made = ran && *ran ? *ran : constKeeping(keeps, [&] { return constValue(e, ctx, depth + 1); });
  setCallPlaceRan(true); // (evaluated here: never a second time)
  if (ran)
    ran->reset();
  if (!made || !made->isObject() || !made->type || made->type->isBraceList() || types.unqualified(types.stripRef(made->type))->kind != TyKind::Class)
    return std::nullopt;
  return constMaterialize(*made, made->type, keeps);
}

auto GlobalScope::Impl::constConditionalValue(ConditionalExpr* c) -> const Ty*
{
  Expr* source = nullptr;
  const Ty* t = c->then && c->else_ && c->ty && c->ty->isKnown() && !types.isDependent(c->ty) ? types.unqualified(types.stripRef(c->ty)) : nullptr;
  return t && t->kind == TyKind::Class && !branchBesideThrow(c) && constCategory(c, source) == 0 ? t : nullptr;
}

auto GlobalScope::Impl::constConditionalPart(std::optional<ConstValue> v, const ConditionalExpr* c, int depth) -> std::optional<ConstValue>
{
  const Ty* want = c->ty && c->ty->isKnown() ? types.unqualified(types.stripRef(c->ty)) : nullptr;
  const Ty* have = v && v->isObject() && v->type && !v->type->isBraceList() ? types.unqualified(types.stripRef(v->type)) : nullptr;
  if (!want || !have || want == have || !isObjectType(want) || have->kind != TyKind::Class)
    return v;
  std::optional<ConstPath> base = constBasePath(have, want, depth + 1);
  return base ? constPart(*v, *base) : v;
}

auto GlobalScope::Impl::constOperandConverts(const Expr* x, const ConditionalExpr* c) -> bool
{
  const Ty* want = c->ty && c->ty->isReference() ? types.unqualified(c->ty->inner) : nullptr;
  const Ty* have = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
  return want && have && have != want && have->kind == TyKind::Class && want->isKnown() && !types.isDependent(want) && !types.isDependent(have) &&
         !(isObjectType(want) && isBaseClass(want, have));
}

auto GlobalScope::Impl::constOperandPlace(Expr* x, const Ty* type, const TypeContext& ctx, int depth) -> std::optional<ConstPlace>
{
  bool other = false;
  std::optional<ConstBound> bound = constBoundOf(x, type, false, ctx, depth, other);
  setCallPlaceRan(true);
  return bound ? bound->place : std::nullopt;
}

auto GlobalScope::Impl::constCategory(Expr* e, Expr*& source) -> uint8_t
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  source = e;
  if (!e)
    return 0;
  // A string literal is an array of static storage, an lvalue, as one of two is (`T&& text` of a Pair's constructor refers to it).
  auto isText = [](const Expr* x) {
    while (x && x->kind == NodeKind::ParenExpr)
      x = static_cast<const ParenExpr*>(x)->inner;
    return x && x->kind == NodeKind::LiteralExpr && static_cast<const LiteralExpr*>(x)->literalKind == TokenKind::String;
  };
  if (isText(e) || (e->kind == NodeKind::ConditionalExpr && isText(static_cast<ConditionalExpr*>(e)->then) && isText(static_cast<ConditionalExpr*>(e)->else_)))
    return 1;
  // `y = x`: the left object, an lvalue, as the built-in and the implicit operator= give it (the
  // walker types the implicit one as the class itself), never a temporary destroyed after the
  // statement; an operator function's own, what that function returns.
  if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword && isAssignmentOperator(P(static_cast<BinaryExpr*>(e)->op)))
    return static_cast<BinaryExpr*>(e)->call != OperatorCall::Function || !e->ty || !e->ty->isKnown() || types.isDependent(e->ty) || e->ty->kind == TyKind::LRef ? 1
         : e->ty->kind == TyKind::RRef                                                                                                                         ? 2
                                                                                                                                                              : 0;
  if (auto* u = e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr;
      u && u->call == OperatorCall::Function && e->ty && e->ty->isKnown() && !types.isDependent(e->ty))
    return e->ty->kind == TyKind::LRef ? 1 : e->ty->kind == TyKind::RRef ? 2 : 0; // (`--flag` of an operator function that gives a value)
  if (e->kind == NodeKind::NamedCastExpr)
  {
    auto* c = static_cast<NamedCastExpr*>(e);
    if (c->castKind == Kw::static_cast_ && c->type && c->type->kind == NodeKind::RRefType)
    {
      source = c->operand;
      return 2;
    }
  }
  if (e->kind == NodeKind::CallExpr)
  {
    auto* c = static_cast<CallExpr*>(e);
    // (`forward<T&>(x)` is x, an lvalue: its source is x too, whose place the result is; an
    // expansion of `forward<U>(u)...` with U an lvalue reference handed its element on as a copy,
    // which a reference then referred to, D 2026-11-06)
    if (CallIntrinsic which = constIntrinsicCall(c); which == CallIntrinsic::Move || which == CallIntrinsic::Forward)
    {
      source = c->args[0];
      return which == CallIntrinsic::Forward && e->ty && e->ty->kind == TyKind::LRef ? 1 : 2;
    }
  }
  if (isLvalueExpression(e) || (e->ty && e->ty->kind == TyKind::LRef))
    return 1;
  if (e->kind == NodeKind::HeldExpr)
    if (auto it = constHeldOperands().find(static_cast<HeldExpr*>(e)->holder); it != constHeldOperands().end() && constObjectClass(it->second.value))
      return it->second.category == 1 ? 1 : 2; // (a temporary that the conditional holds)
  return isXvalueMember(e) || (e->ty && e->ty->kind == TyKind::RRef) ? 2 : 0; // (`make().text`, `move(line).text`: a part of an object that ends)
}

auto GlobalScope::Impl::constCopyGiven(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth, const ConstPlace* target) -> std::optional<ConstValue>
{
  using Given = GlobalScope::Given;
  using By = GlobalScope::ObjectCopy::By;
  t = types.unqualified(types.stripRef(t));
  if (!constCopyRunsCode(t) || !v.isObject())
    return constSliced(constCopied(v), {});
  if (t->kind == TyKind::Array)
  {
    std::vector<ConstValue> elements;
    for (size_t i = 0; i < v.parts->size(); ++i)
    {
      std::optional<ConstPlace> part = at;
      if (part)
      {
        part->path.push_back(i);
        part->type = t->inner; // (the element's: a constructor's reference parameter binds it as one)
        part->bits = 0;
      }
      std::optional<ConstValue> e = constCopyPart(t->inner, (*v.parts)[i], part, GlobalScope::partGiven(given, t->inner->isConst), depth + 1);
      if (!e)
        return std::nullopt;
      elements.push_back(*e);
    }
    return ConstValue::object(t, std::move(elements));
  }
  const bool moving = given == Given::Ending || given == Given::ConstEnding;
  if (depth > maxNestedLevels)
    return std::nullopt;
  const GlobalScope::ObjectCopy how = objectCopy(t, given);
  if (t->kind == TyKind::Lambda && how.by != By::Refused)
    return constCopyClosure(t, v, at, how.by == By::Unknown ? given : how.parts, depth); // (the parts of the value itself tell)
  if (how.by == By::Refused || how.by == By::Unknown)
    return std::nullopt;
  if (how.by == By::Constructor)
  {
    std::vector<std::optional<ConstPlace>> places{at};
    std::vector<uint8_t> categories{uint8_t(moving ? 2 : 1)};
    return constRunConstructor(how.constructor, t, {v}, depth + 1, nullptr, nullptr, &places, target, &categories);
  }
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  const size_t n = layout ? layout->bases.size() + layout->fields.size() : 0;
  if (!layout || v.parts->size() != n)
    return std::nullopt;
  std::vector<ConstValue> parts;
  for (size_t i = 0; i < n; ++i)
  {
    const bool isBase = i < layout->bases.size();
    const Ty* partType = isBase ? layout->bases[i] : layout->fieldTypes[i - layout->bases.size()];
    const VariableDecl* field = isBase ? nullptr : layout->fields[i - layout->bases.size()]; // (null: an anonymous union)
    const Given own = GlobalScope::partGiven(how.parts, partType->isConst, field && (field->flags & DF_Mutable));
    if (!isBase && !field && constHoldsAlternative(*layout, i - layout->bases.size()))
    {
      std::optional<ConstValue> held = constCopyAlternatives(t, v, at, how.parts, depth);
      if (!held)
        return std::nullopt;
      parts.push_back(std::move(*held));
      continue;
    }
    std::optional<ConstPlace> part = at;
    if (part)
    {
      part->path.push_back(i);
      part->type = partType; // (the member's: a constructor's reference parameter binds it as one)
      part->bits = isBase ? 0 : layout->fieldBits[i - layout->bases.size()];
      const bool constant = own == Given::ConstLvalue || own == Given::ConstEnding; // (the implicit copy constructor's `const T& other`: its members are const)
      part->readOnly = part->readOnly || constant;
      part->mutablePart = !constant && (part->mutablePart || (field && (field->flags & DF_Mutable)));
    }
    // (what a reference member refers to, held as its value: the same object)
    std::optional<ConstValue> e = (*v.parts)[i].isObject() && !partType->isReference() ? constCopyPart(partType, constPartAt(v, i), part, own, depth + 1)
                                                                                      : std::optional<ConstValue>((*v.parts)[i]);
    if (!e)
      return std::nullopt;
    parts.push_back(*e);
  }
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::constCopyPart(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth) -> std::optional<ConstValue>
{
  if (!constHasConstructorTemplate(t) || !constObjectClass(v))
    return constCopyGiven(t, v, at, given, depth);
  const bool ends = given == GlobalScope::Given::Ending || given == GlobalScope::Given::ConstEnding;
  const ConstObject part{v, uint8_t(ends ? 2 : 1), at, GlobalScope::givenType(t, given, types)};
  const std::optional<std::optional<ConstValue>> made = constMakeFrom(t, part, false, depth);
  return made ? *made : std::nullopt;
}

auto GlobalScope::Impl::constCopyAlternatives(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth) -> std::optional<ConstValue>
{
  using Given = GlobalScope::Given;
  const std::optional<ConstUnion> u = constUnion(t, depth);
  const std::optional<ConstValue> tag = u ? constUnionTag(v, depth) : std::nullopt;
  const ConstValue storage = tag ? constPartAt(v, u->storageAt) : ConstValue();
  if (!storage.isObject() || !storage.parts || storage.parts->size() != u->storage->fieldTypes.size())
    return std::nullopt;
  std::vector<ConstValue> parts;
  for (const Ty* type : u->storage->fieldTypes)
    parts.push_back(ConstValue::unset(type));
  const size_t which = tag->i >= 0 ? size_t(tag->i) : SIZE_MAX, held = u->partOf(which);
  if (held >= parts.size() || (*storage.parts)[held].isUnset())
    return ConstValue::object(u->storageType, std::move(parts)); // (it holds none, or a number that nothing was assigned to)
  const Ty* type = u->alternative(which);
  const ConstValue& value = (*storage.parts)[held];
  if (!value.isObject())
    parts[held] = value;
  else
  {
    const Given own = GlobalScope::partGiven(given, type->isConst);
    std::optional<ConstPlace> part;
    if (at)
    {
      part = constAlternativePlace(*u, *at, which);
      part->readOnly = part->readOnly || own == Given::ConstLvalue || own == Given::ConstEnding;
    }
    std::optional<ConstValue> copy = constCopyPart(type, value, part, own, depth + 1);
    if (!copy)
      return std::nullopt;
    parts[held] = std::move(*copy);
  }
  return ConstValue::object(u->storageType, std::move(parts));
}

auto GlobalScope::Impl::constCopyClosure(const Ty* t, const ConstValue& v, const std::optional<ConstPlace>& at, GlobalScope::Given given, int depth) -> std::optional<ConstValue>
{
  // Until 2026-12-22 a closure's copy was its value, and the copy constructors of what it holds were not run.
  std::optional<std::vector<ClosureSlot>> slots = closureSlots(t);
  size_t slot = 0;
  std::vector<ConstValue> parts;
  auto copied = [&](const ConstValue& held, const ConstPath& path) -> std::optional<ConstValue>
  {
    // (what `[x]` holds of a const x is const, and copied where the closure is moved, [expr.prim.lambda.capture] 10)
    const Ty* type = slots && slot < slots->size() ? (*slots)[slot].type : nullptr;
    ++slot;
    if (!held.isObject() || !held.type || !constCopyRunsCode(held.type))
      return held;
    const GlobalScope::Given own = GlobalScope::partGiven(given, type && type->isConst);
    std::optional<ConstPlace> part = at;
    if (part)
    {
      for (size_t step : path)
        part->path.push_back(step);
      part->type = types.unqualified(types.stripRef(held.type));
      part->bits = 0;
      const bool constant = own == GlobalScope::Given::ConstLvalue || own == GlobalScope::Given::ConstEnding;
      part->readOnly = part->readOnly || constant;
      part->mutablePart = part->mutablePart && !constant;
    }
    return constCopyPart(held.type, held, part, own, depth + 1);
  };
  for (size_t i = 0; i < v.parts->size(); ++i)
  {
    const ConstValue& held = (*v.parts)[i];
    if (!held.isObject() || !held.type || held.type->kind != TyKind::Pack)
    {
      std::optional<ConstValue> part = copied(held, {i});
      if (!part)
        return std::nullopt;
      parts.push_back(*part);
      continue;
    }
    std::vector<ConstValue> elements; // a captured parameter pack's
    for (size_t k = 0; k < held.parts->size(); ++k)
    {
      std::optional<ConstValue> element = copied((*held.parts)[k], {i, k});
      if (!element)
        return std::nullopt;
      elements.push_back(*element);
    }
    parts.push_back(ConstValue::object(held.type, std::move(elements)));
  }
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::constAssignRunsCode(const Ty* t) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  while (t && t->kind == TyKind::Array)
    t = t->inner ? types.unqualified(t->inner) : nullptr;
  if (!t || t->kind != TyKind::Class || !t->isKnown() || types.isDependent(t))
    return false;
  return constAnswer(assignRunsCode, t, [&]() -> std::optional<bool>
  {
    // (a const object that ends is assigned as a const one or as one that ends is, but by what takes it alone)
    const Given forms[] = {Given::ConstLvalue, Given::Ending, Given::Lvalue, Given::ConstEnding};
    return std::any_of(std::begin(forms), std::end(forms), [&](Given given) { return !assignableFrom(t, given, TraitForm::Trivially).value_or(true); });
  });
}

auto GlobalScope::Impl::constGivenAs(const ConstObject& x) -> GlobalScope::Given
{
  const Ty* const written = x.type ? unqualifiedDeep(types.stripRef(x.type)) : nullptr;
  const bool known = written && x.value.type && written == unqualifiedDeep(types.stripRef(x.value.type));
  const GlobalScope::Given typed = known ? GlobalScope::givenAs(x.type) : GlobalScope::Given::Lvalue;
  const bool constant = known ? typed == GlobalScope::Given::ConstLvalue || typed == GlobalScope::Given::ConstEnding : x.at && x.at->isConstant();
  if (x.category.value_or(1) == 1)
    return constant ? GlobalScope::Given::ConstLvalue : GlobalScope::Given::Lvalue;
  return constant ? GlobalScope::Given::ConstEnding : GlobalScope::Given::Ending;
}

auto GlobalScope::Impl::constAssignObject(const ConstPlace& place, const Ty* t, const ConstObject& x, int depth) -> bool
{
  using Given = GlobalScope::Given;
  t = types.unqualified(types.stripRef(t));
  const ConstValue& v = x.value;
  if (!v.isObject() || !constAssignRunsCode(t))
    return constWrite(place, v);
  if (depth > maxNestedLevels)
    return false;
  auto partOf = [](const std::optional<ConstPlace>& whole, size_t i, const Ty* type) {
    std::optional<ConstPlace> part = whole;
    if (part)
    {
      part->path.push_back(i);
      part->type = type;
      part->bits = 0;
    }
    return part;
  };
  // Part i of the object, of type, assigned x's.
  auto assignPart = [&](size_t i, const Ty* type, const ConstValue& part, Given as)
  {
    const uint8_t category = as == Given::Ending || as == Given::ConstEnding ? 2 : 1;
    std::optional<ConstPlace> to = partOf(place, i, type); // (the value's part is already fitted to a bit field)
    return constAssignObject(*to, type, ConstObject{part, category, partOf(x.at, i, type), GlobalScope::givenType(type, as, types)}, depth + 1);
  };
  const Given given = constGivenAs(x);
  if (t->kind == TyKind::Array)
  {
    for (size_t i = 0; i < v.parts->size(); ++i)
      if (!assignPart(i, t->inner, (*v.parts)[i], given))
        return false;
    return true;
  }
  if (const std::optional<ConstUnion> u = constUnion(t, depth))
    return constAssignUnion(*u, place, x, depth);
  // f called with x, whose place presents it as given: what an operator=(T) takes is made of it by the constructor that takes it so.
  auto call = [&](FunctionDecl* f, const Subst& with)
  {
    std::vector<std::optional<ConstPlace>> places{x.at};
    if (places[0] && (given == Given::ConstLvalue || given == Given::ConstEnding))
    {
      places[0]->readOnly = true;
      places[0]->mutablePart = false;
    }
    std::vector<uint8_t> categories{x.category.value_or(1)};
    std::optional<ConstValue> self = (f->flags & DF_Delete) || !constDefinition(f) ? std::nullopt : constRead(place);
    return self && constCallOn(f, with, {v}, &self, depth + 1, &place, &places, &categories);
  };
  // The class's own operator= that takes x as it presents itself, or another that takes it better.
  Subst args;
  if (FunctionDecl* const other = otherAssignment(t, given, &args))
    return call(other, args);
  ClassDecl* def = classDefinition(t);
  const SpecialMembers own = def ? specialMembersOf(def, t) : SpecialMembers{};
  FunctionDecl* const f = own.assignmentFrom(given);
  if (f ? (f->flags & DF_Delete) != 0 : own.copyAssignNonConst != nullptr)
    return false; // (or it declares one that takes a non-const object alone)
  if (f && !constDefaulted(f))
    return call(f, substFor(t));
  // No move assignment, declared or implicit ([class.copy.assign] 4): a move is a copy.
  const bool copies = !own.moveAssignDeclared && (own.copyCtorDeclared || own.moveCtorDeclared || own.copyAssignDeclared || own.destructor);
  const Given as = given == Given::Ending && !copies ? Given::Ending
                 : !f                                ? assignedPartsAs(t, given, depth)
                 : f == own.copyAssignNonConst       ? Given::Lvalue
                                                     : Given::ConstLvalue;
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  size_t n = layout ? layout->bases.size() + layout->fields.size() : 0;
  if (!layout || !v.parts || v.parts->size() != n)
    return false;
  for (size_t i = 0; i < n; ++i)
    if (!assignPart(i, i < layout->bases.size() ? layout->bases[i] : layout->fieldTypes[i - layout->bases.size()], constPartAt(v, i), as))
      return false;
  return true;
}

auto GlobalScope::Impl::constCallsAssignment(CallExpr*& c, const TypeContext& ctx) -> bool
{
  auto named = [](Expr* callee) -> const QualifiedName*
  {
    return callee->kind == NodeKind::MemberExpr ? &static_cast<MemberExpr*>(callee)->member
         : callee->kind == NodeKind::NameExpr   ? &static_cast<NameExpr*>(callee)->name
                                                : nullptr;
  };
  const QualifiedName* name = c->callee && c->args.size() == 1 ? named(c->callee) : nullptr;
  if (!name || name->empty() || name->last().special != 2 || P(name->last().opToken) != P::Assign)
    return false;
  if (!c->callee->ty)
  {
    Expr* typed = constTyped(c, ctx);
    if (!typed || typed->kind != NodeKind::CallExpr || !named(static_cast<CallExpr*>(typed)->callee))
      return false;
    c = static_cast<CallExpr*>(typed);
  }
  Decl* f = c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee)->resolved : static_cast<NameExpr*>(c->callee)->resolved;
  const Ty* ft = c->callee->ty;
  return ft && ft->kind == TyKind::Function && ft->inner && ft->inner->isReference() &&
         (!f || f->kind != NodeKind::FunctionDecl || constDefaulted(static_cast<FunctionDecl*>(f)));
}

auto GlobalScope::Impl::constCalledAssignment(CallExpr* c, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  auto* m = c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee) : nullptr;
  std::optional<ConstPlace> place;
  if (!m || (m->base->kind == NodeKind::ThisExpr && m->op == P::Arrow))
    place = constThisPlace(ctx);
  else if (m->op == P::Dot)
    place = constPlaceOf(m->base, ctx, depth + 1);
  else if (std::optional<ConstValue> p = constValue(m->base, ctx, depth + 1))
    place = constStoragePlace(*p, "an assignment to", depth);
  const Ty* target = types.unqualified(types.stripRef(c->callee->ty));
  target = target->kind == TyKind::Function ? types.unqualified(types.stripRef(target->inner)) : target;
  if (ctx.subst && types.isDependent(target))
    target = types.unqualified(substitute(target, *ctx.subst));
  if (!place || !place->writable() || !place->type || target->kind != TyKind::Class || !target->isKnown() || types.isDependent(target))
    return std::nullopt;
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  if (!constArguments(c->args, ctx, depth, values, &places, &categories) || values.size() != 1 || !values[0].isObject() || !values[0].type)
    return std::nullopt;
  if (!places[0] && categories[0] == 0)
    places[0] = constMaterialize(values[0], values[0].type);
  // The parts of the object and of the operand that are target's.
  const std::optional<ConstPath> own = constBasePath(place->type, target, depth + 1);
  const std::optional<ConstObject> given = constBaseObject(ConstObject{values[0], categories[0], places[0], constGivenType(c->args[0])}, target, depth);
  if (!own || !given)
    return std::nullopt;
  place->path.append(own->begin(), own->end());
  place->type = target;
  place->bits = 0;
  return constAssignObject(*place, target, *given, depth + 1) ? constRead(*place) : std::nullopt;
}

auto GlobalScope::Impl::constBaseObject(const ConstObject& o, const Ty* t, int depth) -> std::optional<ConstObject>
{
  t = types.unqualified(types.stripRef(t));
  const Ty* const own = constObjectClass(o.value);
  if (!own || own->kind != TyKind::Class || own == t)
    return own == t ? std::optional<ConstObject>(o) : std::nullopt;
  const std::optional<ConstPath> path = constBasePath(own, t, depth + 1);
  std::optional<ConstValue> part = path ? constPart(o.value, *path) : std::nullopt;
  if (!part)
    return std::nullopt;
  ConstObject base{std::move(*part), o.category, o.at, GlobalScope::givenType(t, constGivenAs(o), types)};
  if (base.at)
  {
    base.at->path.append(path->begin(), path->end());
    base.at->type = t;
    base.at->bits = 0;
  }
  return base;
}

auto GlobalScope::Impl::constAssignConverted(const ConstPlace& place, const Ty* t, const ConstObject& o, FunctionDecl* own, const Subst& subst, int depth)
  -> std::optional<bool>
{
  if (!constOtherClass(constObjectClass(o.value), t))
    return std::nullopt;
  const Ty* taken = own && !own->params.empty() ? declaredTypeOf(own->params[0], subst.empty() ? nullptr : &subst, 0) : nullptr;
  auto takenFrom = [&](const Ty* given, const Ty*& reference) {
    if (!taken || !taken->isReference())
      return assignedFrom(t, given, reference).by;
    reference = taken;
    return referenceFrom(taken, given, false).by;
  };
  const auto [given, other] = constGivenTypes(o);
  const Ty* reference = nullptr, *second = nullptr;
  const GlobalScope::ObjectFrom::By by = takenFrom(given, reference);
  if (by == GlobalScope::ObjectFrom::By::Nothing)
    return std::nullopt;
  if (by == GlobalScope::ObjectFrom::By::Ambiguous || (other && (takenFrom(other, second) != by || second != reference)))
    return false;
  std::optional<ConstBound> bound = constBoundFrom(reference, o, false, depth + 1);
  if (!bound)
    return false;
  if (bound->made)
    bound->place = constMaterialize(*bound->made, t);
  const std::optional<ConstValue> source = bound->place ? constRead(*bound->place) : bound->made;
  return source && constAssignObject(place, t, ConstObject{*source, reference->kind == TyKind::RRef ? 2 : 1, bound->place, reference}, depth + 1);
}

auto GlobalScope::Impl::constGivenObject(Expr* init, const TypeContext& ctx, int depth, bool& ran) -> std::optional<ConstObject>
{
  ran = false;
  Expr* source = init;
  const uint8_t category = constCategory(init, source);
  Expr* bare = init;
  while (bare && bare->kind == NodeKind::ParenExpr)
    bare = static_cast<ParenExpr*>(bare)->inner;
  Expr* operand = constReferenceCast(bare).second;
  const Ty* object = operand && operand->ty ? types.unqualified(types.stripRef(operand->ty)) : nullptr;
  if (operand && (constCastOfCall(bare) || !object || !bare->ty || !bare->ty->isReference() || object != types.unqualified(bare->ty->inner)))
    source = bare; // (`static_cast<Text&&>(line)`: the line's part of the class)
  // (a call's reference result: run once, for its place too, which a move empties: `return fwd<A>(a);`; an object made to
  // be moved from, `move(make())`, the same)
  std::optional<ConstPlace> called;
  std::optional<ConstValue> value;
  Expr* made = nullptr;
  if (category != 0 && (constCallsForReference(source) || !constPure(source) || (category == 2 && constCategory(source, made) == 0)))
  {
    setCallPlaceRan(false);
    called = constPlaceOfObject(source, ctx, depth, true, &value);
    ran = !called && !value && constCallPlaceRan;
    if (ran)
      return std::nullopt; // it ran, and gave nothing: never run twice
  }
  const bool referred = called || value;
  if (called)
    value = constPartOrUnset(*called);
  else if (!value)
    value = constValue(source, ctx, depth + 1);
  if (!value)
    return std::nullopt;
  ConstObject given{*value, std::nullopt, called};
  if (!value->isObject() || !value->type || value->type->isBraceList())
    return given;
  given.category = category;
  given.type = constGivenType(init);
  given.at = called ? called : referred ? constReferredPlace(*value, depth) : category != 0 ? constPlaceOf(source, ctx, depth + 1) : std::nullopt;
  if (!given.at && category != 0 && constPure(source))
    given.at = constStaticPlace(source, ctx, depth + 1); // (`Both b = FIRST;`: a const object, which a `Both(Both&)` does not take)
  if (given.at && init->ty && types.stripRef(init->ty)->isConst)
    given.at->readOnly = true; // (`static_cast<const Text&&>(text)`: a const object, which is copied)
  return given;
}

auto GlobalScope::Impl::constCopyInit(Expr* init, const Ty* t, const TypeContext& ctx, int depth, bool copyInit, bool returned, std::optional<ConstValue>* evaluated,
                                      const ConstPlace* target) -> std::optional<std::optional<ConstValue>>
{
  using Made = std::optional<std::optional<ConstValue>>;
  const Ty* u = types.unqualified(types.stripRef(t));
  Expr* source = init;
  if (!init || !(isObjectType(u) || u->kind == TyKind::Array) || (!returned && constCategory(init, source) == 0))
    return std::nullopt; // (a prvalue: the object itself)
  const Ty* written = constGivenType(init);
  const Ty* own = written ? types.unqualified(types.stripRef(written)) : nullptr;
  // (`F f = heir;`, with heir of a class that derives from F, a closure)
  const bool closurePart = own && u->kind == TyKind::Lambda && own->kind == TyKind::Class && isBaseClass(u, own);
  if (own ? own != u && !(isObjectType(own) && u->kind == TyKind::Class) && !constSameLambda(own, u) && !closurePart
          : u->kind != TyKind::Class && !constCopyRunsCode(u))
    return std::nullopt;
  if (own && (own == u || constSameLambda(own, u)) && !constCopyRunsCode(u))
    return std::nullopt;
  bool ran = false;
  std::optional<ConstObject> given = constGivenObject(init, ctx, depth, ran);
  if (!given)
    return ran ? Made(std::optional<ConstValue>()) : Made(); // (it ran, and gave nothing: never run twice)
  if (given->category && u->kind == TyKind::Array && types.unqualified(types.stripRef(given->value.type)) == u)
  {
    const bool constant = given->at ? given->at->isConstant() : true;
    const bool ends = returned || *given->category == 2;
    return Made(constCopyGiven(u, given->value, given->at, ends ? constant ? GlobalScope::Given::ConstEnding : GlobalScope::Given::Ending
                                                                : constant ? GlobalScope::Given::ConstLvalue : GlobalScope::Given::Lvalue, depth + 1, target));
  }
  if (!given->category || !constObjectClass(given->value))
  {
    if (evaluated)
      *evaluated = given->value;
    return std::nullopt;
  }
  if (!given->at && (returned || *given->category == 2))
    return Made(std::optional<ConstValue>()); // (moved where it is not known: no constant)
  if (returned)
  {
    given->category = 2;
    if (given->type)
      given->type = types.rref(types.stripRef(given->type));
    ConstObject ends = *given;
    std::optional<GlobalScope::ObjectFrom> from = GlobalScope::ObjectFrom{GlobalScope::ObjectFrom::By::Object}; // (a closure's: its parts')
    if (u->kind == TyKind::Class)
      from = constObjectFrom(u, ends, true);
    else
      ends.type = constGivenTypes(ends).first;
    if (from && (from->by == GlobalScope::ObjectFrom::By::Nothing ||
                 (from->by == GlobalScope::ObjectFrom::By::Object && objectCopy(u, GlobalScope::givenAs(ends.type)).none)))
    {
      given->category = 1;
      given->type = types.lref(types.stripRef(ends.type));
    }
  }
  const Made made = constMakeFrom(u, *given, copyInit, depth + 1, target);
  if (!made && evaluated)
    *evaluated = given->value;
  return made;
}

auto GlobalScope::Impl::constIsObjectOf(const ConstValue& v, const Ty* u) -> bool
{
  return u && v.isObject() && v.type && !v.type->isBraceList() &&
         (types.unqualified(types.stripRef(v.type)) == types.unqualified(types.stripRef(u)) || constSameLambda(v.type, u));
}

auto GlobalScope::Impl::constCastType(FunctionalCastExpr* f, const TypeContext& ctx, int depth) -> const Ty*
{
  const Ty* t = f->type ? convertType(f->type, ctx, depth + 1) : nullptr;
  // `Pair { "mask", X }`, `Array { ... }`: a class template named without its arguments, the
  // ones the walk deduced (class template argument deduction), unless they depend on an
  // instance's.
  if ((!t || !t->isKnown() || isUndeducedClassTemplate(types.unqualified(t))) && f->ty)
    if (const Ty* deduced = types.unqualified(types.stripRef(f->ty));
        deduced->kind == TyKind::Class && deduced->isKnown() && !types.isDependent(deduced) && !mentionsUnknown(deduced))
      t = deduced;
  return t;
}

auto GlobalScope::Impl::constClassCast(FunctionalCastExpr* f, const Ty* t, const TypeContext& ctx, int depth, const ConstPlace* target)
  -> std::optional<std::optional<ConstValue>>
{
  const bool keeps = constTakeKeeps();
  if (!isObjectType(t))
    return std::nullopt;
  // (`T{}`; `T({})` gives a constructor the empty list, below)
  bool noValue = f->args.empty() || (f->braced && f->args.size() == 1 && f->args[0] &&
                                     f->args[0]->kind == NodeKind::BraceInitExpr &&
                                     static_cast<BraceInitExpr*>(f->args[0])->args.empty());
  if (noValue)
    return std::optional<std::optional<ConstValue>>(constKeeping(keeps && f->braced, [&] { return constEmpty(t, true, depth + 1, target); }));
  // `Point(1, 2)`, `Point{1, 2}`: the constructor's object, or an aggregate's. In parentheses a list is a constructor's
  // argument (`Pick p({1, 3});` of a Pick(Sum) beside a Pick(i32, i32)), as at run time: until 2026-12-05 it was the
  // object's own list here, Pick(1, 3) at compile time where run time made Pick(Sum{1, 3}), silently. (An aggregate's
  // list stays its own, and so does the checker's own list of a Text's pieces.)
  if (f->braced || (f->args.size() == 1 && f->args[0] && f->args[0]->kind == NodeKind::BraceInitExpr &&
                    (static_cast<BraceInitExpr*>(f->args[0])->text || !constParenthesizedListIsAnArgument(t, depth))))
  {
    BraceInitExpr list{};
    list.kind = NodeKind::BraceInitExpr;
    list.token = f->token;
    list.args = f->args.size() == 1 && f->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(f->args[0])->args : f->args;
    // (and its designators: `Point{.y = 4}` was {4} at compile time, x 4 where run time gave y 4, until 2026-11-18,
    // spec expressions/designated_functional_cast_in_constant)
    if (f->args.size() == 1 && f->args[0]->kind == NodeKind::BraceInitExpr)
      list.designators = static_cast<BraceInitExpr*>(f->args[0])->designators;
    return std::optional<std::optional<ConstValue>>(constKeeping(keeps, [&] { return constBraceInit(types.unqualified(t), &list, ctx, depth + 1, target); }));
  }
  if (keeps && f->args.size() == 1 && constIsPrvalueOf(f->args[0], t)) // `Line(Line{Text("a")})`: that object itself
    return std::optional<std::optional<ConstValue>>(constKeeping(true, [&] { return constInitialize(types.unqualified(t), f->args[0], ctx, depth + 1, target); }));
  return std::optional<std::optional<ConstValue>>(constKeeping(keeps, [&] { return constConstructFrom(t, f->args, ctx, depth, target); })); // `T b(a)` copies a by T's copy constructor
}

auto GlobalScope::Impl::constConstructFrom(const Ty* t, Span<Expr*> args, const TypeContext& ctx, int depth, const ConstPlace* target) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  const Ty* u = types.unqualified(types.stripRef(t));
  const ConstChosen chosen = constChosenFor(u, args, false, depth);
  // Several values that a struct's bases and members take: each made before the next value is evaluated, as from a list's.
  if (chosen.members || (args.size() > 1 && u->kind == TyKind::Class && std::none_of(args.begin(), args.end(), [](Expr* a) { return constIsExpansion(a); }) &&
                         constIsAggregate(u, depth, true)))
    return constKeeping(keeps, [&] { return constArrayInit(u, args, ctx, depth, target); });
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  if (!constArguments(args, ctx, depth, values, &places, &categories, nullptr, &chosen.parameters))
    return std::nullopt;
  return constKeeping(keeps, [&] {
    return constConstruct(u, values, false, depth + 1, values.size() == args.size() ? &args : nullptr, target, values.size() == places.size() ? &places : nullptr,
                          values.size() == categories.size() ? &categories : nullptr, &chosen);
  });
}

auto GlobalScope::Impl::constInitialize(const Ty* t, Expr* init, const TypeContext& ctx, int depth, const ConstPlace* target, bool copyList) -> std::optional<ConstValue>
{
  return constOutermost([&] { return constInitializeIn(t, init, ctx, depth, target, copyList); }, depth);
}

auto GlobalScope::Impl::constInitializeIn(const Ty* t, Expr* init, const TypeContext& ctx, int depth, const ConstPlace* target, bool copyList) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  const Ty* u = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!init || depth > 512)
    return std::nullopt;
  if (u && (u->kind == TyKind::Class || u->kind == TyKind::Array))
  {
    if (init->kind == NodeKind::BraceInitExpr)
    {
      auto* b = static_cast<BraceInitExpr*>(init);
      // (`T t = {a};` with a an object of T or of a class derived from T: as `T t = a;`, [dcl.init.list] 3.1)
      Expr* one = copyList && u->kind == TyKind::Class && b->args.size() == 1 && b->designators.empty() && !b->text ? b->args[0] : nullptr;
      if (const Ty* given = one && one->kind != NodeKind::BraceInitExpr && !constIsExpansion(one) ? constGivenType(one) : nullptr)
        if (const Ty* own = types.unqualified(types.stripRef(given)); own == u || (own->kind == TyKind::Class && isBaseClass(u, own)))
          return constKeeping(keeps && own == u, [&] { return constInitialize(u, one, ctx, depth + 1, target); });
      return constKeeping(keeps, [&] {
        return u->kind == TyKind::Array ? constArrayInit(u, b->args, ctx, depth, target) : constBraceInit(u, b, ctx, depth, target);
      });
    }
    // `int a[3](1, 2)` (C++20, [dcl.init.general] 16.5): the values as a list's, each one element (the checker refused
    // one that is none), the rest value-initialized.
    if (u->kind == TyKind::Array && init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(init)->braced &&
        !static_cast<FunctionalCastExpr*>(init)->args.empty())
      return constKeeping(keeps, [&] { return constArrayInit(u, static_cast<FunctionalCastExpr*>(init)->args, ctx, depth); });
    // An object of another class converted by u's converting constructor, the one the value as
    // written chooses, its argument bound by its category: `Optional<String> o = s;` takes s by
    // `const T&`, where it is (by the value alone, an rvalue: `Optional(T&&)` moved from s, a String
    // two objects then freed); `Optional<String> o = String("x");` binds `T&& v` to a temporary of
    // the full expression, which the move leaves empty and that end destroys (it was a copy no one
    // destroyed: "memory allocated at String.kpp:657 is never freed").
    auto otherClass = [&](const std::optional<ConstValue>& value) {
      return !t->isReference() && u->kind == TyKind::Class && value && value->isObject() && value->type && !value->type->isBraceList() &&
             types.unqualified(types.stripRef(value->type)) != u;
    };
    // (a variable of static storage named, an lvalue: the place a reference parameter refers to is the variable, as an
    // argument's is, constArguments; it was a copy of its value, whose address was the evaluation's)
    auto converted = [&](const ConstValue& value, const std::optional<ConstPlace>& at = std::nullopt) {
      Expr* source = nullptr;
      std::vector<std::optional<ConstPlace>> places{at ? at : constPure(init) ? constPlaceOf(init, ctx, depth + 1) : std::nullopt};
      std::vector<uint8_t> categories{constCategory(init, source)};
      if (!places[0] && categories[0] == 1 && constPure(init))
        places[0] = constStaticPlace(init, ctx, depth + 1);
      Span<Expr*> written{&init, 1};
      return constConstruct(u, {value}, true, depth + 1, &written, target, &places, &categories);
    };
    if (!t->isReference())
    {
      Expr* conditional = init;
      while (conditional->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(conditional)->inner)
        conditional = static_cast<ParenExpr*>(conditional)->inner;
      if (auto* c = conditional->kind == NodeKind::ConditionalExpr ? static_cast<ConditionalExpr*>(conditional) : nullptr; c && constConditionalValue(c) == u)
      {
        // `Line t = c ? Line(1) : line;`: the branch taken initializes t itself, where t lives
        ConstObject operand;
        const std::optional<bool> holds = constConditionOf(c, ctx, depth, operand);
        if (!holds)
          return std::nullopt;
        const HeldConstant held(c->cond, operand);
        return constKeeping(keeps, [&] { return constInitialize(t, *holds ? c->then : c->else_, ctx, depth + 1, target); });
      }
      // An array of static storage converted to the class by its constructor that takes the array by reference
      // (`constexpr std::Span<const Tile> all = tiles;`, `Span(T (&a)[N])`): the reference refers to the variable, as an
      // argument naming it does, whether or not a constant expression may read its elements (a const array of no
      // constexpr: unset, so that a read of it is no constant), and the Span's pointer is the array's own address. Until
      // 2026-12-02 its value was read, and the constructor took a copy of it: the pointer into that copy, which code
      // generation emitted beside the array (`all.data() == &tiles[0]` false, at compile time and at run time, silently),
      // and of a const array no constant (OpenTTD's station tables, `std::span`s of `extern const DrawTileSpriteSpan[]`).
      if (const Ty* it = init->ty ? types.unqualified(types.stripRef(init->ty)) : nullptr;
          u->kind == TyKind::Class && it && it->kind == TyKind::Array && constPure(init))
      {
        // (a local array's too, which converted refers to where it is: its value where a value is wanted is its first
        // element's address, constValueIn, from which no constructor made a Span: no constant until 2026-12-02)
        std::optional<ConstPlace> at = constPlaceOf(init, ctx, depth + 1);
        if (!at)
          at = constStaticPlace(init, ctx, depth + 1);
        if (at)
        {
          std::optional<ConstValue> held = constRead(*at);
          return converted(held ? *held : ConstValue::unset(at->type));
        }
      }
      // (`Taker t = *iterator;`, `Taker t = holder.take();`: made from the object the call refers to, where it is, which the
      // constructor may move from)
      std::optional<ConstValue> evaluated;
      if (std::optional<std::optional<ConstValue>> copied = constCopyInit(init, u, ctx, depth, true, false, &evaluated, target))
        return *copied;
      if (otherClass(evaluated))
        return converted(*evaluated);
      if (evaluated)
        return constConvertTo(evaluated, u, depth); // (evaluated once: `C c = *it++;`)
      // `T x(args)`, `T x = T(args)`: the constructor run where the object lives (target). A cast to
      // another type is a value converted below: `B b = A{1, 2};` ran B(i32, i32) with A's
      // arguments (31 where run time gave B(A)'s 122), `Base b = Derived{5};` Base(5), and
      // `Data d = u32{4};` of a typed union was no constant, until 2026-12-01 (spec
      // language/consteval_local_from_another_class_converts).
      Expr* bare = init;
      while (bare && bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      if (target && bare && bare->kind == NodeKind::FunctionalCastExpr && u->kind == TyKind::Class)
      {
        auto* cast = static_cast<FunctionalCastExpr*>(bare);
        const Ty* named = constCastType(cast, ctx, depth);
        named = named ? types.unqualified(types.stripRef(named)) : nullptr;
        if (named && (named == u || (isUndeducedClassTemplate(named) && named->decl == u->decl)))
          if (std::optional<std::optional<ConstValue>> made = constKeeping(keeps, [&] { return constClassCast(cast, u, ctx, depth, target); }))
            return *made;
      }
      if (target && bare && bare->kind == NodeKind::CallExpr && u->kind == TyKind::Class)
      {
        // `Ring q = Ring(4);`: a call naming the class (constCall's class branch), of this class.
        auto* call = static_cast<CallExpr*>(bare);
        auto* callee = call->callee && call->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(call->callee) : nullptr;
        Decl* d = callee ? callee->resolved : nullptr;
        bool namesClass = d && !callee->name.empty() &&
                          (d->kind == NodeKind::ClassDecl || (d->kind == NodeKind::UsingAliasDecl && !callee->name.last().hasTemplateArgs) ||
                           (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)));
        if (namesClass && call->ty && types.unqualified(types.stripRef(call->ty)) == u)
          return call->args.empty() ? constEmpty(u, true, depth + 1, target)
                                    : constKeeping(keeps, [&] { return constConstructFrom(u, call->args, ctx, depth, target); });
      }
    }
    if (std::optional<ConstValue> chars = constCharArrayFromLiteral(u, init, ctx, depth))
      return chars;
    // (what init makes is t's object, or the one that the reference t is bound to a base of)
    const Ty* made = keeps ? constGivenType(init) : nullptr;
    made = made ? types.unqualified(types.stripRef(made)) : nullptr;
    const bool itself = made && (made == u || (t->isReference() && made->kind == TyKind::Class && isBaseClass(u, made)));
    std::optional<ConstValue> value = constKeeping(itself, [&] { return constValue(init, ctx, depth + 1); });
    if (otherClass(value))
      return converted(*value);
    if (Expr* source = nullptr; value && !t->isReference() && constCategory(init, source) != 0)
      value = constCopied(*value);
    // (a reference to an array keeps the array's place, constConvertTo: `return a;` of `const Tile (&)[3]`; one to a class the
    // object it refers to, which is no new object of that class: `return this;` of a `const Shape&`)
    return constConvertTo(value, t->isReference() ? t : u, depth);
  }
  if (u && u->kind == TyKind::Lambda && !t->isReference())
  {
    // `auto g = f;`, `return f;`, `Held(F f) : f(f) {}`: a closure copied or moved, and with it what it holds.
    if (init->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(init)->args.empty())
      return constEmpty(u, true, depth + 1, target); // `F f = {};`
    Expr* source = init->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(init)->args.size() == 1 ? static_cast<BraceInitExpr*>(init)->args[0] : init;
    std::optional<ConstValue> evaluated;
    if (std::optional<std::optional<ConstValue>> copied = constCopyInit(source, u, ctx, depth, true, false, &evaluated, target))
      return *copied;
    if (evaluated)
      return constConvertTo(evaluated, u, depth);
  }
  if (u && u->kind == TyKind::Vector && init->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(init)->designators.empty())
  {
    // `__m128 v = {x, y};`, `return {x};`: the lanes, the rest zero (constVectorFrom).
    std::vector<ConstValue> given;
    if (!constArguments(static_cast<BraceInitExpr*>(init)->args, ctx, depth, given))
      return std::nullopt;
    return constVectorFrom(u, given, depth + 1);
  }
  if (const std::optional<std::optional<ConstValue>> converted = constScalarInit(t, init, false, ctx, depth))
    return *converted; // `int x = result;`
  std::optional<ConstValue> v = constKeeping(keeps && (!u || u->kind == TyKind::Lambda || containsAuto(u)), [&] { return constInitValue(init, ctx, depth, u); });
  if (const Ty* own = v && u && u->isScalar() ? constObjectClass(*v) : nullptr; own && own->kind == TyKind::Class)
  {
    // (of code that no walk typed for these arguments)
    auto* list = init->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(init) : nullptr;
    Expr* given = list && list->args.size() == 1 ? list->args[0] : init;
    return constScalarFrom(constObjectGiven(given, *v, ctx, depth), t, depth, list && list->direct && !t->isReference());
  }
  return constAsDeclared(v, t);
}

auto GlobalScope::Impl::constCharArrayFromLiteral(const Ty* t, Expr* init, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  while (init && init->kind == NodeKind::ParenExpr)
    init = static_cast<ParenExpr*>(init)->inner;
  const Ty* element = t->kind == TyKind::Array && t->inner ? types.unqualified(t->inner) : nullptr;
  if (!element || element->kind != TyKind::Char || !init || init->kind != NodeKind::LiteralExpr ||
      static_cast<LiteralExpr*>(init)->literalKind != TokenKind::String)
    return std::nullopt;
  std::optional<ConstValue> literal = constValue(init, ctx, depth + 1);
  if (!literal || !literal->isObject() || !literal->parts)
    return std::nullopt;
  size_t count = t->count ? t->count : literal->parts->size();
  if (literal->parts->size() > count + 1 || (literal->parts->size() == count + 1 && literal->parts->back().i != 0))
    return std::nullopt;
  std::vector<ConstValue> chars;
  for (size_t i = 0; i < count; ++i)
    chars.push_back(ConstValue::integer(i < literal->parts->size() ? (*literal->parts)[i].i : 0, element));
  return ConstValue::object(t->count ? t : types.array(element, uint32_t(count)), std::move(chars));
}

auto GlobalScope::Impl::constArrayInit(const Ty* t, Span<Expr*> values, const TypeContext& ctx, int depth, const ConstPlace* into) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  // `char name[]{"text"}`: the literal's characters, as without the braces ([dcl.init.string] 1).
  if (values.size() == 1)
    if (std::optional<ConstValue> chars = constCharArrayFromLiteral(types.unqualified(types.stripRef(t)), values[0], ctx, depth))
      return chars;
  // `{sizeof(T)..., 0}`: a pack's elements each initialize one element of the array.
  if (std::any_of(values.begin(), values.end(), [](Expr* v) { return constIsExpansion(v); }))
  {
    const Ty* array = types.unqualified(types.stripRef(t));
    std::vector<ConstValue> given;
    if (array->kind != TyKind::Array || !constElements(values, ctx, depth, given))
      return std::nullopt;
    if (!array->count)
      return constArrayOf(array->inner, given, depth, nullptr);
    size_t next = 0;
    std::optional<ConstValue> v = constKeeping(keeps, [&] { return constElidedFrom(array, given, next, depth); });
    return next < given.size() ? std::nullopt : v;
  }
  size_t next = 0;
  std::optional<ConstValue> v = constKeeping(keeps, [&] { return constElided(t, values, next, ctx, depth, into); });
  if (v && next < values.size())
    return std::nullopt; // more values than the array holds
  return v;
}

auto GlobalScope::Impl::constElided(const Ty* t, Span<Expr*> values, size_t& next, const TypeContext& ctx, int depth, const ConstPlace* into) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  if (depth > maxNestedLevels)
    return std::nullopt;
  auto element = [&](const Ty* et) -> std::optional<ConstValue> {
    if (et && et->isReference() && next < values.size() && values[next])
      return constKeeping(keeps, [&] { return constMemberFrom(et, values[next++], ctx, depth + 1, true); }); // (`View v{a}`)
    const Ty* eu = types.unqualified(types.stripRef(et));
    if (next >= values.size())
      return constKeeping(keeps, [&] { return constEmpty(eu, true, depth + 1); });
    Expr* x = values[next];
    if (bracesElided(eu, x, x->ty, depth))
      return constKeeping(keeps, [&] { return constElided(eu, values, next, ctx, depth + 1); }); // `Array<int, 3> a = {1, 2, 3}`: the braces of items elided
    ++next;
    return constKeeping(keeps, [&] { return constInitialize(eu, x, ctx, depth + 1, nullptr, true); }); // (a part is copy-initialized, by a list too)
  };
  return constKeeping(keeps, [&] { return constObjectOfParts(t, depth, into, [&] { return values.size() - std::min(next, values.size()); }, element); });
}

auto GlobalScope::Impl::constElidedFrom(const Ty* t, const std::vector<ConstValue>& given, size_t& next, int depth, const std::vector<std::optional<ConstPlace>>* places)
  -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  if (depth > maxNestedLevels)
    return std::nullopt;
  auto element = [&](const Ty* et) -> std::optional<ConstValue> {
    if (next >= given.size())
      return constKeeping(keeps, [&] { return constEmpty(types.unqualified(types.stripRef(et)), true, depth + 1); });
    if (et->isReference() && places && next < places->size())
    {
      const size_t i = next++;
      std::optional<ConstValue> referred = (*places)[i] ? constReferTo(*(*places)[i], et, depth) : std::nullopt;
      return referred ? referred : constConvertTo(given[i], et, depth + 1);
    }
    if (bracesElidedAround(et, given[next], depth))
      return constKeeping(keeps, [&] { return constElidedFrom(et, given, next, depth + 1, places); });
    return constOwnPart(given[next++], et, depth + 1);
  };
  return constKeeping(keeps, [&] { return constObjectOfParts(t, depth, nullptr, [&] { return given.size() - std::min(next, given.size()); }, element); });
}

auto GlobalScope::Impl::constArrayOf(const Ty* element, const std::vector<ConstValue>& given, int depth,
                                     const std::vector<std::optional<ConstPlace>>* places) -> std::optional<ConstValue>
{
  if (!constMayMake(given.size()))
    return std::nullopt;
  std::vector<ConstValue> elements;
  for (size_t next = 0; next < given.size();)
  {
    const size_t first = next;
    const bool elided = bracesElidedAround(element, given[next], depth);
    std::optional<ConstValue> e =
      elided ? constElidedFrom(element, given, next, depth + 1, places) : constOwnPart(given[next++], element, depth + 1);
    if (!e || next == first)
      return std::nullopt;
    elements.push_back(*e);
  }
  const uint32_t count = uint32_t(elements.size());
  return ConstValue::object(types.array(element, count), std::move(elements));
}

auto GlobalScope::Impl::constObjectOfParts(const Ty* t, int depth, const ConstPlace* into, const std::function<size_t()>& left,
                                           const std::function<std::optional<ConstValue>(const Ty*)>& element) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  t = types.unqualified(types.stripRef(t));
  if (t->kind == TyKind::Array)
  {
    size_t count = t->count ? t->count : left();
    if (!constMayMake(count))
      return std::nullopt;
    ConstParts elements(*this, t->count ? t : types.array(t->inner, uint32_t(count)), std::vector<const Ty*>(count, t->inner), into, false);
    for (size_t i = 0; i < count; ++i)
    {
      std::optional<ConstValue> e = element(t->inner);
      if (!e)
        return std::nullopt;
      elements.add(*e);
    }
    return elements.object(nullptr);
  }
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  // (a struct's members take what no constructor it declares does, design.md 30)
  if (!layout || !(constIsAggregate(t, depth, true) || (memberwiseBesideConstructors(layout->decl) && !constInheritsConstructors(*layout))) ||
      !constMayMake(layout->bases.size() + layout->fields.size()))
    return std::nullopt;
  ConstParts parts(*this, t, constPartTypes(*layout), into, layout->readsItself);
  for (const Ty* b : layout->bases)
  {
    std::optional<ConstValue> part = element(b);
    if (!part)
      return std::nullopt;
    parts.add(*part);
  }
  // A union takes one element, for its first member, or none (then the member with a default member initializer, else
  // its first, value-initialized); its other members hold nothing ([dcl.init.aggr] 3.3, 5.5, 16). Until 2026-11-10
  // every member took one: `Agg h{4, 6, 9}` with a union member between gave the union both 6 and 9 and the member
  // after it 0 at compile time, 9 at run time (thread A's battery).
  bool union_ = layout->decl && layout->decl->keyword == Kw::union_;
  size_t unionMember = SIZE_MAX;
  if (union_)
  {
    for (size_t i = 0; i < layout->fields.size() && unionMember == SIZE_MAX; ++i)
      if (!constUnnamedField(*layout, i) && !left() && layout->fields[i]->init)
        unionMember = i;
    for (size_t i = 0; i < layout->fields.size() && unionMember == SIZE_MAX; ++i)
      if (!constUnnamedField(*layout, i) || !layout->fields[i])
        unionMember = i;
  }
  for (size_t i = 0; i < layout->fields.size(); ++i)
  {
    if (union_ && i != unionMember)
    {
      parts.add(ConstValue::unset(layout->fieldTypes[i]));
      continue;
    }
    // (an anonymous struct or union member, `struct T { int tag; union { int a; long long b; }; }`, is an element of
    // its own, `T{1, {7}}` or `T{1, 7}` its first member's: [dcl.init.aggr] 3.1; until 2026-11-10 no constant,
    // thread A's battery. An unnamed bit field takes none.)
    bool anonymousMember = !layout->fields[i];
    std::optional<ConstValue> part = constUnnamedField(*layout, i) && !anonymousMember ? constEmpty(layout->fieldTypes[i], true, depth + 1)
                                    : left()                                       ? element(layout->fieldTypes[i])
                                                                                   : constKeeping(keeps, [&] { return parts.byDefault(*layout, i, depth); });
    if (!part)
      return std::nullopt;
    parts.add(*part);
  }
  return parts.object(layout);
}

auto GlobalScope::Impl::constPartTypes(const ConstClassLayout& layout) -> std::vector<const Ty*>
{
  std::vector<const Ty*> partTypes(layout.bases.begin(), layout.bases.end());
  partTypes.insert(partTypes.end(), layout.fieldTypes.begin(), layout.fieldTypes.end());
  return partTypes;
}

GlobalScope::Impl::ConstParts::ConstParts(Impl& impl, const Ty* t, std::vector<const Ty*> partTypes, const ConstPlace* into, bool readsItself)
  : impl(impl), t(t), partTypes(std::move(partTypes))
{
  if (!into && !readsItself)
    return;
  std::vector<ConstValue> unset;
  for (const Ty* part : this->partTypes)
    unset.push_back(ConstValue::unset(part));
  ConstValue whole = ConstValue::object(t, std::move(unset));
  if (into)
  {
    impl.constWrite(*into, whole);
    place = constResolve(*into);
    return;
  }
  own.push_back(impl.constBinding(constThisSymbol, whole, t));
  own.back().writable = true;
  place = ConstPlace{&own, 0, {}, t};
}

auto GlobalScope::Impl::ConstParts::add(const ConstValue& value) -> void
{
  const size_t k = parts.size();
  parts.push_back(value);
  if (!place || value.isUnset()) // (it is there already, and written to a union's member it would end the one the union holds)
    return;
  ConstPlace at = *place;
  at.path.push_back(k);
  at.type = partTypes[k];
  at.bits = 0;
  impl.constMakeAt(at, value);
}

auto GlobalScope::Impl::ConstParts::byDefault(const ConstClassLayout& layout, size_t i, int depth) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  return constKeeping(keeps, [&] {
    return place && layout.readsItself ? impl.constFieldDefaultOn(layout, i, true, *place, depth) : impl.constFieldDefault(layout, i, true, depth);
  });
}

auto GlobalScope::Impl::ConstParts::object(const ConstClassLayout* layout) -> std::optional<ConstValue>
{
  // (as it is where it stands: one part's initializer may have changed another. Until 2026-12-23 `P p{1, ++p.x}` had x 1 in a
  // constant, silently)
  if (place)
  {
    const std::optional<ConstValue> whole = impl.constRead(*place);
    if (!whole || !whole->isObject() || !whole->parts || whole->parts->size() != parts.size())
      return std::nullopt;
    parts.assign(whole->parts->begin(), whole->parts->end());
  }
  if (layout)
    impl.constFitBitFields(*layout, parts);
  ConstValue made = ConstValue::object(t, std::move(parts));
  made.memberwise = layout && !layout->constructors.empty();
  if (!own.empty())
    constMadeIn(made, own.back());
  return made;
}

auto GlobalScope::Impl::bracesElided(const Ty* et, Expr* value, const Ty* vt, int depth) -> bool
{
  if (!value || value->kind == NodeKind::BraceInitExpr)
    return false;
  Expr* inner = value;
  while (inner->kind == NodeKind::ParenExpr)
    inner = static_cast<ParenExpr*>(inner)->inner;
  return bracesElided(et, inner->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(inner)->literalKind == TokenKind::String,
                      conversionObject(argumentType(inner, vt, types)), depth);
}

auto GlobalScope::Impl::bracesElidedAround(const Ty* et, const ConstValue& value, int depth) -> bool
{
  if (constIsBraceList(value))
    return false;
  const Ty* vt = constTypeOfValue(value);
  const Ty* u = vt ? types.unqualified(types.stripRef(vt)) : nullptr;
  return bracesElided(et, u && u->kind == TyKind::Array && u->inner && types.unqualified(u->inner)->kind == TyKind::Char, vt, depth);
}

auto GlobalScope::Impl::bracesElided(const Ty* et, bool literal, const Ty* vt, int depth) -> bool
{
  if (!et || et->isReference() || depth > maxNestedLevels)
    return false;
  et = types.unqualified(et);
  const Ty* given = vt;
  vt = vt && vt->isKnown() && !types.isDependent(vt) ? types.unqualified(types.stripRef(vt)) : nullptr;
  if (et->kind == TyKind::Array)
  {
    // An array is initialized whole by an array of its own type, and one of characters by a
    // string literal (typed as a pointer to its characters); a string literal for an array of
    // pointers is its first element's (`Array<const char*, 3> a = {"a", "b", "c"}`).
    const Ty* element = et->inner ? types.unqualified(et->inner) : nullptr;
    bool characters = element && (element->kind == TyKind::Char || element->kind == TyKind::Int);
    if (et->count == 0 || (characters && literal) || !vt)
      return false;
    return !(vt->kind == TyKind::Array && vt == et);
  }
  if (et->kind != TyKind::Class || !vt || !constIsAggregate(et, depth, true))
    return false;
  if (vt->kind != TyKind::Class)
    return true; // a number, a pointer, an enumerator: no aggregate is made from one
  return vt != et && !derivesFrom(vt, et) && !convertsByOperator(given, et, 0);
}

auto GlobalScope::Impl::valuesForElement(const Ty* et, const std::vector<ElementValue>& values, size_t start,
                                         const std::function<const Ty*(Expr*)>& typeOf, int depth) -> size_t
{
  if (start >= values.size())
    return 0;
  et = types.unqualified(types.stripRef(et));
  Expr* x = values[start].value;
  bool elidable = (et->kind == TyKind::Array && et->count != 0) || (et->kind == TyKind::Class && constIsAggregate(et, depth, true));
  if (depth > maxNestedLevels || !elidable || !x || x->kind == NodeKind::BraceInitExpr ||
      !bracesElided(et, x, values[start].type ? values[start].type : typeOf(x), depth))
    return 1;
  size_t next = start;
  auto element = [&](const Ty* t) -> bool
  {
    if (next >= values.size())
      return false;
    next += std::max<size_t>(1, valuesForElement(t, values, next, typeOf, depth + 1));
    return true;
  };
  if (et->kind == TyKind::Array)
  {
    for (uint32_t i = 0; i < et->count && element(et->inner); ++i)
    {
    }
    return next - start;
  }
  const ConstClassLayout* layout = constLayoutOf(et, depth);
  if (!layout)
    return 1;
  bool union_ = layout->decl && layout->decl->keyword == Kw::union_;
  for (const Ty* b : layout->bases)
    if (!element(b))
      return next - start;
  for (size_t i = 0; i < layout->fields.size(); ++i)
  {
    if (layout->fields[i] && layout->fields[i]->name.empty())
      continue; // an unnamed bit field: no member (an anonymous struct or union, a null field, is one)
    if (!element(layout->fieldTypes[i]) || union_)
      break;
  }
  return std::max<size_t>(1, next - start);
}

auto GlobalScope::Impl::elementsFromValues(const Ty* et, Span<Expr*> values, const std::function<const Ty*(Expr*)>& typeOf, const Subst* subst,
                                           const LocalStack* locals, Scope* scope) -> size_t
{
  const TyKind kind = types.unqualified(types.stripRef(et))->kind;
  const bool parts = kind == TyKind::Array || kind == TyKind::Class; // (an element of any other type takes one value)
  std::vector<ElementValue> each;
  each.reserve(parts ? values.size() : 0);
  size_t count = 0;
  for (Expr* value : values)
  {
    if (!constIsExpansion(value))
    {
      ++count;
      if (parts)
        each.push_back({value});
      continue;
    }
    Expr* pattern = static_cast<UnaryExpr*>(value)->operand;
    Decl* pack = subst ? packNamedIn(pattern, *subst, 0, locals, scope) : nullptr;
    const Ty* bound = pack ? subst->find(pack) : nullptr;
    if (!countedPack(bound))
      return 0; // (the template's own walk: the bound is the instance's)
    count += bound->args.size();
    if (!parts)
      continue;
    // (until 2026-12-29 an element for each, silently: `const Point list[] = {Ns...}` of four numbers had four)
    const Ty* given = bound->args.empty() ? nullptr : typeOf(value);
    const bool typed = given && given->kind == TyKind::Pack && given->args.size() == bound->args.size();
    for (size_t i = 0; i < bound->args.size(); ++i)
      each.push_back({pattern, typed && given->args[i] ? given->args[i] : types.unknown()});
  }
  if (!parts)
    return count;
  count = 0;
  for (size_t next = 0; next < each.size(); ++count)
    next += std::max<size_t>(1, valuesForElement(et, each, next, typeOf));
  return count;
}

auto GlobalScope::Impl::arrayOfValues(const Ty* array, Span<Expr*> values, const TypeContext& ctx) -> const Ty*
{
  auto typeOf = [&](Expr* x) -> const Ty*
  {
    // (`Ns...` has its pattern's type from the template's own walk, one int: its elements' types are the instance's)
    const bool typed = x->ty && x->ty->isKnown() && !types.isDependent(x->ty);
    if (typed && (x->ty->kind == TyKind::Pack || !constIsExpansion(x)))
      return x->ty;
    return typeOfSignatureExpression(x, ctx);
  };
  Subst storage; // (in a lambda in the pattern of another expansion: an expansion among the values has its packs whole)
  const Subst* whole = withPacksWhole(ctx, storage);
  const size_t count = elementsFromValues(array->inner, values, typeOf, whole, ctx.locals, ctx.scope);
  // (none known: every value an expansion of an empty pack, `T[0]`, as clang has it, whose size is 0)
  const bool none = count == 0 && !values.empty() && std::all_of(values.begin(), values.end(), [&](Expr* x) {
    Decl* pack = constIsExpansion(x) && whole ? packNamedIn(static_cast<UnaryExpr*>(x)->operand, *whole, 0, ctx.locals, ctx.scope) : nullptr;
    const Ty* bound = pack ? whole->find(pack) : nullptr;
    return bound && bound->kind == TyKind::Pack && bound->args.empty();
  });
  return types.array(array->inner, uint32_t(count), none);
}

auto GlobalScope::Impl::constIsAggregate(const Ty* t, int depth, bool anonymousMembers) -> bool
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || !layout->constructors.empty() || constInheritsConstructors(*layout) || (layout->anonymous && !anonymousMembers))
    return false;
  // (a typed union is none, as the walk and codegen have it: a value sets the alternative of its type, `Var v = {1,
  // u32{5}}` with a union member; until 2026-12-01 the braces of its tag were elided, "a value of 5 out of its
  // enumeration's range")
  if (layout->decl && layout->decl->isTypedUnion)
    return false;
  for (Decl* m : membersRead(layout->decl))
    if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Virtual))
      return false;
  return true;
}

auto GlobalScope::Impl::constMemberwiseStruct(const Ty* t, int depth) -> bool
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  return layout && memberwiseBesideConstructors(layout->decl) && !layout->anonymous && !constInheritsConstructors(*layout);
}

auto GlobalScope::Impl::constParenthesizedListIsAnArgument(const Ty* t, int depth) -> bool
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || !layout->decl)
    return false;
  if (constInheritsConstructors(*layout))
    return true;
  for (FunctionDecl* c : layout->constructors)
    if (!(c->flags & DF_Default))
      return true;
  return false;
}

auto GlobalScope::Impl::constBraceInit(const Ty* t, BraceInitExpr* b, const TypeContext& ctx, int depth, const ConstPlace* target) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  bool expands = false;
  for (Expr* a : b->args)
    expands = expands || constIsExpansion(a);
  if (expands)
  {
    // `Point{args...}`: the values the expansion gives, as a brace list's (no brace elision).
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    std::optional<ConstValue> list = constBraceList(b, ctx, depth, &places, &categories);
    return list ? constFromBraceList(*list, t, depth, nullptr, &places, &categories) : std::nullopt;
  }
  // (`Point{.y = 4}` of a struct with constructors: its members, which no constructor takes by name, design.md 30)
  if (constIsAggregate(t, depth, true) || (!b->designators.empty() && constMemberwiseStruct(t, depth)))
  {
    // `W b{a}` with a an object of the aggregate itself or of a class derived from it (as the walk typed it): a copy of a,
    // or of its W, as C++ makes it ([dcl.init.list] 3.2), not its first member initialized from it.
    if (Expr* a = b->args.size() == 1 && b->designators.empty() ? b->args[0] : nullptr;
        a && a->kind != NodeKind::BraceInitExpr && !constIsExpansion(a) && a->ty && a->ty->isKnown() && !types.isDependent(a->ty))
      if (const Ty* given = types.unqualified(types.stripRef(a->ty));
          given == types.unqualified(t) || (given->kind == TyKind::Class && isBaseClass(types.unqualified(t), given)))
        return keeps && constIsPrvalueOf(a, t) ? constKeeping(true, [&] { return constInitialize(types.unqualified(t), a, ctx, depth + 1, target); })
                                               : constConstructFrom(t, b->args, ctx, depth, target);
    return constKeeping(keeps, [&] { return b->designators.empty() ? constArrayInit(t, b->args, ctx, depth, target) : constDesignated(t, b, ctx, depth, target); });
  }
  if (const Ty* list = types.unqualified(types.stripRef(t)); isInitializerList(list) && !list->args.empty())
  {
    // Each element copy-initialized from its own expression ([dcl.init.list] 5), its references bound to what that names, or
    // to temporaries that live as long as the list does.
    std::vector<ConstValue> elements;
    for (Expr* a : b->args)
    {
      std::optional<ConstValue> element = constKeeping(keeps, [&] { return constMemberFrom(list->args[0], a, ctx, depth + 1, true); });
      if (!element)
        return std::nullopt;
      elements.push_back(*element);
    }
    return constInitializerList(list, elements, depth);
  }
  // Not an aggregate: a class taking the list by an InitializerList constructor, or the constructor the elements choose
  // (`T b{a}` copies a by T's own).
  const ConstChosen chosen = constChosenFor(t, b->args, true, depth);
  if (chosen.members)
    return constKeeping(keeps, [&] { return constArrayInit(t, b->args, ctx, depth, target); });
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  std::optional<ConstValue> list = constBraceList(b, ctx, depth, &places, &categories, &chosen.parameters);
  return list ? constFromBraceList(*list, t, depth, &b->args, &places, &categories, target, false, &chosen) : std::nullopt;
}

auto GlobalScope::Impl::constDesignated(const Ty* t, BraceInitExpr* b, const TypeContext& ctx, int depth, const ConstPlace* into) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || !layout->decl)
    return std::nullopt;
  struct Given
  {
    Expr* whole = nullptr;
    std::vector<Expr*> within; // an anonymous member's: the values of its members, and their names
    std::vector<uint32_t> names;
  };
  std::vector<Given> given(layout->fields.size());
  size_t next = 0;
  for (size_t k = 0; k < b->args.size(); ++k)
  {
    Expr* value = b->args[k];
    const uint32_t name = k < b->designators.size() ? b->designators[k] : UINT32_MAX;
    auto named = [&](size_t f)
    {
      return layout->fields[f] ? !layout->fields[f]->name.empty() && layout->fields[f]->name.last().symbol == name
                               : designatedMember(static_cast<ClassDecl*>(layout->fieldTypes[f]->decl), layout->subst, name).member != nullptr;
    };
    size_t i = name == UINT32_MAX ? next : 0; // (a value naming no member: the one after the last named)
    while (i < given.size() && (name == UINT32_MAX ? layout->fields[i] && layout->fields[i]->name.empty() : !named(i)))
      ++i;
    if (i == given.size() || !value || given[i].whole)
      return std::nullopt;
    if (name != UINT32_MAX && !layout->fields[i])
    {
      given[i].within.push_back(value);
      given[i].names.push_back(name);
    }
    else if (!given[i].within.empty() || (name == UINT32_MAX && bracesElided(layout->fieldTypes[i], value, value->ty, depth)))
      return std::nullopt; // (a value for a part of the member, whose braces are left out: not evaluated here)
    else
      given[i].whole = value;
    next = i + 1;
  }
  const bool isUnion = layout->decl->keyword == Kw::union_;
  if (isUnion && std::count_if(given.begin(), given.end(), [](const Given& g) { return g.whole || !g.within.empty(); }) > 1)
    return std::nullopt;
  ConstParts parts(*this, types.unqualified(types.stripRef(t)), constPartTypes(*layout), into, layout->readsItself);
  for (const Ty* base : layout->bases) // (no designator names one)
  {
    std::optional<ConstValue> part = constKeeping(keeps, [&] { return constEmpty(base, true, depth + 1); });
    if (!part)
      return std::nullopt;
    parts.add(*part);
  }
  for (size_t i = 0; i < given.size(); ++i)
  {
    BraceInitExpr within{};
    if (!given[i].within.empty())
    {
      within.kind = NodeKind::BraceInitExpr;
      within.token = given[i].within[0]->token;
      within.args = {given[i].within.data(), uint32_t(given[i].within.size())};
      within.designators = {given[i].names.data(), uint32_t(given[i].names.size())};
      given[i].whole = &within;
    }
    std::optional<ConstValue> part = constKeeping(keeps, [&] {
      const bool direct = given[i].whole && given[i].whole->kind == NodeKind::BraceInitExpr && static_cast<BraceInitExpr*>(given[i].whole)->direct;
      return given[i].whole ? constMemberFrom(layout->fieldTypes[i], given[i].whole, ctx, depth + 1, !direct)
           : isUnion        ? std::optional<ConstValue>(ConstValue::unset(layout->fieldTypes[i])) // (it holds the member named)
                            : parts.byDefault(*layout, i, depth);
    });
    if (!part)
      return std::nullopt;
    parts.add(*part);
  }
  return parts.object(layout);
}

auto GlobalScope::Impl::constConvertTo(std::optional<ConstValue> v, const Ty* t, int depth) -> std::optional<ConstValue>
{
  if (!v || !t)
    return v;
  if (constIsBraceList(*v))
    return constFromBraceList(*v, t, depth, nullptr, nullptr, nullptr, nullptr, true);
  const Ty* u = types.unqualified(types.stripRef(t));
  if (u->kind == TyKind::Lambda && constObjectClass(*v) && constObjectClass(*v)->kind == TyKind::Class)
    if (const std::optional<ConstPath> base = constBasePath(v->type, u, 0))
      return t->isReference() ? constPart(*v, *base) : constSliced(*v, *base); // (the closure that its class derives from)
  if (u->kind != TyKind::Class)
  {
    if (v->isObject() && v->type && !v->type->isBraceList() && types.unqualified(types.stripRef(v->type))->kind == TyKind::Class &&
        (u->isArithmetic() || u->kind == TyKind::Enum || u->kind == TyKind::Pointer))
    {
      if (const std::optional<ConstBound> bound =
            t->isReference() ? constBoundFrom(t, ConstObject{*v, std::nullopt, constReferredPlace(*v, depth)}, false, depth + 1) : std::nullopt)
        return bound->place ? constRead(*bound->place) : bound->made;
      return constScalarFrom(ConstObject{*v, std::nullopt, constReferredPlace(*v, depth)}, t, depth);
    }
    // `const Tile (&all())[3] { return tiles; }`: the array where it is, whose value is its first element's address
    // (constValueIn), as the array a call of it names reads.
    if (t->isReference() && u->kind == TyKind::Array && constIsArrayDecayed(*v, u, depth))
      return v;
    return constAsDeclared(v, t);
  }
  if (v->isObject() && v->type && types.unqualified(types.stripRef(v->type)) == u)
    return t->isReference() ? v : constSliced(*v, {});
  if (v->isObject() && v->type)
    if (std::optional<ConstPath> base = constBasePath(v->type, u, 0); base && !base->empty())
      return t->isReference() ? constPart(*v, *base) : constSliced(*v, *base); // (a reference refers to the object's part)
  if (t->isReference() && constObjectClass(*v))
    if (std::optional<ConstBound> bound = constBoundFrom(t, ConstObject{*v, std::nullopt, constReferredPlace(*v, depth)}, false, depth + 1))
    {
      std::optional<ConstValue> referred = bound->place ? constRead(*bound->place) : std::nullopt;
      if (referred && referred->isObject() && constAddressable(constResolve(*bound->place)))
        referred->target = std::make_shared<const ConstTarget>(constStorageTarget(*bound->place));
      return bound->place ? referred : bound->made;
    }
  return constConstruct(u, {*v}, true, depth);
}

auto GlobalScope::Impl::constTypedUnion(const Ty* t, const ConstClassLayout& layout, const std::vector<ConstValue>& args, bool implicitOnly, int depth, const Span<Expr*>* written,
                                        const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories) -> std::optional<ConstValue>
{
  ClassDecl* def = layout.decl;
  const std::optional<ConstUnion> u = constUnion(t, depth);
  if (args.empty() || !u || !layout.bases.empty())
    return std::nullopt;
  size_t which = SIZE_MAX;
  std::vector<ConstValue> rest; // what the alternative is made of
  std::vector<std::optional<ConstPlace>> restPlaces;
  std::vector<uint8_t> restCategories;
  const bool placed = places && categories && places->size() == args.size() && categories->size() == args.size();
  auto takeFrom = [&](size_t first)
  {
    rest.assign(args.begin() + first, args.end());
    if (placed)
    {
      restPlaces.assign(places->begin() + first, places->end());
      restCategories.assign(categories->begin() + first, categories->end());
    }
  };
  auto object = [&]
  {
    ConstObject o{rest[0]};
    if (placed)
    {
      o.category = restCategories[0];
      o.at = restPlaces[0];
    }
    o.type = written && written->size() == args.size() ? constGivenType((*written)[args.size() - 1]) : nullptr;
    return o;
  };
  if (args[0].kind == ConstValue::Kind::Int && args[0].type && types.unqualified(args[0].type) == u->tagType)
  {
    which = size_t(args[0].i); // `U(U::Text, x)`
    takeFrom(1);
  }
  else if (args.size() == 1)
  {
    const Ty* given = args[0].type ? types.typedUnionValueType(args[0].type) : nullptr; // (a function's: its pointer's)
    size_t found = 0;
    which = constAlternativeFor(*u, given, found);
    takeFrom(0);
    if (!found && constObjectClass(args[0]))
      if (std::optional<std::optional<ConstValue>> made = constMakeFrom(t, object(), implicitOnly, depth + 1))
        return *made;
    if (found != 1)
    {
      // (no alternative, or several, of the value's type: codegen's words, alternativeForValue)
      if (constWhy().empty() && given && !given->isBraceList())
        constWhy() = found ? "a " + types.toString(given, &symbols) + " is ambiguous for the typed union " + types.toString(t, &symbols)
                           : "the typed union " + types.toString(t, &symbols) + " has no alternative of type " + types.toString(given, &symbols);
      return std::nullopt;
    }
  }
  const Ty* alternative = u->alternative(which);
  if (!alternative)
    return std::nullopt;
  // An alternative of an `inline(N)` union kept on the heap: built at run time (design.md 8.5).
  if (def->inlineLimit)
  {
    Subst subst = substFor(t);
    if (constBoxedAlternative(def, alternative, subst.empty() ? nullptr : &subst, depth + 1) != std::optional<bool>(false))
      return std::nullopt;
  }
  // (an object copied or moved by its class's constructor, as run time makes the alternative)
  const Ty* au = types.unqualified(alternative);
  const bool same = rest.size() == 1 && rest[0].type && types.unqualified(types.stripRef(rest[0].type)) == au;
  const std::optional<std::optional<ConstValue>> copied = same && placed ? constMakeFrom(au, object(), false, depth + 1) : std::nullopt;
  std::optional<ConstValue> value = copied                    ? *copied
                                  : same                      ? constConvertTo(rest[0], au, depth + 1)
                                  : au->kind == TyKind::Class ? constConstruct(au, rest, false, depth + 1, nullptr, nullptr, placed ? &restPlaces : nullptr,
                                                                               placed ? &restCategories : nullptr)
                                  : rest.size() == 1          ? constConvertTo(rest[0], au, depth + 1)
                                                              : std::nullopt;
  if (!value)
    return std::nullopt;
  std::vector<ConstValue> alternatives;
  for (size_t i = 0; i < u->storage->fields.size(); ++i)
    alternatives.push_back(i == u->partOf(which) ? *value : ConstValue::unset(u->storage->fieldTypes[i]));
  std::vector<ConstValue> parts;
  for (size_t i = 0; i < layout.fields.size(); ++i)
  {
    std::optional<ConstValue> part = i == u->tagAt     ? constArith().convert(ConstValue::integer(int64_t(which)), u->tagType)
                                   : i == u->storageAt ? std::optional<ConstValue>(ConstValue::object(u->storageType, std::move(alternatives)))
                                                       : constFieldDefault(layout, i, true, depth);
    if (!part)
      return std::nullopt;
    parts.push_back(*part);
  }
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::ConstUnion::partOf(size_t which) const -> size_t
{
  if (which < decl->alternatives.size())
    for (size_t i = 0; i < storage->fields.size(); ++i)
      if (storage->fields[i] == decl->alternatives[which])
        return i;
  return SIZE_MAX;
}

auto GlobalScope::Impl::ConstUnion::alternative(size_t which) const -> const Ty*
{
  const size_t at = partOf(which);
  return at < storage->fieldTypes.size() ? storage->fieldTypes[at] : nullptr;
}

auto GlobalScope::Impl::constUnion(const Ty* t, int depth) -> std::optional<ConstUnion>
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  const ConstClassLayout* layout = t && t->kind == TyKind::Class && !t->isBraceList() ? constLayoutOf(t, depth + 1) : nullptr;
  if (!layout || !layout->decl || !layout->decl->isTypedUnion)
    return std::nullopt;
  ConstUnion u{layout->decl, t};
  for (size_t i = 0; i < layout->fields.size(); ++i)
    if (constHoldsAlternative(*layout, i))
    {
      (layout->fields[i] ? u.tagAt : u.storageAt) = layout->bases.size() + i;
      (layout->fields[i] ? u.tagType : u.storageType) = types.unqualified(layout->fieldTypes[i]);
    }
  u.storage = u.tagType && u.storageType ? constLayoutOf(u.storageType, depth + 1) : nullptr;
  return u.storage ? std::optional<ConstUnion>(u) : std::nullopt;
}

auto GlobalScope::Impl::constAlternativePlace(const ConstUnion& u, const ConstPlace& object, size_t which) -> ConstPlace
{
  ConstPlace at = object;
  at.path.push_back(u.storageAt);
  at.path.push_back(u.partOf(which));
  at.type = u.alternative(which);
  at.bits = 0;
  return at;
}

auto GlobalScope::Impl::constAlternativeFor(const ConstUnion& u, const Ty* value, size_t& found) -> size_t
{
  size_t which = SIZE_MAX;
  found = 0;
  for (size_t k = 0; value && k < u.decl->alternatives.size(); ++k)
    if (const Ty* type = u.alternative(k); type && types.unqualified(type) == value)
    {
      which = k;
      ++found;
    }
  return which;
}

auto GlobalScope::Impl::constHoldAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const std::optional<ConstValue>& v) -> bool
{
  ConstPlace part = object;
  part.path.push_back(u.storageAt);
  part.type = u.storageType;
  part.bits = 0;
  if (v && !v->isUnset())
  {
    if (!constMakeAt(constAlternativePlace(u, object, which), *v)) // (the others hold nothing: constSetPart)
      return false;
  }
  else
  {
    std::vector<ConstValue> none;
    for (const Ty* type : u.storage->fieldTypes)
      none.push_back(ConstValue::unset(type));
    if (!constWrite(part, ConstValue::object(u.storageType, std::move(none))))
      return false;
  }
  part.path.back() = u.tagAt;
  part.type = u.tagType;
  const std::optional<ConstValue> tag = constArith().convert(ConstValue::integer(int64_t(v ? which : u.decl->alternatives.size())), u.tagType);
  return tag && constWrite(part, *tag);
}

auto GlobalScope::Impl::constEndAlternative(const ConstUnion& u, const ConstPlace& object, int depth) -> bool
{
  const std::optional<ConstValue> whole = constRead(object);
  const std::optional<ConstValue> tag = whole ? constUnionTag(*whole, depth) : std::nullopt;
  if (!tag || tag->i < 0 || !u.alternative(size_t(tag->i)))
    return false;
  const ConstPlace at = constAlternativePlace(u, object, size_t(tag->i));
  const std::optional<ConstValue> held = constPartOrUnset(at);
  return held && (held->isUnset() || constDestroy(at.type, *held, depth + 1, &at)) &&
         constHoldAlternative(u, object, 0, std::nullopt);
}

auto GlobalScope::Impl::constReplaceAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const ConstObject& x, bool ends, int depth) -> bool
{
  using Given = GlobalScope::Given;
  const ConstPlace at = constAlternativePlace(u, object, which);
  if (!at.type || depth > maxNestedLevels)
    return false;
  if (u.decl->inlineLimit)
  {
    // (one kept on the heap: at run time, as constTypedUnion)
    const Subst subst = substFor(u.type);
    if (constBoxedAlternative(u.decl, at.type, subst.empty() ? nullptr : &subst, depth + 1) != std::optional<bool>(false))
      return false;
  }
  const Ty* t = types.unqualified(at.type);
  const Ty* own = constObjectClass(x.value);
  auto replacedBy = [&](const std::function<std::optional<ConstValue>()>& make)
  {
    if (!constEndAlternative(u, object, depth))
      return false;
    const std::optional<ConstValue> v = make();
    return v && constHoldAlternative(u, object, which, v);
  };
  if (static_cast<VariableDecl*>(u.decl->alternatives[which])->voidAlternative)
    return replacedBy([&] { return constConstruct(t, {}, false, depth + 1); });
  if (!isObjectType(t) && t->kind != TyKind::Array)
  {
    const std::optional<ConstValue> v = constConvertTo(x.value, t, depth + 1);
    return v && replacedBy([&] { return v; });
  }
  // The object that is made before anything goes, moved to the place.
  auto movedFrom = [&](const std::optional<ConstPlace>& made, bool endsNow)
  {
    const std::optional<ConstValue> v = made ? constRead(*made) : std::nullopt;
    if (!v || !replacedBy([&] { return constCopyGiven(t, *v, made, Given::Ending, depth + 1); }))
      return false;
    if (!endsNow)
      return true;
    const std::optional<ConstValue> left = constPartOrUnset(*made);
    if (left && !left->isUnset() && !constDestroy(t, *left, depth + 1, &*made))
      return false;
    made->binding().owns = false;
    return true;
  };
  const bool prvalue = x.category == std::optional<uint8_t>(0);
  if (t->kind == TyKind::Array)
  {
    // (no operator= to call: a temporary array, whose elements move to their place)
    const std::optional<ConstValue> v = prvalue ? constConvertTo(x.value, t, depth + 1) : std::nullopt;
    return v && movedFrom(constMaterialize(*v, t), false);
  }
  if (own == t && prvalue)
    return movedFrom(x.at ? x.at : constMaterialize(x.value, t), false);
  auto made = [&](ConstObject from) -> std::optional<ConstValue>
  {
    // (x is a temporary by then, as in the program: a constructor that takes its parameter by value moves it)
    if (own && own != t && from.category == std::optional<uint8_t>(0))
      from = ConstObject{from.value, 2, from.at ? from.at : constMaterialize(from.value, own), from.type};
    // x of another type as `T item = x` takes it, but where an operator= of T's own does: as `T(x)`.
    if (const std::optional<std::optional<ConstValue>> object = constMakeFrom(t, from, own != t && !ends, depth + 1))
      return *object;
    if (own == t || !ends)
      return own == t ? std::nullopt : constConvertTo(from.value, t, depth + 1);
    const std::vector<std::optional<ConstPlace>> places{from.at};
    const std::vector<uint8_t> categories{from.category.value_or(0)};
    return constConstruct(t, {from.value}, false, depth + 1, nullptr, nullptr, &places, &categories);
  };
  const auto [given, other] = own ? constGivenTypes(x) : std::pair<const Ty*, const Ty*>(x.type ? x.type : x.value.type, nullptr);
  const bool straight = given && alternativeBuiltInPlace(t, given, ends);
  if (!given || (other && alternativeBuiltInPlace(t, other, ends) != straight))
    return false; // (whether it is const is not known here)
  if (!straight)
  {
    const std::optional<ConstValue> v = made(x);
    return v && movedFrom(constMaterialize(*v, t), ends || own == t);
  }
  return replacedBy([&]() -> std::optional<ConstValue>
  {
    // (x as it is once the alternative is gone: one that refers into it is gone too)
    ConstObject now = x;
    if (x.at)
    {
      const std::optional<ConstValue> v = constRead(*x.at);
      if (!v)
        return std::nullopt;
      now.value = *v;
    }
    return made(now);
  });
}

auto GlobalScope::Impl::constSetAlternative(const ConstUnion& u, const ConstPlace& object, size_t which, const ConstObject& x, int depth) -> bool
{
  const std::optional<ConstValue> whole = constRead(object);
  const std::optional<ConstValue> tag = whole ? constUnionTag(*whole, depth) : std::nullopt;
  const Ty* type = u.alternative(which);
  if (!tag || !type)
    return false;
  if (tag->i != int64_t(which) || types.unqualified(type)->kind != TyKind::Class || !alternativeAssigned(type, constGivenAs(x), u.type).value_or(false))
    return constReplaceAlternative(u, object, which, x, false, depth);
  // (a prvalue is a temporary by then: an operator= that takes its parameter by value moves it)
  ConstObject given = x;
  if (given.category == 0 && given.value.isObject())
    given = ConstObject{x.value, 2, x.at ? x.at : constMaterialize(x.value, type), x.type};
  return constAssignObject(constAlternativePlace(u, object, which), type, given, depth + 1);
}

auto GlobalScope::Impl::constAssignUnion(const ConstUnion& u, const ConstPlace& place, const ConstObject& x, int depth) -> bool
{
  const ConstValue& v = x.value;
  const std::optional<ConstPlace>& from = x.at;
  if (from)
    if (const ConstPlace to = constResolve(place), of = constResolve(*from); to.env == of.env && to.index == of.index && to.path == of.path)
      return true; // `u = u`
  // (a move that a part refuses is none: the copy takes the object that ends)
  const bool move = constGivenAs(x) == GlobalScope::Given::Ending && typedUnionAssigned(u.type, u.decl, true, TraitForm::Plain, depth).value_or(false);
  if (!move && !typedUnionAssigned(u.type, u.decl, false, TraitForm::Plain, depth).value_or(false))
    return false;
  const uint8_t as = move ? 2 : 1;
  const GlobalScope::Given part = move ? GlobalScope::Given::Ending : GlobalScope::Given::ConstLvalue;
  const ConstClassLayout* layout = constLayoutOf(u.type, depth);
  if (!layout || !v.parts || v.parts->size() != layout->bases.size() + layout->fields.size())
    return false;
  auto partOf = [](const ConstPlace& whole, size_t i, const Ty* type)
  {
    ConstPlace part = whole;
    part.path.push_back(i);
    part.type = type;
    part.bits = 0;
    return part;
  };
  for (size_t i = 0; i < layout->fields.size(); ++i)
  {
    const size_t at = layout->bases.size() + i;
    if (at == u.tagAt || at == u.storageAt)
      continue;
    const Ty* type = layout->fieldTypes[i];
    const std::optional<ConstPlace> given = from ? std::optional<ConstPlace>(partOf(*from, at, type)) : std::nullopt;
    if (!constAssignObject(partOf(place, at, type), type, ConstObject{constPartAt(v, at), as, given, GlobalScope::givenType(type, part, types)}, depth + 1))
      return false;
  }
  const std::optional<ConstValue> tag = constUnionTag(v, depth);
  const size_t which = tag && tag->i >= 0 ? size_t(tag->i) : SIZE_MAX, partAt = u.partOf(which);
  const ConstValue storage = constPartAt(v, u.storageAt);
  if (storage.isObject() && storage.parts && partAt < storage.parts->size() && (*storage.parts)[partAt].isUnset())
    return constEndAlternative(u, place, depth) && constHoldAlternative(u, place, which, (*storage.parts)[partAt]); // (a number that nothing was assigned to)
  const std::optional<ConstValue> held = tag ? constUnionAlternative(v, tag->i, depth) : std::nullopt;
  if (!held)
    return false;
  const std::optional<ConstPlace> given = from ? std::optional<ConstPlace>(constAlternativePlace(u, *from, which)) : std::nullopt;
  const Ty* type = u.alternative(which);
  const ConstObject taken{*held, as, given, GlobalScope::givenType(type, part, types)};
  if (types.unqualified(type)->kind != TyKind::Array)
    return constSetAlternative(u, place, which, taken, depth);
  // An array: each element assigned where the same alternative is held, else built in its place.
  const std::optional<ConstValue> whole = constRead(place), old = whole ? constUnionTag(*whole, depth) : std::nullopt;
  if (old && old->i == tag->i && alternativeAssigned(type, part, u.type).value_or(false))
    return constAssignObject(constAlternativePlace(u, place, which), type, taken, depth + 1);
  if (!old || !constEndAlternative(u, place, depth))
    return false;
  const std::optional<ConstValue> copy = constCopyGiven(type, *held, given, part, depth + 1);
  return copy && constHoldAlternative(u, place, which, copy);
}

auto GlobalScope::Impl::constUnionTag(const ConstValue& v, int depth) -> std::optional<ConstValue>
{
  const std::optional<ConstUnion> u = v.isObject() && v.parts && v.type ? constUnion(v.type, depth) : std::nullopt;
  if (!u || u->tagAt >= v.parts->size() || (*v.parts)[u->tagAt].kind != ConstValue::Kind::Int)
    return std::nullopt;
  return (*v.parts)[u->tagAt];
}

auto GlobalScope::Impl::constAlternativeNamed(Expr* index, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // (`u[a]`, a the variable of `for constexpr (auto a : alternatives(U))`, which each statement with a `u[]` is written with:
  // until 2026-12-24 no constant)
  if (index && (index->kind == NodeKind::NameExpr || index->kind == NodeKind::IndexExpr))
  {
    const Ty* t = descriptorTypeOf(index, ctx);
    t = t ? types.stripRef(t) : nullptr;
    size_t at = 0;
    if (t && t->kind == TyKind::Member && Walker::alternativeOf(t, at))
      return ConstValue::integer(int64_t(at), types.sizeType());
  }
  return constValue(index, ctx, depth + 1);
}

auto GlobalScope::Impl::constUnionAlternative(const ConstValue& v, int64_t which, int depth) -> std::optional<ConstValue>
{
  std::optional<ConstValue> tag = constUnionTag(v, depth);
  if (!tag)
    return std::nullopt;
  const std::optional<ConstUnion> u = constUnion(v.type, depth);
  const size_t part = which < 0 ? SIZE_MAX : u->partOf(size_t(which));
  if (part == SIZE_MAX)
    return std::nullopt;
  if (tag->i != which)
  {
    if (constWhy().empty())
      constWhy() = "the typed union holds another alternative";
    return std::nullopt;
  }
  const ConstValue* storage = u->storageAt < v.parts->size() ? &(*v.parts)[u->storageAt] : nullptr;
  if (!storage || !storage->isObject() || !storage->parts || part >= storage->parts->size() || (*storage->parts)[part].isUnset())
    return std::nullopt;
  return (*storage->parts)[part];
}

auto GlobalScope::Impl::constRunChosen(FunctionDecl* ctor, const Ty* t, const ConstClassLayout& layout, const std::vector<ConstValue>& args, const std::vector<const Ty*>& argTypes, bool implicitOnly,
                                        int depth, const std::vector<std::optional<ConstPlace>>* places, const ConstPlace* target, const std::vector<uint8_t>* categories) -> std::optional<ConstValue>
{
  if (ctor->templateParams.empty())
    return constRunConstructor(ctor, t, args, depth + 1, nullptr, nullptr, places, target, categories);
  // `template<class T1, class T2> GamePair(T1&& key, T2&& value)`: its parameters as the
  // arguments deduce them, with the class's (an lvalue's a reference: `Box(U&& u) :
  // held(forward<U>(u))` given an lvalue copies it).
  Subst own = layout.subst;
  deduceCall(ctor, declaredTypeOf(ctor, layout.subst.empty() ? nullptr : &layout.subst, 0), argTypes, own);
  if (!fillDefaultTemplateArgs(ctor, own))
    return std::nullopt;
  for (Decl* p : ctor->templateParams)
    if (const Ty* bound = own.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
      return std::nullopt;
  if (implicitOnly && ctor->explicitCondition && isExplicit(ctor, &own))
    return std::nullopt; // `explicit(!isConvertible<U, T>)` true for these arguments: no implicit conversion
  return constRunConstructor(ctor, t, args, depth + 1, &own, nullptr, places, target, categories);
}

auto GlobalScope::Impl::constConstruct(const Ty* t, const std::vector<ConstValue>& args, bool implicitOnly, int depth, const Span<Expr*>* written, const ConstPlace* target,
                                        const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstChosen* chosen)
  -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  t = types.unqualified(types.stripRef(t));
  if (depth > 512)
    return std::nullopt;
  const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth) : nullptr;
  const bool typedUnion = layout && layout->decl && layout->decl->isTypedUnion;
  // One object: what makes a t of it, the copy and move constructors among them. Where nothing does, it may be the value of a
  // struct's first member, or a typed union's alternative.
  if (const Ty* own = args.size() == 1 ? constObjectClass(args[0]) : nullptr; own && (own == t || !typedUnion))
  {
    ConstObject given{args[0]};
    Expr* only = written && written->size() == 1 ? (*written)[0] : nullptr;
    Expr* source = nullptr;
    if (categories && categories->size() == 1)
      given.category = (*categories)[0];
    else if (only)
      given.category = constCategory(only, source);
    if (places && places->size() == 1)
      given.at = (*places)[0];
    given.type = constGivenType(only);
    if (std::optional<std::optional<ConstValue>> made = constMakeFrom(t, given, implicitOnly, depth, target))
      return *made;
  }
  if (!layout)
    return std::nullopt;
  if (typedUnion)
    return constTypedUnion(t, *layout, args, implicitOnly, depth, written, places, categories);
  // An aggregate's values fill its bases and members in order, as does a struct's where no constructor it declares
  // takes them (design.md 30, below).
  auto memberwise = [&]() -> std::optional<ConstValue>
  {
    if (implicitOnly && !args.empty())
      return std::nullopt;
    if (layout->anonymous && !args.empty())
      return std::nullopt; // (an aggregate with an anonymous member: not initialized from values here)
    if (args.empty())
      return constEmpty(t, true, depth + 1);
    ConstParts parts(*this, t, constPartTypes(*layout), nullptr, layout->readsItself);
    size_t next = 0;
    // (each value makes a part of its own, by its category, as a brace list's elements do: `Pair{a, T(2)}` copies a)
    const bool placed = places && categories && places->size() == args.size() && categories->size() == args.size();
    auto partOf = [&](const Ty* pt) {
      const size_t i = next++;
      if (pt->isReference() && placed)
      {
        std::optional<ConstPlace> at = (*categories)[i] != 0 ? (*places)[i] : std::nullopt;
        if (const Ty* object = (*categories)[i] == 0 && constTempList() ? constObjectClass(args[i]) : nullptr;
            object && object->kind == TyKind::Class && (types.unqualified(pt->inner) == object || isBaseClass(types.unqualified(pt->inner), object)))
          at = constMaterialize(args[i], object, keeps); // (`Holder h(Text(5))`)
        std::optional<ConstValue> referred = at ? constReferTo(*at, pt, depth) : std::nullopt;
        return referred ? referred : constConvertTo(args[i], pt, depth + 1);
      }
      if (!placed || args[i].elementCategory)
        return constOwnPart(args[i], pt, depth + 1);
      ConstValue value = args[i];
      constMarkElement(value, (*places)[i], (*categories)[i], written && written->size() == args.size() ? (*written)[i] : nullptr);
      return constOwnPart(value, pt, depth + 1);
    };
    for (const Ty* b : layout->bases)
    {
      std::optional<ConstValue> part = next < args.size() ? partOf(b) : constEmpty(b, true, depth + 1);
      if (!part)
        return std::nullopt;
      parts.add(*part);
    }
    for (size_t i = 0; i < layout->fields.size(); ++i)
    {
      std::optional<ConstValue> part = constUnnamedField(*layout, i) ? constEmpty(layout->fieldTypes[i], true, depth + 1)
                                      : next < args.size()          ? partOf(layout->fieldTypes[i])
                                                                    : constKeeping(keeps, [&] { return parts.byDefault(*layout, i, depth); });
      if (!part)
        return std::nullopt;
      parts.add(*part);
    }
    return next < args.size() ? std::nullopt : parts.object(layout);
  };
  if (layout->constructors.empty() && !constInheritsConstructors(*layout))
    return memberwise();
  if (chosen && chosen->constructor && !chosen->parameters.empty()) // (chosen by the arguments as written, whose values are the parameters they made)
  {
    FunctionDecl* ctor = chosen->constructor;
    return !chosen->inheritedFrom ? constRunChosen(ctor, t, *layout, args, chosen->types, implicitOnly, depth, places, target, categories)
                                  : constRunInherited(ctor, chosen->inheritedFrom, t, args, chosen->types, depth, places, categories, target);
  }
  std::vector<const Ty*> argTypes;
  for (const ConstValue& a : args)
    argTypes.push_back(constTypeOfValue(a));
  // The constructor the arguments choose: the one rule (design.md 24, chooseConstructor), as codegen
  // runs it, among the class's own constructors and those it inherits by `using Base::Base;` (for an
  // implicit conversion, those that convert: as the walk converts, all but those explicit, or
  // explicit(cond) with cond true for the class's arguments; isExplicit). An ambiguous choice by the
  // values' types is made again by the arguments' types as written.
  // The arguments as written, where the walk typed them, with their value categories (an lvalue's
  // type a reference), as overload resolution sees them: by the values' types alone every argument
  // was an rvalue, so `Pair<M, M> p(m, n)` chose Pair(A&&, B&&) and moved from m and n at compile
  // time only (language/consteval_forwarding_constructor_copies_lvalue); else the values' types.
  // (A class object's, a scalar's and an enumerator's, where an lvalue binds what an rvalue does
  // not: a string literal, an lvalue array, stays the value's pointer, as the values' types gave
  // it. A scalar's too since D, 2026-11-06: `C c(x)` with an int x chose C(int&&) over
  // C(const int&) at compile time, 22 where run time gave 12, a silent wrong answer, and
  // Tuple<int, int&>(a, b) deduced its forwarding constructor's UT as int, no constant.)
  auto byCategory = [&](const Ty* at) { return at && (at->kind == TyKind::Class || at->isArithmetic() || at->kind == TyKind::Enum); };
  std::vector<const Ty*> typed = argTypes;
  bool typedWritten = written && written->size() == args.size();
  for (size_t i = 0; typedWritten && i < typed.size(); ++i)
    if (Expr* a = (*written)[i]; a && a->ty && a->ty->isKnown() && !types.isDependent(a->ty) && !mentionsUnknown(a->ty) && !constIsExpansion(a) &&
                                 byCategory(types.unqualified(types.stripRef(a->ty))))
      typed[i] = argumentType(a, a->ty, types);
    else if (a && a->kind == NodeKind::BraceInitExpr)
    {
      // A brace list as codegen presents it, each element's type (braceListType): the value's type is its first element's
      // alone, which overload resolution takes for elements it cannot rank yet, so `Set({'a', 'b'})` chose Set(InitData),
      // InitData an aggregate of two u64, over `template<typename C, i32 N> Set(const C (&chars)[N])` at compile time only
      // (until 2026-11-29: a silent wrong answer, Unreal's FAsciiSet).
      if (const Ty* list = braceListType(a, initializerListDecl(), types))
        typed[i] = list;
    }
  // (Else by the categories constArguments gave: `new (node) E(forward<Args>(args)...)`, Map's node.)
  if (!typedWritten && categories && categories->size() == args.size())
    for (size_t i = 0; i < typed.size(); ++i)
      if (const Ty* at = typed[i] ? types.unqualified(types.stripRef(typed[i])) : nullptr; byCategory(at) && (*categories)[i] != 0)
      {
        bool readOnly = places && i < places->size() && (*places)[i] && !(*places)[i]->writable();
        const Ty* object = readOnly ? types.qualified(at, true, false) : at;
        typed[i] = (*categories)[i] == 1 ? types.lref(object) : types.rref(object);
      }
  std::vector<const Ty*> chosenTypes = typed; // the argument types the choice was made with
  bool ambiguous = false;
  const Ty* inheritedFrom = nullptr;
  FunctionDecl* ctor = chooseConstructor(t, typed, nullptr, &inheritedFrom, implicitOnly, &ambiguous);
  // (None those take, `W(int& x)` given a's value: by every argument as written, an lvalue a
  // reference parameter binds, a brace list as the list it is.)
  if ((ambiguous || !ctor) && typedWritten)
  {
    std::vector<const Ty*> all = argTypes;
    for (size_t i = 0; i < all.size(); ++i)
      if (Expr* a = (*written)[i]; a && a->ty && a->ty->isKnown() && !types.isDependent(a->ty) && !mentionsUnknown(a->ty))
        all[i] = argumentType(a, a->ty, types);
      else if (a && a->kind == NodeKind::BraceInitExpr)
      {
        if (const Ty* list = braceListType(a, initializerListDecl(), types))
          all[i] = list;
      }
    ctor = chooseConstructor(t, all, nullptr, &inheritedFrom, implicitOnly, &ambiguous);
    chosenTypes = all;
  }
  // (Nor by them, with no argument as written: by the categories constArguments gave, every
  // argument's, an lvalue's type a reference, as the written arguments' are above: `R(a...)`
  // of a pack of int& given to `R(int& x)`; D, 2026-11-06: by the values' types an int rvalue,
  // which no `int&` takes, and Tuple<int, int&>(a, b) was no constant.)
  if ((ambiguous || !ctor) && !typedWritten && categories && categories->size() == args.size())
  {
    std::vector<const Ty*> all = argTypes;
    for (size_t i = 0; i < all.size(); ++i)
      if (const Ty* at = all[i] ? types.unqualified(types.stripRef(all[i])) : nullptr; at && (*categories)[i] != 0)
      {
        bool readOnly = places && i < places->size() && (*places)[i] && !(*places)[i]->writable();
        const Ty* object = readOnly ? types.qualified(at, true, false) : at;
        all[i] = (*categories)[i] == 1 ? types.lref(object) : types.rref(object);
      }
    ambiguous = false;
    ctor = chooseConstructor(t, all, nullptr, &inheritedFrom, implicitOnly, &ambiguous);
    chosenTypes = all;
  }
  if (!ctor && !ambiguous && !inheritedFrom && memberwiseBesideConstructors(layout->decl) && !args.empty() &&
      memberwiseTakes(t, layout->decl, chosenTypes))
    return memberwise(); // a struct's members take what no constructor it declares does (design.md 30)
  if (!ctor || ambiguous || (ctor->flags & DF_Delete))
    return std::nullopt; // (a deleted one: no constant; codegen's call of it is an error)
  if (!inheritedFrom)
    return constRunChosen(ctor, t, *layout, args, chosenTypes, implicitOnly, depth, places, target, categories); // (a reference parameter refers to its argument's place)
  return constRunInherited(ctor, inheritedFrom, t, args, chosenTypes, depth, places, categories, target);
}

auto GlobalScope::Impl::constBraceList(BraceInitExpr* b, const TypeContext& ctx, int depth, std::vector<std::optional<ConstPlace>>* places,
                                       std::vector<uint8_t>* categories, const ConstParameters* parameters) -> std::optional<ConstValue>
{
  if (!b->designators.empty() || !constMayMake(b->args.size()))
    return std::nullopt;
  std::vector<ConstValue> elements;
  if (!constElements(b->args, ctx, depth, elements, places, categories, parameters))
    return std::nullopt;
  const Ty* first = nullptr;
  for (const ConstValue& v : elements)
    if (!first)
      first = v.type;
  Decl* list = initializerListDecl();
  if (!elements.empty() && (!first || !list))
    return std::nullopt;
  ConstValue v = ConstValue::object(nullptr, std::move(elements));
  if (first)
    v.type = types.braceList(list, first);
  return v;
}

auto GlobalScope::Impl::constElements(Span<Expr*> args, const TypeContext& ctx, int depth, std::vector<ConstValue>& elements,
                                      std::vector<std::optional<ConstPlace>>* places, std::vector<uint8_t>* categories, const ConstParameters* parameters) -> bool
{
  std::vector<std::optional<ConstPlace>> ownPlaces;
  std::vector<uint8_t> ownCategories;
  auto mayBeObject = [&](Expr* a) {
    if (!a || a->kind == NodeKind::BraceInitExpr || a->kind == NodeKind::LiteralExpr)
      return false; // (a list's own elements are marked)
    const Ty* t = a->ty && a->ty->isKnown() && !types.isDependent(a->ty) ? types.unqualified(types.stripRef(a->ty)) : nullptr;
    return !t || t->kind == TyKind::Class || t->kind == TyKind::Lambda || t->kind == TyKind::Pack;
  };
  if (!places && std::any_of(args.begin(), args.end(), mayBeObject))
  {
    places = &ownPlaces;
    categories = &ownCategories;
  }
  if (!constArguments(args, ctx, depth, elements, places, categories, nullptr, parameters))
    return false;
  if (places && categories && places->size() == elements.size() && categories->size() == elements.size())
    for (size_t i = 0; i < elements.size(); ++i)
    {
      constMarkElement(elements[i], (*places)[i], (*categories)[i], elements.size() == args.size() ? args[i] : nullptr);
      if (i + 1 < elements.size())
        constAsEvaluated(elements[i], depth);
    }
  return true;
}

auto GlobalScope::Impl::constAsEvaluated(ConstValue& v, int depth) -> bool
{
  if (!v.isObject() || !v.parts || !v.type)
    return false;
  if (v.type->isBraceList())
  {
    std::vector<ConstValue> elements;
    for (size_t i = 0; i < v.parts->size(); ++i)
      if (ConstValue element = (*v.parts)[i]; constAsEvaluated(element, depth))
      {
        if (elements.empty())
          elements = *v.parts;
        elements[i] = std::move(element);
      }
    if (elements.empty())
      return false;
    v.parts = std::make_shared<const std::vector<ConstValue>>(std::move(elements));
    return true;
  }
  if (v.elementCategory < 2)
    return false;
  std::optional<ConstPlace> at = constReferredPlace(v, depth);
  std::optional<ConstValue> now = at ? constRead(*at) : std::nullopt;
  if (!now || now->parts == v.parts)
    return false;
  std::optional<ConstPlace> then = constMaterialize(v, v.type);
  if (!then)
    return false;
  then->binding().owns = false; // (no object of the program: nothing destroys it)
  then->binding().value.elementCategory = 0;
  v.target = std::make_shared<const ConstTarget>(constStorageTarget(*then));
  return true;
}

void GlobalScope::Impl::constMarkElement(ConstValue& v, const std::optional<ConstPlace>& at, uint8_t category, Expr* written)
{
  if (!v.isObject() || !v.type || v.type->isBraceList() || types.unqualified(types.stripRef(v.type))->kind == TyKind::Array)
    return;
  v.elementCategory = uint8_t(category + 1);
  const Ty* type = constGivenType(written);
  v.elementConst = type ? types.stripRef(type)->isConst : at && at->isConstant();
  if (at && constAddressable(constResolve(*at)))
    v.target = std::make_shared<const ConstTarget>(constStorageTarget(*at));
}

auto GlobalScope::Impl::constOwnPart(const ConstValue& v, const Ty* t, int depth) -> std::optional<ConstValue>
{
  if (v.elementCategory > 1 && t && t->isReference())
    if (const std::optional<ConstPlace> at = constReferredPlace(v, depth))
      if (std::optional<ConstValue> referred = constReferTo(*at, t, depth))
        return referred;
  if (t && t->isReference() && v.isScalar())
  {
    if (constWhy().empty())
      constWhy() = "a reference to a number that a list within a list names"; // (constMarkElement marks objects alone)
    return std::nullopt;
  }
  if (!v.elementCategory || !t || t->isReference())
    return constConvertTo(v, t, depth);
  const uint8_t category = uint8_t(v.elementCategory - 1);
  const Ty* own = types.unqualified(types.stripRef(v.type));
  const Ty* u = types.unqualified(t);
  std::optional<ConstPlace> at = constReferredPlace(v, depth);
  if (at && v.elementConst)
    at->readOnly = true;
  ConstValue element = v;
  element.elementCategory = 0;
  element.elementConst = false;
  if (std::optional<std::optional<ConstValue>> made = constMakeFrom(u, ConstObject{element, category, at}, true, depth))
  {
    if (*made)
      (*made)->target = nullptr;
    return *made;
  }
  if (category == 0 && !at && constDestroyRunsCode(own))
    at = constMaterialize(element, own);
  if (u->kind != TyKind::Class)
    return constConvertTo(element, t, depth);
  std::vector<std::optional<ConstPlace>> places{at};
  std::vector<uint8_t> categories{category};
  return constConstruct(u, {element}, true, depth + 1, nullptr, nullptr, &places, &categories);
}

auto GlobalScope::Impl::constFromBraceList(const ConstValue& list, const Ty* t, int depth, const Span<Expr*>* written,
                                           const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* target, bool copyList,
                                           const ConstChosen* chosen) -> std::optional<ConstValue>
{
  const Ty* u = types.unqualified(types.stripRef(t));
  const std::vector<ConstValue>& elements = *list.parts;
  if (depth > maxNestedLevels)
    return std::nullopt;
  // (a list that came as a value, an argument or another list's element: its objects as constElements marked them)
  std::vector<std::optional<ConstPlace>> markedPlaces;
  std::vector<uint8_t> markedCategories;
  if (!places && std::any_of(elements.begin(), elements.end(), [](const ConstValue& v) { return v.elementCategory != 0; }))
  {
    for (const ConstValue& v : elements)
    {
      markedPlaces.push_back(v.elementCategory ? constReferredPlace(v, depth) : std::nullopt);
      if (markedPlaces.back() && v.elementConst)
        markedPlaces.back()->readOnly = true;
      markedCategories.push_back(v.elementCategory ? uint8_t(v.elementCategory - 1) : uint8_t(0));
    }
    places = &markedPlaces;
    categories = &markedCategories;
  }
  if (isInitializerList(u))
    return constInitializerList(u, elements, depth);
  if (u->kind == TyKind::Array)
  {
    if (u->count)
    {
      size_t next = 0;
      std::optional<ConstValue> v = constElidedFrom(u, elements, next, depth, places);
      return next < elements.size() ? std::nullopt : v; // (more values than the array holds)
    }
    return elements.empty() ? std::nullopt : constArrayOf(u->inner, elements, depth, places);
  }
  if (u->kind == TyKind::Vector)
    return constVectorFrom(u, elements, depth + 1); // `return {x, y};` of an SSE vector: its lanes, the rest zero
  if (elements.empty())
    return constEmpty(u, true, depth + 1); // `{}`: value-initialized
  if (isObjectType(u))
  {
    if (u->kind == TyKind::Class)
      if (std::optional<std::optional<ConstValue>> v = constByInitializerList(u, elements, depth, target, written))
        return *v;
    // `{make(Is)...}` of a std::Array, whose values are its member array's: an aggregate a part of which takes several of
    // them, its braces elided (until 2026-12-22 no constant).
    if (u->kind == TyKind::Class && constElidesPart(u, elements, depth))
    {
      size_t next = 0;
      std::optional<ConstValue> v = constElidedFrom(u, elements, next, depth + 1, places);
      return next < elements.size() ? std::nullopt : v;
    }
    const Ty* only = copyList && elements.size() == 1 ? constObjectClass(elements[0]) : nullptr;
    const bool converting = only && (only == u || (only->kind == TyKind::Class && u->kind == TyKind::Class && isBaseClass(u, only)));
    return constConstruct(u, elements, converting, depth + 1, written, target, places && places->size() == elements.size() ? places : nullptr,
                          categories && categories->size() == elements.size() ? categories : nullptr, chosen);
  }
  if (elements.size() != 1 || constIsBraceList(elements[0]))
    return std::nullopt;
  if (const Ty* own = constObjectClass(elements[0]); own && own->kind == TyKind::Class && u->isScalar())
  {
    // (`{object}` for a number: what the object's conversion function gives, run on it where it is)
    ConstObject object{elements[0], std::nullopt, std::nullopt};
    object.value.elementCategory = 0;
    object.value.elementConst = false;
    if (places && categories && places->size() == 1 && categories->size() == 1)
    {
      object.at = (*places)[0];
      object.category = (*categories)[0];
    }
    return constScalarFrom(object, u, depth + 1);
  }
  return constAsDeclared(elements[0], t);
}

auto GlobalScope::Impl::constElidesPart(const Ty* u, const std::vector<ConstValue>& elements, int depth) -> bool
{
  const ConstClassLayout* layout = constIsAggregate(u, depth, true) ? constLayoutOf(u, depth) : nullptr;
  if (!layout || (elements.size() == 1 && !bracesElidedAround(u, elements[0], depth)))
    return false; // (a value of the class itself, or of one derived from it or converting to it: the whole object's)
  size_t next = 0;
  for (const Ty* b : layout->bases)
    if (next < elements.size() && bracesElidedAround(b, elements[next++], depth))
      return true;
  for (size_t i = 0; i < layout->fields.size() && next < elements.size(); ++i)
    if ((!constUnnamedField(*layout, i) || !layout->fields[i]) && bracesElidedAround(layout->fieldTypes[i], elements[next++], depth))
      return true;
  return false;
}

auto GlobalScope::Impl::constVectorFrom(const Ty* u, const std::vector<ConstValue>& values, int depth) -> std::optional<ConstValue>
{
  u = types.unqualified(types.stripRef(u));
  if (values.size() == 1 && constIsObjectOf(values[0], u))
    return values[0]; // `__m128 b{a}`: a copy
  if (u->kind != TyKind::Vector || !u->inner || values.size() > u->count || depth > maxNestedLevels)
    return std::nullopt;
  std::vector<ConstValue> lanes;
  for (size_t i = 0; i < u->count; ++i)
  {
    std::optional<ConstValue> lane = i < values.size() ? constConvertTo(values[i], u->inner, depth + 1) : constConverted(ConstValue::integer(0), u->inner);
    if (!lane || !lane->isScalar())
      return std::nullopt;
    lanes.push_back(*lane);
  }
  return ConstValue::object(u, std::move(lanes));
}

auto GlobalScope::Impl::constInitializerList(const Ty* u, const std::vector<ConstValue>& elements, int depth) -> std::optional<ConstValue>
{
  const ConstClassLayout* layout = constLayoutOf(u, depth);
  if (!layout || !layout->bases.empty() || layout->fields.size() != 2 || u->args.empty() || !constMayMake(elements.size()))
    return std::nullopt;
  const Ty* pt = types.unqualified(layout->fieldTypes[0]);
  const Ty* nt = types.unqualified(layout->fieldTypes[1]);
  if (pt->kind != TyKind::Pointer || !pt->inner || !nt->isArithmetic())
    return std::nullopt;
  std::vector<ConstValue> converted;
  for (const ConstValue& e : elements)
  {
    std::optional<ConstValue> c = constOwnPart(e, u->args[0], depth + 1);
    if (!c)
      return std::nullopt;
    converted.push_back(*c);
  }
  std::optional<ConstValue> count = constConverted(ConstValue::integer(int64_t(converted.size())), nt);
  if (!count)
    return std::nullopt;
  ConstValue items = ConstValue::integer(0, pt);
  if (!converted.empty())
  {
    const Ty* backingType = types.array(pt->inner, uint32_t(converted.size())); // (before the move: constString's note)
    ConstValue backing = ConstValue::object(backingType, std::move(converted));
    if (std::optional<ConstPlace> array = constDestroyRunsCode(backingType) || constUnsettled(backing) ? constMaterialize(backing, backingType) : std::nullopt)
    {
      array->binding().listArray = true;
      ConstTarget first = constStorageTarget(*array);
      first.path.push_back(0);
      items = ConstValue::address(pt, std::move(first));
    }
    else
      items = ConstValue::pointer(pt, backing.parts, 0);
  }
  return ConstValue::object(u, {items, *count});
}

auto GlobalScope::Impl::constHasPartsAsGiven(const ConstValue& v, const Ty* t, int depth) -> bool
{
  if (t->kind == TyKind::Array || t->kind == TyKind::Lambda || v.memberwise)
    return true;
  const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth) : nullptr;
  return layout && ((layout->decl && layout->decl->isTypedUnion) || constIsAggregate(t, depth, true));
}

auto GlobalScope::Impl::constKeeps() -> bool&
{
  static thread_local bool keeps = false;
  return keeps;
}

auto GlobalScope::Impl::constIsPrvalueOf(Expr* e, const Ty* t) -> bool
{
  Expr* source = nullptr;
  const Ty* given = constGivenType(e);
  return given && !given->isReference() && types.unqualified(given) == types.unqualified(types.stripRef(t)) && constCategory(e, source) == 0;
}

auto GlobalScope::Impl::constKeepNone(size_t since) -> void
{
  std::vector<ConstBinding>* temps = constTempList();
  for (size_t i = since; temps && i < temps->size(); ++i)
    (*temps)[i].kept = false;
}

auto GlobalScope::Impl::constKeepBound(std::vector<ConstBinding>& env, size_t at, size_t since, ConstPlace* bound) -> size_t
{
  std::vector<ConstBinding>* temps = constTempList();
  for (size_t i = since; temps && temps != &env && i < temps->size(); ++i)
    if ((*temps)[i].kept)
    {
      constKeepTemporary(ConstPlace{temps, i, {}, (*temps)[i].type}, env);
      std::rotate(env.begin() + ptrdiff_t(at), env.end() - 1, env.end()); // (made before the variable, destroyed after it)
      if (bound && bound->env == temps && bound->index == i)
      {
        bound->env = &env;
        bound->index = at;
      }
      constFoundIn(env, at++);
    }
  return at;
}

auto GlobalScope::Impl::constFoundIn(std::vector<ConstBinding>& env, size_t from) -> void
{
  for (size_t i = from; i < env.size(); ++i)
    if (auto it = env[i].serial ? constStorage().find(env[i].serial) : constStorage().end(); it != constStorage().end())
    {
      it->second.env = &env;
      it->second.index = i;
    }
}

auto GlobalScope::Impl::constKeepListArrays(std::vector<ConstBinding>& env, size_t at, int depth) -> size_t
{
  std::vector<ConstBinding>* temps = constTempList();
  if (!temps || temps == &env || !constHasListArray(*temps))
    return at;
  std::vector<ConstBinding> kept;
  std::function<void(const ConstValue&)> keep = [&](const ConstValue& value) {
    const Ty* t = value.isObject() && value.type && value.parts ? types.unqualified(types.stripRef(value.type)) : nullptr;
    if (t && isInitializerList(t))
    {
      const ConstValue& first = value.parts->front();
      if (first.isPointer() && first.parts)
        for (const ConstValue& element : *first.parts) // (`{{a}, {b}}`: lists, whose destruction runs no code, with arrays of theirs)
          keep(element);
      auto it = first.isAddress() && first.target && first.target->storage ? constStorage().find(first.target->storage) : constStorage().end();
      if (it == constStorage().end() || it->second.env != temps || !(*temps)[it->second.index].listArray)
        return;
      ConstBinding& temporary = (*temps)[it->second.index];
      temporary.listArray = false;
      const ConstValue array = temporary.value;
      keep(array); // (made before it, destroyed after it)
      kept.push_back(temporary);
      kept.back().symbol = constHiddenSymbol;
      temporary.owns = false;
      temporary.serial = 0; // (its serial names the array where it is now)
    }
    else if (t && constHasPartsAsGiven(value, t, depth))
      for (const ConstValue& part : *value.parts)
        keep(part);
  };
  const ConstValue value = env[at].value;
  keep(value);
  if (kept.empty())
    return at;
  env.insert(env.begin() + ptrdiff_t(at), std::make_move_iterator(kept.begin()), std::make_move_iterator(kept.end()));
  constFoundIn(env, at);
  return at + kept.size();
}

auto GlobalScope::Impl::constReleaseListArrays(const ConstValue& v, std::vector<ConstBinding>& temps, int depth) -> ConstValue
{
  const Ty* t = v.isObject() && v.type && v.parts ? types.unqualified(types.stripRef(v.type)) : nullptr;
  if (!t)
    return v;
  auto releasedParts = [&](const std::vector<ConstValue>& given) {
    std::vector<ConstValue> parts;
    for (const ConstValue& part : given)
      parts.push_back(constReleaseListArrays(part, temps, depth));
    return std::make_shared<const std::vector<ConstValue>>(std::move(parts));
  };
  ConstValue released = v;
  if (isInitializerList(t))
  {
    std::vector<ConstValue> parts = *v.parts;
    ConstValue& first = parts.front();
    if (first.isPointer() && first.parts) // (a list of lists: theirs too, as below)
      first = ConstValue::pointer(first.type, releasedParts(*first.parts), first.i);
    else
    {
      auto it = first.isAddress() && first.target && first.target->storage ? constStorage().find(first.target->storage) : constStorage().end();
      if (it == constStorage().end() || it->second.env != &temps || !temps[it->second.index].listArray)
        return v;
      ConstBinding& array = temps[it->second.index];
      array.owns = array.listArray = false;
      const ConstValue elements = constReleaseListArrays(ConstValue(array.value), temps, depth);
      first = ConstValue::pointer(first.type, elements.parts, 0);
    }
    released.parts = std::make_shared<const std::vector<ConstValue>>(std::move(parts));
  }
  else if (constHasPartsAsGiven(v, t, depth))
    released.parts = releasedParts(*v.parts);
  return released;
}

auto GlobalScope::Impl::constByInitializerList(const Ty* u, const std::vector<ConstValue>& elements, int depth, const ConstPlace* target,
                                               const Span<Expr*>* written) -> std::optional<std::optional<ConstValue>>
{
  const ConstClassLayout* layout = constLayoutOf(u, depth);
  if (!layout || depth > maxNestedLevels)
    return std::nullopt;
  // The list as overload resolution sees it, as code generation presents it: as written, where the walk typed every element
  // (braceListType: an lvalue's type a reference), else by the values' types.
  auto typed = [&](const Ty* t) { return t && t->isKnown() && !types.isDependent(t) && !mentionsUnknown(t); };
  const Ty* list = nullptr;
  if (written && written->size() == elements.size())
  {
    BraceInitExpr b{};
    b.kind = NodeKind::BraceInitExpr;
    b.args = *written;
    list = braceListType(&b, initializerListDecl(), types);
    const Ty* each = list ? list->inner : nullptr;
    if (!each || each->kind != TyKind::Pack || each->args.size() != elements.size() ||
        !std::all_of(each->args.begin(), each->args.end(), typed))
      list = nullptr;
  }
  if (!list && !elements.empty())
  {
    std::vector<const Ty*> each;
    for (const ConstValue& v : elements)
      each.push_back(constTypeOfValue(v));
    if (std::all_of(each.begin(), each.end(), typed))
      list = types.braceList(initializerListDecl(), each[0], Span<const Ty*>{each.data(), uint32_t(each.size())}, {});
  }
  if (!list)
  {
    // (elements of no known type: no constant where an InitializerList constructor might take them)
    for (FunctionDecl* c : layout->constructors)
      if (isListConstructor(c, layout->subst))
        return std::optional<ConstValue>{};
    return std::nullopt;
  }
  const Ty* inheritedFrom = nullptr;
  bool ambiguous = false;
  FunctionDecl* c = chooseListConstructor(u, list, &inheritedFrom, &ambiguous);
  if (ambiguous || (c && (c->flags & DF_Delete)))
    return std::optional<ConstValue>{}; // (no constant: code generation's error)
  if (!c)
    return std::nullopt;
  if (inheritedFrom)
  {
    // `using Base::Base;`: that base's part from the list, as its own list-initialization chooses the same constructor.
    return constInherited(u, inheritedFrom, depth, target, [&](const ConstClassLayout&, const ConstPlace* at)
                          { return constByInitializerList(inheritedFrom, elements, depth + 1, at, written).value_or(std::nullopt); });
  }
  // A template's parameters as the elements deduce them (`template<class O> Pair(InitializerList<O>)`), with the class's.
  Subst own = layout->subst;
  if (!c->templateParams.empty())
  {
    deduceCall(c, declaredTypeOf(c, layout->subst.empty() ? nullptr : &layout->subst, 0), {list}, own);
    if (!fillDefaultTemplateArgs(c, own))
      return std::optional<ConstValue>{};
    for (Decl* p : c->templateParams)
      if (const Ty* bound = own.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
        return std::optional<ConstValue>{};
  }
  const Ty* ft = declaredTypeOf(c, own.empty() ? nullptr : &own, depth + 1);
  const Ty* pt = ft && ft->kind == TyKind::Function && !ft->args.empty() && ft->args[0] ? types.unqualified(types.stripRef(ft->args[0])) : nullptr;
  if (!pt || !isInitializerList(pt))
    return std::optional<ConstValue>{};
  std::optional<ConstValue> made = constInitializerList(pt, elements, depth + 1);
  if (!made)
    return std::optional<ConstValue>{};
  return constRunConstructor(c, u, {*made}, depth + 1, c->templateParams.empty() ? nullptr : &own, nullptr, nullptr, target);
}

auto GlobalScope::Impl::constStaticStorage(Decl* d) -> bool
{
  if (!d || d->kind != NodeKind::VariableDecl || (d->flags & DF_Typedef))
    return false;
  if (d->flags & DF_Static)
    return true;
  for (Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl || p->kind == NodeKind::ClassDecl)
      return false; // a local, a parameter, a data member
  return true;
}

auto GlobalScope::Impl::constAutomatic(const Decl* d) -> bool
{
  if (!d || d->kind != NodeKind::VariableDecl || (d->flags & (DF_Typedef | DF_Static | DF_ThreadLocal | DF_Extern)))
    return false;
  for (const Decl* p = d->parent; p; p = p->parent)
    if (p->kind == NodeKind::FunctionDecl || p->kind == NodeKind::ClassDecl)
      return p->kind == NodeKind::FunctionDecl;
  return false;
}

auto GlobalScope::Impl::constHeldAutomatic(const ConstValue& v, int depth) -> const Decl*
{
  const Decl* named = v.isAddress() && v.target && !v.target->storage ? v.target->decl : nullptr;
  if (named && (constAutomatic(named) || (named->kind == NodeKind::VariableDecl && (named->flags & DF_ThreadLocal))))
    return named;
  if ((v.isObject() || v.isPointer() || v.isCast()) && v.parts && depth < maxNestedLevels)
    for (const ConstValue& part : *v.parts)
      if (const Decl* d = constHeldAutomatic(part, depth + 1))
        return d;
  return nullptr;
}

auto GlobalScope::Impl::constAutomaticNamed() -> bool&
{
  static thread_local bool named = false;
  return named;
}

auto GlobalScope::Impl::constInstanceOf(Decl* d, const QualifiedName& name, const TypeContext& ctx, int depth) -> const Ty*
{
  Decl* cls = d && d->parent && d->parent->kind == NodeKind::ClassDecl ? d->parent : nullptr;
  Span<Decl*> params = cls ? effectiveParams(cls) : Span<Decl*>{};
  if (params.empty())
    return nullptr;
  Subst whole;
  const Subst* own = withPacksWhole(ctx, whole, &params);
  const Ty* qualifier = nullptr;
  Subst s = name.qualified() ? qualifierSubst(name, ctx, depth + 1, lexicalScopeOf(d), &qualifier) : own ? *own : Subst{};
  if (qualifier && qualifier->kind == TyKind::Class && (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::FunctionDecl) && !types.isDependent(qualifier))
  {
    if (const Ty* in = memberInstance(qualifier, d)) // (of two bases that have it, the one that a using-declaration names)
      return in;
    if (declaringClasses(qualifier, d).size() > 1)
      return nullptr; // (a function that they name in both)
  }
  for (Decl* p : params)
    if (!s.find(p))
      return nullptr;
  return substitute(selfType(cls), s);
}

auto GlobalScope::Impl::constPartType(const Ty* t, const ConstPath& path, size_t count, int depth) -> const Ty*
{
  for (size_t k = 0; k < count && t; ++k)
  {
    t = types.unqualified(types.stripRef(t));
    if (t->kind == TyKind::Array)
      t = t->inner;
    else if (const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth) : nullptr)
      t = path[k] < layout->bases.size() ? layout->bases[path[k]]
        : path[k] - layout->bases.size() < layout->fieldTypes.size() ? layout->fieldTypes[path[k] - layout->bases.size()] : nullptr;
    else
      return nullptr;
  }
  return t;
}

auto GlobalScope::Impl::constTargetType(const ConstTarget& t, int depth) -> const Ty*
{
  if (t.storage)
  {
    const ConstStorage* found = constStorageOf(t.storage);
    return found ? found->type : nullptr;
  }
  if (!t.decl)
    return nullptr;
  Subst s;
  Decl* d = t.decl;
  if (constVariableTemplate(t))
    d = constVariableInstance(t, s); // the declaration that gives the instance, a specialization's own type
  else
  {
    s = t.owner ? substFor(t.owner) : Subst{};
    for (const auto& [param, arg] : t.args)
      s.pairs.push_back({param, arg});
  }
  // (a function's: `auto`, `decltype(auto)`: with the result that the instance's body gives, as the code generator types the instance,
  // typeOfDeclIn; until 2026-11-30 the address of such an instance was no constant, its type's result still `auto`)
  const Ty* declared = !d                                      ? nullptr
                       : d->kind == NodeKind::FunctionDecl ? settledFunctionType(static_cast<FunctionDecl*>(d), s.empty() ? nullptr : &s, depth + 1)
                                                           : declaredTypeOf(d, s.empty() ? nullptr : &s, depth + 1);
  return declared && declared->isKnown() && !types.isDependent(declared) ? declared : nullptr;
}

auto GlobalScope::Impl::constFunctionIsNoexcept(const ConstTarget& t) -> bool
{
  if (t.storage || !t.decl || t.decl->kind != NodeKind::FunctionDecl)
    return false;
  Subst s = t.owner ? substFor(t.owner) : Subst{};
  for (const auto& [param, arg] : t.args)
    s.pairs.push_back({param, arg});
  std::optional<bool> noexceptHere = isNoexcept(static_cast<FunctionDecl*>(t.decl), s.empty() ? nullptr : &s);
  return noexceptHere && *noexceptHere;
}

auto GlobalScope::Impl::constVariableTemplate(const ConstTarget& t) -> bool
{
  return !t.storage && t.decl && t.decl->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(t.decl)->templateParams.empty() &&
         !t.args.empty();
}

auto GlobalScope::Impl::constVariableInstance(const ConstTarget& t, Subst& s) -> VariableDecl*
{
  Subst bound;
  for (const auto& [param, arg] : t.args)
    bound.pairs.push_back({param, arg});
  const Subst outer = t.owner ? substFor(t.owner) : Subst{};
  VariableDecl* source = variableInstanceSource(static_cast<VariableDecl*>(t.decl), bound, t.owner ? &outer : nullptr, s);
  // (a member variable template of a class template's instance: its classes' parameters too, as variableTemplateValue's)
  if (source && t.owner)
  {
    for (Decl* p = source->parent; p; p = p->parent)
      for (Decl* tp : p->templateParams)
        if (const Ty* a = outer.find(tp); a && !s.find(tp))
          s.pairs.push_back({tp, a});
  }
  return source;
}

auto GlobalScope::Impl::constDesignated(Expr* x, const TypeContext& ctx, int depth) -> std::optional<ConstDesignated>
{
  while (x && x->kind == NodeKind::ParenExpr)
    x = static_cast<ParenExpr*>(x)->inner;
  if (!x || depth > maxNestedLevels)
    return std::nullopt;
  if (Expr* operand = constNamedOperand(x, depth)) // `T(x)` with T a reference type
  {
    std::optional<ConstDesignated> a = x->ty->isKnown() && !types.isDependent(x->ty) ? constDesignated(operand, ctx, depth + 1) : std::nullopt;
    return a && a->type ? constDesignatedAs(std::move(*a), x->ty->inner, depth) : std::nullopt;
  }
  auto pointee = [&](const ConstValue& p) -> std::optional<ConstDesignated> {
    const Ty* pt = p.isAddress() && p.type ? types.unqualified(types.stripRef(p.type)) : nullptr;
    if (!pt || pt->kind != TyKind::Pointer || !pt->inner)
      return std::nullopt;
    return ConstDesignated{*p.target, pt->inner};
  };
  switch (x->kind)
  {
    case NodeKind::NameExpr:
    {
      auto* n = static_cast<NameExpr*>(x);
      if (std::optional<ConstPlace> local = constLocal(x, ctx))
      {
        // A local or parameter of the run (what a reference to one refers to): its storage. Not a
        // copy the run holds of something else's (`this`, a reference it could not bind).
        if (!constAddressable(*local) || !local->type || local->type->isReference())
          return std::nullopt;
        return ConstDesignated{constStorageTarget(*local), local->type};
      }
      Decl* d = n->resolved;
      if (!d || d->kind == NodeKind::TemplateParamDecl)
        d = throughNamespaceUsing(lookupQualified(n->name, ctx, depth + 1), depth).decl;
      if (d && d->kind == NodeKind::TemplateParamDecl && ctx.subst)
        if (const Ty* bound = elementOf(d, ctx.subst->find(d), ctx);
            bound && bound->kind == TyKind::Value && bound->decl && bound->decl->kind == NodeKind::VariableDecl && bound->inner->isReference())
        {
          ConstDesignated object{{}, bound->inner->inner}; // `template<const Filter &F>`: the object that F names
          object.target.decl = bound->decl;
          object.target.owner = bound->functionInstance();
          return object;
        }
      if (!constStaticStorage(d))
      {
        if (!constAutomatic(d))
          return std::nullopt;
        const Ty* t = typeOfNamed(d, substOf(d, ctx), depth + 1);
        ConstDesignated local{{}, t};
        local.target.decl = d;
        // `constexpr const Tile& first = tiles[0];` in a function: what it refers to.
        if (t && t->isReference())
          return (d->flags & DF_Constexpr) && d->parent && d->parent->kind == NodeKind::FunctionDecl ? constReferredTo(local.target, t->inner, ctx, depth)
                                                                                                     : std::nullopt;
        // A local variable of the function that the expression is in, none of the run: until 2026-12-22 nothing, so that
        // `static_assert(std::size(names) == 3);` of a local array was "a condition the compiler cannot evaluate". One whose
        // value is a constant, constexpr or const, stays a copy of that value.
        if (!t || !t->isKnown() || types.isDependent(t) || (d->flags & DF_Constexpr) ||
            (isConstObject(t) && (types.unqualified(t)->kind != TyKind::Array || constValueOfDecl(d, ctx, depth + 1))))
          return std::nullopt;
        if (ctx.subst) // (its type is the template's instance's: constTargetType)
          for (const Subst::Pair& p : ctx.subst->pairs)
            local.target.args.push_back({p.param, p.type});
        constAutomaticNamed() = true;
        return local;
      }
      // Until 2026-12-23 the address of a thread_local variable was a constant: `i32* const p = &counter;` held where the program's
      // file keeps its first value, a crash at the first use, and a constexpr one was no error.
      if (d->flags & DF_ThreadLocal)
        constAutomaticNamed() = true;
      ConstDesignated a;
      a.target.decl = d;
      a.target.owner = constInstanceOf(d, n->name, ctx, depth);
      if (n->name.last().hasTemplateArgs)
      {
        // `diagonal<4>`: the variable template's object for these arguments, one of its own for each, named by the
        // primary and its arguments as code generation names it (variableTemplateObject), whichever declaration gives its
        // type and value (constVariableInstance). Until 2026-12-01 it was the template: `&v<1> == &v<2>` held, a read
        // through `&v<2>` evaluated the template's initializer with nothing bound, and a member function called on
        // `diagonal<4>` ran on an unset object (constStaticPlace, "a condition the compiler cannot evaluate yet").
        Lookup l = throughNamespaceUsing(lookupQualified(n->name, ctx, depth + 1), depth);
        const Ty* named = nullptr;
        if (l.decl && l.decl->kind == NodeKind::UsingNameDecl) // (`&Both::pair<i16>` by `using Base<i64>::pair;`)
          l = usingDeclaredMember(n->name, l, ctx, depth + 1, named);
        VariableDecl* primary = primaryVariableTemplate(l);
        if (!primary)
          return std::nullopt;
        a.target.decl = primary;
        a.target.owner = constInstanceOf(primary, n->name, ctx, depth);
        Subst chosen, bound, classes;
        if (a.target.owner)
          classes = substFor(a.target.owner);
        if (!variableTemplateSource(primary, n->name.last(), ctx, depth + 1, false, chosen, nullptr, &bound, a.target.owner ? &classes : nullptr))
          return std::nullopt;
        for (const Subst::Pair& p : bound.pairs)
          a.target.args.push_back({p.param, p.type});
      }
      a.type = constTargetType(a.target, depth);
      if (a.type && a.type->isReference())
        return constReferredTo(a.target, a.type->inner, ctx, depth);
      if (!a.type)
        return std::nullopt;
      return a;
    }
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(x);
      if (m->dynamicMember || m->member.parts.size() != 1)
        return std::nullopt;
      std::optional<ConstDesignated> base;
      if (m->op == P::Dot && m->base->kind != NodeKind::ThisExpr)
        base = constDesignated(m->base, ctx, depth + 1);
      else if (m->base->kind == NodeKind::ThisExpr)
      {
        // `&this->storage.value`: a part of the object the function runs on.
        std::optional<ConstPlace> self = constThisPlace(ctx);
        if (self && constAddressable(*self) && self->type)
          base = ConstDesignated{constStorageTarget(*self), self->type};
      }
      else if (m->op == P::Arrow)
        if (std::optional<ConstValue> p = constValue(m->base, ctx, depth + 1))
          base = pointee(*p);
      const Ty* cls = base ? types.unqualified(types.stripRef(base->type)) : nullptr;
      if (!cls || cls->kind != TyKind::Class)
        return std::nullopt;
      Decl* d = constFieldNamed(m->resolved, m->member, cls);
      ConstPath through;
      std::optional<ConstPath> path = d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Static) ? constNamedField(cls, d, through) : std::nullopt;
      if (!path)
        return std::nullopt;
      base->target.path.append(through.begin(), through.end());
      base->target.path.append(path->begin(), path->end());
      base->type = constPartType(cls, *path, path->size(), depth + 1);
      if (base->type && base->type->isReference())
      {
        // `holder.tile` of a reference member: what it refers to.
        std::optional<ConstValue> part = constReadTarget(ConstValue::address(types.pointer(base->type->inner), base->target), depth + 1);
        if (part && constRefersTo(*part, base->type))
          return ConstDesignated{*part->target, base->type->inner};
      }
      if (!base->type || base->type->isReference())
        return std::nullopt;
      return base;
    }
    case NodeKind::ConditionalExpr:
    {
      // `first ? rail : road` of two lvalues of one type: the one the condition picks (as constPlaceOf has it).
      auto* c = static_cast<ConditionalExpr*>(x);
      Expr* source = nullptr;
      if (!c->then || !c->else_ || !c->then->ty || !c->else_->ty || !constPureScalar(c->cond) || constCategory(c->then, source) != 1 ||
          constCategory(c->else_, source) != 1 || types.unqualified(types.stripRef(c->then->ty)) != types.unqualified(types.stripRef(c->else_->ty)))
        return std::nullopt;
      const std::optional<bool> holds = constTruthOf(c->cond, ctx, depth + 1);
      return holds ? constDesignated(*holds ? c->then : c->else_, ctx, depth + 1) : std::nullopt;
    }
    case NodeKind::IndexExpr:
    {
      auto* ix = static_cast<IndexExpr*>(x);
      if (ix->args.size() != 1)
        return std::nullopt;
      std::optional<ConstValue> index = constIndexValue(ix->args[0], ctx, depth + 1);
      if (!index || index->kind != ConstValue::Kind::Int)
        return std::nullopt;
      if (std::optional<ConstDesignated> base = constDesignated(ix->base, ctx, depth + 1))
      {
        const Ty* at = types.unqualified(types.stripRef(base->type));
        if (at->kind == TyKind::Class)
          return constElementOfStatic(*base, *index, argumentType(ix->args[0], ix->args[0]->ty, types), depth);
        if (at->kind != TyKind::Array || !at->count || index->i < 0 || uint64_t(index->i) >= at->count)
          return std::nullopt;
        base->target.path.push_back(size_t(index->i));
        base->type = at->inner;
        return base;
      }
      std::optional<ConstValue> p = constValue(ix->base, ctx, depth + 1); // `second[1]`
      std::optional<ConstValue> moved = p && p->isAddress() ? constAddressMove(*p, index->i, depth) : std::nullopt;
      return moved && constAddressDereferenceable(*moved, depth) ? pointee(*moved) : std::nullopt;
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(x);
      std::optional<P> op = constOperator(u->op, u->isKeyword);
      if (!op || *op != P::Star || u->postfix)
        return std::nullopt;
      std::optional<ConstValue> p = constValue(u->operand, ctx, depth + 1);
      return p ? pointee(*p) : std::nullopt;
    }
    case NodeKind::CastExpr:
    case NodeKind::NamedCastExpr:
    {
      // `(T&&)c`, `static_cast<const Tile (&)[3]>(tiles)`, `static_cast<const Shape&>(SQUARE)`: its operand's object or its base's
      // part of it (one to another type: no designation here).
      auto [written, operand] = constReferenceCast(x);
      const Ty* t = written ? convertType(written, ctx, depth + 1) : nullptr;
      if (!t || !t->isReference() || !t->inner || !t->inner->isKnown() || types.isDependent(t))
        return std::nullopt;
      std::optional<ConstDesignated> a = constDesignated(operand, ctx, depth + 1);
      return a && a->type ? constDesignatedAs(std::move(*a), t->inner, depth) : std::nullopt;
    }
    default:
      return std::nullopt;
  }
}

auto GlobalScope::Impl::constElementOfStatic(const ConstDesignated& object, const ConstValue& index, const Ty* indexType, int depth) -> std::optional<ConstDesignated>
{
  const std::optional<ConstPlace> self = constStaticTargetPlace(object.target, object.type, depth);
  if (!self)
    return std::nullopt;
  Subst subst;
  const std::vector<const Ty*> given{indexType};
  FunctionDecl* f = constPlaceMember(types.unqualified(types.stripRef(object.type)), opSymbols[uint32_t(P::LBracket)], 1, self->writable(), subst, depth + 1, nullptr, &given);
  const std::optional<ConstPlace> element = f && f->templateParams.empty() ? constCallPlace(f, subst, {index}, *self, depth + 1) : std::nullopt;
  if (!element || !element->type || element->type->isReference() || !constAddressable(*element))
    return std::nullopt;
  ConstDesignated out{constStorageTarget(*element), element->type};
  return out.target.storage ? std::nullopt : std::optional<ConstDesignated>(std::move(out)); // (an object of the call)
}

auto GlobalScope::Impl::constReferredTo(const ConstTarget& reference, const Ty* type, const TypeContext& ctx, int depth) -> std::optional<ConstDesignated>
{
  auto* v = static_cast<VariableDecl*>(reference.decl);
  if (!type || types.unqualified(type)->kind == TyKind::Function || v->kind != NodeKind::VariableDecl)
    return std::nullopt;
  std::optional<ConstValue> p;
  if (!v->templateParams.empty())
  {
    // (a variable template's, for its arguments: `constexpr const i32 &second = numbers<T>[1];`)
    Subst s;
    VariableDecl* source = constVariableTemplate(reference) ? constVariableInstance(reference, s) : nullptr;
    if (!source || !source->init)
      return std::nullopt;
    readInitializer(source);
    readInstanceInitializer(source, &s);
    LocalStack params(source);
    pushEnclosingTemplateParams(source, params);
    p = constAddressOf(source->init, contextOf(source, params, &s), depth + 1);
  }
  else if (v->parent && v->parent->kind == NodeKind::FunctionDecl) // (a function's own: under the context it is used in, as constValueOfDecl)
    p = v->init ? constAddressOf(v->init, ctx, depth + 1) : std::nullopt;
  else
  {
    Span<Decl*> classParams = v->parent && v->parent->kind == NodeKind::ClassDecl ? effectiveParams(v->parent) : Span<Decl*>{};
    if (!classParams.empty() && !reference.owner)
      return std::nullopt;
    Subst ofClass = !classParams.empty() ? substFor(reference.owner) : Subst{};
    VariableDecl* def = v->init ? v : variableDefinitionFor(v, classParams.empty() ? nullptr : &ofClass);
    if (!def || !def->init)
      return std::nullopt;
    readInitializer(def); // (as constValueOfDecl: a compile server's edit of it finds who read it)
    LocalStack params(v);
    for (Decl* t : classParams)
      params.push(static_cast<TemplateParamDecl*>(t)->name, t);
    if (def != v)
      nameDefinitionParameters(def, classParams, ofClass, &params);
    readInstanceInitializer(def, &ofClass);
    TypeContext ictx = contextOf(v, params, classParams.empty() ? nullptr : &ofClass, def);
    p = constAddressOf(constInitializerOf(def, classParams.empty() ? nullptr : &ofClass), ictx, depth + 1);
  }
  const Ty* pt = p && p->isAddress() && p->type && p->target && !p->target->storage && p->target->decl && p->target->decl->kind == NodeKind::VariableDecl
               ? types.unqualified(p->type) : nullptr;
  if (!pt || pt->kind != TyKind::Pointer || !pt->inner)
    return std::nullopt; // (a temporary's, a value converted)
  return constDesignatedAs(ConstDesignated{*p->target, pt->inner}, type, depth);
}

auto GlobalScope::Impl::constDesignatedAs(ConstDesignated a, const Ty* to, int depth) -> std::optional<ConstDesignated>
{
  if (unqualifiedDeep(types.unqualified(to)) != unqualifiedDeep(types.unqualified(a.type)))
  {
    // (`const Shape& shape = circle;`: circle's Shape part)
    const Ty* derived = types.unqualified(a.type);
    std::optional<ConstPath> path = constPartPath(derived, types.unqualified(to), depth);
    if (!path)
      return std::nullopt;
    a.target.path.append(path->begin(), path->end());
  }
  a.type = to;
  return a;
}

auto GlobalScope::Impl::constReferenceCast(Expr* e) -> std::pair<Type*, Expr*>
{
  if (e && e->kind == NodeKind::CastExpr)
    return {static_cast<CastExpr*>(e)->type, static_cast<CastExpr*>(e)->operand};
  if (e && e->kind == NodeKind::NamedCastExpr)
    if (auto* c = static_cast<NamedCastExpr*>(e); c->castKind == Kw::static_cast_ || c->castKind == Kw::const_cast_)
      return {c->type, c->operand};
  return {nullptr, nullptr};
}

auto GlobalScope::Impl::constPartOfCall(Expr* e) -> bool
{
  while (e)
    switch (e->kind)
    {
      case NodeKind::ParenExpr: e = static_cast<ParenExpr*>(e)->inner; break;
      case NodeKind::MemberExpr:
        if (static_cast<MemberExpr*>(e)->op == P::Arrow) // (`find(2)->m`)
        {
          Expr* pointer = static_cast<MemberExpr*>(e)->base;
          return pointer && pointer->kind == NodeKind::CallExpr && pointer->ty && types.unqualified(types.stripRef(pointer->ty))->kind == TyKind::Pointer;
        }
        e = static_cast<MemberExpr*>(e)->base;
        break;
      case NodeKind::IndexExpr:
        if (static_cast<IndexExpr*>(e)->args.size() != 1 || !constPure(static_cast<IndexExpr*>(e)->args[0]))
          return false;
        e = static_cast<IndexExpr*>(e)->base;
        break;
      case NodeKind::CallExpr: return e->ty && e->ty->kind == TyKind::LRef;
      default: return false;
    }
  return false;
}

auto GlobalScope::Impl::constIsArrayDecayed(const ConstValue& v, const Ty* array, int depth) -> bool
{
  if (!v.isAddress() || !v.target || v.target->path.empty() || v.target->path.back() != 0 || !array || !array->inner)
    return false;
  const Ty* whole = constPartType(constTargetType(*v.target, depth), v.target->path, v.target->path.size() - 1, depth);
  whole = whole ? types.unqualified(types.stripRef(whole)) : nullptr;
  return whole && whole->kind == TyKind::Array && whole->inner && (!array->count || array->count == whole->count) &&
         unqualifiedDeep(types.unqualified(whole->inner)) == unqualifiedDeep(types.unqualified(array->inner));
}

auto GlobalScope::Impl::constArrayPlace(const ConstValue& v, const Ty* array, int depth) -> std::optional<ConstPlace>
{
  if (!constIsArrayDecayed(v, array, depth))
    return std::nullopt;
  ConstTarget whole = *v.target;
  whole.path.pop_back();
  const Ty* type = constPartType(constTargetType(whole, depth), whole.path, whole.path.size(), depth);
  if (!type || type->isReference())
    return std::nullopt;
  return whole.storage ? constStoragePlace(ConstValue::address(types.pointer(type), std::move(whole)), "a reference to", depth)
                       : constStaticTargetPlace(whole, type, depth);
}

auto GlobalScope::Impl::constFunctionAddress(FunctionDecl* f, const QualifiedName& name, const TypeContext& ctx, int depth, const Ty* want, bool* several,
                                             const Ty* in) -> std::optional<ConstValue>
{
  const NamePart& written = name.last();
  const bool member = calledOnObject(f);
  // (An explicit specialization is the instance of its template, which names it; written template arguments name templates alone; and
  // nothing points to an enumeration's function that is called on a value.)
  if (isFunctionSpecialization(f) || (written.hasTemplateArgs && f->templateParams.empty()) ||
      (member && (!name.qualified() || f->parent->kind == NodeKind::EnumDecl)))
    return std::nullopt;
  if (want && (want->kind != TyKind::Function || types.isDependent(want)))
    want = nullptr;
  if (!f->templateParams.empty() && !want && !written.hasTemplateArgs)
    return std::nullopt; // (nothing gives its arguments)
  if (!in)
    if (const std::vector<const Ty*> instances = namedInstances(f, name, ctx, depth); instances.size() > 1)
    {
      std::optional<ConstValue> chosen;
      for (size_t i = 0; want && i < instances.size(); ++i)
      {
        std::optional<ConstValue> one = constFunctionAddress(f, name, ctx, depth, want, nullptr, instances[i]);
        if (!one || (one->type->inner != want && !losesNoexcept(one->type->inner, want)))
          continue;
        if (chosen)
        {
          if (several)
            *several = true;
          return std::nullopt; // ([over.over] 5: `using Base<i32>::count; using Base<i64>::count;`, both an `i32 (*)()`)
        }
        chosen = std::move(one);
      }
      return chosen;
    }
  ConstTarget target;
  target.decl = f;
  target.owner = in ? in : constInstanceOf(f, name, ctx, depth);
  if (f->parent && f->parent->kind == NodeKind::ClassDecl && !effectiveParams(f->parent).empty() &&
      (!target.owner || !target.owner->isKnown() || types.isDependent(target.owner) || mentionsUnknown(target.owner)))
    return std::nullopt; // (a class template's member whose instance is not known here)
  if (member && !target.owner)
    target.owner = selfType(f->parent);
  Subst s = target.owner ? substFor(target.owner) : Subst{};
  bool deduced = false;
  if (!f->templateParams.empty())
  {
    // `&decode<3>` for an `i32 (*)(i32)`: the arguments that are not written, and a pack's further elements ([temp.arg.explicit] 9), are
    // want's to deduce, else their defaults.
    if (!bindWritten(f, written, ctx, depth, s))
      return std::nullopt;
    deduced = want && std::any_of(f->templateParams.begin(), f->templateParams.end(),
                                  [&](Decl* p) { return !s.find(p) || static_cast<TemplateParamDecl*>(p)->isPack; });
    if ((deduced && !deduceFromType(f, want, s, depth + 1)) || !fillDefaultTemplateArgs(f, s))
      return std::nullopt;
    for (Decl* p : f->templateParams)
      if (!s.find(p) && static_cast<TemplateParamDecl*>(p)->isPack)
        s.pairs.push_back({p, types.pack({})});
    normalizeValueSubst(f->templateParams, s, depth + 1); // (`&typed<u8, 1>` of `template<class T, T V>`: V a u8, the instance a call `typed<u8, 1>()` runs)
    for (Decl* p : f->templateParams)
    {
      const Ty* a = s.find(p);
      if (!a || !a->isKnown() || types.isDependent(a) || mentionsUnknown(a))
        return std::nullopt;
      target.args.push_back({p, a});
    }
    // (`&owned<Bare>` of an `owned(typename T::Own)`: with them it is no function, [temp.deduct.general] 8)
    if (!signatureStands(f, s))
      return std::nullopt;
  }
  const Ty* ft = constTargetType(target, depth);
  if (!ft || ft->kind != TyKind::Function)
    return std::nullopt;
  ft = namedFunctionType(f, ft, s.empty() ? nullptr : &s); // (const, `&` and noexcept as this function has them)
  // The instance deduced is the one of want's type, or a noexcept one for a want that is none ([over.over] 1).
  if (deduced && ft != want && !losesNoexcept(ft, want))
    return std::nullopt;
  if (member)
    return ConstValue::address(types.memberPointer(ft, target.owner), std::move(target), ConstValue::Kind::MemberPointer);
  return ConstValue::address(types.pointer(ft), std::move(target));
}

auto GlobalScope::Impl::recordedFunctionType(const NameExpr* n) -> const Ty*
{
  const Ty* t = n->ty ? types.unqualified(types.stripRef(n->ty)) : nullptr;
  return t && t->kind == TyKind::Function && !types.isDependent(t) && !mentionsUnknown(t) ? t : nullptr;
}

auto GlobalScope::Impl::constFunctionOf(const std::vector<FunctionDecl*>& functions, const QualifiedName& name, const Decl* resolved, const TypeContext& ctx, int depth, const Ty* want,
                                        bool toMember, bool address, bool& several) -> std::optional<ConstValue>
{
  several = false;
  if (!want && !name.last().hasTemplateArgs && !onlyFunction(functions))
    return std::nullopt; // (several functions: a target's to choose)
  std::vector<FunctionOfTarget> matching;
  std::vector<ConstValue> addresses;
  bool twice = false; // (one that is two bases' functions of the type)
  for (FunctionDecl* f : functions)
  {
    // (a function that is called on an object is a pointer to a member's alone, which its address is, never its name: [over.over] 3)
    const bool ofObjects = calledOnObject(f);
    if ((ofObjects && !address) || (want && ofObjects != toMember))
      continue;
    std::optional<ConstValue> a = constFunctionAddress(f, name, ctx, depth + 1, want, &twice);
    if (!a || (want && a->type->inner != want && !losesNoexcept(a->type->inner, want)))
      continue;
    Subst s = a->target->owner ? substFor(a->target->owner) : Subst{};
    for (const auto& [param, arg] : a->target->args)
      s.pairs.push_back({param, arg});
    if (!want && constrained(f) && !constraintsHold(f, s))
      continue;
    matching.push_back({f, std::move(s)});
    addresses.push_back(std::move(*a));
  }
  size_t best = 0;
  if (want)
    best = chooseForTarget(matching, want->args.size(), resolved, several);
  else
    several = std::any_of(matching.begin(), matching.end(), [&](const FunctionOfTarget& m) { return m.function != matching[0].function && !sameFunction(matching[0].function, m.function); });
  several = several || twice;
  return best < matching.size() && !several ? std::optional<ConstValue>(std::move(addresses[best])) : std::nullopt;
}

auto GlobalScope::Impl::constOverloadOfType(NameExpr* n, const Ty* want, const TypeContext& ctx, int depth, bool address)
  -> std::optional<std::optional<ConstValue>>
{
  // The walk of an initializer alone (constInitializerOf's copy) has no target to choose by.
  const bool toMember = want && want->kind == TyKind::MemberPointer;
  want = want && want->kind != TyKind::Function ? want->inner : want;
  if (!n || n->name.empty() || !want || want->kind != TyKind::Function || types.isDependent(want) || constLocal(n, ctx))
    return std::nullopt;
  std::vector<Entry> brought; // (by a class's using-declaration)
  const Lookup l = namedThroughUsings(n->name, throughNamespaceUsing(lookupQualified(n->name, ctx, depth + 1), depth), ctx, depth + 1, brought);
  if (!l.decl || l.decl->kind != NodeKind::FunctionDecl)
    return std::nullopt;
  const std::vector<FunctionDecl*> functions = functionsNamed(l);
  // (a function that this context does not see, a local class's: the one that the walk found where the name is written)
  if (n->resolved && n->resolved->kind == NodeKind::FunctionDecl)
    if (FunctionDecl* only = onlyFunction(functions); only && only != n->resolved && !sameFunction(only, static_cast<FunctionDecl*>(n->resolved)))
      return std::nullopt;
  bool several = false;
  std::optional<ConstValue> chosen = constFunctionOf(functions, n->name, n->resolved, ctx, depth, want, toMember, address, several);
  return chosen || several ? std::optional<std::optional<ConstValue>>(std::move(chosen)) : std::nullopt;
}

auto GlobalScope::Impl::constAddressOf(Expr* operand, const TypeContext& ctx, int depth, const Ty* want) -> std::optional<ConstValue>
{
  Expr* x = operand;
  while (x && x->kind == NodeKind::ParenExpr)
    x = static_cast<ParenExpr*>(x)->inner;
  if (!x)
    return std::nullopt;
  if (x->kind == NodeKind::NameExpr && !constLocal(x, ctx))
  {
    auto* n = static_cast<NameExpr*>(x);
    Decl* d = n->resolved;
    Lookup l;
    std::vector<Entry> brought; // (`&T::made` of a class that has it by `using Base::made;`)
    const bool lookedUp = !d || d->kind == NodeKind::TemplateParamDecl;
    if (lookedUp)
    {
      l = namedThroughUsings(n->name, throughNamespaceUsing(lookupQualified(n->name, ctx, depth + 1), depth), ctx, depth + 1, brought);
      d = l.decl;
    }
    if (d && d->kind == NodeKind::FunctionDecl && want) // `&thrice`: of the name's functions the one of want's type
      if (std::optional<std::optional<ConstValue>> chosen = constOverloadOfType(n, want, ctx, depth, true))
        return *chosen;
    if (d && d->kind == NodeKind::FunctionDecl)
    {
      bool several = false;
      return lookedUp ? constFunctionOf(functionsNamed(l), n->name, nullptr, ctx, depth + 1, nullptr, false, true, several)
                      : constFunctionAddress(static_cast<FunctionDecl*>(d), n->name, ctx, depth,
                                             !want ? recordedFunctionType(n) : want->kind != TyKind::Function ? want->inner : want);
    }
    // `&Traits::proc` of a reference to a function: the function's address, which is the reference's value (constAsDeclared).
    if (d && d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && constStaticStorage(d))
    {
      ConstTarget reference;
      reference.decl = d;
      reference.owner = constInstanceOf(d, n->name, ctx, depth);
      const Ty* rt = constTargetType(reference, depth);
      if (rt && rt->isReference() && types.unqualified(types.stripRef(rt))->kind == TyKind::Function)
      {
        std::optional<ConstValue> fn = constValue(x, ctx, depth + 1);
        return fn && fn->isAddress() && fn->target->decl && fn->target->decl->kind == NodeKind::FunctionDecl ? fn : std::nullopt;
      }
    }
    if (d && d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::ClassDecl && !(d->flags & (DF_Static | DF_Typedef)))
    {
      if (!n->name.qualified())
      {
        // `&items` in a member function: a part of the object it runs on, as `&this->items`.
        std::optional<ConstPlace> self = constThisPlace(ctx);
        const Ty* cls = self && constAddressable(*self) && self->type ? types.unqualified(types.stripRef(self->type)) : nullptr;
        ConstPath through;
        std::optional<ConstPath> path = cls && cls->kind == TyKind::Class ? constNamedField(cls, d, through) : std::nullopt;
        const Ty* member = path ? constPartType(cls, *path, path->size(), depth + 1) : nullptr;
        if (!member || member->isReference())
          return std::nullopt;
        ConstTarget target = constStorageTarget(*self);
        target.path.append(through.begin(), through.end());
        target.path.append(path->begin(), path->end());
        return ConstValue::address(types.pointer(member), std::move(target));
      }
      ConstTarget target;
      target.decl = d;
      target.owner = constInstanceOf(d, n->name, ctx, depth);
      if (!target.owner && effectiveParams(d->parent).empty())
        target.owner = selfType(d->parent);
      Subst s = target.owner ? substFor(target.owner) : Subst{};
      const Ty* member = !target.owner                             ? nullptr
                         : d->kind == NodeKind::FunctionDecl ? settledFunctionType(static_cast<FunctionDecl*>(d), s.empty() ? nullptr : &s, depth + 1)
                                                             : declaredTypeOf(d, s.empty() ? nullptr : &s, depth + 1);
      if (!member || !member->isKnown() || types.isDependent(member))
        return std::nullopt;
      return ConstValue::address(types.memberPointer(member, target.owner), std::move(target), ConstValue::Kind::MemberPointer);
    }
  }
  // One that runs code is evaluated once, for its place (`&v[0]`, an element a class's operator[] designates where the run holds
  // it, `&*handle`, `&list[i++]`, `&(a += b)`); one of static storage has none of the run's.
  std::optional<ConstPlace> at;
  std::optional<ConstValue> ran;
  const bool once = !constPure(x) && x->kind != NodeKind::CallExpr;
  if (auto* ix = once && x->kind == NodeKind::IndexExpr ? static_cast<IndexExpr*>(x) : nullptr;
      ix && ix->args.size() == 1 && ix->base && ix->base->ty && constPure(ix->base))
    if (const Ty* bt = types.unqualified(types.stripRef(ix->base->ty)); bt->kind == TyKind::Array || bt->kind == TyKind::Pointer)
      if (const std::optional<ConstValue> first = constValue(ix->base, ctx, depth + 1); first && first->isAddress())
      {
        // `&names[COUNT(names) - 1]`, `&at[i++]`: `names + (COUNT(names) - 1)` ([expr.sub] 2), the one past the end included.
        // Until 2026-12-23 no constant where the elements are none (a const array of no constexpr, a variable's): a global so
        // initialized was made at startup, and one made before it read null.
        const std::optional<ConstValue> index = constIndexValue(ix->args[0], ctx, depth + 1);
        return index && index->kind == ConstValue::Kind::Int ? constAddressMove(*first, index->i, depth) : std::nullopt;
      }
  if (once)
  {
    setCallPlaceRan(false);
    at = constPlaceOf(x, ctx, depth + 1, true, &ran);
    if (!at && !ran && constCallPlaceRan)
      return std::nullopt; // (it ran, and gave nothing: never run twice)
  }
  std::optional<ConstDesignated> a = at || ran ? std::nullopt : constDesignated(x, ctx, depth);
  if (!a && x->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(x)->args.size() == 1 && static_cast<IndexExpr*>(x)->base &&
      static_cast<IndexExpr*>(x)->base->ty && constPure(x))
  {
    // `&a[5]` of a built-in array or pointer: `a + 5`, the one past the end included, which designates no element
    // to read (until 2026-11-10 no constant; thread A's battery). ([expr.unary.op] 3 and [expr.add] 4, as clang has it)
    auto* ix = static_cast<IndexExpr*>(x);
    const Ty* bt = types.unqualified(types.stripRef(ix->base->ty));
    if (bt->kind == TyKind::Array || bt->kind == TyKind::Pointer)
    {
      std::optional<ConstValue> base = constValue(ix->base, ctx, depth + 1);
      std::optional<ConstValue> index = base && base->isAddress() ? constValue(ix->args[0], ctx, depth + 1) : std::nullopt;
      if (index && index->kind == ConstValue::Kind::Int)
        return constAddressMove(*base, index->i, depth);
    }
  }
  if (!a)
  {
    // Of an operand without side effects, which a designation that failed above may have evaluated already, or of a call,
    // which it did not (`&pick(FIRST)`, run once here: what its reference result refers to).
    Expr* object = x;
    for (Expr* inner = x; inner;)
    {
      object = inner;
      inner = object->kind == NodeKind::ParenExpr                                                          ? static_cast<ParenExpr*>(object)->inner
            : object->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(object)->op == P::Dot ? static_cast<MemberExpr*>(object)->base
                                                                                                     : constReferenceCast(object).second;
    }
    bool ofCall = object && ((object->kind == NodeKind::CallExpr && (object == x || (object->ty && object->ty->kind == TyKind::LRef))) ||
                             object->kind == NodeKind::ConditionalExpr || listByName(object)); // (`&(step(state) ? a : b)`)
    if (!once && (constPure(x) || ofCall))
      at = constPlaceOf(x, ctx, depth + 1, true, &ran);
    if (!at && ran)
      at = constReferredPlace(*ran, depth);
    if (!at || !at->type || at->type->isReference() || !constAddressable(*at))
      return std::nullopt;
    return ConstValue::address(types.pointer(at->type), constStorageTarget(*at));
  }
  return ConstValue::address(types.pointer(a->type), std::move(a->target));
}

auto GlobalScope::Impl::constAddressMove(const ConstValue& p, int64_t n, int depth) -> std::optional<ConstValue>
{
  if (!p.isAddress() || !p.target || n == 0)
    return p.isAddress() ? std::optional<ConstValue>(p) : std::nullopt;
  const ConstTarget& t = *p.target;
  if (t.path.empty())
    return std::nullopt; // a whole variable: no array to move along
  const Ty* array = constPartType(constTargetType(t, depth), t.path, t.path.size() - 1, depth);
  array = array ? types.unqualified(types.stripRef(array)) : nullptr;
  if (!array || array->kind != TyKind::Array || !array->count)
    return std::nullopt;
  int64_t index = int64_t(t.path.back()) + n;
  if (index < 0 || uint64_t(index) > array->count)
    return std::nullopt;
  ConstTarget moved = t;
  moved.path.back() = size_t(index);
  return ConstValue::address(p.type, std::move(moved));
}

auto GlobalScope::Impl::constAddressDereferenceable(const ConstValue& p, int depth) -> bool
{
  const ConstTarget& t = *p.target;
  if (t.path.empty())
    return true;
  const Ty* array = constPartType(constTargetType(t, depth), t.path, t.path.size() - 1, depth);
  array = array ? types.unqualified(types.stripRef(array)) : nullptr;
  return !array || array->kind != TyKind::Array || t.path.back() < array->count;
}

auto GlobalScope::Impl::constReadTarget(const ConstValue& p, int depth) -> std::optional<ConstValue>
{
  // (an object of a class with virtual functions with where it is: a cast of it to a base has its own class to find)
  auto standing = [&](std::optional<ConstValue> v) {
    if (v && v->isObject() && (v->basePart || constPolymorphic(v->type)))
      v->target = p.target;
    return v;
  };
  if (p.isAddress() && p.target && p.target->storage)
  {
    std::optional<ConstPlace> place = constStoragePlace(p, "a read of", depth);
    return place ? standing(constRead(*place)) : std::nullopt;
  }
  if (!p.isAddress() || !p.target || !p.target->decl || p.target->decl->kind != NodeKind::VariableDecl || !constAddressDereferenceable(p, depth))
    return std::nullopt;
  const ConstTarget& t = *p.target;
  std::optional<ConstValue> v;
  if (constVariableTemplate(t))
  {
    Subst s;
    VariableDecl* source = constVariableInstance(t, s); // a variable template's object: its value for its arguments
    v = source ? variableInstanceValue(source, std::move(s)) : std::nullopt;
  }
  else
  {
    // (one level deeper than the read, so that a variable whose initializer reads it, through a place or a pointer, ends at
    // maxNestedLevels as no constant: `const Wrap w = (Wrap)w;`, Blender's converted `const auto BM_FACE =
    // ((eBMOpSlotSubType_Elem)BM_FACE);`, until 2026-12-07 read from level 1 again and again, until the stack ran out)
    Subst s = t.owner ? substFor(t.owner) : Subst{};
    const LocalStack ofDeclaration(t.decl);
    TypeContext none{lexicalScopeOf(t.decl), &ofDeclaration, nullptr};
    v = constValueOfDecl(t.decl, none, depth + 1, s.empty() ? nullptr : &s);
  }
  return standing(v && !t.path.empty() ? constPart(*v, t.path) : v);
}

auto GlobalScope::Impl::constAddressArith(P op, const ConstValue& l, const ConstValue& r, int depth) -> std::optional<ConstValue>
{
  auto boolean = [this](bool b) { return ConstValue::integer(b, types.boolType()); };
  bool equality = op == P::EqEq || op == P::NotEq;
  // An address of an object whose lifetime ended (a local of a run that returned, a named return
  // variable's among them, whose result the program's address would name) compares as no constant,
  // as C++'s constant evaluation has it, never as another object's.
  if ((l.isAddress() && l.target->storage && !constLiveStorage(*l.target, "a comparison of")) ||
      (r.isAddress() && r.target->storage && !constLiveStorage(*r.target, "a comparison of")))
    return std::nullopt;
  if ((l.isAddress() || l.isMemberPointer()) && (r.isAddress() || r.isMemberPointer()))
  {
    // A pointer to a class and one to a base of it: the first converted to the base, as C++
    // compares them (their composite pointer type), so that `d.prev == &d` holds with prev a Base*
    // holding &d (which points at d's base part).
    ConstTarget a = *l.target, b = *r.target;
    const Ty* lp = l.isAddress() && l.type && l.type->kind == TyKind::Pointer && l.type->inner ? types.unqualified(l.type->inner) : nullptr;
    const Ty* rp = r.isAddress() && r.type && r.type->kind == TyKind::Pointer && r.type->inner ? types.unqualified(r.type->inner) : nullptr;
    if (lp && rp && lp != rp && lp->kind == TyKind::Class && rp->kind == TyKind::Class)
    {
      if (std::optional<ConstPath> up = constBasePath(rp, lp, 0); up && !up->empty())
        b.path.append(up->begin(), up->end());
      else if (std::optional<ConstPath> down = constBasePath(lp, rp, 0); down && !down->empty())
        a.path.append(down->begin(), down->end());
    }
    bool same = l.kind == r.kind && a == b;
    if (equality && !same && !l.truthKnown() && !r.truthKnown())
      return std::nullopt; // (two weak declarations, both null perhaps)
    if (equality)
      return boolean(op == P::EqEq ? same : !same);
    bool siblings = l.isAddress() && r.isAddress() && a.decl == b.decl && a.storage == b.storage && a.owner == b.owner && a.args == b.args && !a.path.empty() &&
                    a.path.size() == b.path.size() && std::equal(a.path.begin(), a.path.end() - 1, b.path.begin());
    if (!siblings)
    {
      // Addresses of different objects: no order, as C++ leaves it unspecified ([expr.rel] 4),
      // which no constant evaluation computes ([expr.const] 5).
      if (constWhy().empty())
        constWhy() = "an order or a difference of pointers to different objects, which C++ leaves unspecified";
      return std::nullopt;
    }
    int64_t x = int64_t(a.path.back()), y = int64_t(b.path.back());
    switch (op)
    {
      case P::Minus: return ConstValue::integer(x - y, types.ptrdiffType());
      case P::Less: return boolean(x < y);
      case P::Greater: return boolean(x > y);
      case P::LessEq: return boolean(x <= y);
      case P::GreaterEq: return boolean(x >= y);
      default: return std::nullopt;
    }
  }
  if (equality && ((l.isAddress() || l.isMemberPointer()) != (r.isAddress() || r.isMemberPointer())))
  {
    const ConstValue& other = l.isAddress() || l.isMemberPointer() ? r : l;
    const ConstValue& address = l.isAddress() || l.isMemberPointer() ? l : r;
    if (other.isPointer() && address.isAddress() && address.target->storage)
      return std::nullopt; // an object of the run and a pointer into a copy of a value: maybe the same object
    if (!address.truthKnown() && !other.isPointer())
    {
      if (constWhy().empty())
        constWhy() = ConstValue::unknownTruth;
      return std::nullopt;
    }
    if ((other.kind == ConstValue::Kind::Int && other.i == 0) || other.isPointer())
      return boolean(op == P::NotEq); // never null, never into an array the evaluation made
    return std::nullopt;
  }
  if (l.isAddress() && r.kind == ConstValue::Kind::Int && (op == P::Plus || op == P::Minus))
    return constAddressMove(l, op == P::Plus ? r.i : -r.i, depth);
  if (r.isAddress() && l.kind == ConstValue::Kind::Int && op == P::Plus)
    return constAddressMove(r, l.i, depth);
  // `text >= chars` of a string literal's text and a String's block (String::insert): an order of
  // pointers into objects the evaluation cannot relate.
  bool order = op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq || op == P::Minus;
  if (order && (l.isAddress() || l.isPointer()) && (r.isAddress() || r.isPointer()) && constWhy().empty())
    constWhy() = "an order or a difference of pointers the evaluation cannot relate (into different objects, C++ leaves it unspecified)";
  return std::nullopt;
}

auto GlobalScope::Impl::constClosureCaptures(LambdaExpr* l, const Ty* closure, std::vector<ConstCapture>& out) -> bool
{
  out.clear();
  for (const LambdaCapture& cap : l->captures)
  {
    if (cap.isThis)
      out.push_back({UINT32_MAX, true, true, nullptr, nullptr});
    else if (cap.init)
    {
      // `[x = expr]`, `[&x = expr]`: the variable the capture declares.
      auto* v = cap.decl && cap.decl->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(cap.decl) : nullptr;
      if (!v || v->name.parts.size() != 1)
        return false;
      out.push_back({v->name.parts[0].symbol, cap.byRef, false, cap.init, v, cap.isPack});
    }
    else
      out.push_back({cap.symbol, cap.byRef, false, nullptr, nullptr});
  }
  if (!l->defaultCapture)
    return true;
  // `[=]`, `[&]`: the variables of the functions around that the body names, each once in the order the body first names
  // them, and `this` where it uses it, as codegen's captureList has them. (Until 2026-12-23 the names found by a search of
  // its own, which had not what a nested lambda captures and does not name, `[guard]` kept alive.)
  bool thisCaptured = std::any_of(out.begin(), out.end(), [](const ConstCapture& c) { return c.isThis; });
  auto capture = [&](uint32_t symbol)
  {
    if (std::none_of(out.begin(), out.end(), [&](const ConstCapture& c) { return !c.isThis && c.symbol == symbol; }))
      out.push_back({symbol, l->defaultCapture == 2, false, nullptr, nullptr});
  };
  const GlobalScope::LambdaNames names = closureNames(l, closure);
  for (const Decl* d : names.used)
    if (d->kind == NodeKind::ParamDecl)
      capture(static_cast<const ParamDecl*>(d)->name);
    else if (const auto* v = static_cast<const VariableDecl*>(d); v->structuredBindings.empty())
      capture(v->name.last().symbol);
    else
      for (const GlobalScope::BindingUse& b : names.bindingUses)
        if (b.object == d)
          capture(b.name);
  if (names.usesThis && !thisCaptured)
    out.push_back({UINT32_MAX, true, true, nullptr, nullptr});
  return true;
}

auto GlobalScope::Impl::constCapturedCopy(const ConstValue& v, const ConstPlace& at, int depth) -> std::optional<ConstValue>
{
  if (constObjectClass(v))
    return constMakeFrom(v.type, ConstObject{v, 1, at}, false, depth).value_or(std::nullopt);
  const Ty* t = v.isObject() && v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
  if (!t || t->kind != TyKind::Array)
    return v;
  return constCopyPart(t, v, at, at.isConstant() ? GlobalScope::Given::ConstLvalue : GlobalScope::Given::Lvalue, depth);
}

auto GlobalScope::Impl::constCapturedPack(const ConstCapture& c, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (!ctx.env)
    return std::nullopt;
  for (size_t i = ctx.env->size(); i-- > 0;)
  {
    const ConstBinding& b = (*ctx.env)[i];
    if (b.symbol != c.symbol || b.packElement)
      continue;
    if (!b.pack || !b.value.parts || !b.type || b.type->kind != TyKind::Pack)
      return std::nullopt;
    std::vector<ConstValue> parts;
    std::vector<const Ty*> elementTypes;
    // The elements' own types, as which a closure holds them: where the pack is a closure's copy, the code here may see it as
    // const (b.type) though what it holds is not (constCallClosure).
    const Ty* own = b.value.type && b.value.type->kind == TyKind::Pack ? b.value.type : b.type;
    for (size_t k = 0; k < b.value.parts->size(); ++k)
    {
      const Ty* type = k < b.type->args.size() ? b.type->args[k] : nullptr;
      ConstPlace at = k < b.packPlaces.size() && b.packPlaces[k].env ? b.packPlaces[k] : ConstPlace{ctx.env, i, {k}, type};
      at = constResolve(at);
      const Ty* object = !type ? nullptr : types.stripRef(!c.byRef && k < own->args.size() ? own->args[k] : type);
      std::optional<ConstValue> element;
      if (c.byRef)
        element = object && constAddressable(at) ? std::optional<ConstValue>(ConstValue::address(types.pointer(object), constStorageTarget(at))) : std::nullopt;
      else
      {
        element = constRead(at);
        if (element)
          element = constCapturedCopy(*element, at, depth + 1);
      }
      if (!element || !object)
        return std::nullopt;
      parts.push_back(*element);
      elementTypes.push_back(c.byRef ? types.lref(object) : object);
    }
    return ConstValue::object(types.pack(Span<const Ty*>{elementTypes.data(), uint32_t(elementTypes.size())}), std::move(parts));
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constClosure(LambdaExpr* l, const Ty* type, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const Ty* t = type ? types.unqualified(types.stripRef(type)) : nullptr;
  std::vector<ConstCapture> captures;
  const bool keeps = constTakeKeeps();
  // (which variables, as the closure's call reads them, constCallClosure; an init-capture's initializer is l's own)
  LambdaExpr* const typed = t && t->kind == TyKind::Lambda ? constLambdaNodes(l, t) : nullptr;
  if (!typed || !l->body || !constClosureCaptures(typed, t, captures) || !constMayMake(captures.size()))
    return std::nullopt;
  for (size_t i = 0; typed != l && i < l->captures.size(); ++i)
    if (l->captures[i].init)
    {
      captures[i].init = l->captures[i].init;
      captures[i].decl = static_cast<VariableDecl*>(l->captures[i].decl);
    }
  // An address of a place the run holds (by reference): what a reference capture keeps, to const where the code here names a
  // const object by it.
  auto addressOf = [&](const ConstPlace& p) -> std::optional<ConstValue> {
    if (!p.type || !constAddressable(p))
      return std::nullopt;
    return ConstValue::address(types.pointer(types.qualified(p.type, p.isConstant(), p.type->isVolatile)), constStorageTarget(p));
  };
  std::vector<ConstValue> parts;
  for (const ConstCapture& c : captures)
  {
    std::optional<ConstValue> part;
    const auto* variable = c.init ? static_cast<const VariableDecl*>(c.decl) : nullptr;
    const bool direct = variable && (variable->bracedInit || variable->parenthesizedInit); // (`[x{v}]`, `[x(v)]`)
    if (c.isThis)
    {
      std::optional<ConstPlace> self = constThisPlace(ctx);
      part = self ? addressOf(*self) : std::nullopt;
    }
    else if (c.isPack)
    {
      // `[...xs = args * 2]`: the pattern's value for each element, an object copied or moved as the variable `auto x = e;` is
      // made; `[&...xs = args]`: each one's address.
      std::vector<std::optional<ConstPlace>> places;
      std::vector<uint8_t> categories;
      std::optional<std::vector<ConstValue>> values =
        constIsExpansion(c.init) ? constExpand(static_cast<UnaryExpr*>(c.init)->operand, ctx, depth + 1, &places, &categories) : std::nullopt;
      if (values)
      {
        std::vector<const Ty*> elementTypes;
        bool known = places.size() == values->size() && categories.size() == values->size();
        for (size_t k = 0; known && k < values->size(); ++k)
        {
          ConstValue& v = (*values)[k];
          std::optional<ConstValue> held;
          if (c.byRef)
          {
            held = places[k] && !places[k]->givesValue() ? addressOf(*places[k]) : std::nullopt;
            elementTypes.push_back(held ? types.lref(held->type->inner) : nullptr);
          }
          else
          {
            const Ty* object = v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
            // Until 2026-12-22 the object's value, neither copied nor moved by its class's constructor, silently.
            held = constObjectClass(v) ? constMakeFrom(object, ConstObject{v, categories[k], places[k]}, !direct, depth + 1).value_or(std::nullopt)
                                       : std::optional<ConstValue>(v);
            elementTypes.push_back(object);
          }
          known = held && elementTypes.back();
          if (known)
            v = std::move(*held);
        }
        if (known)
          part = ConstValue::object(types.pack(Span<const Ty*>{elementTypes.data(), uint32_t(elementTypes.size())}), std::move(*values));
      }
    }
    else if (c.init && c.byRef)
    {
      std::optional<ConstValue> ran;
      setCallPlaceRan(false);
      std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOf(c.init, ctx, depth + 1, true, &ran); });
      if (!at && !ran && !constCallPlaceRan && constPure(c.init))
        at = constStaticPlace(c.init, ctx, depth + 1); // (`[&limit = LIMIT]` of a constant LIMIT)
      part = at && !at->givesValue() ? addressOf(*at) : std::nullopt; // (a bit-field: an error or not built yet, as in code generation)
    }
    else if (c.init)
    {
      const Ty* declared = c.decl ? constDeducedType(static_cast<VariableDecl*>(c.decl), nullptr) : nullptr;
      Expr* init = c.init;
      if (!declared || containsAuto(declared))
        part = constKeeping(keeps, [&] { return constValue(init, ctx, depth + 1); });
      else if (variable && variable->parenthesizedInit && isObjectType(types.unqualified(declared)) && !(keeps && constIsPrvalueOf(init, declared)))
        part = constConstructFrom(types.unqualified(declared), Span<Expr*>{&init, 1}, ctx, depth + 1);
      else
        part = constKeeping(keeps, [&] { return constInitialize(declared, init, ctx, depth + 1); });
    }
    else
    {
      // A parameter pack (`[args...]`, `[&args...]`): a part with its elements, a copy of each or the address of each.
      if (std::optional<ConstValue> pack = constCapturedPack(c, ctx, depth))
      {
        parts.push_back(*pack);
        continue;
      }
      // A local of the run, by its name: its place (by reference), or a copy of it.
      std::optional<ConstPlace> at;
      for (size_t i = ctx.env ? ctx.env->size() : 0; i-- > 0 && !at;)
        if ((*ctx.env)[i].symbol == c.symbol && !(*ctx.env)[i].pack && !(*ctx.env)[i].packElement)
        {
          at = constResolve(ConstPlace{ctx.env, i, {}, (*ctx.env)[i].type});
          at->type = (*ctx.env)[i].type;
        }
      if (at && c.byRef)
        part = addressOf(*at);
      else if (at)
      {
        part = constRead(*at);
        if (part)
          part = constCapturedCopy(*part, *at, depth + 1);
      }
    }
    if (!part || part->isUnset())
    {
      if (constWhy().empty())
        constWhy() = "a lambda's capture the evaluator cannot make";
      return std::nullopt;
    }
    parts.push_back(*part);
  }
  // A lambda written in a template, made where the instance's arguments are in effect: its type
  // under them (its parameters' and result's, `N<int>*` for `N<T>*`), which a call from elsewhere
  // takes (constCallClosure: stableSort calling the comparator, where they are not in scope).
  if (ctx.subst && !ctx.subst->empty())
  {
    if (const Ty* typed = substitute(t, *ctx.subst); typed && typed->kind == TyKind::Lambda)
      t = typed;
    if (std::optional<Subst> own = lambdaInstanceSubst(t);
        own && std::any_of(own->pairs.begin(), own->pairs.end(), [&](const Subst::Pair& p) { return ctx.subst->find(p.param) != p.type; }))
    {
      std::lock_guard lock(closureInstanceMutex);
      closuresOfSeveral.insert(t);
    }
    // One written outside any function with nothing in its brackets may become a pointer to function (constPointerTo): the
    // arguments of the instance it is made in, under which the code generator emits its call operator, as no function's
    // code does (emitOwnCallOperator: a class template's static constexpr member's lambda).
    if (l->ownFunction && l->captures.empty() && !l->defaultCapture)
    {
      std::vector<std::pair<Decl*, const Ty*>> instance;
      for (const Subst::Pair& p : ctx.subst->pairs)
        instance.push_back({p.param, p.type});
      std::lock_guard lock(closureInstanceMutex);
      closureInstanceArgs.try_emplace(t, std::move(instance));
    }
    else if (l->captures.empty() && !l->defaultCapture && l->templateParams.empty())
      noteClosureMaker(l, t);
  }
  if (lambdaOf(t) != l)
    constClosureMakers()[t] = l;
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::noteClosureMaker(const LambdaExpr* l, const Ty* closure) -> void
{
  const Decl* writer = l->closure ? l->closure->parent : nullptr;
  if (!writer || writer->kind != NodeKind::FunctionDecl)
    return;
  const ConstRunOf* run = constRunOf;
  while (run && run->body != writer) // (the run of the instance's copy that the closure is written in)
    run = run->outer;
  if (!run || !run->arguments || run->arguments->empty() || (run->called->flags & DF_Consteval))
    return;
  Decl* cls = owningClassOf(run->called);
  if (cls && (cls->kind != NodeKind::ClassDecl || declaredInFunction(cls)))
    return;
  GlobalScope::ClosureMaker maker;
  maker.function = run->called;
  for (Decl* p : run->called->templateParams)
  {
    const Ty* t = run->arguments->find(p);
    if (!t)
      return;
    maker.args.push_back({p, t});
  }
  maker.classType = run->classType ? types.unqualified(run->classType) : cls ? substitute(selfType(cls), *run->arguments) : nullptr;
  std::lock_guard lock(closureInstanceMutex);
  closureMakers.insert_or_assign(closure, std::move(maker));
}

auto GlobalScope::Impl::closureArguments(const Ty* closure) -> std::optional<Subst>
{
  const Ty* t = closure ? types.unqualified(types.stripRef(closure)) : nullptr;
  if (!t || t->kind != TyKind::Lambda || !t->value)
    return std::nullopt;
  {
    std::lock_guard lock(closureInstanceMutex);
    if (closuresOfSeveral.contains(t))
      return std::nullopt;
  }
  return lambdaInstanceSubst(t);
}

auto GlobalScope::Impl::constTypedCopyOf(LambdaExpr* l, const Ty* type) -> LambdaExpr*
{
  Decl* f = l->closure ? l->closure->parent : nullptr;
  const Ty* t = type ? types.unqualified(types.stripRef(type)) : nullptr;
  if (!t || !f || f->kind != NodeKind::FunctionDecl || !static_cast<FunctionDecl*>(f)->body)
    return nullptr;
  LambdaExpr* typed = nullptr;
  forEachNode(constInstanceBody(static_cast<FunctionDecl*>(f), nullptr)->body, [&](Node* n) {
    auto* e = n->kind == NodeKind::LambdaExpr && n != l ? static_cast<LambdaExpr*>(n) : nullptr;
    if (!typed && e && e->closure == l->closure && e->ty && types.unqualified(e->ty) == t)
      typed = e;
  });
  return typed;
}

auto GlobalScope::Impl::constCallClosure(LambdaExpr* l, const ConstValue& closure, CallExpr* c, const TypeContext& ctx, int depth, const ConstPlace* at,
                                          std::optional<ConstPlace>* returnPlace, const Ty* through) -> std::optional<ConstValue>
{
  // A closure's type names the lambda written in the function's own body (lambdaOf), which no walk may have typed yet
  // where a typed copy of the function made the closure: a no-argument instance's, which keeps its closures' types
  // (Walker::runFunctionInstance), run for `constexpr i64 c = captures();` written above captures(). That copy's lambda
  // runs, the one that made the closure: its body typed, its captures the closure's parts. Until 2026-12-13 the untyped
  // body ran, whose names name nothing: `[&](i64 v) { return v + base; }` captured nothing there where the copy's closure
  // held `base`, and was no constant (a compile server's build, whose earlier walk had typed the function, printed the
  // value), and a lambda written in such a body had no type to be made with.
  // So does a constant's copy's, which is written in no function: `constexpr i32 TWICE = TOTAL * 2;` of a TOTAL whose lambda
  // calls one of its own. Until 2026-12-23 the plain one ran, which the walk had not typed yet where TWICE is written above TOTAL
  // ("the constexpr variable TWICE is no constant"), nor, in about one clean build of 20, where another file's walk types it (spec
  // language/constant_written_above_one_whose_lambda_calls_its_own).
  if (auto made = constClosureMakers().find(closure.type ? types.unqualified(types.stripRef(closure.type)) : nullptr); made != constClosureMakers().end())
    l = made->second;
  l = constLambdaNodes(l, closure.type); // (typed, a `for constexpr` in its body with a body for each element)
  if (!l)
    return std::nullopt;
  std::vector<ConstCapture> captures;
  bool variadic = !l->params.empty() && l->params[l->params.size() - 1]->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(l->params[l->params.size() - 1])->isPack;
  if (!l->body || (c->args.size() > l->params.size() && !variadic) || !closure.isObject() || !closure.parts ||
      !constClosureCaptures(l, closure.type, captures) || captures.size() != closure.parts->size())
    return std::nullopt;
  // A generic lambda (`[](auto a, auto b) { return a + b; }`): the instance of its call operator
  // for the template arguments the walk deduced for this call, as code generation calls it
  // (checkLambdaInstance: its parameters and body copied and typed for them, its result deduced).
  // (It was no constant, without a reason.)
  LambdaExpr* run = l;
  const LambdaExpr* checked = l; // (whose walk decided what run's body is)
  const Ty* instanceTy = nullptr;
  std::optional<ArgumentsOfCode> of;
  std::optional<Subst> written;
  const Subst* instance = nullptr;
  // (where the lambda is written, its names and its file's private ones, whoever calls it; none of the caller's locals)
  LocalStack instanceParams = l->closure ? namesAround(l->closure, l) : localsOf(ctx).withoutLocals();
  if (!l->templateParams.empty())
  {
    // (Its own parameters the closure type's lambda's, as codegen keys the instance: lambdaOf.)
    const Ty* lambdaTy = closure.type ? types.unqualified(types.stripRef(closure.type)) : nullptr;
    LambdaExpr* original = lambdaTy && lambdaTy->kind == TyKind::Lambda ? lambdaOf(lambdaTy) : nullptr;
    const Span<const Ty*> recorded = c->templateArgs();
    if (!original || original->templateParams.size() != l->templateParams.size() || (!through && recorded.size() != original->templateParams.size()))
      return std::nullopt;
    Subst own;
    if (through)
    {
      if (std::optional<const Ty*> call = closureForPointer(lambdaTy, through, own); !call || !*call)
        return std::nullopt;
    }
    for (size_t i = 0; !through && i < original->templateParams.size(); ++i)
    {
      const Ty* a = recorded[i];
      if (!a || !a->isKnown() || types.isDependent(a))
        return std::nullopt;
      own.pairs.push_back({original->templateParams[i], a});
    }
    LambdaExpr* body = nullptr;
    LambdaEnv environment;
    instanceTy = checkLambdaInstance(lambdaTy, own, &environment, nullptr, &body);
    instance = &of.emplace(environment, own).args;
    if (!instanceTy || instanceTy->kind != TyKind::Function || !body || !body->body || body->params.size() != l->params.size() ||
        (instanceTy->args.size() != body->params.size() && !variadic)) // (its type lists a pack's elements)
      return std::nullopt;
    useCopy(body); // (its errors count, as those of an instance's function do that a constant runs: ranBody)
    checked = body;
    run = constantsCallOperator(body, lambdaTy, own);
  }
  // One written in a template's instance, whoever calls it: that instance's arguments, by which its body names the template's
  // parameters (until 2026-12-23 a body that names one was no constant: `[] (i32 x) { return x + i32(sizeof(T)); }`), and for
  // which an expansion's pattern in it is typed element by element (constExpand: until 2026-12-22 none, so
  // `((r = kind(args)), ...)` in `[&] { ... }` called for every element what it calls for the last one, in constants alone).
  else if ((written = closureArguments(closure.type)))
    instance = &*written;
  if (instance)
    pushInstanceParams(instanceParams, *instance);
  // (Its body is what the walk of the function around it decided; a generic one's copy, what that copy's own check did: a run of it is
  // noted as a function's. Until 2026-12-23 it was not, and `u8 bytes[maker()(3)]` kept its bound, SILENT, when an edit elsewhere gave
  // the overload that the lambda of maker calls for an i32 another type: spec
  // kpp/server_constant_that_ran_a_generic_lambda_follows_what_its_copy_calls.)
  if (l->closure)
    readUnder(l->closure, l->ownFunction);
  if (checked != l)
    ranLambda(checked);
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places; // what reference parameters refer to
  std::vector<uint8_t> categories;
  std::vector<const Ty*> elementTypes;
  // (its parameters' types: the instance's, else the closure type's)
  const Ty* signature = run != l ? instanceTy : closure.type ? types.unqualified(types.stripRef(closure.type)) : nullptr;
  ConstParameters parameters;
  if (signature && constOrderTells(c->args) && (run != l || (signature->kind == TyKind::Lambda && !variadic)))
    parameters.assign(signature->args.begin(), signature->args.end());
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, &elementTypes, &parameters))
    return std::nullopt;
  EvaluationCall call;
  if (!call.ok)
    return std::nullopt;
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  ParsedFile* file = l->closure && l->closure->file ? l->closure->file : nullptr;
  TypeContext fctx{l->closure ? lexicalScopeOf(l->closure) : ctx.scope, &instanceParams, instance && !instance->empty() ? instance : nullptr,
                   file ? file->tokens : ctx.tokens, file ? file->text : ctx.text};
  fctx.env = &env;
  // The captures: one by reference, and `this`, referring to the object where it is; a copy, the
  // closure's part where the closure is (what the body changes stays for its next call, a `mutable`
  // lambda's state, as the program keeps it: it was read only, so `[n]() mutable { return ++n; }`
  // was no constant), else a binding of its own.
  // The copies are const in the body of a lambda that is not mutable ([expr.prim.lambda.closure] 12); in another's as the
  // closure holds them, of a const variable's type or not (slotTypes).
  std::optional<std::vector<ClosureSlot>> slotTypes = l->isMutable ? closureSlots(closure.type) : std::nullopt;
  auto constantCopy = [&](size_t slot) {
    return !l->isMutable || (slotTypes && slot < slotTypes->size() && (*slotTypes)[slot].type && isConstObject((*slotTypes)[slot].type));
  };
  // A captured parameter pack's declaration, by which the body's expansions are typed for each element (constPatternFor).
  std::vector<Decl*> packs;
  if (std::any_of(closure.parts->begin(), closure.parts->end(), [](const ConstValue& v) { return v.type && v.type->kind == TyKind::Pack; }))
  {
    std::unordered_set<Decl*> inner(l->params.begin(), l->params.end());
    std::vector<Decl*> used;
    bool usesThis = false;
    lambdaNames(l->body, inner, used, usesThis);
    for (const ConstCapture& c : captures)
      packs.push_back(c.isThis ? nullptr : c.decl ? c.decl : lambdaCaptured(l, c.symbol, used));
  }
  size_t slot = 0; // (a pack's elements each have one)
  for (size_t i = 0; i < captures.size(); ++i)
  {
    const ConstValue& part = (*closure.parts)[i];
    const size_t first = slot;
    slot += part.type && part.type->kind == TyKind::Pack ? part.type->args.size() : 1;
    if (part.type && part.type->kind == TyKind::Pack)
    {
      // A captured parameter pack: bound as the parameter pack it is, read one element at a time by the body's
      // expansions; by reference each element where it is, a copy where the closure is.
      ConstBinding b{captures[i].symbol, part};
      b.type = part.type;
      b.pack = true;
      b.decl = packs.empty() ? nullptr : packs[i];
      // (by reference: to copies that a lambda around it holds which is not mutable, or to const objects)
      b.constCopies = captures[i].byRef && std::all_of(part.type->args.begin(), part.type->args.end(), [&](const Ty* t) { return isConstObject(types.stripRef(t)); });
      if (!captures[i].byRef)
      {
        std::vector<const Ty*> elementTypes;
        for (size_t k = 0; k < part.type->args.size(); ++k)
          elementTypes.push_back(types.qualified(types.unqualified(part.type->args[k]), !l->isMutable || part.type->args[k]->isConst, false));
        b.type = types.pack(Span<const Ty*>{elementTypes.data(), uint32_t(elementTypes.size())});
        b.constCopies = !l->isMutable;
        for (size_t k = 0; at && k < elementTypes.size(); ++k)
        {
          ConstPlace element = constResolve(*at);
          element.path.push_back(i);
          element.path.push_back(k);
          element.type = elementTypes[k];
          element.bits = 0;
          element.readOnly = element.readOnly || elementTypes[k]->isConst;
          b.packPlaces.push_back(std::move(element));
        }
      }
      if (captures[i].byRef)
        for (const ConstValue& element : *part.parts)
        {
          std::optional<ConstPlace> place = constPointeePlace(element, depth);
          if (!place)
            return std::nullopt;
          b.packPlaces.push_back(constResolve(*place));
        }
      env.push_back(std::move(b));
      continue;
    }
    if (!captures[i].isThis && !captures[i].byRef && at)
    {
      ConstPlace resolved = constResolve(*at);
      resolved.path.push_back(i);
      ConstBinding alias{captures[i].symbol, ConstValue::unset(part.type)};
      alias.type = part.type;
      alias.writable = !resolved.readOnly && !constantCopy(first);
      alias.aliasEnv = resolved.env;
      alias.aliasIndex = resolved.index;
      alias.aliasPath = resolved.path;
      env.push_back(std::move(alias));
      continue;
    }
    if (captures[i].isThis || captures[i].byRef)
    {
      std::optional<ConstPlace> at = constPointeePlace(part, depth); // (a local's, or what a reference to a constant refers to)
      if (!at)
        return std::nullopt;
      ConstPlace resolved = constResolve(*at);
      ConstBinding alias{captures[i].isThis ? constThisSymbol : captures[i].symbol, ConstValue::unset(at->type)};
      alias.type = at->type;
      alias.writable = !resolved.readOnly;
      alias.aliasEnv = resolved.env;
      alias.aliasIndex = resolved.index;
      alias.aliasPath = resolved.path;
      env.push_back(std::move(alias));
    }
    else
    {
      env.push_back(constBinding(captures[i].symbol, part, part.type)); // (a temporary closure's: its changes end with it)
      env.back().writable = env.back().writable && !constantCopy(first);
    }
  }
  // The closure's type as the walk typed it where the lambda is (an instance's: its parameters'
  // and result's types under that instance's arguments, `N<int>*` for a written `N<T>*`), which a
  // lambda written in a template takes where its own written types stay dependent: here, called
  // from anywhere (stableSort's comparator), the enclosing instance's arguments are not in
  // scope (D, 2026-11-06: `[](N<T>* x, N<T>* y) {...}` given an N<int>* was no constant, and so
  // List<T>::sort at compile time).
  const Ty* closureTy = closure.type ? types.unqualified(types.stripRef(closure.type)) : nullptr;
  bool typedClosure = run == l && closureTy && closureTy->kind == TyKind::Lambda && closureTy->args.size() == l->params.size();
  for (size_t i = 0; i < run->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(run->params[i]);
    if (p->kind != NodeKind::ParamDecl)
      return std::nullopt;
    if (p->isPack)
    {
      // `auto... xs`: the arguments from here on, as a function's parameter pack (constRun).
      if (!constBindPack(p, run != l && i + 1 == run->params.size() ? declaredTypeOf(p, fctx.subst, depth + 1) : nullptr, i, values, fctx, depth, &places, &categories, env))
        return std::nullopt;
      break;
    }
    // (A generic lambda's parameter: of the type its instance has, `auto a` given 2 an int.)
    const Ty* type = run != l ? instanceTy->args[i] : p->type ? convertType(p->type, fctx, 1) : nullptr;
    if (typedClosure && (!type || !type->isKnown() || types.isDependent(type) || mentionsUnknown(type)) && closureTy->args[i] && closureTy->args[i]->isKnown() &&
        !types.isDependent(closureTy->args[i]))
      type = closureTy->args[i];
    if (type && containsAuto(type))
      return std::nullopt;
    if (run != l && i >= values.size() && p->defaultValue)
      useCopy(p); // (its errors, which the instance's walk found, count)
    if (!constBindLambdaParameter(p, type, i, values, places, categories, fctx, depth, env))
      return std::nullopt;
  }
  // (A generic lambda's result: the one its instance deduced.)
  const Ty* returns = run != l ? instanceTy->inner : l->returnType ? convertType(l->returnType, fctx, 1) : constDeducedClassResult(closureTy);
  if (typedClosure && returns && (!returns->isKnown() || types.isDependent(returns) || mentionsUnknown(returns)) && closureTy->inner && closureTy->inner->isKnown() &&
      !types.isDependent(closureTy->inner))
    returns = closureTy->inner;
  if (returns && containsAuto(returns))
    returns = nullptr;
  fctx.returnType = returns;
  fctx.returnPlace = returnPlace;
  fctx.namedReturn = returnPlace ? nullptr : constNamedReturn(run->body, returns, fctx, 1);
  std::optional<ConstValue> result;
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = nullptr; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(run->body, fctx, env, result, 1);
  if (!constEndLocals(env, captures.size(), depth, flow != ConstFlow::Failed)) // the by-value parameters
    return std::nullopt;
  if (returnPlace)
    return constReturnedPlace(flow, *returnPlace, result, returns, 0);
  if (returns && types.unqualified(returns)->kind == TyKind::Void && (flow == ConstFlow::Next || flow == ConstFlow::Returned))
    return ConstValue::integer(0, types.voidType());
  if ((flow == ConstFlow::Next || flow == ConstFlow::Returned) && !returns && !result && c->ty && types.unqualified(c->ty)->kind == TyKind::Void)
    return ConstValue::integer(0, types.voidType()); // (one whose deduced result is void)
  if (flow != ConstFlow::Returned || !result)
    return std::nullopt;
  return returns ? constConvertTo(result, returns, 1) : result;
}

auto GlobalScope::Impl::constDeducedClassResult(const Ty* closure) -> const Ty*
{
  const Ty* t = closure && closure->kind == TyKind::Lambda ? closure->inner : nullptr;
  return t && t->isKnown() && !t->isReference() && !types.isDependent(t) && !mentionsUnknown(t) && isObjectType(t) ? t : nullptr;
}

auto GlobalScope::Impl::constCallLambda(LambdaExpr* l, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace)
  -> std::optional<ConstValue>
{
  if (!l->body || !l->templateParams.empty() || !l->captures.empty() || l->defaultCapture || c->args.size() > l->params.size())
    return std::nullopt;
  if (l->ty && mayHaveForConstexpr(l->body))
    l = constLambdaNodes(l, l->ty); // (its loops with a body for each element)
  if (!l)
    return std::nullopt;
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  ConstParameters parameters;
  if (const Ty* closure = l->ty ? types.unqualified(types.stripRef(l->ty)) : nullptr; closure && closure->kind == TyKind::Lambda && constOrderTells(c->args))
    parameters.assign(closure->args.begin(), closure->args.end());
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, nullptr, &parameters))
    return std::nullopt;
  EvaluationCall call;
  if (!call.ok)
    return std::nullopt;
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  TypeContext fctx = ctx; // where the lambda is written: its names, the instance's arguments
  fctx.env = &env;        // none of the enclosing run's locals: it captures nothing
  fctx.returnPlace = returnPlace;
  for (size_t i = 0; i < l->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(l->params[i]);
    if (p->kind != NodeKind::ParamDecl || p->isPack)
      return std::nullopt;
    const Ty* type = p->type ? convertType(p->type, fctx, 1) : nullptr;
    if ((type && containsAuto(type)) || !constBindLambdaParameter(p, type, i, values, places, categories, fctx, depth, env))
      return std::nullopt;
  }
  const Ty* returns = l->returnType ? convertType(l->returnType, fctx, 1) : constDeducedClassResult(l->ty ? types.unqualified(types.stripRef(l->ty)) : nullptr);
  if (returns && containsAuto(returns))
    returns = nullptr;
  fctx.returnType = returns;
  fctx.namedReturn = returnPlace ? nullptr : constNamedReturn(l->body, returns, fctx, 1);
  std::optional<ConstValue> result;
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = nullptr; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(l->body, fctx, env, result, 1);
  if (!constEndLocals(env, 0, depth, flow != ConstFlow::Failed)) // the by-value parameters
    return std::nullopt;
  if (returnPlace)
    return constReturnedPlace(flow, *returnPlace, result, returns, 0);
  if (returns && types.unqualified(returns)->kind == TyKind::Void && (flow == ConstFlow::Next || flow == ConstFlow::Returned))
    return ConstValue::integer(0, types.voidType());
  if (flow != ConstFlow::Returned || !result)
    return std::nullopt;
  return returns ? constConvertTo(result, returns, 1) : result;
}

auto GlobalScope::Impl::constCallThrough(const ConstValue& fn, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace)
  -> std::optional<ConstValue>
{
  // (a lambda's function, constPointerTo's: its call operator, on a closure that holds nothing)
  if (fn.isAddress() && !fn.target->decl && !fn.target->storage && fn.target->owner && fn.target->owner->kind == TyKind::Lambda)
    if (LambdaExpr* l = lambdaOf(fn.target->owner))
    {
      const Ty* pointer = fn.type ? types.unqualified(types.stripRef(fn.type)) : nullptr;
      return constCallClosure(l, ConstValue::object(fn.target->owner, {}), c, ctx, depth, nullptr, returnPlace,
                              pointer && pointer->kind == TyKind::Pointer && pointer->inner ? types.unqualified(pointer->inner) : nullptr);
    }
  if (!fn.isAddress() || !fn.target->decl || fn.target->decl->kind != NodeKind::FunctionDecl)
    return std::nullopt;
  auto* f = static_cast<FunctionDecl*>(fn.target->decl);
  if (!constDefinition(f) || !constRunnableBody(constDefinition(f)->body))
    return std::nullopt;
  Subst bound = fn.target->owner ? substFor(fn.target->owner) : Subst{};
  for (const auto& [param, arg] : fn.target->args)
    bound.pairs.push_back({param, arg});
  const ConstParameters parameters = constOrderTells(c->args) ? constParameterTypes(f, bound, depth) : ConstParameters();
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  std::vector<const Ty*> elementTypes;
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, &elementTypes, &parameters))
    return std::nullopt;
  if (values.size() > f->params.size() && std::none_of(f->params.begin(), f->params.end(), [](const Decl* p) { return static_cast<const ParamDecl*>(p)->isPack; }))
    return std::nullopt; // (what a C variadic function's `...` takes)
  LocalStack params = namesAround(f);
  pushInstanceParams(params, bound);
  TypeContext fctx = contextOf(f, params, bound.empty() ? nullptr : &bound);
  return constRun(f, values, fctx, depth, nullptr, &places, &categories, nullptr, returnPlace);
}

auto GlobalScope::Impl::constMemberPointerRead(BinaryExpr* b, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  std::optional<ConstValue> object = constValue(b->lhs, ctx, depth + 1);
  if (object && P(b->op) == P::ArrowStar)
    object = object->isAddress() ? constReadTarget(*object, depth + 1) : object->isPointer() ? constDeref(*object) : std::nullopt;
  else if (const std::optional<ConstPlace> made = constTemporary(b->lhs, object)) // (`make().*size`: what was made ends with the full expression)
    object = constRead(*made);
  std::optional<ConstValue> member = object ? constValue(b->rhs, ctx, depth + 1) : std::nullopt;
  if (!object || !object->isObject() || !member || !member->isMemberPointer() || member->target->decl->kind != NodeKind::VariableDecl)
    return std::nullopt;
  std::optional<ConstPath> path = constFieldPath(object->type, *member->target);
  return path ? constPart(*object, *path) : std::nullopt;
}

auto GlobalScope::Impl::constRangeEnd(const ConstValue& range, const Ty* object, uint32_t symbol, const ConstPlace& at, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (instanceMember(range.type, symBegin, depth).found != Found::No && instanceMember(range.type, symEnd, depth).found != Found::No)
  {
    MemberFunctions members = constMembersNamed(range.type, symbol, depth);
    bool ambiguous = false;
    FunctionDecl* f = chooseMember(members, {}, types.lref(object), ambiguous);
    if (!f || ambiguous)
      return std::nullopt;
    std::optional<ConstValue> self = range;
    return constCallOn(f, members.shared, {}, &self, depth + 1, &at);
  }
  // Not both as members: the free function the loop calls (rangeFunction), given the range itself. (Until 2026-12-22 none:
  // such a loop was no constant.)
  const RangeFunction free = rangeFunction(symbol, object, ctx.scope, ctx.locals);
  if (!free.function)
    return std::nullopt;
  Subst args = free.classArgs;
  if (!free.function->templateParams.empty())
  {
    deduceCall(free.function, declaredTypeOf(free.function, args.empty() ? nullptr : &args, 0), {types.lref(object)}, args);
    fillDefaultTemplateArgs(free.function, args);
  }
  const std::vector<std::optional<ConstPlace>> places{at};
  const std::vector<uint8_t> categories{1};
  return constCallOn(free.function, args, {range}, nullptr, depth + 1, nullptr, &places, &categories);
}

auto GlobalScope::Impl::ranEnumBody(FunctionDecl* def) -> FunctionDecl*
{
  ranBody(def);
  if (recordingDependencies)
  {
    std::lock_guard lock(ranOutsideMutex);
    ranOwnBodies.insert(def);
  }
  FunctionDecl* walked = constInstanceBody(def, nullptr);
  if (walked != def)
    ranBody(walked);
  return walked;
}

auto GlobalScope::Impl::constEnumConstruct(const Ty* t, const std::vector<ConstValue>& args, int depth) -> std::optional<ConstValue>
{
  EvaluationCall call; // (past the bound: its why is set)
  if (!call.ok)
    return std::nullopt;
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  auto none = [&](const std::string& why) -> std::optional<ConstValue> {
    if (constWhy().empty())
      constWhy() = "a value of " + types.toString(t, &symbols) + " made by its constructor: " + why;
    return std::nullopt;
  };
  if (!t || !enumWithConstructors(t))
    return std::nullopt;
  if (!t->args.empty())
    return none("an enum of a class template's instance, whose constructors the constant evaluation does not run yet");
  std::vector<const Ty*> argTypes;
  for (const ConstValue& a : args)
    argTypes.push_back(a.type);
  FunctionDecl* ctor = chooseConstructor(t, argTypes, nullptr, nullptr);
  if (args.empty() && (!ctor || ((ctor->flags & DF_Default) && !(ctor->flags & DF_Delete))))
    return constConverted(ConstValue::integer(0), t); // no default constructor declared, or `E() = default;`: the implicit one's zero (design.md 29)
  if (!ctor)
    return none("none takes these arguments");
  FunctionDecl* def = ctor->body ? ctor : constDefinition(ctor);
  if (!def || !def->body || def->params.size() != ctor->params.size() || !ctor->templateParams.empty())
    return none("its body is not where the constant evaluation sees it");
  // (noted as a method's, constEnumMethod. Until 2026-12-23 it was not: a compile server kept `i32 a[i32(Mode(1, 0))]` as long as it was
  // when the constructor's body was edited; spec kpp/server_enum_constructor_edited_is_followed_to_what_ran_it)
  def = ranEnumBody(def);
  depth = 0; // as a function's body (constRun): the call guard bounds the chain
  LocalStack params = namesAround(ctor), declaredParams = params;
  const Subst* around = instanceSubstOf(ctor); // (of an enumeration that a template's code declares: what the instance around it binds)
  TypeContext fctx = contextOf(ctor, params, around, def);
  TypeContext declared = contextOf(ctor, declaredParams, around); // (the default arguments written in the enum)
  FunctionDecl* const code = constantsBody(def); // (what of it is run: its parameters and statements)
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  ConstRunning running(def->file);
  fctx.env = declared.env = &env;
  for (size_t i = 0; i < code->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(code->params[i]);
    if (p->isPack)
      return none("a parameter pack");
    const Ty* type = constParameterType(p, fctx, depth + 1);
    const bool own = holdsDefault(p);
    if (!constBindParameter(p, type, i, args, own ? p->defaultValue : constDefaultLeftOut(ctor, i, args, around), own ? fctx : declared, depth, nullptr,
                            nullptr, env))
      return std::nullopt;
  }
  size_t self = env.size();
  // `this` starts from the zero, as the code generator's does (a constructor assigning it on some paths only)
  std::optional<ConstValue> zero = constConverted(ConstValue::integer(0), t);
  env.push_back(constBinding(constThisSymbol, zero ? *zero : ConstValue::unset(t), t));
  env.back().writable = true;
  std::optional<ConstValue> result;
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = def; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(code->body, fctx, env, result, depth + 1);
  if (flow != ConstFlow::Next && flow != ConstFlow::Returned)
    return std::nullopt;
  ConstValue made = env[self].value;
  if (!constEndLocals(env, 0, depth, true))
    return std::nullopt;
  if (!made.isScalar())
    return none("its constructor gives `this` no value");
  return constConverted(made, t);
}

auto GlobalScope::Impl::constScalarOperand(Expr* e, const TypeContext& ctx, int depth, ConstOperand& operand) -> std::optional<ConstValue>
{
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  if (!constArguments(Span<Expr*>{&e, 1}, ctx, depth, values, &places, &categories) || values.size() != 1)
    return std::nullopt;
  operand = ConstOperand{places[0], categories[0]};
  return values[0];
}

auto GlobalScope::Impl::constIsScalarOperand(const Expr* e) -> bool
{
  const Ty* t = e && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
  return t && (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer);
}

auto GlobalScope::Impl::constEnumConversion(const ConstValue& v, const Ty* t, bool direct, int depth, bool cast) -> std::optional<std::optional<ConstValue>>
{
  const Ty* from = v.kind == ConstValue::Kind::Int && v.type && t ? types.unqualified(types.stripRef(v.type)) : nullptr;
  if (!from || from->kind != TyKind::Enum || !from->decl || from == types.unqualified(types.stripRef(t)))
    return std::nullopt;
  const EnumDecl* e = enumWithMembers(from);
  if (!e || (cast && e->isExplicitType && types.unqualified(types.stripRef(t)) == types.unqualified(declaredUnderlying(from))))
    return std::nullopt;
  FunctionDecl* f = enumConversion(from, t, direct || e->isClass);
  if (!f)
    return std::nullopt;
  ConstValue self = v;
  return constEnumMethod(f, self, {}, depth + 1);
}

auto GlobalScope::Impl::constEnumMethod(FunctionDecl* f, ConstValue& self, const std::vector<ConstValue>& args, int depth, const ConstOperand* object, const std::vector<std::optional<ConstPlace>>* places,
                                        const std::vector<uint8_t>* categories, ConstOperand* result) -> std::optional<ConstValue>
{
  EvaluationCall call; // (past the bound: its why is set)
  if (!call.ok)
    return std::nullopt;
  const Ty* t = self.type ? types.unqualified(types.stripRef(self.type)) : nullptr;
  auto none = [&](const std::string& why) -> std::optional<ConstValue> {
    if (constWhy().empty())
      constWhy() = "a call of " + debugName(f->name.last().special ? 0 : f->name.last().symbol) + " on a value of " + types.toString(t, &symbols) + ": " + why;
    return std::nullopt;
  };
  if (!t || t->kind != TyKind::Enum || !self.isScalar())
    return std::nullopt;
  if (!t->args.empty())
    return none("an enum of a class template's instance, whose methods the constant evaluation does not run yet");
  if (f->builtin == BUILTIN_EnumIsValid && f->parent && f->parent->kind == NodeKind::EnumDecl && self.kind == ConstValue::Kind::Int)
  {
    // The generated isValid(): whether one of the enumerators has the value (design.md 8.4).
    auto* e = static_cast<EnumDecl*>(f->parent);
    LocalStack ofEnumeration(e);
    TypeContext ctx = enumeratorsContext(e, ofEnumeration);
    bool valid = false;
    for (Decl* m : enumeratorsRead(e))
      if (m->kind == NodeKind::EnumeratorDecl)
      {
        std::optional<ConstValue> v = constValueOfDecl(m, ctx, depth + 1);
        if (!v || v->kind != ConstValue::Kind::Int)
          return none("an enumerator that is no constant");
        valid = valid || v->i == self.i;
      }
    return ConstValue::integer(valid, types.boolType());
  }
  FunctionDecl* def = f->body ? f : constDefinition(f);
  if (!def || !def->body || def->params.size() != f->params.size() || !f->templateParams.empty())
    return none("its body is not where the constant evaluation sees it");
  const Ty* returned = constResultType(f, Subst{});
  const bool refers = result && returned && returned->isReference() && returned->inner;
  if (result)
    *result = ConstOperand{std::nullopt, uint8_t(!refers ? 0 : returned->kind == TyKind::RRef ? 2 : 1)};
  // (a const one runs on a copy, as code generation has it)
  const bool changes = !(f->flags & DF_Const);
  std::optional<ConstPlace> stands = changes && object ? object->place : std::nullopt;
  if (changes && object && !stands && object->category != 0)
    return none("it is not const, and where that value is is not known");
  if (object && !stands && (changes || refers))
    stands = constMaterialize(self, t); // `Dir::East.turn()`: a temporary of the full expression
  // What the current unit computes depends on that body now, as on a function's body constRunCall runs (ranBody), and the
  // edit of it finds what ran it (ranOwnBodies: no copy of it says so). Until 2026-12-14 neither was noted: after an edit of
  // `Dir next() const`'s body a compile server kept what a static_assert in another file computed by running it, and the
  // program built where a build from scratch fails the assertion, silently (found by the edit fuzzer, seed 107;
  // kpp/server_static_assert_that_ran_an_edited_enum_method_is_checked_again).
  def = ranEnumBody(def);
  depth = 0; // as a function's body (constRun): the call guard bounds the chain
  LocalStack params = namesAround(f), declaredParams = params;
  const Subst* around = instanceSubstOf(f); // (of an enumeration that a template's code declares: what the instance around it binds)
  TypeContext fctx = contextOf(f, params, around, def);
  TypeContext declared = contextOf(f, declaredParams, around); // (the default arguments written in the enum)
  FunctionDecl* const code = constantsBody(def); // (what of it is run: its parameters and statements)
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  ConstRunning running(def->file);
  fctx.env = declared.env = &env;
  for (size_t i = 0; i < code->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(code->params[i]);
    if (p->isPack)
      return none("a parameter pack");
    const Ty* type = constParameterType(p, fctx, depth + 1);
    const bool own = holdsDefault(p);
    if (!constBindParameter(p, type, i, args, own ? p->defaultValue : constDefaultLeftOut(f, i, args, around), own ? fctx : declared, depth, places,
                            categories, env))
      return std::nullopt;
  }
  size_t at = env.size();
  std::optional<ConstValue> given = constConverted(self, t);
  if (!given)
    return std::nullopt;
  env.push_back(constBinding(constThisSymbol, *given, t));
  if (stands)
    constAliasTo(env.back(), *stands, !changes);
  env.back().writable = changes;
  std::optional<ConstPlace> where; // (what its reference result refers to)
  fctx.returnPlace = refers ? &where : nullptr;
  std::optional<ConstValue> value;
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = def; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(code->body, fctx, env, value, depth + 1);
  if (flow != ConstFlow::Next && flow != ConstFlow::Returned)
    return std::nullopt;
  const std::optional<ConstValue> after = stands ? constRead(*stands) : std::optional<ConstValue>(env[at].value);
  if (!constEndLocals(env, 0, depth, true))
    return std::nullopt;
  if (!after || !after->isScalar())
    return none("it leaves `this` without a value");
  std::optional<ConstValue> left = constConverted(*after, t);
  if (!left)
    return std::nullopt;
  self = *left;
  if (!returned || returned->kind == TyKind::Void)
    return ConstValue::integer(0, types.voidType());
  if (where)
  {
    where->type = returned->inner;
    where->readOnly = where->readOnly || returned->inner->isConst;
    result->place = where;
    return constRead(*where);
  }
  if (!value)
    return none("it returns no value");
  return returned->isReference() ? *value : constConverted(*value, returned);
}

auto GlobalScope::Impl::constRunConstructor(FunctionDecl* ctor, const Ty* t, const std::vector<ConstValue>& args, int depth, const Subst* own, FunctionDecl* declared, const std::vector<std::optional<ConstPlace>>* places, const ConstPlace* target,
                                             const std::vector<uint8_t>* categories) -> std::optional<ConstValue>
{
  EvaluationCall call; // (past the bound: its why is set)
  if (!call.ok)
    return std::nullopt;
  depth = 0; // as a function's body (constRun): the call guard bounds the chain
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout)
    return std::nullopt;
  if (!ctor->body && !(ctor->flags & DF_Default) && !ctor->builtin)
  {
    // Declared in the class, defined after it (`Rectangle::Rectangle(int x, ...)`): that body;
    // defined nowhere the evaluator sees, no constant (never the members' defaults).
    FunctionDecl* def = constDefinition(ctor);
    if (!def || (def->params.size() != ctor->params.size() && !isExplicitSpecialization(def)))
      return std::nullopt;
    return constRunConstructor(def, t, args, depth, own, ctor, places, target, categories);
  }
  if (!ctor->body)
  {
    // `= default`: the default constructor's members from their defaults; a copy's the source.
    if (args.empty())
      return constEmpty(t, false, depth + 1, target, true);
    if (args.size() == 1 && args[0].isObject())
    {
      // `C(const C&) = default`: member by member, each part copied (moved) as its type copies.
      const std::optional<ConstPlace> at = places && !places->empty() ? (*places)[0] : std::nullopt;
      ClassDecl* def = classDefinition(t);
      const int self = def && !ctor->params.empty() ? selfParameter(ctor->params[0], def) : 0;
      return constCopyGiven(t, args[0], at, self == 2   ? GlobalScope::Given::Lvalue
                                            : self == 3 ? GlobalScope::Given::Ending
                                            : self == 5 ? GlobalScope::Given::ConstEnding
                                                        : GlobalScope::Given::ConstLvalue, depth + 1);
    }
    return std::nullopt;
  }
  const Subst& subst = own ? *own : layout->subst;
  LocalStack params = namesAround(declared ? declared : ctor);
  pushInstanceParams(params, subst);
  TypeContext fctx = contextOf(declared ? declared : ctor, params, subst.empty() ? nullptr : &subst, ctor);
  LocalStack declaredParams = params;
  TypeContext declaredCtx = contextOf(declared ? declared : ctor, declaredParams, fctx.subst); // (the default arguments written in the class)
  // A class template's constructor: its instance's (constInstanceBody; as constRunCall asks for it).
  FunctionDecl* const definition = ctor;
  const bool specialized = declared && isExplicitSpecialization(ctor); // (as in constRunCall)
  FunctionDecl* const asked = declared && (!declared->templateParams.empty() || specialized) ? declared : ctor;
  FunctionDecl* const instance = constInstanceBody(asked, fctx.subst);
  if (!instance || (specialized && instance == asked))
  {
    FunctionDecl* none = fctx.subst ? specializationRun(asked, *fctx.subst, nullptr) : nullptr;
    return constNoBody(none ? none : asked);
  }
  if (instance != asked)
  {
    ranBody(specialized ? instance : definition);
    ctor = instance;
  }
  std::optional<LocalStack> ofDefinition;
  Subst definitionArguments;
  if (!isExplicitSpecialization(asked) && isExplicitSpecialization(ctor))
    constNamesOfSpecialization(ctor, fctx, ofDefinition);
  else if (declared)
    constNameDefinitionParameters(declared, definition, fctx, ofDefinition, definitionArguments);
  FunctionDecl* const walked = ctor;
  ctor = constantsBody(ctor); // (what of it is run: its parameters, initializers and statements)
  std::vector<ConstBinding> env;
  ConstFrame frame(&env);
  ConstRunning running(ctor->file);
  ConstRunOf run(walked, declared ? declared : definition, &subst, t);
  fctx.env = &env;
  declaredCtx.env = &env;
  for (size_t i = 0; i < ctor->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(ctor->params[i]);
    if (p->isPack)
    {
      // `Holder(int, Args&&... args)`: the arguments from here on, as constRun binds them.
      if (!constBindPack(p, i + 1 == ctor->params.size() ? declaredTypeOf(p, fctx.subst, depth + 1) : nullptr, i, args, fctx, depth, places, categories, env))
        return std::nullopt;
      break;
    }
    // As a function's (constBindParameter): `Text(Text&& other)` given the source's place refers to
    // it (a move empties it); `Optional(T&& v)` given `String("x")` to a temporary of the caller's
    // full expression, which the move leaves empty and that end destroys (it was a copy no one
    // destroyed: "memory allocated at String.kpp:657 is never freed"); `ByValue(String v)` given
    // an lvalue gets a copy by String's copy constructor (it shared the lvalue's block: "memory
    // freed twice"), which the constructor destroys when it returns (constRunBody).
    const Ty* type = constParameterType(p, fctx, depth + 1);
    const bool own = holdsDefault(p);
    if (!constBindParameter(p, type, i, args, own ? p->defaultValue : constDefaultLeftOut(declared ? declared : definition, i, args, declaredCtx.subst),
                            own ? fctx : declaredCtx, depth, places, categories, env))
      return std::nullopt;
  }
  // The members' initial values: the bases' in their order, then the data members' in declaration
  // order, as C++ initializes them whatever order the initializers are written in ([class.base.init]
  // 13: `X(int* l) : m(l, 2), L(l, 1)` runs L's constructor first; written order ran m's first).
  size_t nb = layout->bases.size(), nf = layout->fields.size();
  std::vector<const FunctionDecl::CtorInit*> written(nb + nf, nullptr);
  // `T() : tag(2), b(9) {}` with b a member of T's anonymous union: the anonymous member made as without one,
  // then b written in it (until 2026-11-10 no constant; thread A's battery). A member of an anonymous member in it too:
  // `FIndex3i(int A, int B, int C) : A(A), B(B), C(C)` of Unreal's GeometryCore, its A, B and C an anonymous struct's
  // in an anonymous union beside `int ABC[3]` (until 2026-12-02 no constant: "the constexpr variable InvalidTriangle
  // is no constant").
  struct InnerInit
  {
    size_t part;               // the anonymous member's, among the bases and fields
    ConstPath inner; // the member's within it, through the anonymous members in it
    std::vector<const Ty*> through; // the types of those anonymous members, one fewer than inner
    const ConstClassLayout* layout; // the innermost one's, which holds the member
    const FunctionDecl::CtorInit* init;
  };
  std::vector<InnerInit> innerInits;
  // (the member named symbol in an anonymous member's layout, or in one of its own anonymous members)
  std::function<bool(const ConstClassLayout*, uint32_t, InnerInit&, int)> findInner = [&](const ConstClassLayout* inner, uint32_t symbol,
                                                                                         InnerInit& into, int level) -> bool
  {
    for (size_t j = 0; j < inner->fields.size(); ++j)
      if (inner->fields[j] && !inner->fields[j]->name.empty() && inner->fields[j]->name.last().symbol == symbol)
      {
        into.inner.push_back(j);
        into.layout = inner;
        return true;
      }
    if (level > 8)
      return false;
    for (size_t j = 0; j < inner->fields.size(); ++j)
      if (const ConstClassLayout* deeper = !inner->fields[j] ? constLayoutOf(inner->fieldTypes[j], depth + 1) : nullptr)
      {
        into.inner.push_back(j);
        into.through.push_back(inner->fieldTypes[j]);
        if (findInner(deeper, symbol, into, level + 1))
          return true;
        into.inner.pop_back();
        into.through.pop_back();
      }
    return false;
  };
  auto absent = [&](const FunctionDecl::CtorInit& init) { return absentMemberInit(layout->decl, init) || absentInstanceInit(layout->decl, init, layout->subst); };
  for (const FunctionDecl::CtorInit& init : ctor->ctorInits)
  {
    if (absent(init))
      continue; // (design.md 19)
    if (init.member.empty() || init.isPack)
      return std::nullopt;
    uint32_t symbol = init.member.last().symbol;
    bool found = false;
    for (size_t i = 0; i < nf && !found; ++i)
      if (layout->fields[i] && !layout->fields[i]->name.empty() && layout->fields[i]->name.last().symbol == symbol)
      {
        written[nb + i] = &init;
        found = true;
      }
    for (size_t i = 0; i < nf && !found && init.member.parts.size() == 1; ++i)
      if (const ConstClassLayout* inner = !layout->fields[i] ? constLayoutOf(layout->fieldTypes[i], depth + 1) : nullptr)
      {
        InnerInit into{nb + i, {}, {}, nullptr, &init};
        if (findInner(inner, symbol, into, 0))
        {
          innerInits.push_back(std::move(into));
          found = true;
        }
      }
    size_t sameName = 0, namedBase = 0;
    for (size_t b = 0; b < nb && !found; ++b)
      if (layout->bases[b]->decl && !static_cast<ClassDecl*>(layout->bases[b]->decl)->name.empty() &&
          static_cast<ClassDecl*>(layout->bases[b]->decl)->name.last().symbol == symbol)
        namedBase = sameName++ ? namedBase : b;
    if (sameName == 1)
    {
      written[namedBase] = &init;
      found = true;
    }
    // A base named through an alias (Tuple's `using Leaf = TupleLeaf<...>;` and `: Leaf(head)`), or one of two
    // instances of a template (`Leaf<A>(a), Leaf<B>(b)`, both of which went to the first, the second built
    // by its default constructor): the type the name gives where the constructor is, under its arguments.
    if (!found && nb)
    {
      NamedType named{};
      named.kind = NodeKind::NamedType;
      named.token = ctor->token;
      named.name = init.member;
      if (const Ty* bt = convertType(&named, fctx, depth + 1); bt && bt->isKnown() && !types.isDependent(bt))
        for (size_t b = 0; b < nb && !found; ++b)
          if (layout->bases[b] && types.unqualified(types.stripRef(bt)) == types.unqualified(layout->bases[b]))
          {
            written[b] = &init;
            found = true;
          }
    }
    if (!found && !(!layout->decl->name.empty() && symbol == layout->decl->name.last().symbol && ctor->ctorInits.size() == 1))
      return std::nullopt; // a member the layout does not hold
  }
  // The values an initializer gives: one expression, a brace list, none (value-initialized).
  const ConstPlace* standing = nullptr; // (where the object of a class that it makes stands: a part, or the whole of a delegating constructor)
  auto initialize = [&](const FunctionDecl::CtorInit& init, const Ty* target) -> std::optional<ConstValue> {
    if (init.args.empty())
      return constEmpty(target, true, depth + 1, standing);
    // `ref(r)`, a reference member: the address of what r names (constReferenceTo).
    if (target->isReference() && init.args.size() == 1 && init.args[0] && init.args[0]->kind != NodeKind::BraceInitExpr &&
        !constIsExpansion(init.args[0]))
      if (std::optional<std::optional<ConstValue>> referred = constReferenceTo(init.args[0], target, true, fctx, depth + 1))
        return *referred;
    // `m{a, b}` of a class: the list the braces are, as `T m{a, b};` has it ([dcl.init.list] 3: an InitializerList
    // constructor first, `m{{3, 4}}`'s lone list one element, a constructor's argument); `m{.x = 1}`'s one argument is the
    // list itself (designated). Until 2026-12-01 they were a constructor's arguments, as code generation had them: `: two{5,
    // 6}` of a class with an InitializerList constructor called its (i32, i32) one, `: w{{3, 4}}` took {3, 4} for w's own list.
    if (init.braced && !init.designated && !target->isReference() && types.unqualified(target)->kind == TyKind::Class)
    {
      BraceInitExpr list{};
      list.kind = NodeKind::BraceInitExpr;
      list.token = init.args[0] ? init.args[0]->token : ctor->token;
      list.args = init.args;
      return constBraceInit(types.unqualified(target), &list, fctx, depth + 1, standing);
    }
    // An array member's elements from the values, `v{x, x + 1, x + 2}` as `int v[3] = {...}` has them (until 2026-11-10 no
    // constant: the list was taken for a constructor's arguments; thread A's battery): the one list of `cells{{1, 2}}` is the
    // first element's (until 2026-12-23 it was the array's own, silently: the elements 1 and 2). So with `v(4, 5)` (C++20,
    // [dcl.init.general] 16.5: each value one element, the checker refused another), and with an expansion among the values
    // (until 2026-12-23 no constant).
    if (!init.designated && types.unqualified(types.stripRef(target))->kind == TyKind::Array && (init.braced || !target->isReference()))
    {
      BraceInitExpr list{};
      list.kind = NodeKind::BraceInitExpr;
      list.token = init.args[0] ? init.args[0]->token : ctor->token;
      list.args = init.args;
      return constInitialize(target, &list, fctx, depth + 1);
    }
    bool expands = false;
    for (Expr* a : init.args)
      expands = expands || constIsExpansion(a);
    // `Leaf(fwd<U>(a))`: a call's reference result, run once for its place too, which a reference parameter
    // of the constructor then refers to (given the value alone, a reference member kept a copy, silently:
    // `get<0>(t) = 3` of a Tuple<int&, int> left a as it was at compile time).
    Expr* only = init.args.size() == 1 ? init.args[0] : nullptr;
    while (only && only->kind == NodeKind::ParenExpr)
      only = static_cast<ParenExpr*>(only)->inner;
    bool referenceCall = only && only->kind == NodeKind::CallExpr && only->ty && only->ty->isReference() && !init.braced && !target->isReference() &&
                         types.unqualified(target)->kind == TyKind::Class;
    if (expands || referenceCall)
    {
      // `value(forward<Args>(args)...)`: the values the expansions give; none value-initializes.
      std::vector<ConstValue> values;
      std::vector<std::optional<ConstPlace>> places;
      std::vector<uint8_t> categories;
      if (!constArguments(init.args, fctx, depth, values, &places, &categories))
        return std::nullopt;
      const Ty* tu = types.unqualified(types.stripRef(target));
      if (values.empty())
        return constEmpty(target, true, depth + 1, standing);
      if (target->isReference() && values.size() == 1 && places.size() == 1 && places[0] && categories[0] != 0)
        if (std::optional<ConstValue> referred = constReferTo(*places[0], target, depth + 1))
          return referred; // a reference member: where it refers
      if (tu->kind == TyKind::Class)
        return constConstruct(tu, values, false, depth + 1, nullptr, standing, &places, &categories);
      return values.size() == 1 ? constConvertTo(values[0], target, depth + 1) : std::nullopt;
    }
    if (init.args.size() == 1)
    {
      const Ty* tu = types.unqualified(types.stripRef(target));
      if (init.braced && tu->kind == TyKind::Class && init.args[0]->kind != NodeKind::BraceInitExpr)
      {
        BraceInitExpr list{};
        list.kind = NodeKind::BraceInitExpr;
        list.token = init.args[0]->token;
        list.args = init.args;
        return constBraceInit(tu, &list, fctx, depth + 1, standing);
      }
      if (!init.braced && tu->kind == TyKind::Class && !target->isReference() && init.args[0]->kind != NodeKind::BraceInitExpr)
      {
        // `bits(toBits(values))`: a direct-initialization, which an explicit constructor takes
        // too (SmallBitset(uint64_t)); an object of the class, or of one derived from it
        // (sliced), is copied.
        // `a(x)`: copied (or moved, `a(move(x))`) by the class's copy constructor, an implicit
        // one member by member.
        std::optional<ConstValue> evaluated;
        if (std::optional<std::optional<ConstValue>> copied = constCopyInit(init.args[0], tu, fctx, depth + 1, false, false, &evaluated, standing))
          return *copied;
        std::optional<ConstValue> v = evaluated ? evaluated : constValue(init.args[0], fctx, depth + 1); // (evaluated once: `c(*it++)`)
        if (!v)
          return std::nullopt;
        // The constructor given the argument where it is, as a call's argument is (`: R(a)` of a
        // `D(int& a)`, R's `int& x` referring to what a refers to; D, 2026-11-06: given the value
        // alone, a reference parameter had nothing to refer to, and every such constructor was no
        // constant, Tuple<int, int&>'s among them).
        Expr* source = nullptr;
        std::vector<std::optional<ConstPlace>> places{constPure(init.args[0]) ? constPlaceOf(init.args[0], fctx, depth + 1) : std::nullopt};
        std::vector<uint8_t> categories{constCategory(init.args[0], source)};
        return constConstruct(tu, {*v}, false, depth + 1, &init.args, standing, &places, &categories);
      }
      // `: pick({3, 4})`, `: super({7, 8})`, `: Pick({1, 2})` delegating: in parentheses a list is a constructor's
      // argument, as in `Pick p({3, 4});`, never the object's own list (`: pick{3, 4}`; until 2026-12-05 it was, Pick(3, 4)
      // where run time made Pick(Sum{3, 4}), silently); an aggregate's stays its own
      if (!init.braced && tu->kind == TyKind::Class && !target->isReference() && init.args[0]->kind == NodeKind::BraceInitExpr &&
          !static_cast<BraceInitExpr*>(init.args[0])->text && constParenthesizedListIsAnArgument(tu, depth))
        return constConstructFrom(tu, init.args, fctx, depth, standing);
      if (const std::optional<std::optional<ConstValue>> converted = constScalarInit(target, init.args[0], true, fctx, depth + 1))
        return *converted; // `: count(wrapper)`
      return constInitialize(target, init.args[0], fctx, depth + 1);
    }
    return constConstructFrom(target, init.args, fctx, depth, standing);
  };
  for (const FunctionDecl::CtorInit& init : ctor->ctorInits)
    if (!absent(init) && std::find(written.begin(), written.end(), &init) == written.end() &&
        std::none_of(innerInits.begin(), innerInits.end(), [&](const InnerInit& ii) { return ii.init == &init; }))
    {
      // `Frame(int x) : Frame(x, 0) {}`: the delegated-to constructor makes the object, this object ([class.base.init] 6):
      // made elsewhere and copied, a pointer it stored to `this` pointed at an object that had ended (K, 2026-11-09).
      const size_t made = env.size();
      ConstPlace here{&env, made, {}, t};
      if (!target)
      {
        env.push_back(constBinding(constThisSymbol, ConstValue::unset(t), t));
        env.back().writable = true;
      }
      standing = target ? target : &here;
      std::optional<ConstValue> whole = init.args.empty() ? constConstruct(t, {}, false, depth + 1, nullptr, standing) : initialize(init, t);
      standing = nullptr;
      if (!whole || (!target && (made >= env.size() || env[made].symbol != constThisSymbol)))
        return std::nullopt;
      return constRunBody(walked, ctor->body, t, *whole, fctx, env, depth, target, made);
    }
  if (!constMayMake(nb + nf))
    return std::nullopt;
  // The object where it is made, `this` while its parts are (the target, else a binding of this
  // run's own): an initializer reads the parts made before it (`b(a + 1)`, `int b = a + 1;`, a
  // member function they call), one not made yet is unset, no constant ([class.base.init] 13; they
  // were no constant: language/consteval_initializer_reads_earlier_member).
  std::vector<ConstValue> unset;
  for (size_t b = 0; b < nb; ++b)
    unset.push_back(ConstValue::unset(layout->bases[b]));
  for (size_t i = 0; i < nf; ++i)
    unset.push_back(ConstValue::unset(layout->fieldTypes[i]));
  ConstPlace home;
  if (target)
  {
    if (!constWrite(*target, ConstValue::object(t, std::move(unset))))
      return std::nullopt;
    home = constResolve(*target);
    ConstBinding self{constThisSymbol, ConstValue::unset(t)};
    self.type = t;
    self.aliasEnv = home.env;
    self.aliasIndex = home.index;
    self.aliasPath = home.path;
    env.push_back(std::move(self));
  }
  else
  {
    env.push_back(constBinding(constThisSymbol, ConstValue::object(t, std::move(unset)), t));
    env.back().writable = true; // (a const object's constructor makes it too)
    home = ConstPlace{&env, env.size() - 1, {}, t};
  }
  size_t made = env.size() - 1;
  bool union_ = layout->decl && layout->decl->keyword == Kw::union_;
  // (a part an initializer names a member of: an anonymous member, of which a union's own constructor may name the members, `union
  // { u32 data; struct { u8 b, g, r, a; }; }` with `: b(b), g(g), r(r), a(a)`, OpenTTD's ColourBGRA, that struct the member the
  // union holds: until 2026-12-05 it was skipped as a member no initializer names, its members unset, the constant all zero)
  auto namedWithin = [&](size_t k)
  { return std::any_of(innerInits.begin(), innerInits.end(), [&](const InnerInit& ii) { return ii.part == k; }); };
  size_t unionNamed = 0; // (a union's members its constructor names, its own or its anonymous members' members: it holds one)
  for (size_t k = nb; union_ && k < nb + nf; ++k)
    unionNamed += written[k] || namedWithin(k) ? 1 : 0;
  if (unionNamed > 1)
    return std::nullopt; // (code generation's error: a union holds one member)
  for (size_t k = 0; k < nb + nf; ++k)
  {
    bool base = k < nb;
    const Ty* partType = base ? layout->bases[k] : layout->fieldTypes[k - nb];
    // (a union's member no initializer names: none it holds, nothing made; one with a default member initializer is the one
    // it holds when its constructor names none, the initializer unused when it names one, [class.base.init] 9)
    bool held = !union_ || written[k] || namedWithin(k) || (!base && !unionNamed && layout->fields[k - nb] && layout->fields[k - nb]->init);
    if (union_ && !base && !held)
      continue;
    ConstPlace at = home;
    at.path.push_back(k);
    at.type = partType;
    at.bits = base ? 0 : layout->fieldBits[k - nb];
    // (what an initializer before its turn wrote into a member that nothing initializes stays. Until 2026-12-23 it was lost,
    // and a global that such a constructor makes was constant data with zeros there, silently)
    const bool left = held && !written[k] && (base || !(layout->fields[k - nb] && layout->fields[k - nb]->init));
    const ConstValue* now = left ? constHeldAt(at) : nullptr;
    const std::optional<ConstValue> before = now ? std::optional<ConstValue>(*now) : std::nullopt;
    // (one of a class is made where it stands: what its constructor points at in it is there)
    standing = held && types.unqualified(partType)->kind == TyKind::Class ? &at : nullptr;
    std::optional<ConstValue> part = written[k] ? initialize(*written[k], partType)
                                   : base     ? constEmpty(partType, false, depth + 1, standing)
                                              : constFieldDefaultOn(*layout, k - nb, false, home, depth);
    standing = nullptr;
    if (!part || made >= env.size() || env[made].symbol != constThisSymbol)
      return std::nullopt;
    if (before)
      part = constKeepWritten(partType, *part, &*before, depth + 1);
    if (held && !constMakeAt(at, *part))
      return std::nullopt;
    for (const InnerInit& ii : innerInits)
      if (ii.part == k)
      {
        ConstPlace in = at;
        in.bits = 0;
        // (an anonymous member on the way that its union does not hold, another member's default initializer having
        // made the union, is made empty first: the member a mem-initializer names is the one C++ initializes, the
        // other's default initializer is not used, [class.base.init] 9)
        for (size_t level = 0; level + 1 < ii.inner.size(); ++level)
        {
          in.path.push_back(ii.inner[level]);
          in.type = ii.through[level];
          ConstPlace there = constResolve(in);
          const ConstValue* now = &there.binding().value;
          for (size_t step : there.path)
            now = now && now->isObject() && step < now->parts->size() ? &(*now->parts)[step] : nullptr;
          if (now && now->isObject())
            continue;
          std::optional<ConstValue> empty = constEmpty(ii.through[level], false, depth + 1);
          if (!empty || !constMakeAt(in, *empty))
            return std::nullopt;
        }
        in.path.push_back(ii.inner.back());
        in.type = ii.layout->fieldTypes[ii.inner.back()];
        in.bits = ii.layout->fieldBits[ii.inner.back()];
        std::optional<ConstValue> v = initialize(*ii.init, in.type);
        if (!v || !constMakeAt(in, *v))
          return std::nullopt;
      }
  }
  std::optional<ConstValue> built = constRead(home);
  if (!built || !built->isObject() || !built->parts || built->parts->size() != nb + nf)
    return std::nullopt;
  std::vector<ConstValue> object(built->parts->begin(), built->parts->end());
  constFitBitFields(*layout, object);
  return constRunBody(walked, ctor->body, t, ConstValue::object(t, std::move(object)), fctx, env, depth, target, made);
}

auto GlobalScope::Impl::constRunBody(FunctionDecl* ctor, Stmt* body, const Ty* t, const ConstValue& object, TypeContext& fctx, std::vector<ConstBinding>& env, int depth, const ConstPlace* target,
                                     size_t made) -> std::optional<ConstValue>
{
  if (target)
  {
    // Made where it lives: the members written there, `this` that place (what the body points at
    // the object points at it there, a List's sentinel at itself).
    if (!constWrite(*target, object))
      return std::nullopt;
    ConstPlace at = constResolve(*target);
    ConstBinding self{constThisSymbol, ConstValue::unset(t)};
    self.type = t;
    self.aliasEnv = at.env;
    self.aliasIndex = at.index;
    self.aliasPath = at.path;
    env.push_back(std::move(self));
  }
  else if (made < env.size())
    env[made].value = object; // (where its initializers made it, `: self(&this)`: until 2026-12-23 a copy of it, silently)
  else
    env.push_back(constBinding(constThisSymbol, object, t));
  size_t self = target || made >= env.size() ? env.size() - 1 : made;
  std::optional<ConstValue> result;
  ranBody(ctor);
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = ctor; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(body, fctx, env, result, depth + 1);
  if (flow != ConstFlow::Next && flow != ConstFlow::Returned)
    return std::nullopt;
  if (self >= env.size() || env[self].symbol != constThisSymbol)
    return std::nullopt;
  std::optional<ConstValue> left = target ? constRead(*target) : std::optional<ConstValue>(env[self].value);
  if (!target)
    constMadeIn(*left, env[self]);
  // The parameters end with the constructor: a by-value one it made is destroyed (`ByValue(String
  // v) : s(move(v))`: v's empty String), as a function's are (constRun).
  if (!constEndLocals(env, 0, depth, true))
    return std::nullopt;
  return left;
}

auto GlobalScope::Impl::constThis(const TypeContext& ctx) -> ConstBinding*
{
  if (!ctx.env)
    return nullptr;
  for (size_t i = ctx.env->size(); i-- > 0;)
    if ((*ctx.env)[i].symbol == constThisSymbol)
      return &(*ctx.env)[i];
  return nullptr;
}

auto GlobalScope::Impl::constOperandType(const ConstValue& v, const ConstOperand* o) -> const Ty*
{
  const Ty* t = constTypeOfValue(v);
  if (!o || o->category != 1 || !t || t->isReference() || t->isBraceList())
    return t;
  bool readOnly = o->place && !o->place->writable();
  return types.lref(readOnly ? types.qualified(t, true, false) : t);
}

auto GlobalScope::Impl::constOperandOf(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth, bool placed, const std::optional<ConstPlace>& place) -> ConstOperand
{
  ConstOperand o;
  Expr* source = nullptr;
  o.category = constCategory(e, source);
  o.place = place;
  if (place || !v.isObject() || !v.type || v.type->isBraceList() || types.unqualified(types.stripRef(v.type))->kind != TyKind::Class)
    return o;
  if (!placed && o.category == 0)
    o.place = constMaterialize(v, v.type); // `name() + "/in"`: a temporary of the full expression
  else if (!placed && constPure(source))
    o.place = constPlaceOf(source, ctx, depth + 1);
  if (!o.place)
    o.place = constReferredPlace(v, depth);
  return o;
}

auto GlobalScope::Impl::constOperand(Expr* e, const TypeContext& ctx, int depth, ConstOperand& operand) -> std::optional<ConstValue>
{
  std::optional<ConstPlace> place;
  std::optional<std::optional<ConstValue>> placed = constPlacedOperand(e, ctx, depth, place);
  std::optional<ConstValue> v = placed ? *placed : constValue(e, ctx, depth + 1);
  if (v)
    operand = constOperandOf(e, *v, ctx, depth, placed.has_value(), place);
  return v;
}

auto GlobalScope::Impl::constChangesCopy(const FunctionDecl* f, uint8_t category, const std::optional<ConstPlace>& place) -> bool
{
  if (place || category == 0 || !f || (f->flags & (DF_Const | DF_Static)))
    return false;
  if (constWhy().empty())
    constWhy() = "the member function " + debugName(f->name.last().symbol) + ", which is not const, run on an object whose place is not known";
  return true;
}

void GlobalScope::Impl::constAliasTo(ConstBinding& alias, const ConstPlace& at, bool constant)
{
  alias.writable = !constant && (at.mutablePart || !at.readOnly);
  alias.aliasEnv = at.env;
  alias.aliasIndex = at.index;
  alias.aliasPath = at.path;
  alias.aliasMutable = !constant && at.mutablePart;
}

auto GlobalScope::Impl::constResolve(ConstPlace p) -> ConstPlace
{
  for (int n = 0; n < 64 && p.binding().aliasEnv; ++n)
  {
    const ConstBinding& b = p.binding();
    if (b.aliasBits && p.path.empty())
      p.bits = b.aliasBits; // (`c += 3` through a binding of a 3-bit field wraps)
    ConstPath path = b.aliasPath;
    path.append(p.path.begin(), p.path.end());
    p.readOnly = p.readOnly || !b.writable;
    p.mutablePart = p.mutablePart || (b.aliasMutable && !p.readOnly);
    p.env = b.aliasEnv;
    p.index = b.aliasIndex;
    p.path = std::move(path);
  }
  return p;
}

auto GlobalScope::Impl::constStorage() -> std::unordered_map<uint64_t, ConstStorage>&
{
  static thread_local std::unordered_map<uint64_t, ConstStorage> storage;
  return storage;
}

auto GlobalScope::Impl::constFrames() -> std::vector<const void*>&
{
  static thread_local std::vector<const void*> frames;
  return frames;
}

auto GlobalScope::Impl::constRunningFile() -> const ParsedFile*&
{
  static thread_local const ParsedFile* file = nullptr;
  return file;
}

auto GlobalScope::Impl::constFailedAt() -> ConstWhere&
{
  static thread_local ConstWhere at;
  return at;
}

auto GlobalScope::Impl::constUnevaluated() -> ConstWhere&
{
  static thread_local ConstWhere at;
  return at;
}

auto GlobalScope::Impl::constExpressionText(const ConstWhere& w) -> std::string
{
  if (!w.file || !w.file->tokens || w.token >= w.file->tokens->size())
    return std::string();
  std::string_view text = w.file->text;
  std::string_view line = text.substr(std::min<size_t>((*w.file->tokens)[w.token].offset, text.size()));
  line = line.substr(0, line.find_first_of(";\r\n"));
  return "`" + std::string(line.substr(0, 80)) + (line.size() > 80 ? "...`" : "`");
}

auto GlobalScope::Impl::constWhereText(const ConstWhere& w) -> std::string
{
  if (!w.file || !w.file->tokens || w.token >= w.file->tokens->size())
    return "a place the evaluator does not know";
  std::string_view text = w.file->text;
  size_t offset = std::min<size_t>((*w.file->tokens)[w.token].offset, text.size());
  // (Until 2026-12-24 its text without a mark, which a compile server moved with no edit: lines added above the function whose
  // expression has no value left `cannot evaluate `side` (main.kpp:4)` at the old line, spec
  // kpp/server_error_of_a_constant_names_the_line_where_its_evaluation_ended_now.)
  return sourceNameLine(w.file->path, 1 + size_t(std::count(text.begin(), text.begin() + offset, '\n')));
}

auto GlobalScope::Impl::constHeap() -> std::vector<ConstBinding>&
{
  static thread_local std::vector<ConstBinding> heap;
  return heap;
}

auto GlobalScope::Impl::constAllocations() -> std::vector<ConstAllocation>&
{
  static thread_local std::vector<ConstAllocation> allocations;
  return allocations;
}

auto GlobalScope::Impl::constStatics() -> ConstStatics&
{
  static thread_local ConstStatics statics;
  return statics;
}

auto GlobalScope::Impl::constStaticPlace(Expr* x, const TypeContext& ctx, int depth) -> std::optional<ConstPlace>
{
  while (x && x->kind == NodeKind::ParenExpr)
    x = static_cast<ParenExpr*>(x)->inner;
  if (!x || depth > maxNestedLevels || constEvaluating() == 0)
    return std::nullopt; // (outside an evaluation nothing would clear it: a compile server's next build reads the variables anew)
  // The members on the way (`G.m.x`): a bit field's value is what a reference binds (a temporary of it), and a mutable
  // one's part is no const lvalue in a const object.
  bool mutablePart = false;
  for (Expr* e = x; e;)
  {
    if (e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    else if (e->kind == NodeKind::IndexExpr)
      e = static_cast<IndexExpr*>(e)->base;
    else if (e->kind == NodeKind::MemberExpr)
    {
      auto* m = static_cast<MemberExpr*>(e);
      if (m->resolved && m->resolved->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(m->resolved)->bitfield)
        return std::nullopt;
      mutablePart = mutablePart || (m->resolved && (m->resolved->flags & DF_Mutable));
      e = m->op == P::Dot ? m->base : nullptr;
    }
    else
      break;
  }
  std::optional<ConstDesignated> a = constDesignated(x, ctx, depth + 1);
  if (!a)
    return std::nullopt;
  std::optional<ConstPlace> place = constStaticTargetPlace(a->target, a->type, depth);
  if (place)
    place->mutablePart = mutablePart;
  return place;
}

auto GlobalScope::Impl::constStaticTargetPlace(const ConstTarget& target, const Ty* type, int depth) -> std::optional<ConstPlace>
{
  Decl* d = !target.storage ? target.decl : nullptr;
  if (!d || d->kind != NodeKind::VariableDecl || (d->flags & DF_ThreadLocal) || !type || type->isReference() || depth > maxNestedLevels ||
      constEvaluating() == 0)
    return std::nullopt; // (a thread_local's address is no constant, [expr.const] 11)
  ++staticPlaces; // (keptCalls)
  ConstTarget variable = target;
  variable.path.clear();
  ConstStatics& statics = constStatics();
  size_t index = SIZE_MAX;
  if (auto it = statics.of.find(d); it != statics.of.end())
    for (size_t i : it->second)
      if (statics.variables[i] == variable)
        index = i;
  if (index == SIZE_MAX)
  {
    const Ty* whole = constTargetType(variable, depth + 1);
    if (!whole || whole->isReference())
      return std::nullopt;
    // Its value as a constant expression reads it: unset where none may (`i32 counter;`), a read of it no constant.
    std::optional<ConstValue> value = constReadTarget(ConstValue::address(types.pointer(whole), variable), depth + 1);
    ConstBinding b{static_cast<VariableDecl*>(d)->name.last().symbol, value ? *value : ConstValue::unset(whole)};
    b.type = whole;
    b.writable = !isConstObject(whole) && !(d->flags & DF_Constexpr); // (what a reference to it is typed as; no write reaches it)
    b.decl = d;
    index = statics.bindings.size();
    statics.bindings.push_back(std::move(b));
    statics.variables.push_back(std::move(variable));
    statics.of[d].push_back(index);
  }
  ConstPlace place{&statics.bindings, index, target.path, type};
  place.readOnly = !statics.bindings[index].writable || type->isConst;
  return place;
}

auto GlobalScope::Impl::constNewSerial() -> uint64_t
{
  // (numbers of its own per thread: a value kept beyond its evaluation may name an object of it, which is none of another's)
  static std::atomic<uint64_t> threads{0};
  static thread_local uint64_t serials = threads++ << 40;
  return ++serials;
}

auto GlobalScope::Impl::constMadeApart() -> bool&
{
  static thread_local bool made = false;
  return made;
}

auto GlobalScope::Impl::constMadeIn(ConstValue& object, const ConstBinding& where) -> void
{
  if (!object.isObject() || !where.serial)
    return;
  object.i = int64_t(where.serial);
  constMadeApart() = true;
}

auto GlobalScope::Impl::constUnsettled(const ConstValue& v, int depth) -> bool
{
  if (!constMadeApart() || !v.isObject() || depth > maxNestedLevels)
    return false;
  return v.i || (v.parts && std::any_of(v.parts->begin(), v.parts->end(), [&](const ConstValue& part) { return constUnsettled(part, depth + 1); }));
}

auto GlobalScope::Impl::constSettled(const ConstValue& v, const ConstTarget& at) -> ConstValue
{
  // The storages in which the objects around a value were made, each with where in `at` its object stands now.
  std::vector<std::pair<uint64_t, ConstPath>> made;
  std::function<ConstValue(const ConstValue&, ConstPath&)> settled = [&](const ConstValue& value, ConstPath& path) -> ConstValue {
    ConstValue now = value;
    if (value.isAddress() && value.target && value.target->storage)
    {
      for (const auto& [storage, there] : made)
        if (storage == value.target->storage)
        {
          ConstTarget target = at;
          target.path = there;
          target.path.append(value.target->path.begin(), value.target->path.end());
          now.target = std::make_shared<const ConstTarget>(std::move(target));
          break;
        }
      return now;
    }
    if (!value.isObject() || !value.parts)
      return now;
    if (value.i)
      made.emplace_back(uint64_t(value.i), path);
    now.i = 0;
    std::vector<ConstValue> parts;
    parts.reserve(value.parts->size());
    for (size_t k = 0; k < value.parts->size(); ++k)
    {
      path.push_back(k);
      parts.push_back(settled((*value.parts)[k], path));
      path.pop_back();
    }
    now.parts = std::make_shared<const std::vector<ConstValue>>(std::move(parts));
    if (value.i)
      made.pop_back();
    return now;
  };
  ConstPath path = at.path;
  return settled(v, path);
}

auto GlobalScope::Impl::constSettle(ConstBinding& b) -> void
{
  if (!constUnsettled(b.value))
    return;
  if (!b.serial)
    b.serial = constNewSerial(); // (constLiveStorage finds the binding by it)
  ConstTarget here;
  here.storage = b.serial;
  b.value = constSettled(b.value, here);
}

auto GlobalScope::Impl::constCopied(const ConstValue& v) -> ConstValue
{
  if (!constUnsettled(v))
    return v;
  ConstValue copy = v;
  copy.i = 0;
  std::vector<ConstValue> parts;
  parts.reserve(v.parts->size());
  for (const ConstValue& part : *v.parts)
    parts.push_back(constCopied(part));
  copy.parts = std::make_shared<const std::vector<ConstValue>>(std::move(parts));
  return copy;
}

auto GlobalScope::Impl::constStorageTarget(const ConstPlace& place) -> ConstTarget
{
  if (ConstPlace at = constResolve(place); at.env == &constStatics().bindings)
  {
    ConstTarget t = constStatics().variables[at.index]; // a variable of static storage duration: its own address
    t.path = std::move(at.path);
    return t;
  }
  ConstBinding& b = place.binding();
  if (!b.serial)
    b.serial = constNewSerial();
  const Ty* whole = b.type && !b.type->isReference() ? b.type : b.value.type;
  constStorage()[b.serial] = ConstStorage{place.env, place.index, b.symbol, whole};
  ConstTarget t;
  t.storage = b.serial;
  t.path = place.path;
  return t;
}

auto GlobalScope::Impl::constStorageName(const ConstStorage& s) -> std::string
{
  // (The evaluation's own bindings, `this`, a range-for's range, a structured binding's object, are
  // named by no symbol.)
  bool own = s.symbol == constThisSymbol || s.symbol == constRangeSymbol || s.symbol == constHiddenSymbol;
  return s.symbol && !own ? std::string(symbols.name(s.symbol)) : !s.symbol ? std::string("a temporary") : std::string("an object of the evaluation");
}

auto GlobalScope::Impl::constStorageOf(uint64_t serial) -> const ConstStorage*
{
  auto it = constStorage().find(serial);
  if (it == constStorage().end() && constMadeApart()) // (an object that got its place: constSettle)
    for (const void* frame : constFrames())
    {
      auto* env = static_cast<std::vector<ConstBinding>*>(const_cast<void*>(frame));
      for (size_t i = 0; i < env->size() && it == constStorage().end(); ++i)
        if (const ConstBinding& b = (*env)[i]; b.serial == serial)
          it = constStorage().emplace(serial, ConstStorage{env, i, b.symbol, b.type && !b.type->isReference() ? b.type : b.value.type}).first;
    }
  return it != constStorage().end() ? &it->second : nullptr;
}

auto GlobalScope::Impl::constLiveStorage(const ConstTarget& t, const char* use) -> const ConstStorage*
{
  const ConstStorage* found = constStorageOf(t.storage);
  if (!found)
  {
    if (constWhy().empty())
      constWhy() = std::string(use) + " an object whose lifetime ended";
    return nullptr;
  }
  const ConstStorage& s = *found;
  if (s.env == &constHeap() && s.index < constAllocations().size() && constAllocations()[s.index].isFreed)
  {
    if (constWhy().empty())
      constWhy() = std::string(use) + " memory freed at " + constWhereText(constAllocations()[s.index].freed);
    return nullptr;
  }
  const std::vector<const void*>& frames = constFrames();
  if (std::find(frames.begin(), frames.end(), s.env) == frames.end() || s.index >= s.env->size() || (*s.env)[s.index].serial != t.storage)
  {
    if (constWhy().empty())
      constWhy() = std::string(use) + " " + constStorageName(s) + ", whose lifetime ended";
    return nullptr;
  }
  return &s;
}

auto GlobalScope::Impl::constStoragePlace(const ConstValue& p, const char* use, int depth) -> std::optional<ConstPlace>
{
  if (!p.isAddress() || !p.target || !p.target->storage)
    return std::nullopt;
  const ConstStorage* s = constLiveStorage(*p.target, use);
  if (!s || !constAddressDereferenceable(p, depth))
    return std::nullopt;
  const Ty* pt = p.type ? types.unqualified(types.stripRef(p.type)) : nullptr;
  ConstPlace place{s->env, s->index, p.target->path, pt && pt->kind == TyKind::Pointer ? pt->inner : nullptr};
  place.readOnly = place.type && place.type->isConst;
  return place;
}

auto GlobalScope::Impl::constHeldStorage(const ConstValue& v, int depth) -> const ConstStorage*
{
  if (v.isAddress() && v.target && v.target->storage)
  {
    static const ConstStorage unknown;
    const ConstStorage* found = constStorageOf(v.target->storage);
    return found ? found : &unknown;
  }
  if ((v.isObject() || v.isPointer() || v.isCast()) && v.parts && depth < maxNestedLevels)
    for (const ConstValue& part : *v.parts)
      if (const ConstStorage* s = constHeldStorage(part, depth + 1))
        return s;
  return nullptr;
}

auto GlobalScope::Impl::constCAllocation(std::string_view name, const std::vector<ConstValue>& args, CallExpr* c, int depth) -> std::optional<ConstValue>
{
  auto fail = [&](const std::string& why) -> std::optional<ConstValue> {
    if (constWhy().empty())
      constWhy() = why;
    return std::nullopt;
  };
  const Ty* voidPointer = types.pointer(types.voidType());
  auto block = [&](const ConstValue& p) -> std::optional<size_t> {
    auto it = p.isAddress() && p.target->storage ? constStorage().find(p.target->storage) : constStorage().end();
    if (it == constStorage().end() || it->second.env != &constHeap())
      return std::nullopt;
    return it->second.index;
  };
  // Whether path designates the start of the object of type t, whose address is that object's:
  // element 0, each class's first base, or its first member where it has none, in classes with no
  // virtual function, own or a base's (no vtable pointer before them, nor bases reordered).
  // `free(node)` with node a ForwardLinks*, the ForwardNode's base: the block malloc gave.
  std::function<bool(const ConstClassLayout*, int)> polymorphic = [&](const ConstClassLayout* l, int d) {
    if (!l || !l->decl || d > 32)
      return true;
    for (Decl* m : membersRead(l->decl))
      if (m->kind == NodeKind::FunctionDecl && saysVirtual(m))
        return true;
    for (const Ty* b : l->bases)
      if (polymorphic(constLayoutOf(b, depth + 1), d + 1))
        return true;
    return false;
  };
  auto atStart = [&](const Ty* t, const ConstPath& path) -> bool {
    for (size_t k = 0; k < path.size(); ++k)
    {
      t = t ? types.unqualified(types.stripRef(t)) : nullptr;
      if (!t || path[k] != 0)
        return false;
      if (t->kind == TyKind::Array)
      {
        t = t->inner;
        continue;
      }
      const ConstClassLayout* l = t->kind == TyKind::Class ? constLayoutOf(t, depth + 1) : nullptr;
      if (!l || l->anonymous || polymorphic(l, 0))
        return false;
      if (!l->bases.empty())
        t = l->bases[0];
      else if (!l->fieldTypes.empty() && !l->fieldBits[0])
        t = l->fieldTypes[0];
      else
        return false;
    }
    return true;
  };
  auto release = [&](const ConstValue& p, const char* what) -> std::optional<size_t> {
    std::optional<size_t> index = block(p);
    if (!index || !constAllocations()[*index].raw)
    {
      fail(std::string(what) + " of memory malloc did not allocate" +
           (index ? " (new allocated it at " + constWhereText(constAllocations()[*index].allocated) + ")" : std::string()));
      return std::nullopt;
    }
    ConstAllocation& a = constAllocations()[*index];
    if (a.isFreed)
    {
      fail("memory freed twice (first at " + constWhereText(a.freed) + ")");
      return std::nullopt;
    }
    const Ty* typed = constHeap()[*index].type; // (the array of objects made in it, if any)
    if (typed ? !atStart(typed, p.target->path) : !p.target->path.empty())
    {
      fail(std::string(what) + " of a pointer into memory allocated at " + constWhereText(a.allocated));
      return std::nullopt;
    }
    return index;
  };
  auto allocate = [&](int64_t bytes, bool zero) -> std::optional<ConstValue> {
    if (bytes < 0 || !constMayMake(size_t(bytes) / 64 + 1))
      return std::nullopt;
    std::vector<ConstBinding>& heap = constHeap();
    heap.push_back(ConstBinding{0, ConstValue::unset(nullptr)});
    ConstAllocation a;
    a.allocated = constHere(c);
    a.raw = true;
    a.zero = zero;
    a.bytes = bytes;
    constAllocations().push_back(a);
    return ConstValue::address(voidPointer, constStorageTarget(ConstPlace{&heap, heap.size() - 1, {}, nullptr}));
  };
  for (const ConstValue& a : args)
    if (a.isUnset())
      return std::nullopt;
  if (name == "malloc")
    return args[0].kind == ConstValue::Kind::Int ? allocate(args[0].i, false) : std::nullopt;
  if (name == "calloc")
    return args.size() == 2 && args[0].kind == ConstValue::Kind::Int && args[1].kind == ConstValue::Kind::Int ? allocate(args[0].i * args[1].i, true) : std::nullopt;
  bool null = args[0].kind == ConstValue::Kind::Int && args[0].i == 0;
  if (name == "free")
  {
    if (null)
      return ConstValue::integer(0, types.voidType());
    std::optional<size_t> index = release(args[0], "free");
    if (!index)
      return std::nullopt;
    constAllocations()[*index].isFreed = true; // (no destructor: free ends what it holds without one)
    constAllocations()[*index].freed = constHere(c);
    constHeap()[*index].value = ConstValue::unset(constHeap()[*index].type);
    return ConstValue::integer(0, types.voidType());
  }
  // realloc: a new block, the old one's elements moved over bitwise (trivially copyable only)
  if (args.size() != 2 || args[1].kind != ConstValue::Kind::Int)
    return std::nullopt;
  if (null)
    return allocate(args[1].i, false);
  std::optional<size_t> old = release(args[0], "realloc");
  if (!old)
    return std::nullopt;
  const Ty* oldType = constHeap()[*old].type;
  ConstValue oldValue = constHeap()[*old].value;
  std::optional<ConstValue> grown = allocate(args[1].i, false);
  if (!grown)
    return std::nullopt;
  if (oldType)
  {
    const Ty* element = types.unqualified(oldType->inner);
    std::optional<bool> trivial = triviallyCopyable(element);
    if (!trivial || !*trivial)
      return fail("realloc of " + types.toString(element, &symbols) + ", which is not trivially copyable");
    std::optional<ConstValue> typed = constTypeAllocation(*grown, element, depth);
    if (!typed)
      return std::nullopt;
    std::optional<size_t> index = block(*typed);
    std::vector<ConstValue> elements = *constHeap()[*index].value.parts;
    for (size_t i = 0; i < elements.size() && oldValue.isObject() && i < oldValue.parts->size(); ++i)
      elements[i] = (*oldValue.parts)[i];
    constHeap()[*index].value = ConstValue::object(constHeap()[*index].type, std::move(elements));
    grown = typed;
    grown->type = voidPointer;
  }
  constAllocations()[*old].isFreed = true;
  constAllocations()[*old].freed = constHere(c);
  constHeap()[*old].value = ConstValue::unset(oldType);
  return grown;
}

auto GlobalScope::Impl::constTypeAllocation(const ConstValue& p, const Ty* t, int depth, bool retype) -> std::optional<ConstValue>
{
  auto it = p.isAddress() && p.target->storage ? constStorage().find(p.target->storage) : constStorage().end();
  if (it == constStorage().end() || it->second.env != &constHeap())
    return std::nullopt;
  size_t index = it->second.index;
  ConstAllocation& a = constAllocations()[index];
  if (!a.raw || a.isFreed)
    return std::nullopt;
  if (constHeap()[index].type)
  {
    const ConstValue& held = constHeap()[index].value;
    bool untouched = retype && p.target->path == ConstPath{0} && held.isObject() && held.parts;
    for (size_t i = 0; untouched && i < held.parts->size(); ++i)
      untouched = (*held.parts)[i].isUnset();
    if (!untouched)
      return std::nullopt;
    constHeap()[index].type = nullptr; // typed anew below
    constHeap()[index].value = ConstValue::unset(nullptr);
  }
  else if (!p.target->path.empty())
    return std::nullopt;
  t = types.unqualified(t);
  std::optional<int64_t> size = constSizeOf(t, depth);
  if (!size || *size <= 0 || t->kind == TyKind::Void)
    return std::nullopt;
  if (a.bytes % *size != 0)
  {
    if (constWhy().empty())
      constWhy() = std::to_string(a.bytes) + " bytes allocated at " + constWhereText(a.allocated) + " used as objects of " + types.toString(t, &symbols) +
                   ", which are " + std::to_string(*size) + " bytes";
    return std::nullopt;
  }
  int64_t count = a.bytes / *size;
  if (!constMayMake(size_t(count)))
    return std::nullopt;
  std::vector<ConstValue> elements;
  for (int64_t i = 0; i < count; ++i)
  {
    std::optional<ConstValue> e = constRawObject(t, a.zero, depth + 1);
    if (!e)
      return std::nullopt;
    elements.push_back(*e);
  }
  const Ty* array = types.array(t, uint32_t(count));
  constHeap()[index].type = array;
  constHeap()[index].value = ConstValue::object(array, std::move(elements));
  it->second.type = array;
  ConstTarget first = *p.target;
  first.path = {0};
  return ConstValue::address(types.pointer(t), std::move(first));
}

auto GlobalScope::Impl::constRawObject(const Ty* t, bool zero, int depth) -> std::optional<ConstValue>
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  if (!t || depth > maxNestedLevels)
    return std::nullopt;
  if (t->isArithmetic() || t->kind == TyKind::Enum || t->kind == TyKind::Pointer)
    return zero ? constConverted(ConstValue::integer(0), t) : std::optional<ConstValue>(ConstValue::unset(t));
  if (t->kind == TyKind::Vector)
    return zero ? constVectorFrom(t, {}, depth + 1) : std::optional<ConstValue>(ConstValue::unset(t));
  if (t->kind == TyKind::Array)
  {
    if (t->count == 0)
      return ConstValue::object(t, {});
    if (!constMayMake(t->count))
      return std::nullopt;
    std::optional<ConstValue> element = constRawObject(t->inner, zero, depth + 1);
    if (!element)
      return std::nullopt;
    return ConstValue::object(t, std::vector<ConstValue>(t->count, *element));
  }
  const ConstClassLayout* layout = t->kind == TyKind::Class ? constLayoutOf(t, depth) : nullptr;
  // (A class whose objects malloc makes none of: a union, whose member alive is not known, a
  // typed union, one with a virtual function or one of a base, an anonymous member's.)
  std::function<bool(const ConstClassLayout*, int)> implicitLifetime = [&](const ConstClassLayout* l, int d) {
    if (!l || !l->decl || l->anonymous || l->decl->isTypedUnion || l->decl->keyword == Kw::union_ || d > 32)
      return false;
    for (Decl* m : membersRead(l->decl))
      if (m->kind == NodeKind::FunctionDecl && (m->flags & DF_Virtual))
        return false;
    for (const Ty* b : l->bases)
      if (!implicitLifetime(constLayoutOf(b, depth + 1), d + 1))
        return false;
    return true;
  };
  if (!implicitLifetime(layout, 0))
    return zero ? constEmpty(t, true, depth + 1) : std::optional<ConstValue>(ConstValue::unset(t)); // (as before)
  if (!constMayMake(layout->bases.size() + layout->fields.size()))
    return std::nullopt;
  std::vector<ConstValue> parts;
  for (const Ty* b : layout->bases)
  {
    std::optional<ConstValue> part = constRawObject(b, zero, depth + 1);
    if (!part)
      return std::nullopt;
    parts.push_back(*part);
  }
  for (const Ty* f : layout->fieldTypes)
  {
    std::optional<ConstValue> part = f && f->isReference() ? std::optional<ConstValue>(ConstValue::unset(f)) : constRawObject(f, zero, depth + 1);
    if (!part)
      return std::nullopt;
    parts.push_back(*part);
  }
  constFitBitFields(*layout, parts);
  return ConstValue::object(t, std::move(parts));
}

auto GlobalScope::Impl::constPointedType(const ConstValue& p, int depth) -> const Ty*
{
  if (!p.isAddress() || !p.target)
    return nullptr;
  const ConstTarget& t = *p.target;
  const Ty* whole = constTargetType(t, depth);
  const Ty* part = whole ? constPartType(whole, t.path, t.path.size(), depth) : nullptr;
  return part ? types.unqualified(types.stripRef(part)) : nullptr;
}

auto GlobalScope::Impl::constBitCast(const ConstValue& v, const Ty* to, int depth) -> std::optional<ConstValue>
{
  std::optional<int64_t> fromSize = v.type ? constSizeOf(v.type, depth) : std::nullopt, toSize = constSizeOf(to, depth);
  if (!v.isScalar() || !fromSize || !toSize || *fromSize != *toSize || (*toSize != 4 && *toSize != 8))
    return std::nullopt;
  uint64_t bits = 0;
  if (v.isFloat())
  {
    if (*fromSize == 4)
    {
      float f = float(v.f);
      uint32_t b;
      memcpy(&b, &f, 4);
      bits = b;
    }
    else
      memcpy(&bits, &v.f, 8);
  }
  else
    bits = uint64_t(v.i) & (*fromSize == 4 ? 0xFFFFFFFFull : ~0ull);
  if (to->kind == TyKind::Float)
  {
    if (*toSize == 4)
    {
      uint32_t b = uint32_t(bits);
      float f;
      memcpy(&f, &b, 4);
      return ConstValue::floating(f, to);
    }
    double d;
    memcpy(&d, &bits, 8);
    return ConstValue::floating(d, to);
  }
  if (!to->isArithmetic() && to->kind != TyKind::Enum)
    return std::nullopt;
  return constArith().convert(ConstValue::integer(int64_t(bits), types.intType(64, true)), to);
}

auto GlobalScope::Impl::constMemcpy(const ConstValue& to, const ConstValue& from, const ConstValue& count, int depth) -> std::optional<ConstValue>
{
  auto fail = [&](const std::string& why) -> std::optional<ConstValue> {
    if (constWhy().empty())
      constWhy() = why;
    return std::nullopt;
  };
  if (count.kind != ConstValue::Kind::Int || count.i < 0)
    return std::nullopt;
  if (count.i == 0)
    return to;
  if (from.isObject() && from.type && types.unqualified(from.type)->kind == TyKind::Array && types.unqualified(from.type)->inner)
    return constMemcpy(to, ConstValue::pointer(types.pointer(types.unqualified(from.type)->inner), from.parts, 0), count, depth); // `memcpy(text, "abc", 3)`
  const Ty* target = constPointedType(to, depth);
  const Ty* source = from.isAddress() ? constPointedType(from, depth) : from.isPointer() && from.parts && from.i >= 0 && size_t(from.i) < from.parts->size() ? (*from.parts)[size_t(from.i)].type : nullptr;
  if (!to.isAddress() || !to.target->storage || !target || !source)
    return fail("a memcpy the evaluator cannot follow (not between objects of the evaluation)");
  source = types.unqualified(types.stripRef(source));
  std::optional<int64_t> targetSize = constSizeOf(target, depth), sourceSize = constSizeOf(source, depth);
  auto read = [&](const ConstValue& p) -> std::optional<ConstValue> { return p.isAddress() ? constReadTarget(p, depth + 1) : constDeref(p); };
  auto move = [&](const ConstValue& p, int64_t n) -> std::optional<ConstValue> {
    return p.isAddress() ? constAddressMove(p, n, depth) : constPointerArith(P::Plus, p, ConstValue::integer(n, types.intType()));
  };
  if (targetSize && sourceSize && *targetSize == count.i && *sourceSize == count.i)
  {
    std::optional<ConstValue> v = read(from);
    if (v && target != source)
      v = target->kind == TyKind::Class || source->kind == TyKind::Class ? std::nullopt : constBitCast(*v, target, depth);
    std::optional<ConstPlace> place = v ? constStoragePlace(to, "a memcpy into", depth) : std::nullopt;
    if (!place)
      return v ? std::nullopt : fail("a memcpy between objects of different types: " + types.toString(source, &symbols) + " into " + types.toString(target, &symbols));
    place->type = target;
    return constWrite(*place, *v) ? std::optional<ConstValue>(to) : std::nullopt;
  }
  if (target != source || !targetSize || !*targetSize || count.i % *targetSize)
    return fail("a memcpy of " + std::to_string(count.i) + " bytes between " + types.toString(source, &symbols) + " and " + types.toString(target, &symbols));
  int64_t n = count.i / *targetSize;
  if (constCopyNumbers(to, from, size_t(n), depth))
    return to;
  std::vector<ConstValue> elements;
  for (int64_t i = 0; i < n; ++i)
  {
    // An element no one wrote is copied as such (memcpy copies indeterminate bytes; reading the
    // copy is what is no constant).
    std::optional<ConstValue> at = move(from, i);
    std::optional<ConstPlace> place = at && at->isAddress() ? constStoragePlace(*at, "a memcpy from", depth) : std::nullopt;
    std::optional<ConstValue> v = place ? constPartOrUnset(*place) : at ? read(*at) : std::nullopt;
    if (!v)
      return fail("a memcpy reading past what the source holds");
    elements.push_back(*v);
  }
  for (int64_t i = 0; i < n; ++i)
  {
    std::optional<ConstValue> at = move(to, i);
    std::optional<ConstPlace> place = at ? constStoragePlace(*at, "a memcpy into", depth) : std::nullopt;
    if (!place)
      return fail("a memcpy writing past what the target holds");
    place->type = target;
    if (!constWrite(*place, elements[size_t(i)]))
      return std::nullopt;
  }
  return to;
}

auto GlobalScope::Impl::constArrayAround(const ConstPlace& p) -> const ConstValue*
{
  if (p.path.empty())
    return nullptr;
  const ConstValue* at = &p.binding().value;
  for (size_t k = 0; k + 1 < p.path.size(); ++k)
  {
    if (!at->isObject() || p.path[k] >= at->parts->size())
      return nullptr;
    at = &(*at->parts)[p.path[k]];
  }
  return at->isObject() && at->type && types.unqualified(at->type)->kind == TyKind::Array ? at : nullptr;
}

auto GlobalScope::Impl::constCopyNumbers(const ConstValue& to, const ConstValue& from, size_t n, int depth) -> bool
{
  auto holds = [&](const std::vector<ConstValue>& array, size_t first) { return first <= array.size() && n <= array.size() - first; };
  const std::vector<ConstValue>* source = nullptr;
  size_t first = 0;
  if (from.isPointer())
    source = from.parts.get(), first = size_t(from.i);
  else if (std::optional<ConstPlace> place = constStoragePlace(from, "a memcpy from", depth))
  {
    const ConstPlace at = constResolve(*place);
    if (const ConstValue* array = constArrayAround(at))
      source = array->parts.get(), first = at.path.back();
  }
  if (!source || !holds(*source, first) || !std::all_of(source->begin() + first, source->begin() + first + n, [](const ConstValue& v) { return v.isScalar(); }))
    return false;
  std::optional<ConstPlace> place = constStoragePlace(to, "a memcpy into", depth);
  if (!place)
    return false;
  const ConstPlace at = constResolve(*place);
  const ConstValue* array = constArrayAround(at);
  if (!array || !holds(*array->parts, at.path.back()))
    return false;
  // The first one is written as any value is, after which the parts on the way to it are the place's alone (constSetPart), and
  // the others beside it.
  const std::vector<ConstValue> numbers(source->begin() + first, source->begin() + first + n); // (the arrays may be one)
  if (!constWrite(*place, numbers[0]))
    return false;
  std::copy(numbers.begin() + 1, numbers.end(), const_cast<std::vector<ConstValue>&>(*constArrayAround(at)->parts).begin() + at.path.back() + 1);
  return true;
}

auto GlobalScope::Impl::constBytePointer(const ConstValue& p) -> std::optional<ConstValue>
{
  if (p.isObject() && p.type && types.unqualified(p.type)->kind == TyKind::Array && types.unqualified(p.type)->inner)
    return ConstValue::pointer(types.pointer(types.unqualified(p.type)->inner), p.parts, 0); // an array given as it is
  return p.isPointer() || p.isAddress() ? std::optional<ConstValue>(p) : std::nullopt;
}

auto GlobalScope::Impl::constByteAt(const ConstValue& p, int64_t i, const char* why, int depth) -> std::optional<int>
{
  std::optional<ConstValue> x = p.isAddress() ? constAddressMove(p, i, depth) : constPointerArith(P::Plus, p, ConstValue::integer(i, types.intType()));
  std::optional<ConstValue> c = x ? (x->isAddress() ? constReadTarget(*x, depth + 1) : constDeref(*x)) : std::nullopt;
  if (!c || c->kind != ConstValue::Kind::Int)
    return std::nullopt;
  if (std::optional<int64_t> width = c->type ? constSizeOf(c->type, depth) : std::nullopt; !width || *width != 1)
  {
    if (constWhy().empty())
      constWhy() = std::string("a ") + why + " of elements wider than a byte";
    return std::nullopt;
  }
  return int(uint8_t(c->i));
}

auto GlobalScope::Impl::constMemcmp(const ConstValue& a, const ConstValue& b, const ConstValue& count, int depth) -> std::optional<ConstValue>
{
  if (count.kind != ConstValue::Kind::Int || count.i < 0)
    return std::nullopt;
  std::optional<ConstValue> pa = constBytePointer(a), pb = constBytePointer(b);
  if (!pa || !pb)
    return std::nullopt;
  for (int64_t i = 0; i < count.i; ++i)
  {
    std::optional<int> ux = constByteAt(*pa, i, "memcmp", depth), uy = ux ? constByteAt(*pb, i, "memcmp", depth) : std::nullopt;
    if (!ux || !uy)
      return std::nullopt;
    if (*ux != *uy)
      return ConstValue::integer(*ux < *uy ? -1 : 1, types.intType());
  }
  return ConstValue::integer(0, types.intType());
}

auto GlobalScope::Impl::constMemchr(const ConstValue& p, const ConstValue& byte, const ConstValue& count, int depth) -> std::optional<ConstValue>
{
  if (count.kind != ConstValue::Kind::Int || count.i < 0 || byte.kind != ConstValue::Kind::Int)
    return std::nullopt;
  std::optional<ConstValue> pa = constBytePointer(p);
  if (!pa)
    return std::nullopt;
  for (int64_t i = 0; i < count.i; ++i)
  {
    std::optional<int> u = constByteAt(*pa, i, "memchr", depth);
    if (!u)
      return std::nullopt;
    if (*u == int(uint8_t(byte.i)))
      return pa->isAddress() ? constAddressMove(*pa, i, depth) : constPointerArith(P::Plus, *pa, ConstValue::integer(i, types.intType()));
  }
  return constConverted(ConstValue::integer(0), types.pointer(types.voidType()));
}

auto GlobalScope::Impl::constStrcmp(const ConstValue& a, const ConstValue& b, int depth) -> std::optional<ConstValue>
{
  std::optional<ConstValue> pa = constBytePointer(a), pb = constBytePointer(b);
  if (!pa || !pb)
    return std::nullopt;
  for (int64_t i = 0;; ++i)
  {
    if (++constSteps() > constStepBudget())
      return std::nullopt;
    std::optional<int> ux = constByteAt(*pa, i, "strcmp", depth), uy = ux ? constByteAt(*pb, i, "strcmp", depth) : std::nullopt;
    if (!ux || !uy)
      return std::nullopt; // (past an array's end: no terminating zero)
    if (*ux != *uy)
      return ConstValue::integer(*ux < *uy ? -1 : 1, types.intType());
    if (*ux == 0)
      return ConstValue::integer(0, types.intType());
  }
}

auto GlobalScope::Impl::constMemset(const ConstValue& to, const ConstValue& byte, const ConstValue& count, int depth) -> std::optional<ConstValue>
{
  const Ty* target = constPointedType(to, depth);
  std::optional<int64_t> size = target ? constSizeOf(target, depth) : std::nullopt;
  if (!to.isAddress() || !to.target->storage || byte.kind != ConstValue::Kind::Int || count.kind != ConstValue::Kind::Int || count.i < 0 || !size ||
      !*size || count.i % *size)
  {
    if (constWhy().empty())
      constWhy() = "a memset the evaluator cannot follow";
    return std::nullopt;
  }
  bool chars = target->kind == TyKind::Char;
  if (!chars && (byte.i & 0xFF) != 0)
  {
    if (constWhy().empty())
      constWhy() = "a memset of a nonzero byte over " + types.toString(target, &symbols);
    return std::nullopt;
  }
  for (int64_t i = 0; i < count.i / *size; ++i)
  {
    std::optional<ConstValue> at = constAddressMove(to, i, depth);
    std::optional<ConstPlace> place = at ? constStoragePlace(*at, "a memset of", depth) : std::nullopt;
    std::optional<ConstValue> v = chars ? constArith().convert(ConstValue::integer(byte.i & 0xFF), target) : constEmpty(target, true, depth + 1);
    if (!place || !v)
      return std::nullopt;
    place->type = target;
    if (!constWrite(*place, *v))
      return std::nullopt;
  }
  return to;
}

auto GlobalScope::Impl::constAddressable(const ConstPlace& p) -> bool
{
  const ConstBinding& b = p.binding();
  // (a by-value parameter pack's elements live as long as the run; a static, as long as the program: constStaticPlace)
  return b.owns || b.pack || b.symbol == constThisSymbol || p.env == &constHeap() || p.env == &constStatics().bindings;
}

auto GlobalScope::Impl::constTextOf(const std::vector<ConstValue>& values, const std::vector<std::optional<ConstPlace>>* places, size_t from, int depth) -> std::optional<ConstValue>
{
  Decl* pieceDecl = libraryDecl("TextPiece", NodeKind::ClassDecl);
  const Ty* textTy = textType();
  const Ty* countTy = textTy ? constPartType(textTy, {1}, 1, depth + 1) : nullptr;
  if (!pieceDecl || !countTy)
    return std::nullopt;
  const Ty* pieceTy = selfType(pieceDecl);
  std::vector<ConstValue> pieces;
  for (size_t i = from; i < values.size(); ++i)
  {
    const ConstValue& v = values[i];
    std::optional<ConstPlace> place = places && i < places->size() ? (*places)[i] : std::nullopt;
    // (An array variable's value reads as the pointer it decays to: its place has its type.)
    const Ty* type = !v.isObject() && place && place->type && !place->type->isReference() ? place->type : v.type;
    if (const Ty* array = type ? types.unqualified(types.stripRef(type)) : nullptr;
        array && array->kind == TyKind::Array && !array->count && v.isObject() && v.parts)
      type = types.array(array->inner, uint32_t(v.parts->size())); // a string literal's chars, `const char[]` as it reads
    TextPieceKind kind = textPieceOf(nullptr, type);
    if (!kind.thunk)
    {
      if (constWhy().empty())
        constWhy() = kind.error.empty() ? "a piece of a Text of no known type" : kind.error;
      return std::nullopt;
    }
    // Its own object, or a temporary of the full expression (a value, or a string literal, whose
    // place does not know its length).
    if (!place || !constAddressable(*place) || !place->type ||
        types.unqualified(types.stripRef(place->type)) != types.unqualified(types.stripRef(type)))
      place = constMaterialize(v, type);
    if (!place)
      return std::nullopt;
    ConstTarget at = constStorageTarget(*place);
    const Ty* objectTy = types.unqualified(types.stripRef(type));
    if (objectTy->kind == TyKind::Array)
    {
      at.path.push_back(0); // C text: its first char
      objectTy = objectTy->inner;
    }
    ConstTarget fn;
    fn.decl = kind.thunk;
    if (kind.type && !kind.thunk->templateParams.empty())
      fn.args.push_back({kind.thunk->templateParams[0], kind.type});
    const Ty* fnTy = declaredTypeOf(kind.thunk, nullptr, depth + 1);
    pieces.push_back(ConstValue::object(pieceTy, {ConstValue::address(types.pointer(types.qualified(objectTy, true, false)), std::move(at)),
                                                  ConstValue::address(types.pointer(fnTy), std::move(fn))}));
  }
  ConstValue array;
  array.kind = ConstValue::Kind::Pointer;
  array.type = types.pointer(types.qualified(pieceTy, true, false));
  array.i = 0;
  int64_t count = int64_t(pieces.size());
  array.parts = std::make_shared<const std::vector<ConstValue>>(std::move(pieces));
  return ConstValue::object(textTy, {array, ConstValue::integer(count, countTy)});
}

auto GlobalScope::Impl::constTempsOfRun() -> bool&
{
  static thread_local bool ofRun = false;
  return ofRun;
}

auto GlobalScope::Impl::constTempList() -> std::vector<ConstBinding>*&
{
  static thread_local std::vector<ConstBinding>* list = nullptr;
  return list;
}

auto GlobalScope::Impl::constThrown(ThrowExpr* t, const TypeContext& ctx, int depth) -> std::string
{
  std::string where = " (" + constWhereText(constHere(t)) + ")";
  Expr* operand = t->operand;
  while (operand && operand->kind == NodeKind::ParenExpr)
    operand = static_cast<ParenExpr*>(operand)->inner;
  if (!operand)
    return "it rethrows" + where;
  // The characters a const char* points to, up to the null (nullopt when it is no string the
  // evaluation holds).
  auto text = [&](const ConstValue& p) -> std::optional<std::string> {
    std::string out;
    for (int64_t i = 0; i < 4096; ++i)
    {
      std::optional<ConstValue> at = p.isAddress() ? constAddressMove(p, i, depth + 1) : constPointerArith(P::Plus, p, ConstValue::integer(i, types.intType()));
      std::optional<ConstValue> c = at ? (at->isAddress() ? constReadTarget(*at, depth + 1) : constDeref(*at)) : std::nullopt;
      if (!c || c->kind != ConstValue::Kind::Int)
        return std::nullopt;
      if (c->i == 0)
        return out;
      out.push_back(char(c->i));
    }
    return out + "...";
  };
  if (operand->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(operand)->literalKind == TokenKind::String)
    if (std::optional<ConstValue> chars = constString(static_cast<LiteralExpr*>(operand), ctx); chars && chars->parts)
    {
      std::string out;
      for (const ConstValue& c : *chars->parts)
        if (c.kind == ConstValue::Kind::Int && c.i != 0)
          out.push_back(char(c.i));
      return "it throws \"" + out + "\"" + where;
    }
  std::optional<ConstValue> v = constValue(operand, ctx, depth + 1);
  if (!v)
    return "it throws an exception the evaluator cannot build" + where;
  const Ty* type = v->type ? types.unqualified(types.stripRef(v->type)) : nullptr;
  if (!type || type->kind != TyKind::Class || !v->isObject())
    return "it throws " + (v->kind == ConstValue::Kind::Int ? std::to_string(v->i) : std::string("a value")) + where;
  std::string name = types.toString(type, &symbols);
  std::optional<ConstPlace> place = constMaterialize(*v, type);
  const MemberFunctions what = constMembersNamed(type, symbols.intern("what"), depth + 1);
  for (FunctionDecl* f : what.functions)
    if (f->params.empty())
    {
      std::optional<ConstValue> self = place ? constRead(*place) : v;
      std::optional<ConstValue> p = constCallOn(f, what.shared, {}, &self, depth + 1, place ? &*place : nullptr);
      if (std::optional<std::string> message = p && (p->isAddress() || p->kind == ConstValue::Kind::Pointer) ? text(*p) : std::nullopt)
        return "it throws " + name + "(\"" + *message + "\")" + where;
      break;
    }
  return "it throws " + name + where;
}

auto GlobalScope::Impl::constMaterialize(const ConstValue& v, const Ty* t, bool kept) -> std::optional<ConstPlace>
{
  std::vector<ConstBinding>* list = constTempList();
  if (!list)
    return std::nullopt;
  ConstBinding b{0, v};
  if (v.isObject())
    b.value.target = nullptr; // (it stands here)
  constSettle(b);
  b.type = types.unqualified(types.stripRef(t));
  b.owns = true;
  b.kept = kept;
  if (list->capacity() == 0)
    list->reserve(4); // (a full expression's: one or a few)
  list->push_back(std::move(b));
  return ConstPlace{list, list->size() - 1, {}, list->back().type};
}

auto GlobalScope::Impl::constKeepTemporary(const ConstPlace& at, std::vector<ConstBinding>& env) -> ConstPlace
{
  ConstBinding& temporary = at.env->at(at.index);
  env.push_back(temporary);
  env.back().symbol = constHiddenSymbol;
  env.back().kept = temporary.kept = false;
  temporary.owns = false;
  temporary.serial = 0; // (its serial names the object where it is now)
  ConstPlace kept = at;
  kept.env = &env;
  kept.index = env.size() - 1;
  constFoundIn(env, kept.index);
  return kept;
}

auto GlobalScope::Impl::constDestroyRunsCode(const Ty* t) -> bool
{
  if (!t || t->isReference())
    return false;
  std::optional<bool> trivial = triviallyDestructible(types.unqualified(t));
  return !trivial || !*trivial;
}

auto GlobalScope::Impl::constDestroy(const Ty* t, const ConstValue& v, int depth, const ConstPlace* at) -> bool
{
  t = t ? types.unqualified(types.stripRef(t)) : nullptr;
  // A part's place: the object's, one step in.
  auto partAt = [&](size_t i, const Ty* type) {
    std::optional<ConstPlace> part;
    if (at)
    {
      part = *at;
      part->path.push_back(i);
      part->type = type;
      part->bits = 0;
    }
    return part;
  };
  if (t && (t->kind == TyKind::Lambda || t->kind == TyKind::Pack))
  {
    // A closure: its captures by copy destroyed, the last first (one by reference is an address), and of a captured parameter
    // pack its elements.
    for (size_t i = v.isObject() && v.parts ? v.parts->size() : 0; i-- > 0;)
      if (const ConstValue& part = (*v.parts)[i]; part.isObject() && part.type)
      {
        std::optional<ConstPlace> held = partAt(i, part.type);
        if (!constDestroy(part.type, part, depth + 1, held ? &*held : nullptr))
          return false;
      }
    return true;
  }
  if (!constDestroyRunsCode(t))
    return true;
  auto cannot = [&](const char* what) {
    if (constWhy().empty())
      constWhy() = std::string(what) + " " + types.toString(t, &symbols);
    return false;
  };
  if (!triviallyDestructible(t) || depth > maxNestedLevels || !v.isObject() || !v.parts)
    return cannot("a destruction the evaluator cannot run: of");
  if (t->kind == TyKind::Array)
  {
    for (size_t i = v.parts->size(); i-- > 0;)
    {
      std::optional<ConstPlace> element = partAt(i, t->inner);
      if (!constDestroy(t->inner, (*v.parts)[i], depth + 1, element ? &*element : nullptr))
        return false;
    }
    return true;
  }
  ClassDecl* def = t->kind == TyKind::Class ? classDefinition(t) : nullptr;
  const ConstClassLayout* layout = def ? constLayoutOf(t, depth) : nullptr;
  if (!def || !layout)
    return cannot("a destruction the evaluator cannot run: of");
  if (def->isTypedUnion)
  {
    // The alternative its tag names, destroyed where it is (design.md 8.5); the others hold nothing. Then the data members of
    // its own, the last first.
    const std::optional<ConstUnion> u = constUnion(t, depth);
    const std::optional<ConstValue> tag = constUnionTag(v, depth);
    const Ty* alternative = u && tag && tag->i >= 0 ? u->alternative(size_t(tag->i)) : nullptr;
    const ConstValue* storage = alternative && u->storageAt < v.parts->size() ? &(*v.parts)[u->storageAt] : nullptr;
    if (!storage || !storage->isObject() || !storage->parts || u->partOf(size_t(tag->i)) >= storage->parts->size())
      return cannot("the destruction of a typed union the evaluator cannot run:");
    const std::optional<ConstPlace> held = at ? std::optional<ConstPlace>(constAlternativePlace(*u, *at, size_t(tag->i))) : std::nullopt;
    const ConstValue& part = (*storage->parts)[u->partOf(size_t(tag->i))];
    if (!part.isUnset() && !constDestroy(alternative, part, depth + 1, held ? &*held : nullptr))
      return false;
    for (size_t i = layout->fields.size(); i-- > 0;)
    {
      const size_t own = layout->bases.size() + i;
      if (own == u->tagAt || own == u->storageAt || own >= v.parts->size() || layout->fieldTypes[i]->isReference())
        continue;
      const std::optional<ConstPlace> member = partAt(own, layout->fieldTypes[i]);
      const std::optional<ConstValue> now = member ? constPartOrUnset(*member) : std::optional<ConstValue>((*v.parts)[own]);
      if (!now || (!now->isUnset() && !constDestroy(layout->fieldTypes[i], *now, depth + 1, member ? &*member : nullptr)))
        return false;
    }
    return true;
  }
  // (the one whose constraint holds for the class's arguments: until 2026-11-30 the last one written, so `~Opt() requires
  // (!trivial<T>) { ... }` beside `~Opt() requires trivial<T> = default` ran for an Opt<int> too)
  FunctionDecl* dtor = eligibleDestructor(def, t);
  ConstValue object = v;
  if (dtor && !(dtor->flags & DF_Default))
  {
    if (dtor->flags & DF_Delete)
      return cannot("the destruction of an object whose destructor is deleted:");
    std::optional<ConstValue> self = v;
    // (its virtual calls are its class's while it runs, on a base part too: constDynamicPlace)
    struct Dying
    {
      ~Dying()
      {
        if (on)
          constDyingPlaces().pop_back();
      }

      bool on;
    } dying{at != nullptr};
    if (at)
      constDyingPlaces().push_back(constResolve(*at));
    if (!constCallOn(dtor, layout->subst, {}, &self, depth + 1, at) || !self || !self->isObject())
      return false;
    if (at)
      self = constRead(*at); // (run where it is: the object as its body left it there)
    if (!self || !self->isObject())
      return false;
    object = *self;
  }
  if (def->keyword == Kw::union_)
    return true; // its destructor's body chose what to destroy
  size_t nb = layout->bases.size(), nf = layout->fields.size();
  if (!object.parts || object.parts->size() != nb + nf)
    return cannot("a destruction the evaluator cannot run: of");
  for (size_t i = nf; i-- > 0;)
  {
    std::optional<ConstPlace> member = partAt(nb + i, layout->fieldTypes[i]);
    if (!constDestroy(layout->fieldTypes[i], (*object.parts)[nb + i], depth + 1, member ? &*member : nullptr))
      return false;
  }
  for (size_t b = nb; b-- > 0;)
  {
    std::optional<ConstPlace> base = partAt(b, layout->bases[b]);
    if (!constDestroy(layout->bases[b], (*object.parts)[b], depth + 1, base ? &*base : nullptr))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::constEndLocals(std::vector<ConstBinding>& env, size_t mark, int depth, bool run) -> bool
{
  bool ok = true;
  for (size_t i = env.size(); run && ok && i-- > mark;)
    if (env[i].owns && env[i].pack)
    {
      // A parameter pack's elements taken by value, the last first.
      const ConstValue all = env[i].value;
      for (size_t k = all.parts ? all.parts->size() : 0; ok && k-- > 0;)
        if (const Ty* t = env[i].type->args[k]; isObjectType(t) && !(*all.parts)[k].isUnset())
        {
          const ConstValue v = (*env[i].value.parts)[k];
          ConstPlace at{&env, i, {k}, t};
          env[i].writable = true;
          ok = constDestroy(t, v, depth + 1, &at);
        }
    }
    else if (const Ty* t = env[i].type ? env[i].type : env[i].value.type; env[i].owns && !env[i].aliasEnv && !(t && t->isScalar()))
    {
      ConstValue v = env[i].value;   // (the destructor may write through pointers into env)
      ConstPlace at{&env, i, {}, t}; // (run where it is: what it made pointing at itself is its own)
      env[i].writable = true;        // (a const one's destructor changes it too, as C++'s does)
      ok = v.isUnset() || constDestroy(t, v, depth + 1, &at);
    }
  if (mark < env.size())
    env.resize(mark);
  return ok;
}

auto GlobalScope::Impl::constNewObject(NewExpr* n, const Ty* t, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const Ty* u = types.unqualified(t);
  bool expands = false;
  for (Expr* a : n->args)
    expands = expands || constIsExpansion(a);
  if (expands && !n->braced)
  {
    // `new (slot) T(forward<Args>(args)...)`: what the expansion gives; none value-initializes.
    std::vector<ConstValue> values;
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    if (!constArguments(n->args, ctx, depth, values, &places, &categories))
      return std::nullopt;
    if (values.empty())
      return constEmpty(u, true, depth + 1);
    if (isObjectType(u))
      return constConstruct(u, values, false, depth + 1, nullptr, nullptr, &places, &categories);
    return values.size() == 1 ? constConvertTo(values[0], u, depth + 1) : std::nullopt;
  }
  if (n->args.size() == 1)
    if (const std::optional<std::optional<ConstValue>> converted = constScalarInit(u, n->args[0], true, ctx, depth + 1))
      return *converted; // `new i32(wrapper)`
  if (n->braced && n->args.size() == 1)
    return constInitialize(u, n->args[0], ctx, depth + 1);
  if (n->args.empty())
    return constEmpty(u, n->parenthesized, depth + 1);
  if (n->args.size() == 1)
  {
    if (!isObjectType(u))
      return constConvertTo(constValue(n->args[0], ctx, depth + 1), u, depth + 1);
    // (as `T(x)`: the argument where it is, a reference parameter's. Until 2026-12-22 its value alone was given to the
    // constructor: `new Base(derived)` moved out of derived, silently.)
    return constConstructFrom(u, n->args, ctx, depth);
  }
  return constConstructFrom(u, n->args, ctx, depth);
}

auto GlobalScope::Impl::constNew(NewExpr* n, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (!n->type || n->placement.size() > 1)
    return std::nullopt;
  if (n->allocator && owningClassOf(n->allocator))
  {
    // A class's own operator new is no constant expression's ([expr.const] 5.19: only the global
    // allocation functions are).
    if (constWhy().empty())
      constWhy() = "a new that calls its class's own operator new is not evaluated at compile time";
    return std::nullopt;
  }
  // (`new (std::nothrow) T`: the library's non-throwing operator new, a replaceable global allocation function, which
  // allocates here as `new T` does, [expr.const] 5.19)
  const bool placed = !n->placement.empty() && !(n->placement[0] && isNothrowTag(n->placement[0]->ty));
  // `new T[n]`: n may be a value that only the evaluation knows; any other array's length is in its type
  Expr* count = n->type->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(n->type)->size : nullptr;
  const Ty* t = convertType(count ? static_cast<ArrayType*>(n->type)->element : n->type, ctx, depth + 1);
  if (!t || !t->isKnown() || types.isDependent(t) || t->isReference())
    return std::nullopt;
  t = types.unqualified(t);
  BraceInitExpr* list = n->braced && n->args.size() == 1 && n->args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(n->args[0]) : nullptr;
  const Ty* array = nullptr; // (the array made, of elements of type t)
  if (count)
  {
    std::optional<ConstValue> size = constValue(count, ctx, depth + 1);
    if (!size || size->kind != ConstValue::Kind::Int || size->i < 0 || !constMayMake(size_t(size->i)))
      return std::nullopt;
    array = types.array(t, uint64_t(size->i));
  }
  else if (t->kind == TyKind::Array)
  {
    // `using Row = i32[3]; new Row`, `new T[]{a, b}`
    const bool counted = list && t->isUnboundedArray();
    array = counted ? arrayOfValues(t, list->args, ctx) : t;
    if (!counted && !array->count && !array->isZeroBound())
      return std::nullopt;
    t = types.unqualified(t->inner);
  }
  if (placed && array)
  {
    if (constWhy().empty())
      constWhy() = "a placement new of an array is not evaluated at compile time";
    return std::nullopt;
  }
  if (placed)
  {
    std::optional<ConstValue> where = constValue(n->placement[0], ctx, depth + 1);
    if (!where || !where->isAddress() || !where->target->storage)
      return std::nullopt; // (placement new into what the evaluation does not hold)
    ConstValue typed = *where;
    typed.type = types.pointer(t);
    if (std::optional<ConstValue> fresh = constTypeAllocation(*where, t, depth))
      typed = *fresh; // `new (malloc(sizeof(T))) T(...)`
    std::optional<ConstPlace> place = constStoragePlace(typed, "a placement new into", depth);
    std::optional<ConstValue> object = place ? constNewObject(n, t, ctx, depth) : std::nullopt;
    if (!object || !constMakeAt(*place, *object))
      return std::nullopt;
    return typed;
  }
  std::optional<ConstValue> value;
  if (array)
  {
    if (!constMayMake(size_t(array->count)))
      return std::nullopt;
    if (list && array->count)
      value = constArrayInit(array, list->args, ctx, depth + 1);
    else if (n->args.empty() || (list && list->args.empty()))
    {
      std::vector<ConstValue> elements;
      for (uint64_t i = 0; i < array->count; ++i)
      {
        std::optional<ConstValue> e = constEmpty(t, n->parenthesized, depth + 1);
        if (!e)
          return std::nullopt;
        elements.push_back(*e);
      }
      value = ConstValue::object(array, std::move(elements));
    }
    if (!value)
      return std::nullopt;
  }
  else if (!(value = constNewObject(n, t, ctx, depth)))
    return std::nullopt;
  std::vector<ConstBinding>& heap = constHeap();
  ConstBinding b{0, *value};
  constSettle(b);
  b.type = value->type ? value->type : t;
  heap.push_back(std::move(b));
  constAllocations().push_back(ConstAllocation{constHere(n), {}, array != nullptr, false});
  ConstTarget target = constStorageTarget(ConstPlace{&heap, heap.size() - 1, {}, heap.back().type});
  if (array)
    target.path.push_back(0);
  return ConstValue::address(types.pointer(t), std::move(target));
}

auto GlobalScope::Impl::constDelete(DeleteExpr* d, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const std::optional<ConstObject> given = constGiven(d->operand, ctx, depth);
  if (!given)
    return std::nullopt;
  std::optional<ConstValue> p = given->value;
  if (const Ty* own = constObjectClass(*p); own && own->kind == TyKind::Class)
  {
    // `delete owner;`: the pointer that the object converts to.
    const std::vector<const Ty*> pointers = contextualTypes(own, ConversionKind::ToPointer);
    p = pointers.size() == 1 ? constScalarFrom(*given, pointers.front(), depth) : std::nullopt;
    if (!p)
      return std::nullopt;
  }
  ConstValue done = ConstValue::integer(0, types.voidType());
  if (p->kind == ConstValue::Kind::Int && p->i == 0)
    return done;
  auto fail = [&](const std::string& why) -> std::optional<ConstValue> {
    if (constWhy().empty())
      constWhy() = why;
    return std::nullopt;
  };
  if (d->deallocator)
    return fail("a delete that calls its class's own operator delete is not evaluated at compile time");
  auto it = p->isAddress() && p->target->storage ? constStorage().find(p->target->storage) : constStorage().end();
  if (it == constStorage().end() || it->second.env != &constHeap())
    return fail(std::string(d->isArray ? "delete[]" : "delete") + " of memory new did not allocate");
  size_t index = it->second.index;
  ConstAllocation& a = constAllocations()[index];
  if (a.raw)
    return fail(std::string(d->isArray ? "delete[]" : "delete") + " of memory malloc allocated at " + constWhereText(a.allocated));
  if (a.isFreed)
    return fail("memory freed twice (first at " + constWhereText(a.freed) + ")");
  const Ty* pointee = p->type && types.unqualified(types.stripRef(p->type))->kind == TyKind::Pointer ? types.unqualified(types.unqualified(types.stripRef(p->type))->inner) : nullptr;
  // `delete base` of a derived object new made: through its base part, whose destructor is virtual
  // ([expr.delete] 3), the whole object destroyed (its destructor first) and its block freed.
  // (virtual written or by kpp's rule, a polymorphic class's: design.md 23b)
  auto virtualDestructor = [&](const Ty* t) { return t && t->kind == TyKind::Class && hasVirtualDestructor(t); };
  bool throughBase = !a.array && !d->isArray && !p->target->path.empty() && virtualDestructor(pointee) &&
                     constDynamicPlace(ConstPlace{&constHeap(), index, p->target->path, pointee}, depth).path.empty();
  if (a.array != d->isArray || (!throughBase && p->target->path != (a.array ? ConstPath{0} : ConstPath{})))
    return fail(std::string(d->isArray ? "delete[]" : "delete") + " of memory " + (a.array ? "new[]" : "new") + " allocated at " +
                constWhereText(a.allocated) + (p->target->path.size() > (a.array ? 1u : 0u) ? ", through a pointer into it" : ""));
  const Ty* object = constHeap()[index].type;
  if (!pointee || (!throughBase && types.unqualified(a.array ? object->inner : object) != pointee))
    return fail("a delete through a pointer of another type than the object's is not supported in a constant evaluation yet");
  ConstValue value = constHeap()[index].value;
  ConstPlace held{&constHeap(), index, {}, object};
  if (!value.isUnset() && !constDestroy(object, value, depth + 1, &held))
    return std::nullopt;
  ConstAllocation& freed = constAllocations()[index]; // (the destructor may have allocated)
  freed.isFreed = true;
  freed.freed = constHere(d);
  constHeap()[index].value = ConstValue::unset(object);
  return done;
}

auto GlobalScope::Impl::runBuild(std::string_view configuration, std::string& error, unsigned threads) -> std::optional<std::string>
{
  auto named = [&](const char* name, NodeKind kind) -> Decl* {
    Lookup l;
    if (!lookupInScope(&root, symbols.intern(name), l, 0))
      return nullptr;
    if (!l.overloads)
      return l.decl && l.decl->kind == kind ? l.decl : nullptr;
    Decl* only = nullptr;
    for (const Entry& entry : *l.overloads)
      if (entry.decl && entry.decl->kind == kind && (kind != NodeKind::FunctionDecl || static_cast<FunctionDecl*>(entry.decl)->body))
      {
        if (only)
          return nullptr; // several: which is not decided
        only = entry.decl;
      }
    return only;
  };
  auto* project = static_cast<ClassDecl*>(named("Project", NodeKind::ClassDecl));
  auto* configurations = static_cast<EnumDecl*>(named("Configuration", NodeKind::EnumDecl));
  auto* build = static_cast<FunctionDecl*>(named("build", NodeKind::FunctionDecl));
  auto* describe = static_cast<FunctionDecl*>(named("describe", NodeKind::FunctionDecl));
  if (!project || !build || !describe || build->params.size() != 1 || describe->params.size() != 1)
  {
    error = "a build description needs one class Project, one build(Project&) and one describe(const Project&)";
    return std::nullopt;
  }
  const Ty* projectTy = selfType(project);
  const ConstClassLayout* layout = constLayoutOf(projectTy, 0);
  size_t field = SIZE_MAX;
  for (size_t i = 0; layout && i < layout->fields.size(); ++i)
    if (layout->fields[i] && !layout->fields[i]->name.empty() && symbols.name(layout->fields[i]->name.last().symbol) == "configuration")
      field = i;
  Decl* chosen = nullptr;
  if (field != SIZE_MAX)
  {
    if (!configurations)
    {
      error = "Project has a member configuration and there is no one enum Configuration";
      return std::nullopt;
    }
    for (Decl* e : configurations->enumerators)
      if (e->kind == NodeKind::EnumeratorDecl && symbols.name(static_cast<EnumeratorDecl*>(e)->name) == configuration)
        chosen = e;
    if (!chosen)
    {
      error = "no configuration named " + std::string(configuration);
      return std::nullopt;
    }
  }
  // projectlib's describe(project) in parts (kppDescribe(project, part, parts)): the cells shared out, the parts' texts
  // joined in their order are describe's. Each part is an evaluation of its own on a thread of its own: build(project),
  // then its part. The game's 50 cells took 0.72 s of a 1.0 s description on one thread (2026-12-19).
  // The budget is describe()'s on one thread, whatever the thread count: build() and describe() together at most
  // 32 million steps and values made. Each part has the whole budget (a loop that never ends stops in it); the parts
  // together, build() counted once, must stay within it too. They count more than one thread would (each part
  // resolves the configurations again), so a description within it on one thread may not be in parts: then, as when
  // a part fails, the description is made again on one thread, whose text or error is the answer.
  const uint64_t budgetSteps = 32000000, budgetValues = 32000000;
  FunctionDecl* parted = static_cast<FunctionDecl*>(named("kppDescribe", NodeKind::FunctionDecl));
  if (parted && parted->params.size() != 3)
    parted = nullptr;
  const unsigned parts = parted ? std::clamp(threads, 1u, 8u) : 1u;
  std::vector<std::string> texts(parts), errors(parts);
  std::vector<uint8_t> finished(parts, 0);
  std::vector<uint64_t> steps(parts, 0), values(parts, 0), buildSteps(parts, 0), buildValues(parts, 0);
  auto runPart = [&](unsigned part, unsigned count) {
    std::string& text = texts[part];
    text.clear();
    constWhy().clear();
    ConstBudget budget(budgetSteps, budgetValues); // (build() and describe() together, never reset at their statements: ConstBudget)
    std::optional<ConstValue> done = constOutermost([&]() -> std::optional<ConstValue> {
      std::vector<ConstBinding> env;
      ConstFrame frame(&env);
      std::optional<ConstValue> object = constConstruct(projectTy, {}, false, 0);
      LocalStack ofBuild(build), ofDescription(parted ? parted : describe);
      const TypeContext building = contextOf(build, ofBuild, nullptr);
      const TypeContext describing = contextOf(parted ? parted : describe, ofDescription, nullptr);
      std::optional<ConstValue> tag = object && chosen ? constValueOfDecl(chosen, building, 0) : std::nullopt;
      if (!object || (chosen && !tag))
        return std::nullopt;
      env.push_back(constBinding(symbols.intern("project"), *object, projectTy));
      env.back().owns = true;
      ConstPlace whole{&env, 0, {}, projectTy};
      if (chosen && !constWrite(ConstPlace{&env, 0, {layout->bases.size() + field}, layout->fieldTypes[field]}, *tag))
        return std::nullopt;
      std::vector<std::optional<ConstPlace>> places{whole};
      std::vector<uint8_t> lvalue{1};
      if (!constRun(build, {*constRead(whole)}, building, 0, nullptr, &places, &lvalue))
        return std::nullopt;
      buildSteps[part] = constSteps();
      buildValues[part] = constValuesMade();
      std::optional<ConstValue> described;
      if (parted)
      {
        std::vector<std::optional<ConstPlace>> partPlaces{whole, std::nullopt, std::nullopt};
        std::vector<uint8_t> partCategories{1, 0, 0};
        std::vector<ConstValue> arguments{*constRead(whole), ConstValue::integer(int64_t(part), types.intType(32)),
                                          ConstValue::integer(int64_t(count), types.intType(32))};
        described = constRun(parted, arguments, describing, 0, nullptr, &partPlaces, &partCategories);
      }
      else
        described = constRun(describe, {*constRead(whole)}, describing, 0, nullptr, &places, &lvalue);
      if (!described || !described->isObject() || !described->type)
        return std::nullopt;
      env.push_back(constBinding(0, *described, described->type));
      env.back().owns = true; // destroyed with the project, after its characters are read
      ConstPlace string{&env, 1, {}, described->type};
      auto member = [&](const char* name) -> std::optional<ConstValue> {
        const MemberFunctions named = constMembersNamed(described->type, symbols.intern(name), 0);
        for (FunctionDecl* f : named.functions)
          if (f->params.empty())
          {
            std::optional<ConstValue> self = constRead(string);
            return constCallOn(f, named.shared, {}, &self, 0, &string);
          }
        return std::nullopt;
      };
      std::optional<ConstValue> chars = member("data"), size = member("size");
      if (!chars || !size || size->kind != ConstValue::Kind::Int)
        return std::nullopt;
      for (int64_t i = 0; i < size->i; ++i)
      {
        std::optional<ConstValue> at = chars->isAddress() ? constAddressMove(*chars, i, 0)
                                                          : constPointerArith(P::Plus, *chars, ConstValue::integer(i, types.intType()));
        std::optional<ConstValue> c = at ? (at->isAddress() ? constReadTarget(*at, 1) : constDeref(*at)) : std::nullopt;
        if (!c || c->kind != ConstValue::Kind::Int)
          return std::nullopt;
        text.push_back(char(c->i));
      }
      if (!constEndLocals(env, 0, 0))
        return std::nullopt;
      return ConstValue::integer(1, types.intType());
    }, 0);
    steps[part] = constSteps();
    values[part] = constValuesMade();
    finished[part] = done ? 1 : 0;
    if (done)
      return;
    std::string why = constWhy().empty() ? "the build description is no constant" : constWhy();
    errors[part] = constFailedAt().file ? constWhereText(constFailedAt()) + ": " + why : why;
  };
  std::vector<std::thread> others;
  for (unsigned part = 1; part < parts; ++part)
    others.emplace_back(runPart, part, parts);
  runPart(0, parts);
  for (std::thread& t : others)
    t.join();
  bool made = true;
  uint64_t stepsMade = 0, valuesMade = 0;
  for (unsigned part = 0; part < parts; ++part)
  {
    made = made && finished[part];
    stepsMade += steps[part] - (part ? buildSteps[part] : 0);
    valuesMade += values[part] - (part ? buildValues[part] : 0);
  }
  if (parts > 1 && (!made || stepsMade > budgetSteps || valuesMade > budgetValues))
  {
    runPart(0, 1); // (describe() on one thread: its error and place, or its text)
    made = finished[0];
    texts.resize(1);
  }
  if (!made)
  {
    error = errors[0];
    return std::nullopt;
  }
  std::string text;
  for (const std::string& t : texts)
    text += t;
  return text;
}

auto GlobalScope::Impl::constLocal(Expr* e, const TypeContext& ctx) -> std::optional<ConstPlace>
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::NameExpr || !ctx.env)
    return std::nullopt;
  auto* n = static_cast<NameExpr*>(e);
  if (n->name.empty() && n->resolved && n->resolved->kind == NodeKind::VariableDecl &&
      !static_cast<VariableDecl*>(n->resolved)->structuredBindings.empty())
  {
    // The hidden object of `auto [a, b] = e;`, which a tuple-like binding's get<i>(object) names.
    for (size_t i = ctx.env->size(); i-- > 0;)
      if ((*ctx.env)[i].symbol == constHiddenSymbol && (*ctx.env)[i].hiddenOf == n->resolved)
      {
        ConstPlace r = constResolve(ConstPlace{ctx.env, i, {}, (*ctx.env)[i].type});
        r.type = (*ctx.env)[i].type;
        return r;
      }
    return std::nullopt;
  }
  if (!n->name.alone() || n->name.parts[0].hasTemplateArgs)
    return std::nullopt;
  for (size_t i = ctx.env->size(); i-- > 0;)
    if ((*ctx.env)[i].symbol == n->name.parts[0].symbol)
    {
      ConstPlace p{ctx.env, i, {}, (*ctx.env)[i].type};
      ConstPlace r = constResolve(p);
      r.type = (*ctx.env)[i].type;
      return r;
    }
  return std::nullopt;
}

auto GlobalScope::Impl::constOwnLocal(Expr* e, const TypeContext& ctx) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::NameExpr || !ctx.env)
    return false;
  auto* n = static_cast<NameExpr*>(e);
  if (!n->name.alone() || n->name.parts[0].hasTemplateArgs)
    return false;
  for (size_t i = ctx.env->size(); i-- > 0;)
    if ((*ctx.env)[i].symbol == n->name.parts[0].symbol)
    {
      const ConstBinding& b = (*ctx.env)[i];
      if (b.aliasEnv || b.pack || !b.type || b.type->isReference())
        return false;
      // (a reference parameter bound to a temporary holds the temporary's value, typed as it: still a
      // reference, whose `return r;` copies a `const C&` and a `const C&&`; until 2026-11-08 it moved)
      Decl* d = n->resolved;
      if (d && (d->kind == NodeKind::ParamDecl || d->kind == NodeKind::VariableDecl))
        if (const Ty* t = typeOfNamed(d, substOf(d, ctx), 0); t && t->isReference())
          return false;
      return true;
    }
  return false;
}

auto GlobalScope::Impl::constRvalueReferenceLocal(Expr* e, const TypeContext& ctx) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || e->kind != NodeKind::NameExpr || !ctx.env)
    return false;
  auto* n = static_cast<NameExpr*>(e);
  if (!n->name.alone() || n->name.parts[0].hasTemplateArgs)
    return false;
  // (by the declaration: a parameter bound to a temporary holds the temporary's value, typed as it)
  Decl* d = n->resolved;
  if (!d || (d->kind != NodeKind::ParamDecl && d->kind != NodeKind::VariableDecl) || (d->flags & (DF_Static | DF_ThreadLocal | DF_Extern)))
    return false;
  for (size_t i = ctx.env->size(); i-- > 0;)
    if ((*ctx.env)[i].symbol == n->name.parts[0].symbol)
    {
      if ((*ctx.env)[i].pack)
        return false;
      const Ty* t = typeOfNamed(d, substOf(d, ctx), 0);
      return t && t->kind == TyKind::RRef;
    }
  return false;
}

auto GlobalScope::Impl::constThisPlace(const TypeContext& ctx) -> std::optional<ConstPlace>
{
  if (!ctx.env)
    return std::nullopt;
  for (size_t i = ctx.env->size(); i-- > 0;)
    if ((*ctx.env)[i].symbol == constThisSymbol)
      return constResolve(ConstPlace{ctx.env, i, {}, (*ctx.env)[i].type});
  return std::nullopt;
}

auto GlobalScope::Impl::constFieldNamed(Decl* resolved, const QualifiedName& name, const Ty* objectType) -> Decl*
{
  if (resolved)
    return resolved;
  if (name.parts.size() == 2 && !name.global && !name.parts[1].hasTemplateArgs)
  {
    // `b.A::v`: the data member of the base the qualifier names (one the derived class hides).
    std::function<Decl*(const Ty*, int)> declaredIn = [&](const Ty* t, int depth) -> Decl* {
      const ConstClassLayout* layout = t && depth <= 16 ? constLayoutOf(t, depth) : nullptr;
      if (!layout)
        return nullptr;
      if (layout->decl && !layout->decl->name.empty() && layout->decl->name.last().symbol == name.parts[0].symbol)
      {
        for (VariableDecl* f : layout->fields)
          if (f && !f->name.empty() && f->name.last().symbol == name.parts[1].symbol)
            return f;
        return nullptr;
      }
      for (const Ty* b : layout->bases)
        if (Decl* d = declaredIn(b, depth + 1))
          return d;
      return nullptr;
    };
    return declaredIn(objectType, 0);
  }
  if (!name.alone() || name.parts[0].hasTemplateArgs)
    return nullptr;
  const Lookup l = objectType ? instanceMember(objectType, name.parts[0].symbol, 0) : Lookup{};
  return l.decl && l.decl->kind == NodeKind::VariableDecl && !(l.decl->flags & (DF_Static | DF_Typedef)) ? l.decl : nullptr;
}

auto GlobalScope::Impl::constPointsIntoStorage(Expr* e) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  // (One no walk typed, in a template's own body, may be a pointer too: its value says.)
  const Ty* t = e && e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr;
  return e && (!t || t->kind == TyKind::Pointer) && !constFrames().empty() && constPure(e);
}

auto GlobalScope::Impl::constPure(Expr* e, int depth) -> bool
{
  if (!e || depth > maxNestedLevels)
    return !e;
  // (a class's operator, its conversion and a constructor may change what they are given)
  auto runsCode = [&](const Expr* x) { return constMayRunCode(x); };
  auto castRunsCode = [&](const Expr* operand) {
    return e->ty && e->ty->isReference() ? operand && constOtherClass(operand->ty, e->ty->inner) : runsCode(e) || runsCode(operand);
  };
  switch (e->kind)
  {
    case NodeKind::NameExpr: case NodeKind::LiteralExpr: case NodeKind::ThisExpr: return true;
    case NodeKind::ParenExpr: return constPure(static_cast<ParenExpr*>(e)->inner, depth + 1);
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      return constPure(m->base, depth + 1) && !(m->op == P::Arrow && m->base && m->base->kind != NodeKind::ThisExpr && runsCode(m->base));
    }
    case NodeKind::IndexExpr:
    {
      auto* x = static_cast<IndexExpr*>(e);
      if (runsCode(x->base))
        return false;
      for (Expr* a : x->args)
        if (!constPure(a, depth + 1) || runsCode(a))
          return false;
      return constPure(x->base, depth + 1);
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      std::optional<P> op = constOperator(u->op, u->isKeyword);
      return op && *op != P::PlusPlus && *op != P::MinusMinus && u->call != OperatorCall::Function && constPure(u->operand, depth + 1) &&
             (*op == P::Amp || (u->operand && u->operand->kind == NodeKind::ThisExpr) || !runsCode(u->operand));
    }
    case NodeKind::BinaryExpr:
    {
      auto* b = static_cast<BinaryExpr*>(e);
      const bool builtin = P(b->op) == P::DotStar || (P(b->op) == P::Comma && b->call != OperatorCall::Function) ||
                           (b->call != OperatorCall::Function && b->call != OperatorCall::Rewritten && !runsCode(b->lhs) && !runsCode(b->rhs));
      return !b->isKeyword && !isAssignmentOperator(P(b->op)) && builtin && constPure(b->lhs, depth + 1) && constPure(b->rhs, depth + 1);
    }
    case NodeKind::CastExpr: return constPure(static_cast<CastExpr*>(e)->operand, depth + 1) && !castRunsCode(static_cast<CastExpr*>(e)->operand);
    case NodeKind::NamedCastExpr:
      return constPure(static_cast<NamedCastExpr*>(e)->operand, depth + 1) && !castRunsCode(static_cast<NamedCastExpr*>(e)->operand);
    case NodeKind::FunctionalCastExpr:
    case NodeKind::CallExpr:
    {
      Expr* operand = constNamedOperand(e, depth); // `T(x)` with T a reference type
      return operand && constPure(operand, depth + 1) && !castRunsCode(operand);
    }
    case NodeKind::ConditionalExpr:
    {
      auto* c = static_cast<ConditionalExpr*>(e);
      return constPure(c->cond, depth + 1) && !runsCode(c->cond) && constPure(c->then, depth + 1) && constPure(c->else_, depth + 1) &&
             !constOperandConverts(c->then, c) && !constOperandConverts(c->else_, c);
    }
    default: return false;
  }
}

auto GlobalScope::Impl::constPureScalar(Expr* e) -> bool
{
  return constPure(e) && !constMayRunCode(e);
}

auto GlobalScope::Impl::constMayRunCode(const Expr* x) -> bool
{
  const Ty* t = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
  return t && (t->kind == TyKind::Class || t->kind == TyKind::Lambda || !t->isKnown() || types.isDependent(t));
}

auto GlobalScope::Impl::constArrowOf(Expr* e, const ConstValue& v, const TypeContext& ctx, int depth, std::optional<ConstPlace> place) -> std::optional<ConstValue>
{
  if (!v.isObject() || !v.type || v.type->isBraceList() || types.unqualified(types.stripRef(v.type))->kind != TyKind::Class)
    return std::nullopt;
  Expr* source = nullptr;
  const uint8_t category = e ? constCategory(e, source) : 0;
  if (!place)
    place = e ? constOperandOf(e, v, ctx, depth).place : constReferredPlace(v, depth);
  Subst subst;
  FunctionDecl* arrow = constClassOperator(v.type, P::Arrow, {}, subst, depth, false, constObjectOf(e, v, place));
  if (!arrow || !constDefinition(arrow) || constChangesCopy(arrow, category, place))
    return std::nullopt;
  if (!place)
    place = constMaterialize(v, v.type);
  std::optional<ConstValue> self = place ? constRead(*place) : std::optional<ConstValue>(v);
  return constCallOn(arrow, subst, {}, &self, depth + 1, place ? &*place : nullptr);
}

auto GlobalScope::Impl::constArrowPointer(Expr* e, std::optional<ConstValue> v, const TypeContext& ctx, int depth, const std::optional<ConstPlace>& place) -> std::optional<ConstValue>
{
  for (int hops = 0; v && v->isObject() && hops < 16; ++hops)
    v = constArrowOf(hops ? nullptr : e, *v, ctx, depth, hops ? std::nullopt : place); // (a class an operator-> gives: its own operator-> run on it in turn)
  if (!v || !(v->isAddress() || v->isPointer()) || !v->type || types.unqualified(v->type)->kind != TyKind::Pointer)
    return std::nullopt;
  return v;
}

auto GlobalScope::Impl::constCallObject(Expr* object, CallExpr* c, const TypeContext& ctx, int depth, std::optional<ConstPlace>* returnPlace)
  -> std::optional<ConstValue>
{
  std::optional<ConstPlace> place;
  std::optional<ConstValue> self = constCallee(object, ctx, depth, place);
  return self ? constCallObjectValue(*self, place, c, ctx, depth, returnPlace) : std::nullopt;
}

auto GlobalScope::Impl::constCallee(Expr* callee, const TypeContext& ctx, int depth, std::optional<ConstPlace>& place) -> std::optional<ConstValue>
{
  // Until 2026-12-22 the place of an object that a call gives or that is written with more than its name was not looked
  // for: `(*counter)()`, `counters[1]()`, `(counter)()` and `holder.get()()` changed a copy, silently.
  Expr* bare = callee;
  while (bare->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(bare)->inner)
    bare = static_cast<ParenExpr*>(bare)->inner;
  std::optional<ConstValue> ran;
  setCallPlaceRan(false);
  place = constPlaceOf(callee, ctx, depth + 1, true, &ran);
  if (place)
    return constRead(*place);
  if (ran)
    return ran;
  const bool reference = callee->ty && (callee->ty->isReference() || bare->kind == NodeKind::ConditionalExpr);
  if (constCallPlaceRan && reference && !constPure(callee))
    return std::nullopt; // (it ran, and gave nothing: never run twice)
  return constValue(callee, ctx, depth + 1);
}

auto GlobalScope::Impl::constCallsValue(CallExpr* c, const TypeContext& ctx) -> bool
{
  if (!c->callee)
    return false;
  if (c->callee->kind == NodeKind::MemberExpr)
  {
    auto* m = static_cast<MemberExpr*>(c->callee);
    return m->resolved && m->resolved->kind == NodeKind::VariableDecl && !(m->resolved->flags & DF_Typedef);
  }
  if (c->callee->kind != NodeKind::NameExpr)
    return true;
  Decl* d = static_cast<NameExpr*>(c->callee)->resolved;
  return constLocal(c->callee, ctx) || (d && (d->kind == NodeKind::ParamDecl || (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef)) ||
                                              (d->kind == NodeKind::TemplateParamDecl && !static_cast<TemplateParamDecl*>(d)->isType)));
}

auto GlobalScope::Impl::constReturnedPlace(ConstFlow flow, const std::optional<ConstPlace>& place, const std::optional<ConstValue>& result, const Ty* returns, int depth)
  -> std::optional<ConstValue>
{
  if (flow != ConstFlow::Returned)
    return std::nullopt;
  if (place)
    return ConstValue::integer(0, types.voidType());
  return result && returns ? constConvertTo(result, returns, depth + 1) : result; // a constant's value (the return statement's)
}

auto GlobalScope::Impl::constCallObjectValue(const ConstValue& object, std::optional<ConstPlace> place, CallExpr* c, const TypeContext& ctx, int depth,
                                              std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  std::optional<ConstValue> self = object;
  Expr* source = nullptr;
  const uint8_t category = c->callee ? constCategory(c->callee, source) : 0;
  if (self->isObject() && self->type)
    if (LambdaExpr* l = lambdaOf(types.unqualified(types.stripRef(self->type))))
    {
      if (!place && category == 0 && self->parts && !self->parts->empty())
        place = constMaterialize(*self, self->type); // (`make()(5)`: the closure is a temporary, what it holds has an address)
      return constCallClosure(l, *self, c, ctx, depth, place ? &*place : nullptr, returnPlace); // `twice(5)`: a closure's body, its captures bound
    }
  if (!self->isObject() || !self->type || self->type->isBraceList() || types.unqualified(types.stripRef(self->type))->kind != TyKind::Class)
    return std::nullopt;
  if (!place)
    place = constReferredPlace(*self, depth);
  const bool copied = !place && category != 0;
  if (!place)
    place = constMaterialize(*self, self->type);
  // The call operator of a closure that the class derives from (`struct Overload : Ts... { using Ts::operator()...; }`): the
  // lambda's body, its captures the base's. Until 2026-12-29 no object of such a class was a constant, nor was a call of one.
  if (const ClosureCall* closure = maybeClosureCall(c->callOperator) ? closureCallOf(c->callOperator) : nullptr)
  {
    LambdaExpr* l = lambdaOf(closure->closure);
    if (!l || (copied && l->isMutable))
      return std::nullopt;
    const ConstObject whole{*self, category, place, nullptr};
    const std::optional<ConstObject> base = constBaseObject(whole, closure->closure, depth);
    return base ? constCallClosure(l, base->value, c, ctx, depth, base->at ? &*base->at : nullptr, returnPlace) : std::nullopt;
  }
  // The function that the walk chose, whose parameters are made with their arguments; else the one that the values choose.
  Subst subst;
  FunctionDecl* call = c->callOperator && c->callOperator->parent && c->callOperator->parent->ownScope && constOrderTells(c->args) ? c->callOperator : nullptr;
  if (call)
  {
    std::vector<const Ty*> given;
    for (Expr* a : c->args)
      given.push_back(constOperandGivenType(a));
    if (const Ty* in = memberInstance(self->type, call, given, c->callee ? constObjectOf(c->callee, *self, place) : nullptr))
      subst = memberSubst(in, call->parent->ownScope, depth + 1);
    else
      call = nullptr;
  }
  const ConstParameters parameters = call ? constParametersOf(c, call, subst, depth) : ConstParameters();
  if (parameters.empty())
    call = nullptr;
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  std::vector<const Ty*> elementTypes;
  if (!constArguments(c->args, ctx, depth, values, &places, &categories, &elementTypes, &parameters))
    return std::nullopt;
  if (!call)
  {
    std::vector<const Ty*> argTypes;
    for (size_t i = 0; i < values.size(); ++i)
    {
      ConstOperand o{i < places.size() ? places[i] : std::nullopt, i < categories.size() ? categories[i] : uint8_t(0)};
      argTypes.push_back(constOperandType(values[i], &o));
    }
    subst = Subst{};
    call = constClassOperator(self->type, P::LParen, argTypes, subst, depth, true, c->callee ? constObjectOf(c->callee, *self, place) : nullptr);
  }
  if (!call || !constDefinition(call) || (copied && constChangesCopy(call, category, std::nullopt)))
    return std::nullopt;
  if (!call->templateParams.empty())
  {
    // `less(a, b)` of a Less<>, sort's default comparator: an operator() template, its own
    // parameters deduced from the arguments (it was run unbound, so sort was no constant).
    LocalStack own(call);
    if (!constBindTemplate(call, {}, c, values, ctx, depth, subst, own, &categories, &elementTypes))
      return std::nullopt;
  }
  return constCallOn(call, subst, values, &self, depth + 1, place ? &*place : nullptr, &places, &categories, returnPlace);
}

auto GlobalScope::Impl::constPlaceOf(Expr* e, const TypeContext& ctx, int depth, bool calls, std::optional<ConstValue>* ran) -> std::optional<ConstPlace>
{
  const bool keeps = constTakeKeeps();
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || depth > maxNestedLevels)
    return std::nullopt;
  if (e->kind == NodeKind::ThisExpr)
    if (std::optional<ConstPlace> self = constThisPlace(ctx); self && self->type && types.unqualified(types.stripRef(self->type))->kind == TyKind::Enum)
      return self; // `this = None;` in a kpp enum's constructor: the value it makes (constEnumConstruct)
  if (e->kind == NodeKind::NameExpr)
  {
    if (std::optional<ConstPlace> local = constLocal(e, ctx))
      return local;
    Decl* d = static_cast<NameExpr*>(e)->resolved;
    std::optional<ConstPlace> self = constThisPlace(ctx);
    std::optional<ConstValue> object = self && !d && !static_cast<NameExpr*>(e)->name.requiresThis ? constRead(*self) : std::nullopt;
    if (object && object->isObject())
      d = constFieldNamed(nullptr, static_cast<NameExpr*>(e)->name, object->type);
    if (self && d && d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::ClassDecl && !(d->flags & DF_Static))
    {
      if (!object)
        object = constRead(*self);
      if (!object || !object->isObject())
        return std::nullopt;
      const Ty* holder = object->type;
      ConstPath through = constQualifierPath(holder, static_cast<NameExpr*>(e)->name, ctx, depth);
      if (std::optional<ConstPath> path = constNamedField(holder, d, through))
      {
        self->path.append(through.begin(), through.end());
        self->path.append(path->begin(), path->end());
        self->type = constPartType(holder, *path, path->size(), 0);
        self->bits = constBitsOf(holder, d);
        return constThroughReference(*self, depth);
      }
    }
    return std::nullopt;
  }
  // `a ?: b`: a itself, where it was evaluated; a temporary that a reference is bound to through the conditional lives as long
  if (e->kind == NodeKind::HeldExpr)
  {
    const ParenExpr* holder = static_cast<HeldExpr*>(e)->holder;
    if (auto it = constHeldOperands().find(holder); it != constHeldOperands().end() && it->second.at)
    {
      if (keeps && it->second.category == 0)
        it->second.at->binding().kept = true;
      return it->second.at;
    }
    return constPure(holder->inner) ? constPlaceOf(holder->inner, ctx, depth + 1, calls, ran) : std::nullopt;
  }
  if (e->kind == NodeKind::ConditionalExpr)
  {
    // `c ? a : b` of two lvalues (an lvalue itself): the place of the one the condition picks, which
    // a reference bound to it refers to (`const int& r = c ? a : b;` followed a's later changes at run
    // time and was a copy here: language/consteval_reference_to_conditional_lvalue). A condition
    // with a side effect only for a caller that takes a value in the place's stead (ran), never to evaluate it again.
    auto* c = static_cast<ConditionalExpr*>(e);
    const bool pure = constPureScalar(c->cond);
    Expr* source = nullptr;
    if (!c->then || !c->else_ || !c->ty || !c->then->ty || !c->else_->ty || (!pure && !(calls && ran)) || constCategory(c, source) == 0)
      return std::nullopt; // (a value of its own)
    // (`first ? text : wrapper`: a conversion function gives the place, and is run by a caller that asks for a call's)
    const bool converts = constOperandConverts(c->then, c) || constOperandConverts(c->else_, c);
    if (converts && !calls)
      return std::nullopt;
    ConstObject operand;
    std::optional<bool> holds;
    {
      const Restore requiredRestore(constRequired);
      constRequired = true;
      holds = constConditionOf(c, ctx, depth, operand);
    }
    std::optional<HeldConstant> held;
    if (holds)
      held.emplace(c->cond, operand);
    Expr* picked = !holds ? nullptr : *holds ? c->then : c->else_;
    if (picked && constOperandConverts(picked, c))
      return constOperandPlace(picked, c->ty, ctx, depth + 1);
    while (picked && picked->kind == NodeKind::ParenExpr)
      picked = static_cast<ParenExpr*>(picked)->inner;
    if (picked && picked->kind == NodeKind::CallExpr && constCategory(picked, source) == 2)
      picked = source; // (`c ? move(a) : move(b)`)
    if (!pure)
      setCallPlaceRan(false);
    std::optional<ConstPlace> place = picked ? constKeeping(keeps, [&] { return constPlaceOf(picked, ctx, depth + 1, calls, ran); }) : std::nullopt;
    if (place)
    {
      place->bitField = place->givesValue() || isBitField(*holds ? c->else_ : c->then, ctx.subst, depth + 1);
      // The part of it that the conditional names: of a class and one derived from it, the base's (`c ? derived : base`).
      const Ty* want = types.unqualified(types.stripRef(c->ty));
      const Ty* have = place->type ? types.unqualified(types.stripRef(place->type)) : nullptr;
      if (have && have != want && have->kind == TyKind::Class && isObjectType(want))
      {
        std::optional<ConstPath> base = constBasePath(have, want, depth + 1);
        if (!base)
          return std::nullopt;
        place->path.append(base->begin(), base->end());
        place->type = want;
      }
      place->readOnly = place->readOnly || types.stripRef(c->ty)->isConst;
    }
    if (pure)
      return place;
    if (picked && !place && !*ran && !constCallPlaceRan)
    {
      place = constPure(picked) ? constStaticPlace(picked, ctx, depth + 1) : std::nullopt;
      if (!place)
        *ran = constConditionalPart(constValue(picked, ctx, depth + 1), c, depth);
    }
    setCallPlaceRan(true); // (the condition was evaluated here: never a second time)
    return place;
  }
  // (`**whole = 5`, whole a pointer to an array: `*whole` converts to the pointer to its first element)
  auto dereferencesArray = [&](Expr* x) {
    const Ty* t = x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
    return t && t->kind == TyKind::Array && !constFrames().empty() && constPure(x);
  };
  if (e->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(e)->op) == P::Star && !static_cast<UnaryExpr*>(e)->isKeyword &&
      static_cast<UnaryExpr*>(e)->operand && static_cast<UnaryExpr*>(e)->operand->kind == NodeKind::ThisExpr)
    return constThisPlace(ctx); // `*this`
  if (e->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(e)->op) == P::Star && !static_cast<UnaryExpr*>(e)->isKeyword &&
      !static_cast<UnaryExpr*>(e)->postfix && static_cast<UnaryExpr*>(e)->operand &&
      (constPointsIntoStorage(static_cast<UnaryExpr*>(e)->operand) || (calls && !constFrames().empty()) || dereferencesArray(static_cast<UnaryExpr*>(e)->operand)))
  {
    // (`*this->slotAt(i)` where a place is needed (a reference result): the call evaluated once.)
    // `*p` with p pointing at an object of the evaluation; at a constant's, its value (ran). `*it`,
    // `*optional`: what the class's operator* refers to, run on the operand where it is, a prvalue
    // as a temporary of the full expression (`*list.begin()`: it was a copy of the element).
    Expr* operand = static_cast<UnaryExpr*>(e)->operand;
    bool pure = constPure(operand);
    std::optional<ConstPlace> object;
    const std::optional<std::optional<ConstValue>> placed = calls ? constPlacedOperand(operand, ctx, depth, object) : std::nullopt;
    if (!placed && pure && calls && !dereferencesArray(operand))
      object = constPlaceOf(operand, ctx, depth + 1, calls);
    std::optional<ConstValue> p = placed ? *placed : object ? constRead(*object) : constValue(operand, ctx, depth + 1);
    if (!pure || placed)
      setCallPlaceRan(true); // (evaluated here: never a second time)
    if (const bool object_ = calls && p && p->isObject() && constObjectClass(*p) && constObjectClass(*p)->kind == TyKind::Class; object_)
      if (UnaryExpr* u = constDecidedOperator(static_cast<UnaryExpr*>(e), ctx); u && u->call == OperatorCall::Builtin)
      {
        // `*scoped = 5`: the pointer that it converts to
        const ConstOperand at = constOperandOf(operand, *p, ctx, depth, placed.has_value(), object);
        p = constPointerOf(constOperandObject(*p, &at, operand), false, depth);
        setCallPlaceRan(true);
      }
    if (p && p->isAddress() && p->target->storage)
      return constStoragePlace(*p, "a use of", depth);
    if (p && p->isAddress() && p->target->decl && p->target->decl->kind == NodeKind::VariableDecl)
    {
      // (its place among the statics, as an element's is, `p[i]` below)
      if (constAddressDereferenceable(*p, depth))
        if (std::optional<ConstPlace> object = constStaticTargetPlace(*p->target, constPointedType(*p, depth), depth))
          return object;
      if (ran)
        *ran = constReadTarget(*p, depth + 1); // what a variable of static storage duration holds
      return std::nullopt;
    }
    if (calls && p && p->isObject() && p->type && !p->type->isBraceList() && types.unqualified(types.stripRef(p->type))->kind == TyKind::Class)
    {
      const ConstOperand at = constOperandOf(operand, *p, ctx, depth, placed.has_value(), object);
      ConstOperand result;
      std::optional<std::optional<ConstValue>> called = constUnaryOperator(static_cast<UnaryExpr*>(e), P::Star, *p, at, ctx, depth, &result);
      setCallPlaceRan(constCallPlaceRan || called); // (evaluated here: never a second time)
      if (called && *called && result.place)
        return result.place;
      if (called && ran)
        *ran = *called; // (a proxy's operator* giving a value: a temporary, its value)
    }
    if (ran && p && p->isPointer())
      *ran = constDeref(*p); // (`*name()`: a pointer into a value no place holds, a string literal's: that value)
    return std::nullopt;
  }
  if (e->kind == NodeKind::MemberExpr)
  {
    auto* m = static_cast<MemberExpr*>(e);
    Decl* d = m->resolved;
    if ((d && (d->kind != NodeKind::VariableDecl || (d->flags & DF_Static))) || m->dynamicMember)
      return std::nullopt;
    std::optional<ConstPlace> base;
    std::optional<ConstValue> baseRan; // (the object a call gave as its value alone: the member's value, the call never run again)
    if (m->base && m->base->kind == NodeKind::ThisExpr && m->op == P::Arrow)
      base = constThisPlace(ctx);
    else if (m->op == P::Dot) // (what a reference member refers to is no part of the object: `Line{Text("a")}.text` ends with the statement)
      base = constKeeping(keeps && isMemberPart(m), [&] { return constPlaceOfObject(m->base, ctx, depth, calls, ran ? &baseRan : nullptr); });
    else if (m->base && ((!constFrames().empty() && constPure(m->base)) || calls))
    {
      std::optional<ConstPlace> object;
      std::optional<std::optional<ConstValue>> placed = calls ? constPlacedOperand(m->base, ctx, depth, object) : std::nullopt;
      if (std::optional<ConstValue> p = placed ? *placed : constValue(m->base, ctx, depth + 1))
      {
        std::optional<ConstValue> q;
        if (p->isAddress() && p->target->storage)
          base = constStoragePlace(*p, "a use of", depth); // `p->m`, p pointing at an object of the evaluation
        else if (calls && !constPure(m->base) && p->isAddress() && p->target->decl && p->target->decl->kind == NodeKind::VariableDecl && constAddressDereferenceable(*p, depth))
          base = constStaticTargetPlace(*p->target, constPointedType(*p, depth), depth); // `find(2)->m`: at a variable of static storage
        else if (q = constArrowPointer(m->base, p, ctx, depth, object); q && q->isAddress() && q->target->storage)
          base = constStoragePlace(*q, "a use of", depth); // `at->second`: through the iterator's operator-> (a class one gives: its own in turn)
        else if (q && !q->isAddress() && ran && (p->isObject() || !constPure(m->base)))
          baseRan = constDeref(*q); // (what a pointer into a copy points at: the call never run again)
        else if (q && q->isAddress() && ran && (p->isObject() || !constPure(m->base)))
          baseRan = constReadTarget(*q, depth + 1);
        if (p->isObject())
          setCallPlaceRan(true); // (its class's operator-> ran: never a second time)
      }
    }
    if (!base && !baseRan)
      return std::nullopt;
    std::optional<ConstValue> object = base ? constRead(*base) : baseRan;
    // (`current().m` of a variable no constant expression reads, `State state;`: its place all the same)
    bool unread = base && calls && !object && base->type && types.unqualified(base->type)->kind == TyKind::Class && base->env == &constStatics().bindings;
    if (unread)
      object = ConstValue::object(base->type, {});
    if (!object || !object->isObject())
      return std::nullopt;
    d = constFieldNamed(d, m->member, object->type);
    const Ty* holder = object->type;
    ConstPath through = constQualifierPath(holder, m->member, ctx, depth, true);
    std::optional<ConstPath> path = d ? constNamedField(holder, d, through) : std::nullopt;
    if (!path)
      return std::nullopt;
    if (!base)
    {
      path->prepend(through.begin(), through.end());
      std::optional<ConstValue> part = constPart(*object, *path);
      *ran = part && constRefersTo(*part, constPartType(holder, *path, path->size(), 0)) ? constReadTarget(*part, depth + 1) : part;
      return std::nullopt;
    }
    base->path.append(through.begin(), through.end());
    base->path.append(path->begin(), path->end());
    // (by the path: an inherited member's type is under its base's arguments, not holder's)
    base->type = constPartType(holder, *path, path->size(), 0);
    base->bits = constBitsOf(holder, d);
    base->mutablePart = base->mutablePart || (d->flags & DF_Mutable);
    if (unread && (!base->type || base->type->isReference()))
      return std::nullopt; // (what its reference member refers to is not known)
    return constThroughReference(*base, depth, calls);
  }
  if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
      (P(static_cast<BinaryExpr*>(e)->op) == P::DotStar || P(static_cast<BinaryExpr*>(e)->op) == P::ArrowStar))
  {
    // `c.*pa`, `p->*pa` with pa a pointer to a data member: that member of the object, a place a
    // write goes to (`c.*pa = 7`, `++(c.*pa)`; it was only read: constMemberPointerRead).
    auto* b = static_cast<BinaryExpr*>(e);
    std::optional<ConstPlace> base;
    std::optional<ConstValue> baseRan; // (the object a call gave as its value alone)
    if (P(b->op) == P::DotStar)
      base = constKeeping(keeps, [&] { return constPlaceOfObject(b->lhs, ctx, depth, calls, ran ? &baseRan : nullptr); });
    else if (!constFrames().empty() && constPure(b->lhs))
      if (std::optional<ConstValue> p = constValue(b->lhs, ctx, depth + 1); p && p->isAddress() && p->target->storage)
        base = constStoragePlace(*p, "a use of", depth); // `p->*pa`, p pointing at an object of the evaluation
    std::optional<ConstValue> member = (base || baseRan) && constPure(b->rhs) ? constValue(b->rhs, ctx, depth + 1) : std::nullopt;
    if (!member || !member->isMemberPointer() || !member->target->decl || member->target->decl->kind != NodeKind::VariableDecl)
      return std::nullopt;
    std::optional<ConstValue> object = base ? constRead(*base) : baseRan;
    if (!object || !object->isObject())
      return std::nullopt;
    std::optional<ConstPath> path = constFieldPath(object->type, *member->target);
    if (!path)
      return std::nullopt;
    if (!base)
    {
      *ran = constPart(*object, *path);
      return std::nullopt;
    }
    base->path.append(path->begin(), path->end());
    base->type = constPartType(object->type, *path, path->size(), 0);
    base->bits = constBitsOf(member->target->owner ? member->target->owner : object->type, member->target->decl);
    return constThroughReference(*base, depth);
  }
  if (e->kind == NodeKind::IndexExpr)
  {
    auto* x = static_cast<IndexExpr*>(e);
    const bool converts = x->args.size() == 1 && constSubscriptConverts(x, depth);
    if (x->args.size() != 1 || (converts && !calls))
      return std::nullopt;
    const Ty* bt = x->base && x->base->ty ? types.unqualified(types.stripRef(x->base->ty)) : nullptr;
    bool pointer = bt && bt->kind == TyKind::Pointer && !types.isDependent(bt);
    if (converts || constPointsIntoStorage(x->base) || (calls && pointer && !constFrames().empty()))
    {
      // `p[i]`, `this->data()[index]` (String's operator[]): p pointing into an array of the
      // evaluation, evaluated once; into a constant's, the element's value (ran).
      bool pure = !converts && constPure(x->base) && constPureScalar(x->args[0]);
      std::optional<ConstValue> index = x->indexFirst ? constIndexValue(x->args[0], ctx, depth + 1) : std::nullopt; // (`2[p]`: from the left)
      std::optional<ConstValue> p;
      if (!x->indexFirst || index)
      {
        const std::optional<ConstObject> object = converts ? constGiven(x->base, ctx, depth + 1) : std::nullopt;
        p = !converts ? constValue(x->base, ctx, depth + 1) : object ? constPointerOf(*object, true, depth) : std::nullopt;
      }
      if (!pure)
        setCallPlaceRan(true); // (evaluated here: never a second time)
      if (p && p->isAddress() && (p->target->storage || (p->target->decl && p->target->decl->kind == NodeKind::VariableDecl)))
      {
        if (!x->indexFirst)
          index = constIndexValue(x->args[0], ctx, depth + 1);
        if (!index || index->kind != ConstValue::Kind::Int)
          return std::nullopt;
        std::optional<ConstValue> moved = constAddressMove(*p, index->i, depth);
        if (moved && !moved->target->storage)
        {
          // An element of a variable of static storage (`span[1]` of a Span of a static array, Span's operator[]): its
          // place among the statics, which no write reaches, so that `&span[1] == &tiles[1]` (until 2026-12-02 its value
          // alone, ran: no constant).
          if (constAddressDereferenceable(*moved, depth))
            if (std::optional<ConstPlace> element = constStaticTargetPlace(*moved->target, constPointedType(*moved, depth), depth))
              return element;
          if (ran && constAddressDereferenceable(*moved, depth))
            *ran = constReadTarget(*moved, depth + 1);
          return std::nullopt;
        }
        return moved ? constStoragePlace(*moved, "a use of", depth) : std::nullopt;
      }
      if (!pure)
      {
        // (`name()[1]`: a pointer into a value no place holds, a string literal's or an InitializerList's: the element's value)
        if (!x->indexFirst && ran && p && p->isPointer())
          index = constIndexValue(x->args[0], ctx, depth + 1);
        if (const std::optional<ConstValue> at = index && ran && p && p->isPointer() ? constPointerArith(P::Plus, *p, *index) : std::nullopt)
          *ran = constDeref(*at);
        return std::nullopt;
      }
    }
    std::optional<ConstValue> baseRan;
    const bool pureIndex = bt && bt->kind == TyKind::Class ? constPure(x->args[0]) : constPureScalar(x->args[0]); // (a class's operator[] takes an object)
    std::optional<ConstValue>* baseValue = calls || (ran && pureIndex) ? &baseRan : nullptr;
    const bool element = bt && (bt->kind == TyKind::Array || Walker::typedUnionOf(bt));
    std::optional<ConstPlace> base = constKeeping(keeps && element, [&] { // (of an array, or a typed union's alternative: a part of it)
      return bt && bt->kind == TyKind::Class ? constPlaceOfObject(x->base, ctx, depth, calls, baseValue) // (`make()[1] = 5`: a temporary)
                                             : constPlaceOf(x->base, ctx, depth + 1, calls, baseValue);
    });
    if (!base && baseRan && !(ran && pureIndex))
    {
      if (!constPure(x->base))
      {
        setCallPlaceRan(true); // (evaluated, and no place of it: never a second time)
        return std::nullopt;
      }
      baseRan.reset();
    }
    if (!base && baseRan && baseRan->isObject() && baseRan->type && types.unqualified(types.stripRef(baseRan->type))->kind == TyKind::Array)
      if (std::optional<ConstValue> at = constIndexValue(x->args[0], ctx, depth + 1); at && at->kind == ConstValue::Kind::Int && at->i >= 0)
      {
        *ran = constPart(*baseRan, {size_t(at->i)}); // (an element of an array a call gave as its value alone)
        return std::nullopt;
      }
    // (`return tiles[i++];`: an element of a variable of static storage, its index evaluated once; `SQUARES[1].area()` of a static
    // std::Array of a class with virtual functions: the element where it stands)
    if (!base && !baseRan && calls && x->base && x->base->ty && constPure(x->base))
      if (const Ty* of = types.unqualified(types.stripRef(x->base->ty)); of->kind == TyKind::Array ? !pureIndex
                                                                                                   : of->kind == TyKind::Class && constPolymorphic(e->ty))
        base = constStaticPlace(x->base, ctx, depth + 1);
    std::optional<ConstValue> array = base ? constRead(*base) : std::nullopt;
    if (base && calls && !array && base->type && types.unqualified(base->type)->kind == TyKind::Array && base->env == &constStatics().bindings)
    {
      const std::optional<ConstValue> index = constIndexValue(x->args[0], ctx, depth + 1);
      if (!pureIndex)
        setCallPlaceRan(true); // (evaluated here: never a second time)
      if (!index || index->kind != ConstValue::Kind::Int || index->i < 0 || uint64_t(index->i) >= types.unqualified(base->type)->count)
        return std::nullopt;
      base->path.push_back(size_t(index->i)); // (of one no constant expression reads: its place all the same)
      base->type = types.unqualified(base->type)->inner;
      base->bits = 0;
      return base;
    }
    const Ty* at = array && array->type ? types.unqualified(array->type) : nullptr;
    bool classObject = array && array->isObject() && at && at->kind == TyKind::Class && !at->isBraceList();
    if (const std::optional<ConstUnion> u = classObject ? constUnion(at, depth) : std::nullopt)
    {
      // `v[V::Number]` of a typed union (design.md 8.5): the alternative the enumerator names, which
      // the union must hold (it was no constant at compile time).
      const std::optional<ConstValue> which = constAlternativeNamed(x->args[0], ctx, depth + 1);
      const std::optional<ConstValue> tag = constUnionTag(*array, depth);
      if (!tag || !which || which->kind != ConstValue::Kind::Int || which->i < 0 || !u->alternative(size_t(which->i)))
        return std::nullopt;
      if (tag->i != which->i)
      {
        if (constWhy().empty())
          constWhy() = "the typed union holds another alternative";
        return std::nullopt;
      }
      return constAlternativePlace(*u, *base, size_t(which->i));
    }
    if (!base || (classObject && !calls))
      return std::nullopt; // (no call here: its index is not evaluated either, a String key never made and lost)
    // (The key where it is, a prvalue's as a temporary of the full expression, destroyed at its end:
    // `String("b")`'s heap block was never freed.)
    ConstOperand key;
    std::optional<ConstValue> index = !classObject                       ? constIndexValue(x->args[0], ctx, depth + 1)
                                    : constIsScalarOperand(x->args[0]) ? constScalarOperand(x->args[0], ctx, depth, key)
                                                                         : constOperand(x->args[0], ctx, depth, key);
    if (!pureIndex)
      setCallPlaceRan(true); // (evaluated here: never a second time)
    if (!index)
      return std::nullopt;
    if (classObject)
    {
      // `result[i]` of an Array, `names[String("b")]` of a Map (a key of any type: it was an
      // integer's only, so a Map keyed by String was no constant): the element its operator[]
      // refers to.
      Subst subst;
      std::vector<const Ty*> indexType{x->args[0]->ty ? argumentType(x->args[0], x->args[0]->ty, types) : nullptr};
      FunctionDecl* f = constPlaceMember(at, opSymbols[uint32_t(P::LBracket)], 1, base->writable(), subst, depth + 1, nullptr, &indexType);
      std::vector<uint8_t> categories{key.category};
      std::vector<std::optional<ConstPlace>> places{key.place};
      return f && f->templateParams.empty() ? constCallPlace(f, subst, {*index}, *base, depth + 1, &places, &categories, ran) : std::nullopt;
    }
    if (index->kind != ConstValue::Kind::Int || !array || !array->isObject() || !at || at->kind != TyKind::Array || index->i < 0 ||
        uint64_t(index->i) >= array->parts->size())
      return std::nullopt;
    base->path.push_back(size_t(index->i));
    base->type = at->inner;
    base->bits = 0;
    return base;
  }
  if (calls && e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword &&
      (isAssignmentOperator(P(static_cast<BinaryExpr*>(e)->op)) || P(static_cast<BinaryExpr*>(e)->op) == P::Comma))
  {
    // `(a = 3)`, `a += 1`: the left operand's object, once assigned; `(x, a)`: the right operand's,
    // x evaluated first. A reference bound to one was a copy of the value.
    auto* b = static_cast<BinaryExpr*>(e);
    Expr* source = nullptr;
    if (P(b->op) == P::Comma ? b->call == OperatorCall::Function || constCategory(b->rhs, source) == 0 : constCategory(b, source) == 0)
      return std::nullopt; // (a class's operator, or a prvalue: no place)
    if (P(b->op) == P::Comma)
    {
      std::optional<ConstValue> discarded = constValue(b->lhs, ctx, depth + 1);
      constTemporary(b->lhs, discarded);
      setCallPlaceRan(false);
      std::optional<ConstPlace> at = discarded ? constKeeping(keeps, [&] { return constPlaceOf(b->rhs, ctx, depth + 1, calls, ran); }) : std::nullopt;
      if (discarded && !at && !constCallPlaceRan && !(ran && *ran))
      {
        at = constPure(b->rhs) ? constStaticPlace(b->rhs, ctx, depth + 1) : std::nullopt; // `(count(), GLOBAL)`
        if (!at && ran)
          *ran = constValue(b->rhs, ctx, depth + 1);
      }
      setCallPlaceRan(true); // (evaluated here: never a second time)
      return at;
    }
    std::optional<ConstPlace> where;
    std::optional<ConstValue> v = constAssign(b, ctx, depth + 1, &where);
    if (v && !where && ran)
      *ran = v;
    setCallPlaceRan(true);
    return v ? where : std::nullopt;
  }
  if (calls && e->kind == NodeKind::FoldExpr)
  {
    // `(x, ...)`, `(log << ... << x)`: what the last step gives, where it is
    if (Expr* source = nullptr; constCategory(e, source) == 0)
      return std::nullopt;
    ConstOperand result;
    std::optional<ConstValue> v = constFold(static_cast<FoldExpr*>(e), ctx, depth + 1, &result);
    if (v && !result.place && ran)
      *ran = v;
    setCallPlaceRan(true); // (evaluated here: never a second time)
    return v ? result.place : std::nullopt;
  }
  auto ofEnum = [&](UnaryExpr* u) -> std::optional<ConstPlace> {
    ConstOperand result;
    std::optional<std::optional<ConstValue>> called = constEnumUnary(u, P(u->op), ctx, depth, &result);
    if (called)
      setCallPlaceRan(true); // (evaluated here: never a second time)
    if (called && *called && !result.place && ran)
      *ran = *called;
    return called && *called ? result.place : std::nullopt;
  };
  if (calls && e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword && !static_cast<UnaryExpr*>(e)->postfix &&
      (P(static_cast<UnaryExpr*>(e)->op) == P::PlusPlus || P(static_cast<UnaryExpr*>(e)->op) == P::MinusMinus))
  {
    // `++a`: its operand's object, once stepped (a copy of the value before), or what the operator function's reference
    // refers to; nothing of what it returns by value.
    auto* u = static_cast<UnaryExpr*>(e);
    if (Expr* source = nullptr; u->call == OperatorCall::Function && constCategory(u, source) == 0)
      return std::nullopt;
    if (u->operand && u->operand->ty && types.unqualified(types.stripRef(u->operand->ty))->kind == TyKind::Enum)
      return ofEnum(u);
    std::optional<ConstPlace> where;
    std::optional<ConstValue> v = constIncrement(u, P(u->op) == P::PlusPlus, ctx, depth + 1, &where);
    if (v && !where && ran)
      *ran = v;
    setCallPlaceRan(true); // (evaluated here: never a second time)
    return v ? where : std::nullopt;
  }
  if (auto* u = calls && e->kind == NodeKind::UnaryExpr && constCallsForReference(e) ? static_cast<UnaryExpr*>(e) : nullptr;
      u && u->operand && u->operand->ty && types.unqualified(types.stripRef(u->operand->ty))->kind == TyKind::Enum)
    return ofEnum(u); // `~flags`, `flag++`, of an operator function that gives a reference
  if (auto* u = calls && e->kind == NodeKind::UnaryExpr && constCallsForReference(e) ? static_cast<UnaryExpr*>(e) : nullptr;
      u && !u->postfix && (P(u->op) == P::Minus || P(u->op) == P::Plus || P(u->op) == P::Tilde || P(u->op) == P::Bang))
  {
    // `~holder` of a class whose operator~ gives a reference: what it refers to, as `*holder` above.
    ConstOperand operand;
    std::optional<ConstValue> v = constOperand(u->operand, ctx, depth, operand);
    setCallPlaceRan(true); // (evaluated here: never a second time)
    if (!v || !v->isObject() || !v->type || v->type->isBraceList() || types.unqualified(types.stripRef(v->type))->kind != TyKind::Class)
      return std::nullopt;
    ConstOperand result;
    std::optional<std::optional<ConstValue>> called = constUnaryOperator(u, P(u->op), *v, operand, ctx, depth, &result);
    setCallPlaceRan(true);
    if (called && *called && result.place)
      return result.place;
    if (called && ran)
      *ran = *called;
    return std::nullopt;
  }
  if (e->kind == NodeKind::NamedCastExpr && static_cast<NamedCastExpr*>(e)->castKind == Kw::dynamic_cast_)
  {
    // `dynamic_cast<Dog&>(animal)`: the complete object's part of class Dog, where it is (it was
    // no place: a reference bound to it was no constant).
    auto* c = static_cast<NamedCastExpr*>(e);
    const Ty* t = c->type ? convertType(c->type, ctx, depth + 1) : nullptr;
    if (!t || !t->isReference() || !t->inner || !t->inner->isKnown() || types.isDependent(t))
      return std::nullopt;
    std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOf(c->operand, ctx, depth + 1, calls, ran); });
    if (!at && constPure(c->operand))
      at = constStaticPlace(c->operand, ctx, depth + 1);
    if (!at || !at->type)
      return std::nullopt;
    const ConstPlace whole = constDynamicPlace(*at, depth);
    std::optional<ConstPlace> part = constDynamicPart(whole, types.unqualified(t->inner), depth);
    if (!part && !constRead(whole))
      return std::nullopt;
    if (!part)
    {
      if (constWhy().empty())
        constWhy() = "a dynamic_cast to a reference to " + types.toString(types.unqualified(t->inner), &symbols) +
                     " of an object that is none (C++ throws bad_cast)";
      return std::nullopt;
    }
    part->readOnly = at->readOnly || t->inner->isConst;
    return part;
  }
  // `T(x)`, `T{x}` with T naming a reference type: a cast, and what a variable of that type is bound to
  const Ty* const byName = e->kind == NodeKind::FunctionalCastExpr ? constCastType(static_cast<FunctionalCastExpr*>(e), ctx, depth)
                         : e->kind == NodeKind::CallExpr && e->ty && e->ty->isKnown() && !types.isDependent(e->ty) ? e->ty : nullptr;
  Expr* const list = listByName(e, byName);
  Expr* const named = list ? constNamedBy(list, byName, depth) : castByName(e, byName);
  if (list && !named)
  {
    if (!calls || !constTempList() || !byName->isKnown() || types.isDependent(byName) || !(byName->kind == TyKind::RRef || byName->inner->isConst))
      return std::nullopt;
    std::optional<ConstValue> made = constKeeping(keeps, [&] { return constListedFor(byName, list, true, ctx, depth); });
    setCallPlaceRan(true);
    return made ? constMaterialize(*made, types.unqualified(byName->inner), keeps) : std::nullopt;
  }
  if (named || e->kind == NodeKind::CastExpr ||
      (e->kind == NodeKind::NamedCastExpr && (static_cast<NamedCastExpr*>(e)->castKind == Kw::static_cast_ || static_cast<NamedCastExpr*>(e)->castKind == Kw::const_cast_)))
  {
    // `(T&&)value` (forward's, move's), `static_cast<const Base&>(derived)`: the operand's object
    // (its base part) in another value category, which a reference bound to it refers to (it was a
    // copy, blind to the object's later changes: language/consteval_reference_through_cast).
    auto [written, operand] = constReferenceCast(e);
    const Ty* t = named ? byName : written ? convertType(written, ctx, depth + 1) : nullptr;
    if (named)
      operand = named;
    if (!t || !t->isReference() || !t->inner || !t->inner->isKnown() || types.isDependent(t))
      return std::nullopt;
    const Ty* want = types.unqualified(t->inner);
    const size_t temporaries = constTempCount();
    if (const Ty* given = calls && constTempList() && want->kind == TyKind::Class ? constGivenType(operand) : nullptr;
        given && !given->isBraceList() && !isObjectType(types.unqualified(types.stripRef(given))))
    {
      // `static_cast<const Text&>("a")`: a temporary, which a constructor makes
      std::optional<ConstValue> made = constInitialize(want, operand, ctx, depth + 1);
      setCallPlaceRan(true);
      return made && constIsObjectOf(*made, want) ? constMaterialize(*made, want, keeps) : std::nullopt;
    }
    std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOfObject(operand, ctx, depth, calls, ran); });
    if (!at && calls && constOtherClass(constGivenType(operand), want) && constPure(operand))
      at = constStaticPlace(operand, ctx, depth + 1); // (`static_cast<const Text&>(TITLE)`, whose conversion function runs)
    if (!at || !at->type)
      return std::nullopt;
    const Ty* have = types.unqualified(types.stripRef(at->type));
    if (want != have)
    {
      std::optional<ConstPath> base = constPartPath(have, want, depth + 1);
      if (!base && calls && constOtherClass(have, want))
      {
        // `static_cast<const Text&>(wrapper)`: what its conversion function refers to, or a temporary of the full expression
        Expr* source = nullptr;
        const std::optional<ConstValue> object = constPartOrUnset(*at);
        const std::optional<ConstBound> bound =
          object && constObjectClass(*object) ? constBoundFrom(t, ConstObject{*object, constCategory(operand, source), at, constGivenType(operand)}, true, depth + 1)
                                              : std::nullopt;
        setCallPlaceRan(true);
        constKeepNone(temporaries); // (the wrapper ends with the statement)
        if (bound && bound->temporary && bound->place)
          bound->place->binding().kept = keeps;
        return !bound ? std::nullopt : bound->made ? constMaterialize(*bound->made, want, keeps) : bound->place;
      }
      const bool constCast = e->kind == NodeKind::NamedCastExpr ? static_cast<NamedCastExpr*>(e)->castKind == Kw::const_cast_ : !list; // (which a C-style cast is first)
      const bool itself = !base && have->isScalar() && !at->givesValue() && (constCast ? types.similar(have, want) : types.referenceCompatible(have, t->inner));
      if (!base && !itself && calls && constTempList() && !(constCast && castNamesBytes(t, types.lref(have))))
        if (const std::optional<std::optional<ConstValue>> number = constScalarFor(*at, t, depth))
        {
          // `static_cast<const f64&>(count)`: a temporary of the full expression, the value converted
          setCallPlaceRan(true);
          constKeepNone(temporaries);
          return *number ? constMaterialize(**number, want, keeps) : std::nullopt;
        }
      if (!base && !itself && !constCast)
        if (std::optional<ConstPlace> derived = constDerivedPlace(*at, t, depth))
          return derived;
      if (!base && !itself)
        return std::nullopt; // (a cast to another type: no place of it here)
      if (base)
      {
        at->path.append(base->begin(), base->end());
        at->bits = 0;
      }
    }
    at->type = t->inner;
    at->readOnly = at->readOnly || t->inner->isConst;
    return at;
  }
  if (e->kind == NodeKind::BinaryExpr && calls && e->ty && e->ty->isReference() && e->ty->inner && !static_cast<BinaryExpr*>(e)->isKeyword &&
      !isAssignmentOperator(P(static_cast<BinaryExpr*>(e)->op)))
  {
    // `out << a`: the object an operator's reference result refers to (String's `<<` returns out).
    std::optional<ConstPlace> out;
    std::optional<ConstValue> value = constBinaryChain(static_cast<BinaryExpr*>(e), ctx, depth + 1, &out);
    if (constCallsForReference(e))
      setCallPlaceRan(true); // (evaluated here: never a second time)
    if (value && !out && ran)
      *ran = value; // (a reference the run holds no place of: what it refers to, as a value)
    if (!value || !out)
      return std::nullopt;
    out->type = e->ty->inner;
    out->readOnly = out->readOnly || e->ty->inner->isConst;
    return out;
  }
  if (e->kind == NodeKind::CallExpr && calls && e->ty && e->ty->isReference() && e->ty->inner && static_cast<CallExpr*>(e)->callee &&
      (static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr || constCallsValue(static_cast<CallExpr*>(e), ctx)))
  {
    // `add(uses, name)`, `forward<U>(value)`, `move(x)`: what a named function's reference result
    // refers to (a part of an object its arguments refer to), the function run once for it; a closure's, an operator()'s
    // and a function pointer's the same (until 2026-12-22 a copy: `choose().increment()` changed it, silently).
    std::optional<ConstPlace> out;
    std::optional<ConstValue> value = constCall(static_cast<CallExpr*>(e), ctx, depth + 1, &out);
    if (value && !out && ran)
      *ran = value; // (a reference the run holds no place of: what it refers to, as a value)
    if (!value || !out)
      return std::nullopt;
    const Ty* referred = e->ty->inner->isKnown() && !types.isDependent(e->ty->inner) ? e->ty->inner : out->type; // (else the run's: a template's own call)
    if (!referred)
      return std::nullopt;
    out->type = referred;
    out->readOnly = out->readOnly || referred->isConst;
    return out;
  }
  if (e->kind == NodeKind::CallExpr && calls)
  {
    // `result.front()`, `this->back()`: the part of the object a member function's reference
    // result refers to.
    auto* c = static_cast<CallExpr*>(e);
    auto* m = c->callee && c->callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(c->callee) : nullptr;
    if (!m || !m->base || m->dynamicMember || m->member.parts.size() != 1)
      return std::nullopt;
    // (a result by value: no place, and nothing evaluated for it here, since its value's evaluation runs the object and the
    // arguments: `item.more(++k).plain()` counted k twice, silently)
    const bool typed = e->ty && e->ty->isKnown() && !types.isDependent(e->ty);
    if (typed && !e->ty->isReference())
      return std::nullopt;
    std::optional<ConstValue> held; // (what the object's expression gave, no place of the run's)
    std::optional<ConstPlace> base = m->base->kind == NodeKind::ThisExpr && m->op == P::Arrow ? constThisPlace(ctx)
                                   : m->op == P::Dot                                         ? constPlaceOf(m->base, ctx, depth + 1, true, &held)
                                                                                              : std::nullopt;
    if (!base && held)
      base = constReferredPlace(*held, depth);
    if (!base && !held && m->op == P::Dot && constPure(m->base))
      base = constStaticPlace(m->base, ctx, depth + 1); // `FIRST.lastRef()`: a part of FIRST
    if (Expr* source = nullptr; !base && typed && m->op == P::Dot && constTempList() && constCategory(m->base, source) == 0)
    {
      // `Square().self()`: the object made, a temporary of the full expression.
      std::optional<ConstValue> made = constValue(m->base, ctx, depth + 1);
      setCallPlaceRan(true); // (evaluated here: never a second time)
      if (made && made->isObject() && made->type && types.unqualified(made->type)->kind == TyKind::Class)
        base = constMaterialize(*made, made->type);
    }
    if (!base && typed && m->op == P::Arrow)
    {
      // `shape->self()`, `last(shapes)->self()`: the object pointed at, one of a copy the run holds as a value a temporary of its own;
      // `handle->self()`: what the class's operator-> points at.
      std::optional<ConstPlace> object;
      const std::optional<std::optional<ConstValue>> placed = constPlacedOperand(m->base, ctx, depth, object);
      std::optional<ConstValue> p = placed ? *placed : constValue(m->base, ctx, depth + 1);
      const bool arrow = p && p->isObject();
      if (arrow)
        p = constArrowPointer(m->base, p, ctx, depth, object);
      if (arrow || placed || !constPure(m->base))
        setCallPlaceRan(true); // (evaluated here: never a second time)
      if (p)
        base = constPointeePlace(*p, depth);
      if (std::optional<ConstValue> pointed = p && !base && p->isPointer() ? constDeref(*p) : std::nullopt; pointed && pointed->isObject() && pointed->type)
        if ((base = constMaterialize(*pointed, pointed->type)))
          base->binding().owns = false; // (no object of the run's: nothing to destroy)
    }
    std::optional<ConstValue> object = base ? constRead(*base) : std::nullopt;
    if (!object || !object->isObject() || !object->type || object->type->isBraceList())
      return std::nullopt;
    Subst subst;
    // The overload the walk chose, else the one the arguments' types choose.
    std::vector<const Ty*> argTypes;
    for (Expr* a : c->args)
      argTypes.push_back(a && a->ty && !constIsExpansion(a) ? argumentType(a, a->ty, types) : nullptr);
    Decl* chosen = m->resolved && m->resolved->kind == NodeKind::FunctionDecl ? m->resolved : nullptr;
    FunctionDecl* f = constPlaceMember(object->type, m->member.parts[0].symbol, c->args.size(), base->writable(), subst, depth + 1, chosen, &argTypes);
    if (!f)
      return std::nullopt;
    bool unknown = false;
    if (std::optional<ConstOverride> g = constOverride(f, &subst, *base, depth, unknown))
    {
      f = g->function;
      subst = std::move(g->subst);
      base = std::move(g->place);
    }
    if (unknown)
      return std::nullopt;
    std::vector<ConstValue> args;
    std::vector<std::optional<ConstPlace>> places;
    std::vector<uint8_t> categories;
    std::vector<const Ty*> elementTypes;
    const ConstParameters parameters = f == chosen || f->templateParams.empty() ? constParametersOf(c, f, subst, depth) : ConstParameters();
    bool argued = constArguments(c->args, ctx, depth, args, &places, &categories, &elementTypes, &parameters);
    for (Expr* a : c->args)
      if (!constPure(a))
        setCallPlaceRan(true); // (an argument with a side effect evaluated: never a second time)
    if (!argued)
      return std::nullopt;
    LocalStack own(f);
    // (Written: `object.get<0>()`, a tuple-like structured binding's, referring into the object.)
    std::vector<const Ty*> given;
    if (const NamePart& part = m->member.parts[0]; part.hasTemplateArgs && !f->templateParams.empty())
      for (Node* w : part.templateArgs)
      {
        EarlierArguments earlier = EarlierArguments::of(f->templateParams, Span<const Ty* const>{given.data(), uint32_t(given.size())}, &subst);
        size_t at = std::min(paramOfWritten(f->templateParams, given.size()), f->templateParams.size() - 1);
        const Ty* t = templateArgument(w, f->templateParams[at], ctx, depth + 1, earlier.get());
        if (w && w->kind == NodeKind::PackType && t && t->kind == TyKind::Pack)
          given.insert(given.end(), t->args.begin(), t->args.end());
        else
          given.push_back(t);
      }
    if (!f->templateParams.empty() && !constBindTemplate(f, given, c, args, ctx, depth, subst, own, &categories, &elementTypes))
      return std::nullopt; // `all.emplace_back().roots`: a member function template's own parameters
    return constCallPlace(f, subst, args, *base, depth + 1, &places, &categories, ran, c->ty);
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constPlacedOperand(Expr* e, const TypeContext& ctx, int depth, std::optional<ConstPlace>& place)
  -> std::optional<std::optional<ConstValue>>
{
  place.reset();
  Expr* source = nullptr;
  if (constCategory(e, source) == 0 || !source || !source->ty || !source->ty->isKnown() || types.isDependent(source->ty))
    return std::nullopt;
  const Ty* t = types.unqualified(types.stripRef(source->ty));
  // (`static_cast<Text&&>(make())`, `move(make())`: a temporary, which what takes it may change)
  if (Expr* cast = constCastOfCall(e))
    source = cast;
  if (t->kind != TyKind::Class || constOnlyNames(source))
    return std::nullopt;
  setCallPlaceRan(false);
  std::optional<ConstValue> ran;
  if (std::optional<ConstPlace> at = constPlaceOfObject(source, ctx, depth, true, &ran))
  {
    place = at;
    return std::optional<std::optional<ConstValue>>(constPartOrUnset(*at));
  }
  if (ran)
    return std::optional<std::optional<ConstValue>>(ran);
  if (constCallPlaceRan)
    return std::optional<std::optional<ConstValue>>(std::optional<ConstValue>()); // it ran, and gave nothing: never run twice
  return std::nullopt;
}

auto GlobalScope::Impl::constOnlyNames(Expr* e, int depth) -> bool
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (!e || depth > maxNestedLevels)
    return false;
  auto pointer = [&](Expr* x) {
    const Ty* t = x && x->ty ? types.unqualified(types.stripRef(x->ty)) : nullptr;
    return t && (t->kind == TyKind::Pointer || t->kind == TyKind::Array) && constOnlyNames(x, depth + 1);
  };
  switch (e->kind)
  {
    case NodeKind::NameExpr: case NodeKind::ThisExpr:
      return true;
    case NodeKind::MemberExpr:
    {
      auto* m = static_cast<MemberExpr*>(e);
      return m->base && (m->op == P::Dot || m->base->kind == NodeKind::ThisExpr ? constOnlyNames(m->base, depth + 1) : pointer(m->base));
    }
    case NodeKind::UnaryExpr:
    {
      auto* u = static_cast<UnaryExpr*>(e);
      return !u->isKeyword && !u->postfix && P(u->op) == P::Star && (pointer(u->operand) || (u->operand && u->operand->kind == NodeKind::ThisExpr));
    }
    case NodeKind::IndexExpr:
    {
      auto* x = static_cast<IndexExpr*>(e);
      return x->args.size() == 1 && x->args[0] && pointer(x->base) &&
             (x->args[0]->kind == NodeKind::LiteralExpr || (constOnlyNames(x->args[0], depth + 1) && !constMayBeObject(x->args[0])));
    }
    default:
      return false;
  }
}

auto GlobalScope::Impl::constPartOrUnset(const ConstPlace& place) -> std::optional<ConstValue>
{
  ConstPlace p = constResolve(place);
  if (p.path.empty())
    return p.binding().value;
  std::optional<ConstValue> v = constPart(p.binding().value, p.path);
  return v ? v : std::optional<ConstValue>(ConstValue::unset(place.type));
}

auto GlobalScope::Impl::constFreedPlace(const ConstPlace& p, const char* use) -> bool
{
  if (p.env != &constHeap() || p.index >= constAllocations().size() || !constAllocations()[p.index].isFreed)
    return false;
  if (constWhy().empty())
    constWhy() = std::string(use) + " memory freed at " + constWhereText(constAllocations()[p.index].freed);
  return true;
}

auto GlobalScope::Impl::constEndReferences(std::vector<ConstBinding>& env, size_t from, const ConstTemps& temps) -> void
{
  for (size_t i = from; i < env.size(); ++i)
    if (env[i].aliasEnv == &temps.list)
    {
      env[i].aliasEnv = nullptr;
      env[i].aliasPath = {};
      env[i].writable = false;
      env[i].ended = true;
    }
}

auto GlobalScope::Impl::constRead(const ConstPlace& place) -> std::optional<ConstValue>
{
  // Most often a variable, or what a reference names whole: what it holds, with no place made for it.
  if (place.path.empty())
  {
    const std::vector<ConstBinding>* env = place.env;
    const ConstBinding* b = &place.binding();
    for (int n = 0; n < 64 && b->aliasEnv && b->aliasPath.empty(); ++n)
    {
      env = b->aliasEnv;
      b = &(*b->aliasEnv)[b->aliasIndex];
    }
    if (!b->aliasEnv && !b->ended && env != &constHeap())
      return b->value.isUnset() ? std::nullopt : std::optional<ConstValue>(b->value);
  }
  ConstPlace p = constResolve(place);
  if (constFreedPlace(p, "a read of"))
    return std::nullopt;
  if (p.binding().ended)
  {
    if (constWhy().empty())
      constWhy() = "a read of a temporary, whose lifetime ended";
    return std::nullopt;
  }
  if (p.path.empty())
    return p.binding().value.isUnset() ? std::nullopt : std::optional<ConstValue>(p.binding().value);
  return constPart(p.binding().value, p.path);
}

auto GlobalScope::Impl::constWrite(const ConstPlace& place, const ConstValue& v) -> bool
{
  ConstPlace p = constResolve(place);
  if (constFreedPlace(p, "a write to"))
    return false;
  if (p.env == &constStatics().bindings)
  {
    // A variable of static storage duration (constStaticPlace): a constant expression changes no object whose lifetime
    // began outside it ([expr.const] 5.16), and its binding is a copy of the variable's value, which the program never sees.
    if (constWhy().empty())
      constWhy() = "a write to " + std::string(symbols.name(p.binding().symbol)) + ", a variable whose lifetime began outside the evaluation";
    return false;
  }
  return constSetPart(p.binding().value, p.path, 0, place.bits ? constFitBits(v, place.type, place.bits) : constCopied(v));
}

auto GlobalScope::Impl::constMakeAt(const ConstPlace& place, const ConstValue& v) -> bool
{
  return constWrite(place, constUnsettled(v) ? constSettled(v, constStorageTarget(constResolve(place))) : v);
}

auto GlobalScope::Impl::constBitsOf(const Ty* t, Decl* field, int depth) -> uint8_t
{
  const ConstClassLayout* layout = constLayoutOf(t, depth);
  if (!layout || depth > maxNestedLevels)
    return 0;
  for (size_t i = 0; i < layout->fields.size(); ++i)
    if (layout->fields[i] == field)
      return layout->fieldBits[i];
  for (size_t i = 0; i < layout->fields.size(); ++i)
    if (!layout->fields[i])
      if (uint8_t bits = constBitsOf(layout->fieldTypes[i], field, depth + 1))
        return bits; // in an anonymous member
  for (const Ty* b : layout->bases)
    if (uint8_t bits = constBitsOf(b, field, depth + 1))
      return bits;
  return 0;
}

auto GlobalScope::Impl::constDeref(const ConstValue& p) -> std::optional<ConstValue>
{
  if (!p.isPointer() || !p.parts || p.i < 0 || uint64_t(p.i) >= p.parts->size())
    return std::nullopt;
  const ConstValue& e = (*p.parts)[size_t(p.i)];
  return e.isUnset() ? std::nullopt : std::optional<ConstValue>(e);
}

auto GlobalScope::Impl::constPointerArith(P op, const ConstValue& l, const ConstValue& r) -> std::optional<ConstValue>
{
  auto into = [](const ConstValue& v) { return v.isPointer() && v.parts; };
  auto isNull = [](const ConstValue& v) { return v.kind == ConstValue::Kind::Int && v.i == 0; };
  if (into(l) && r.kind == ConstValue::Kind::Int && (op == P::Plus || op == P::Minus) && !(op == P::Minus && into(r)))
  {
    int64_t index = op == P::Plus ? l.i + r.i : l.i - r.i;
    if (index < 0 || uint64_t(index) > l.parts->size())
      return std::nullopt; // outside the array: undefined
    return ConstValue::pointer(l.type, l.parts, index);
  }
  if (into(r) && l.kind == ConstValue::Kind::Int && op == P::Plus)
    return constPointerArith(P::Plus, r, l);
  if (into(l) && into(r))
  {
    ++pointerComparisons; // (keptCalls)
    if (l.parts != r.parts)
    {
      if (constWhy().empty() && op != P::EqEq && op != P::NotEq) // pointers into different arrays: no order, no difference
        constWhy() = "an order or a difference of pointers to different objects, which C++ leaves unspecified";
      return std::nullopt;
    }
    switch (op)
    {
      case P::Minus: return ConstValue::integer(l.i - r.i, types.ptrdiffType());
      case P::EqEq: return ConstValue::integer(l.i == r.i, types.boolType());
      case P::NotEq: return ConstValue::integer(l.i != r.i, types.boolType());
      case P::Less: return ConstValue::integer(l.i < r.i, types.boolType());
      case P::Greater: return ConstValue::integer(l.i > r.i, types.boolType());
      case P::LessEq: return ConstValue::integer(l.i <= r.i, types.boolType());
      case P::GreaterEq: return ConstValue::integer(l.i >= r.i, types.boolType());
      default: return std::nullopt;
    }
  }
  if ((into(l) && isNull(r)) || (isNull(l) && into(r)))
  {
    if (op == P::EqEq || op == P::NotEq)
      return ConstValue::integer(op == P::NotEq, types.boolType());
  }
  return std::nullopt;
}

auto GlobalScope::Impl::constStrlen(const ConstValue& p) -> std::optional<ConstValue>
{
  if (p.isAddress() && p.target && (p.target->storage || p.target->decl))
  {
    // Along chars of the evaluation's own (a local array, malloc's) or of a variable of static storage (`constexpr char
    // name[] = "abc";`, whose value where a value is wanted is its first char's address, constValueIn) to the terminating
    // zero.
    for (int64_t n = 0;; ++n)
    {
      std::optional<ConstValue> at = constAddressMove(p, n, 0);
      std::optional<ConstValue> c = at && constAddressDereferenceable(*at, 0) ? constReadTarget(*at, 1) : std::nullopt;
      if (!c || c->kind != ConstValue::Kind::Int)
        return std::nullopt;
      if (c->i == 0)
        return ConstValue::integer(n, types.sizeType());
    }
  }
  if (!p.isPointer() || !p.parts)
    return std::nullopt;
  for (size_t i = size_t(p.i); i < p.parts->size(); ++i)
  {
    const ConstValue& c = (*p.parts)[i];
    if (c.kind != ConstValue::Kind::Int)
      return std::nullopt;
    if (c.i == 0)
      return ConstValue::integer(int64_t(i - size_t(p.i)), types.sizeType());
  }
  return std::nullopt; // no terminating zero: reading past the array
}

auto GlobalScope::Impl::constRefersTo(const ConstValue& part, const Ty* declared) -> bool
{
  if (!declared || !declared->isReference() || !part.isAddress() || !part.target || !part.type)
    return false;
  // (Told from a copy of what it refers to by its type: a pointer to the referred type, where a
  // copy of a pointer, `T*&`'s, is a pointer to what that points at.)
  const Ty* pt = types.unqualified(types.stripRef(part.type));
  return pt->kind == TyKind::Pointer && pt->inner && types.unqualified(pt->inner) == types.unqualified(types.stripRef(declared));
}

auto GlobalScope::Impl::constReferTo(const ConstPlace& at, const Ty* reference, int depth) -> std::optional<ConstValue>
{
  if (at.givesValue() || !constAddressable(at) || !at.type)
    return std::nullopt;
  const Ty* referent = types.stripRef(reference);
  std::optional<ConstDesignated> part = constDesignatedAs(ConstDesignated{constStorageTarget(at), types.stripRef(at.type)}, referent, depth + 1);
  return part ? std::optional<ConstValue>(ConstValue::address(types.pointer(referent), std::move(part->target))) : std::nullopt;
}

auto GlobalScope::Impl::constMemberFrom(const Ty* t, Expr* x, const TypeContext& ctx, int depth, bool copyList, const ConstPlace* target) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  if (Expr* named = t && t->isReference() ? constNamedBy(x, t, depth) : nullptr)
  {
    if (std::optional<std::optional<ConstValue>> referred = constKeeping(keeps, [&] { return constReferenceTo(named, t, false, ctx, depth); }))
      return *referred;
  }
  else if (const Ty* made = t && t->isReference() && ctx.env && constTempList() ? types.unqualified(t->inner) : nullptr; made && !made->isScalar())
  {
    // `Holder h{{5}};` of a `const Text& text`: the list makes a temporary Text ([dcl.init.list] 3.10).
    const std::optional<ConstValue> object = constKeeping(keeps, [&] { return constInitialize(made, x, ctx, depth, nullptr, copyList); });
    const std::optional<ConstPlace> at = object && object->isObject() ? constMaterialize(*object, made, keeps) : std::nullopt;
    return at ? constReferTo(*at, t, depth) : std::nullopt;
  }
  return constKeeping(keeps, [&] { return constInitialize(t, x, ctx, depth, target, copyList); });
}

auto GlobalScope::Impl::constNamedBy(Expr* x, const Ty* reference, int depth) -> Expr*
{
  if (!x || x->kind != NodeKind::BraceInitExpr)
    return x;
  auto* b = static_cast<BraceInitExpr*>(x);
  Expr* one = b->args.size() == 1 && b->designators.empty() && b->args[0] && b->args[0]->kind != NodeKind::BraceInitExpr && !constIsExpansion(b->args[0]) ? b->args[0] : nullptr;
  const Ty* given = one && one->ty && one->ty->isKnown() && !types.isDependent(one->ty) ? types.unqualified(types.stripRef(one->ty)) : nullptr;
  const Ty* want = types.unqualified(types.stripRef(reference));
  return given && (types.similar(given, want) || constPartPath(given, want, depth)) ? one : nullptr;
}

auto GlobalScope::Impl::constNamedOperand(Expr* e, int depth) -> Expr*
{
  if (Expr* operand = castByName(e))
    return operand;
  Expr* list = listByName(e);
  return list ? constNamedBy(list, e->ty, depth) : nullptr;
}

auto GlobalScope::Impl::constListedFor(const Ty* type, Expr* list, bool direct, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const bool keeps = constTakeKeeps();
  Expr* listed = constListedObject(list);
  if (!listed || isObjectType(types.unqualified(type->inner)))
    return constKeeping(keeps, [&] { return constInitialize(type, list, ctx, depth + 1); });
  // `const i32& r{wrapper};`: a temporary, whatever the conversion function refers to ([dcl.init.list] 3.10)
  const std::optional<ConstObject> object = constGiven(listed, ctx, depth + 1);
  return object ? constScalarFrom(*object, types.unqualified(type->inner), depth + 1, direct) : std::nullopt;
}

auto GlobalScope::Impl::constListedObject(Expr* x) -> Expr*
{
  auto* b = x && x->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(x) : nullptr;
  Expr* one = b && b->args.size() == 1 && b->designators.empty() && b->args[0] && b->args[0]->kind != NodeKind::BraceInitExpr && !constIsExpansion(b->args[0]) ? b->args[0] : nullptr;
  const Ty* given = one && one->ty && one->ty->isKnown() && !types.isDependent(one->ty) ? types.unqualified(types.stripRef(one->ty)) : nullptr;
  return given && given->kind == TyKind::Class && !given->isBraceList() ? one : nullptr;
}

auto GlobalScope::Impl::constReferenceTo(Expr* x, const Ty* reference, bool direct, const TypeContext& ctx, int depth) -> std::optional<std::optional<ConstValue>>
{
  using Referred = std::optional<std::optional<ConstValue>>;
  const bool keeps = constTakeKeeps() && !direct;
  const size_t temporaries = constTempCount();
  const Ty* referent = types.stripRef(reference);
  Expr* source = nullptr;
  if (!x || !referent)
    return std::nullopt;
  // (`const Shape& shape;` given a Circle: the circle's Shape part)
  auto referred = [&](const ConstTarget& object, const Ty* type) -> std::optional<ConstValue> {
    std::optional<ConstDesignated> part = type ? constDesignatedAs(ConstDesignated{object, types.stripRef(type)}, referent, depth + 1) : std::nullopt;
    return ConstValue::address(types.pointer(referent), part ? std::move(part->target) : object);
  };
  // Another class's object (`Owner owner{wrapper};`): what its conversion function refers to, or a temporary made of it, which in a
  // constructor's initializer would end with the constructor (C++ refuses it).
  auto bind = [&](const ConstBound& bound) {
    const bool temporary = bound.made || bound.temporary;
    if (temporary && direct && constWhy().empty())
      constWhy() = "a reference member bound to a temporary, which ends with the constructor (" + constWhereText(constHere(x)) + ")";
    if (temporary && direct)
      return Referred(std::optional<ConstValue>());
    if (bound.made && !(ctx.env && constTempList()))
      return Referred(bound.made); // (of static storage: the member keeps a copy, as below)
    constKeepNone(temporaries); // (the object that is converted ends with the statement)
    const std::optional<ConstPlace> at = bound.made ? constMaterialize(*bound.made, referent) : bound.place;
    if (!at || !constAddressable(*at))
      return Referred(std::optional<ConstValue>());
    if (temporary)
      at->binding().kept = keeps;
    return Referred(referred(constStorageTarget(*at), at->type));
  };
  bool other = false;
  if (const std::optional<ConstBound> bound = constBoundOf(x, reference, direct, ctx, depth, other); other)
    return bind(bound ? *bound : ConstBound{});
  const Ty* const want = types.unqualified(referent);
  if (const Ty* given = x->ty && x->ty->isKnown() && !types.isDependent(x->ty) ? types.unqualified(types.stripRef(x->ty)) : nullptr;
      given && want->kind == TyKind::Class && !isObjectType(given) && !given->isBraceList())
  {
    ConstBound object; // `Holder h{count};` of a `const Text& text`: the temporary that a constructor makes of the number
    object.made = constInitialize(want, x, ctx, depth + 1, nullptr, true);
    return object.made ? bind(object) : Referred(std::optional<ConstValue>());
  }
  if (constCategory(x, source) == 0)
  {
    // An object that x makes (`View view{Circle(3)};`): in a run a temporary, which the member refers to. Of a variable of static
    // storage, or where x is a number, the member keeps a copy of it.
    const Ty* made = x->ty && x->ty->isKnown() && !types.isDependent(x->ty) ? types.unqualified(x->ty) : nullptr;
    if (!ctx.env || !constTempList() || !made || made->kind != TyKind::Class || !(made == want || constPartPath(made, want, 0)))
      return std::nullopt;
    std::optional<ConstValue> object = constKeeping(keeps, [&] { return constInitialize(made, x, ctx, depth + 1); });
    std::optional<ConstPlace> at = object && object->isObject() ? constMaterialize(*object, made, keeps) : std::nullopt;
    if (!at)
      return std::optional<std::optional<ConstValue>>(std::optional<ConstValue>()); // it ran, and gave nothing: never run twice
    return referred(constStorageTarget(*at), made);
  }
  std::optional<ConstValue> ran;
  setCallPlaceRan(false);
  std::optional<ConstPlace> at = constKeeping(keeps, [&] { return constPlaceOf(x, ctx, depth + 1, true, &ran); });
  if (const std::optional<ConstBound> bound = at ? constBoundAt(*at, x, reference, direct, depth) : std::nullopt)
    return bind(*bound); // (a call's, whose type this instance gives)
  if (const std::optional<std::optional<ConstValue>> number = at ? constScalarFor(*at, reference, depth) : std::nullopt)
  {
    // (the member keeps a bit-field's value, a temporary's; until 2026-12-22 it referred to the field)
    if (at->givesValue() || !*number)
      return *number;
    ConstBound bound;
    bound.made = **number;
    return bind(bound);
  }
  if (at && constAddressable(*at))
    return referred(constStorageTarget(*at), at->type);
  // What x's value refers to where the value says (ConstValue::target), else the value.
  auto held = [&](const std::optional<ConstValue>& v) -> std::optional<std::optional<ConstValue>> {
    std::optional<ConstValue> value = constConvertTo(v, reference, depth + 1);
    if (value && value->isObject() && value->target)
      return std::optional<ConstValue>(ConstValue::address(types.pointer(referent), *value->target));
    return std::optional<std::optional<ConstValue>>(value);
  };
  if (ran)
    return held(ran); // (a call that ran: never run again)
  if (!at && constCallPlaceRan)
    return std::optional<std::optional<ConstValue>>(std::optional<ConstValue>()); // it ran, and gave nothing: never run twice
  if (!at && constPure(x))
    if (std::optional<ConstValue> a = constAddressOf(x, ctx, depth + 1);
        a && a->isAddress() && a->target && a->target->decl && a->target->decl->kind == NodeKind::VariableDecl)
      return referred(*a->target, a->type ? types.unqualified(a->type)->inner : nullptr); // a global's, or a part of one: read through as the constant it is
  if (constPolymorphic(referent, depth))
    return held(constValue(x, ctx, depth + 1)); // (no copy of the base's part, which would be an object of its own)
  return std::nullopt;
}

auto GlobalScope::Impl::constDesignatesConstant(Expr* x, const TypeContext& ctx, int depth) -> bool
{
  std::optional<ConstDesignated> a = constDesignated(x, ctx, depth);
  return a && !a->target.storage && a->target.decl && a->target.decl->kind == NodeKind::VariableDecl;
}

auto GlobalScope::Impl::constStaticReferent(Expr* x, const TypeContext& ctx, int depth) -> std::optional<ConstPlace>
{
  const Ty* to = ctx.returnType && ctx.returnType->isReference() ? ctx.returnType->inner : nullptr;
  std::optional<ConstDesignated> a = to ? constDesignated(x, ctx, depth) : std::nullopt;
  if (!a || a->target.storage || !a->target.decl || a->target.decl->kind != NodeKind::VariableDecl || !a->type)
    return std::nullopt;
  std::optional<ConstDesignated> part = constDesignatedAs(*a, to, depth);
  std::optional<ConstPlace> place = part ? constStaticPlace(x, ctx, depth) : std::nullopt; // (none of a bit field: a temporary of its value)
  if (place && part->target.path.size() > a->target.path.size())
  {
    place->path = part->target.path; // (`return circle;` as a `const Shape&`: its Shape part)
    place->type = part->type;
  }
  return place;
}

auto GlobalScope::Impl::constThroughReference(const ConstPlace& member, int depth, bool calls) -> std::optional<ConstPlace>
{
  if (!member.type || !member.type->isReference())
    return member;
  std::optional<ConstValue> part = constRead(member);
  if (!part || !constRefersTo(*part, member.type))
    return member; // (a copy of what it refers to: made where no place of it was known)
  if (!part->target->storage) // (a global: a constant, which constMemberRead reads, but for what a caller runs a call for)
    return calls ? constStaticTargetPlace(*part->target, types.stripRef(member.type), depth) : std::nullopt;
  return constStoragePlace(*part, "a use of", depth);
}

auto GlobalScope::Impl::constMemberRead(MemberExpr* m, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // (`handle->count`, `static_cast<const Text&>(wrapper).size`: the class's operator-> or its conversion function run once, for
  // the place of what it gives, else for its value)
  const Ty* of = m->op == P::Arrow && m->base && m->base->ty ? types.unqualified(types.stripRef(m->base->ty)) : nullptr;
  const bool calls = (of && of->kind == TyKind::Class) || constCastOfCall(m->base);
  std::optional<ConstValue> ran;
  if (calls)
    setCallPlaceRan(false);
  if (std::optional<ConstPlace> place = constPlaceOf(m, ctx, depth + 1, calls, calls ? &ran : nullptr))
    return constRead(*place);
  if (ran || (calls && constCallPlaceRan))
    return ran;
  if (!m->base || m->base->kind == NodeKind::ThisExpr)
    return std::nullopt;
  std::optional<ConstValue> object = constValue(m->base, ctx, depth + 1);
  if (object && m->op == P::Arrow) // `where->x`: through the address of a constant
    object = object->isAddress() ? constReadTarget(*object, depth + 1) : object->isPointer() ? constDeref(*object) : std::nullopt;
  else if (const std::optional<ConstPlace> made = constTemporary(m->base, object)) // (`make().size`: what was made ends with the full expression)
    object = constRead(*made);
  if (!object || !object->isObject())
    return std::nullopt;
  Decl* d = constFieldNamed(m->resolved, m->member, object->type);
  const Ty* holder = object->type;
  ConstPath through = constQualifierPath(holder, m->member, ctx, depth, true);
  std::optional<ConstPath> path = d ? constNamedField(holder, d, through) : std::nullopt;
  if (path)
    path->prepend(through.begin(), through.end());
  std::optional<ConstValue> part = path ? constPart(*object, *path) : std::nullopt;
  const Ty* declared = part ? constPartType(object->type, *path, path->size(), 0) : nullptr;
  if (part && constRefersTo(*part, declared))
    return constReadTarget(*part, depth + 1); // a reference member: what it refers to, as it is now
  return part;
}

auto GlobalScope::Impl::constSubscriptConverts(IndexExpr* x, int depth) -> bool
{
  const Ty* t = x->base && x->base->ty ? types.unqualified(types.stripRef(x->base->ty)) : nullptr;
  if (!t || t->kind != TyKind::Class || t->isBraceList() || !t->isKnown() || types.isDependent(t) || Walker::typedUnionOf(t))
    return false;
  if (x->indexFirst)
    return true;
  Scope* s = !x->callee && x->ty && x->ty->isKnown() ? classScopeOf(t) : nullptr;
  Lookup l;
  return s && !lookupInScope(s, opSymbols[uint32_t(P::LBracket)], l, depth + 1);
}

auto GlobalScope::Impl::constIndex(IndexExpr* x, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (x->args.size() != 1)
    return std::nullopt;
  // (`several[++at][1]`: an object whose operator[] is called is evaluated once, below)
  const Ty* of = x->base && x->base->ty ? types.unqualified(types.stripRef(x->base->ty)) : nullptr;
  ClassDecl* def = of && of->kind == TyKind::Class && of->isKnown() ? classDefinition(of) : nullptr;
  if (std::optional<ConstPlace> place = !def || def->isTypedUnion ? constPlaceOf(x, ctx, depth + 1) : std::nullopt)
    return constRead(*place);
  std::optional<ConstValue> index = x->indexFirst ? constIndexValue(x->args[0], ctx, depth + 1) : std::nullopt; // (`2[list]`: from the left)
  if (x->indexFirst && !index)
    return std::nullopt;
  std::optional<ConstPlace> object;
  std::optional<std::optional<ConstValue>> placed;
  if (constSubscriptConverts(x, depth))
  {
    const std::optional<ConstObject> given = constGiven(x->base, ctx, depth);
    placed = given ? constPointerOf(*given, true, depth) : std::optional<ConstValue>();
  }
  else
    placed = constPlacedOperand(x->base, ctx, depth, object);
  std::optional<ConstValue> base = placed ? *placed : constValue(x->base, ctx, depth + 1);
  if (!base)
    return std::nullopt;
  // `D[U::A]` of a typed union no place holds (a constexpr global's, a call's result): the alternative the tag names.
  if (constUnionTag(*base, depth + 1))
  {
    std::optional<ConstValue> which = constAlternativeNamed(x->args[0], ctx, depth + 1);
    return which && which->kind == ConstValue::Kind::Int ? constUnionAlternative(*base, which->i, depth + 1) : std::nullopt;
  }
  if (base->isObject() && base->type && types.unqualified(base->type)->kind == TyKind::Class)
  {
    const ConstOperand operand = constOperandOf(x->base, *base, ctx, depth, placed.has_value(), object);
    return constOperatorCall(*base, operand, opSymbols[uint32_t(P::LBracket)], x->args, ctx, depth, constObjectOf(x->base, *base, operand.place));
  }
  if (!x->indexFirst)
    index = constIndexValue(x->args[0], ctx, depth + 1);
  if (!index || index->kind != ConstValue::Kind::Int)
    return std::nullopt;
  if (base->isAddress()) // `second[1]`: the element of the global it points into
  {
    std::optional<ConstValue> moved = constAddressMove(*base, index->i, depth);
    return moved ? constReadTarget(*moved, depth + 1) : std::nullopt;
  }
  if (base->isPointer())
    return constPointerArith(P::Plus, *base, *index) ? constDeref(*constPointerArith(P::Plus, *base, *index)) : std::nullopt;
  if (!base->isObject() || index->i < 0 || uint64_t(index->i) >= base->parts->size())
  {
    if (base->isObject() && constWhy().empty())
      constWhy() = "an index of " + std::to_string(index->i) + " into an array of " + std::to_string(base->parts->size());
    return std::nullopt;
  }
  const ConstValue& e = (*base->parts)[size_t(index->i)];
  return e.isUnset() ? std::nullopt : std::optional<ConstValue>(e);
}

auto GlobalScope::Impl::constOperatorCall(const ConstValue& object, const ConstOperand& operand, uint32_t name, Span<Expr*> args, const TypeContext& ctx, int depth,
                                           const Ty* objectType) -> std::optional<ConstValue>
{
  MemberFunctions members = constMembersNamed(object.type, name, depth, true);
  if (members.functions.empty())
    return std::nullopt;
  // The arguments where they are, a prvalue's as a temporary of the full expression, destroyed at
  // its end (`names[String("b")]`'s heap block was never freed), a class object's lvalue typed as one.
  std::vector<ConstValue> values;
  std::vector<std::optional<ConstPlace>> places;
  std::vector<uint8_t> categories;
  if (!constArguments(args, ctx, depth, values, &places, &categories))
    return std::nullopt;
  std::vector<const Ty*> argTypes;
  for (size_t i = 0; i < values.size(); ++i)
  {
    const Ty* t = constTypeOfValue(values[i]);
    if (t && i < categories.size() && categories[i] == 1 && !t->isReference() && types.unqualified(t)->kind == TyKind::Class)
      t = types.lref(i < places.size() && places[i] && !places[i]->writable() ? types.qualified(types.unqualified(t), true, false) : t);
    argTypes.push_back(t);
  }
  members.filter([&](FunctionDecl* f) { return constDefinition(f) != nullptr; });
  // (Until 2026-12-22 always the const one of a const `operator[]` and one that is not, and either run on a copy of the
  // object: what it changed there was lost, silently.)
  bool ambiguous = false;
  FunctionDecl* f = chooseMember(members, argTypes, objectType ? objectType : types.unqualified(object.type), ambiguous);
  const Subst& subst = members.shared;
  if (!f || ambiguous || !f->templateParams.empty() || constChangesCopy(f, operand.category, operand.place))
    return std::nullopt;
  std::optional<ConstValue> self = object;
  return constCallOn(f, subst, values, &self, depth, operand.place ? &*operand.place : nullptr, &places, &categories);
}

auto GlobalScope::Impl::constRun(FunctionDecl* f, const std::vector<ConstValue>& args, TypeContext fctx, int depth, std::optional<ConstValue>* self, const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* selfPlace, std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  bool qualified = std::exchange(constQualifiedCall(), false); // (read first: no other run takes it)
  if (int which = intrinsicOf(f))
    return constIntrinsic(which, f, args, fctx.subst, depth);
  // The library's move, forward and asConst (design.md 25): the casts they are, the argument's value and, as a
  // reference, the object its parameter refers to; never a body run through an instance, which the walk no longer
  // makes for them (0a52de89; the evaluator's runs made the game's last 42). A prvalue's (`move(3)` wanting a place)
  // runs as before.
  if (callIntrinsicOf(f) != CallIntrinsic::None && args.size() == 1 && (!returnPlace || (places && !places->empty() && (*places)[0])))
  {
    if (returnPlace)
      *returnPlace = (*places)[0];
    else if (const Ty* t = args[0].isObject() && args[0].type && !args[0].type->isBraceList() ? types.unqualified(types.stripRef(args[0].type)) : nullptr;
             t && t->kind == TyKind::Class && categories && !categories->empty() && (*categories)[0] == 0 && constDestroyRunsCode(t))
      constMaterialize(args[0], t); // (`move(make())`: what was made ends with the full expression)
    return args[0];
  }
  // A call of a function taking a Text the walk left as written (a template's own nodes): its
  // arguments from the Text parameter's position on packed here (design.md 14). (The library's Text, no type of the
  // program's own of that name.)
  if (size_t k = f->params.size() - 1; namesTextLast(f) && args.size() >= k && !(args.size() == k + 1 && isText(args[k].type)) &&
                                       textParameterOf(declaredTypeOf(f, fctx.subst, 0)) == k)
  {
    std::optional<ConstValue> text = constTextOf(args, places, k, depth);
    if (!text)
      return std::nullopt;
    std::vector<ConstValue> packed(args.begin(), args.begin() + k);
    packed.push_back(*text);
    std::vector<std::optional<ConstPlace>> packedPlaces;
    std::vector<uint8_t> packedCategories;
    for (size_t i = 0; i < k; ++i)
    {
      packedPlaces.push_back(places && i < places->size() ? (*places)[i] : std::nullopt);
      packedCategories.push_back(categories && i < categories->size() ? (*categories)[i] : 0);
    }
    packedPlaces.push_back(std::nullopt);
    packedCategories.push_back(0);
    constQualifiedCall() = qualified;
    return constRun(f, packed, fctx, depth, self, &packedPlaces, &packedCategories, selfPlace, returnPlace);
  }
  // An object a reference refers to, its value at hand: where it is.
  if (std::optional<ConstPlace> at = self && *self && !selfPlace ? constReferredPlace(**self, depth) : std::nullopt)
  {
    constQualifiedCall() = qualified;
    *self = constRead(*at);
    return *self ? constRun(f, args, fctx, depth, self, places, categories, &*at, returnPlace) : std::nullopt;
  }
  // `this` is the object's part of f's class: a member of a class derived from it, the same template's another instance too, hides
  // or repeats that class's in the whole object (`four.middle()` of a Rank<4> ran Mid's `this.at` on the Rank<4>'s `at`, the
  // Rank<2>'s at run time). An object of no place the run holds has one for the call.
  if (self && *self && (*self)->isObject() && (*self)->type && !(*self)->type->isBraceList())
    if (std::optional<ConstPath> path = constSelfPart(f, fctx.subst, (*self)->type); path && !path->empty())
    {
      std::vector<ConstBinding> held;
      ConstFrame frame(&held);
      if (!selfPlace)
      {
        held.push_back(constBinding(constHiddenSymbol, **self, (*self)->type));
        held.back().value.basePart = (*self)->basePart;
      }
      const ConstPlace whole = selfPlace ? *selfPlace : ConstPlace{&held, 0, {}, (*self)->type};
      ConstPlace at = whole;
      at.path.append(path->begin(), path->end());
      at.bits = 0;
      std::optional<ConstValue> part = constRead(at);
      if (!part || !part->isObject())
        return std::nullopt;
      at.type = part->type;
      constQualifiedCall() = qualified;
      std::optional<ConstValue> r = constRun(f, args, fctx, depth, &part, places, categories, &at, returnPlace);
      *self = constRead(whole); // (the object as the call left it)
      if (returnPlace && *returnPlace && (*returnPlace)->env == &held)
        return std::nullopt; // (a reference into the object that ends with the call)
      return r;
    }
  // A virtual function runs as the object's own class overrides it: the most-derived object's, which
  // a base part's place leads to (`const A* a = &b; a->f()` ran A::f at compile time, B::f at run
  // time: language/consteval_virtual_call_through_base_pointer), its overrider run on its part of
  // the class that declares it. Not one named with its class (`A::f()` in B's override of f ran B's
  // again, until calls nested 512 deep: language/consteval_qualified_call_is_no_virtual_call).
  if (!qualified && self && *self && !selfPlace && (*self)->basePart && !constRunsOnUnknown(f, fctx.subst))
    return std::nullopt;
  bool unknown = false;
  if (!qualified && self && *self && selfPlace)
    if (std::optional<ConstOverride> g = constOverride(f, fctx.subst, *selfPlace, depth, unknown))
    {
      std::optional<ConstValue> object = constRead(g->place);
      std::optional<ConstValue> r = object ? constCallOn(g->function, g->subst, args, &object, depth + 1, &g->place, places, categories, returnPlace) : std::nullopt;
      *self = constRead(*selfPlace); // (the object as the call left it)
      return r;
    }
  if (unknown)
    return std::nullopt;
  // A call whose result is kept (keptCalls): that result, else its run, its result kept where it may be.
  std::vector<uint64_t> key;
  if ((self && *self) || returnPlace || !keptCallKey(f, args, fctx, categories, key))
    return constRunCall(f, args, fctx, self, places, categories, selfPlace, returnPlace);
  if (const KeptCall* kept = keptCalls.find(key); kept && keptCallFits(*kept))
  {
    replayUses(kept->uses);
    if (kept->placeRan >= 0)
      setCallPlaceRan(kept->placeRan != 0);
    return kept->value;
  }
  // The run, as CachedEvaluation tracks a cached answer's computation, but the caller's: its budgets, its nesting, its
  // const globals' values. It starts with no reason (constWhy) and no layout needed (layoutNeeded): the reason it leaves
  // is the one it gives an asker whose evaluation has none yet (where the caller's had one, that stays, as the run sets
  // one only where there is none), and one that needed a layout is not kept. Nor is one that took the evaluation's state
  // (its static variables, its globals' values and layouts, a failed statement's place: AccessChecker.hpp's counters) or
  // left memory allocated, which the evaluation's end finds.
  struct Run
  {
    Run()
      : names(nameEvaluations), calls(constCalls()), levels(cachedLevels), outerNames(deepestNames), outerCalls(deepestCalls), outerLevels(deepestLevels),
        outerCut(cycleCutAt), trips(evaluationTrips), steps(constSteps()), made(constValuesMade()), compared(pointerComparisons), writes(placeRanWrites),
        reads(placeRanReads), statics(staticPlaces), globals(globalValueReads), layouts(layoutReads), told(variablesTold), failed(failedStatements),
        allocations(constAllocations().size()), outerNeeded(layoutNeeded), outerWhy(std::move(constWhy()))
    {
      deepestNames = names;
      deepestCalls = calls;
      deepestLevels = levels;
      cycleCutAt = INT_MAX;
      layoutNeeded = false;
      constWhy().clear();
    }
    ~Run()
    {
      cycleCutAt = std::min(outerCut, cycleCutAt);
      deepestNames = std::max(outerNames, deepestNames);
      deepestCalls = std::max(outerCalls, deepestCalls);
      deepestLevels = std::max(outerLevels, deepestLevels);
      layoutNeeded = outerNeeded || layoutNeeded;
      if (!outerWhy.empty())
        constWhy() = std::move(outerWhy);
    }
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;

    // Whether the run (its result r) may be kept.
    bool keepable(const std::optional<ConstValue>& r) const
    {
      if (!r || evaluationTrips != trips || cycleCutAt <= levels || pointerComparisons != compared || placeRanReads != reads || layoutNeeded ||
          !constWhy().empty() || staticPlaces != statics || globalValueReads != globals || layoutReads != layouts || variablesTold != told ||
          failedStatements != failed)
        return false;
      const std::vector<ConstAllocation>& all = constAllocations();
      return std::all_of(all.begin() + std::min(allocations, all.size()), all.end(), [](const ConstAllocation& a) { return a.isFreed; }) &&
             keptCallResult(*r, 0);
    }

    int names, calls, levels, outerNames, outerCalls, outerLevels, outerCut;
    uint64_t trips, steps, made, compared, writes, reads, statics, globals, layouts, told, failed;
    size_t allocations;
    bool outerNeeded;
    std::string outerWhy;
  };
  CollectUses collected;
  Run run;
  std::optional<ConstValue> r = constRunCall(f, args, fctx, self, places, categories, selfPlace, returnPlace);
  if (!run.keepable(r))
    return r;
  // (every parameter by value, of a type whose argument the run takes nothing of the caller's but its value from, as its
  // type is here (keptCallKey's look at the declarations sees no alias's reference): a scalar; a pointer into an array, to
  // a declaration, or to an array given as a value, which the call holds no place of (a string literal); an object whose
  // destruction runs no code, made for the call or copied as its bytes are. Not one a constructor copies from the
  // caller's: which constructor depends on how the caller holds it (a forwarding constructor takes a non-const lvalue,
  // the copy constructor a const one), and one may change it; nor one whose destructor runs, which the caller's temporary
  // would run where the call hands it over or converts it. Not an array the caller holds either, whose pointer parameter
  // points where it is. Nor the caller's object that one of its conversion functions makes the scalar of, as those choose by
  // how the caller holds it too, and may change it: until 2026-12-24 `take(board)` of a Board that converts by `operator
  // i32&()`, and a const one by its base's `operator i64() const`, gave one what it had given the other, silently (spec
  // language/constant_call_converts_its_argument_by_how_the_caller_holds_it).)
  for (size_t i = 0; i < f->params.size(); ++i)
  {
    const Ty* t = constParameterType(static_cast<ParamDecl*>(f->params[i]), fctx, 1);
    t = t ? types.unqualified(t) : nullptr;
    const ConstValue& a = args[i];
    const Ty* object = constObjectClass(a);
    const bool prvalue = categories && i < categories->size() && (*categories)[i] == 0;
    bool plain = false;
    switch (t ? t->kind : TyKind::Unknown)
    {
      case TyKind::Bool:
      case TyKind::Char:
      case TyKind::Int:
      case TyKind::Float:
      case TyKind::Enum:
      case TyKind::Nullptr:
      case TyKind::MemberPointer:
      case TyKind::Vector:
        plain = !object || (prvalue && !constDestroyRunsCode(object));
        break;
      case TyKind::Pointer:
        plain = a.isPointer() || a.kind == ConstValue::Kind::Int || (a.isAddress() && a.target && !a.target->storage) ||
                (a.isObject() && a.type && types.unqualified(a.type)->kind == TyKind::Array && !(places && i < places->size() && (*places)[i]));
        break;
      case TyKind::Class:
      case TyKind::Lambda:
      {
        const Ty* given = a.isObject() && a.type ? types.unqualified(types.stripRef(a.type)) : nullptr;
        plain = given && !constDestroyRunsCode(t) && !constDestroyRunsCode(given) && (prvalue || (given == t && !constCopyRunsCode(t)));
        break;
      }
      default:
        break;
    }
    if (!plain)
      return r;
  }
  KeptCall kept{*r, collected.uses, {deepestNames - run.names, deepestCalls - run.calls, deepestLevels - run.levels}, constSteps() - run.steps,
                constValuesMade() - run.made, int8_t(placeRanWrites != run.writes ? constCallPlaceRan : -1)};
  keptCalls.keep(std::move(key), std::move(kept));
  return r;
}

auto GlobalScope::Impl::keptCallKey(FunctionDecl* f, const std::vector<ConstValue>& args, const TypeContext& fctx, const std::vector<uint8_t>* categories,
                                    std::vector<uint64_t>& key) -> bool
{
  // (an argument for each parameter, none a pack; no reference parameter as declared, and none of an alias or a template
  // parameter either, which the run's types show: constRun)
  if (args.size() != f->params.size() || fctx.elementPacks || fctx.variableTemplate)
    return false;
  for (Decl* d : f->params)
    if (auto* p = static_cast<ParamDecl*>(d); p->isPack || !p->type || p->type->kind == NodeKind::LRefType || p->type->kind == NodeKind::RRefType)
      return false;
  // (the code generator's hooks: which it lends, each lender's answers alike, and its arithmetic's mode)
  const ConstHooks* hooks = constHooks();
  key.push_back(reinterpret_cast<uintptr_t>(f));
  key.push_back((exactLayoutOnly ? 1 : 0) |
                (!hooks ? 0
                        : 2 | (hooks->mode == ConstMode::Required || constRequired ? 4 : 0) | (hooks->underlying ? 8 : 0) | (hooks->layout ? 16 : 0) |
                              (hooks->offset ? 32 : 0) | (hooks->ran ? 64 : 0) | (hooks->read ? 128 : 0) | (hooks->variable ? 256 : 0) |
                              (constStaticData() ? 512 : 0)));
  if (fctx.subst)
    for (const Subst::Pair& p : fctx.subst->pairs)
    {
      key.push_back(reinterpret_cast<uintptr_t>(p.param));
      key.push_back(reinterpret_cast<uintptr_t>(p.type));
    }
  key.push_back(UINT64_MAX);
  std::vector<const void*> arrays; // (the arrays the arguments' pointers point into, numbered as met)
  for (size_t i = 0; i < args.size(); ++i)
  {
    if (isDefaultArgumentMark(args[i]))
      return false;
    key.push_back(categories && i < categories->size() ? (*categories)[i] : 255);
    if (!keptCallKeyOf(args[i], key, arrays, 0))
      return false;
  }
  return true;
}

auto GlobalScope::Impl::keptCallKeyOf(const ConstValue& v, std::vector<uint64_t>& key, std::vector<const void*>& arrays, int depth) -> bool
{
  if (depth > 8 || key.size() > 4096)
    return false;
  key.push_back(uint64_t(v.kind) | (v.basePart ? 256 : 0));
  key.push_back(reinterpret_cast<uintptr_t>(v.type));
  auto parts = [&]() -> bool
  {
    if (!v.parts)
    {
      key.push_back(UINT64_MAX);
      return true;
    }
    key.push_back(v.parts->size());
    // (a string's chars: one type, then the values)
    const Ty* same = !v.parts->empty() && (*v.parts)[0].kind == ConstValue::Kind::Int ? (*v.parts)[0].type : nullptr;
    for (const ConstValue& p : *v.parts)
      if (p.kind != ConstValue::Kind::Int || p.type != same)
      {
        same = nullptr;
        break;
      }
    if (same && same->bits == 8 && (same->kind == TyKind::Char || same->kind == TyKind::Int))
    {
      // (eight to a word: each value is its type's, and one byte holds it)
      key.push_back(reinterpret_cast<uintptr_t>(same));
      uint64_t word = 0;
      size_t n = 0;
      for (const ConstValue& p : *v.parts)
      {
        word |= uint64_t(uint8_t(p.i)) << (8 * (n % 8));
        if (++n % 8 == 0)
        {
          key.push_back(word);
          word = 0;
        }
      }
      if (n % 8 != 0)
        key.push_back(word);
      return key.size() <= 4096;
    }
    if (same)
    {
      key.push_back(reinterpret_cast<uintptr_t>(same));
      for (const ConstValue& p : *v.parts)
        key.push_back(uint64_t(p.i));
      return key.size() <= 4096;
    }
    key.push_back(0);
    for (const ConstValue& p : *v.parts)
      if (!keptCallKeyOf(p, key, arrays, depth + 1))
        return false;
    return true;
  };
  switch (v.kind)
  {
    case ConstValue::Kind::Int:
      key.push_back(uint64_t(v.i));
      return true;
    case ConstValue::Kind::Float:
    {
      uint64_t bits = 0;
      memcpy(&bits, &v.f, sizeof bits);
      key.push_back(bits);
      return true;
    }
    case ConstValue::Kind::Unset:
      return true;
    case ConstValue::Kind::Object:
      return parts();
    case ConstValue::Kind::Pointer:
    {
      key.push_back(uint64_t(v.i));
      auto known = std::find(arrays.begin(), arrays.end(), static_cast<const void*>(v.parts.get()));
      key.push_back(uint64_t(known - arrays.begin())); // (the array's number: arguments sharing one alike)
      if (known != arrays.end())
        return true;
      arrays.push_back(v.parts.get());
      return parts();
    }
    case ConstValue::Kind::Address:
    case ConstValue::Kind::MemberPointer:
    {
      if (!v.target || v.target->storage)
        return false; // (one of the evaluation's own objects)
      key.push_back(reinterpret_cast<uintptr_t>(v.target->decl));
      key.push_back(reinterpret_cast<uintptr_t>(v.target->owner));
      key.push_back(v.target->args.size());
      for (const auto& [param, type] : v.target->args)
      {
        key.push_back(reinterpret_cast<uintptr_t>(param));
        key.push_back(reinterpret_cast<uintptr_t>(type));
      }
      key.push_back(v.target->path.size());
      for (size_t i : v.target->path)
        key.push_back(i);
      return true;
    }
    case ConstValue::Kind::Cast:
      return parts();
  }
  return false;
}

auto GlobalScope::Impl::keptCallFits(const KeptCall& kept) -> bool
{
  int names = nameEvaluations + kept.needed.names, calls = constCalls() + kept.needed.calls, levels = cachedLevels + kept.needed.levels;
  if (names > maxNestedNames || calls > maxNestedCalls || levels > maxNestedLevels || constSteps() + kept.steps > constStepBudget() ||
      constValuesMade() + kept.values > constValueBudget())
    return false;
  deepestNames = std::max(deepestNames, names);
  deepestCalls = std::max(deepestCalls, calls);
  deepestLevels = std::max(deepestLevels, levels);
  constSteps() += kept.steps;
  constValuesMade() += kept.values;
  return true;
}

auto GlobalScope::Impl::keptCallResult(const ConstValue& v, int depth) -> bool
{
  if (depth > 64)
    return false;
  switch (v.kind)
  {
    case ConstValue::Kind::Pointer:
    case ConstValue::Kind::Cast:
      return false;
    case ConstValue::Kind::Address:
    case ConstValue::Kind::MemberPointer:
      return v.target && !v.target->storage;
    case ConstValue::Kind::Object:
      if (v.i) // (the storage it was made in is this evaluation's: constSettled)
        return false;
      if (v.parts)
        for (const ConstValue& p : *v.parts)
          if (!keptCallResult(p, depth + 1))
            return false;
      return true;
    case ConstValue::Kind::Int:
    case ConstValue::Kind::Float:
    case ConstValue::Kind::Unset:
      return true;
  }
  return false;
}

auto GlobalScope::Impl::constRunCall(FunctionDecl* f, const std::vector<ConstValue>& args, TypeContext fctx, std::optional<ConstValue>* self,
                                     const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, const ConstPlace* selfPlace,
                                     std::optional<ConstPlace>* returnPlace) -> std::optional<ConstValue>
{
  EvaluationCall call; // (past the bound: its why is set)
  if (!call.ok)
    return std::nullopt;
  // The body counts its own nesting from here: the calls that reached it are the call guard's to
  // bound, and a type written in it converts as deep as it is written, not as deep as the chain
  // (`sizeof(T)` in Limits<T>::max(), six calls into BoundingBox::emptyValue()).
  int depth = 0;
  // A member function declared in the class and defined after it, and a free one declared before it is defined: the
  // definition's body and parameters, the declaration's default arguments.
  FunctionDecl* def = constDefinition(f);
  // (specialized: by explicit specializations alone, of which that is one, not the one for these arguments)
  const bool specialized = def && !isExplicitSpecialization(f) && isExplicitSpecialization(def);
  if (!def || (!specialized && def->params.size() != f->params.size()))
    return std::nullopt;
  if (!specialized)
    ranBody(def);
  // A template's function: its instance's, which runs too (ranBody: code generation's folding counts it as emitted, its
  // errors with it, as a constructor's instance's are in constRunBody; until 2026-12-01 a namespace-scope
  // `i32 g = narrowed<i32>(7);` folded built silently, `i8 s{y};` in its body unreported).
  // (a template so declared is asked for by the declaration, whose parameters the call's arguments are of: Walker's
  // instantiateFunction gives the definition's instance)
  FunctionDecl* const definition = def;
  FunctionDecl* const written = f->templateParams.empty() && !specialized ? def : f;
  const Subst* const given = fctx.subst;
  FunctionDecl* const instance = constInstanceBody(written, given);
  if (!instance || (specialized && instance == written))
  {
    // An explicit specialization for these arguments that is only declared, or deleted, or none where only others are defined.
    FunctionDecl* none = given ? specializationRun(f, *given, nullptr) : nullptr;
    return constNoBody(none ? none : f);
  }
  if (instance != written)
  {
    ranBody(instance);
    def = instance;
  }
  const bool ofSpecialization = !isExplicitSpecialization(f) && isExplicitSpecialization(def);
  // The types of its parameters and of its result: an instance's are the same each time it runs (KnownInstanceBody).
  KnownInstanceBody::Signature signature;
  auto knownBody = [&]
  {
    return def != written && def->params.size() <= std::size(signature.params) && !fctx.elementPacks && !fctx.variableTemplate
             ? knownInstanceBody(written, given)
             : nullptr;
  };
  KnownInstanceBody* last = knownBody();
  const bool typed = last && last->signature.of == f && cachedNestingFits(last->signature.needed);
  bool keepTypes = last && !typed;
  if (typed)
    signature = last->signature;
  auto typeOnce = [&](const Ty*& type, const auto& convert)
  {
    if (typed)
      return;
    AnswerNesting nesting;
    type = convert();
    keepTypes = keepTypes && nesting.keepable() && (!type || type->isKnown());
    const Nesting needed = nesting.needed();
    signature.needed = {std::max(signature.needed.names, needed.names), std::max(signature.needed.calls, needed.calls),
                        std::max(signature.needed.levels, needed.levels)};
  };
  std::vector<ConstBinding> env;
  env.reserve(def->params.size() + 2); // (`this`, and a local)
  ConstFrame frame(&env);
  ConstRunning running(def->file);
  ConstRunOf run(def, f, given, nullptr);
  fctx.env = &env;
  // The definition's code, whose names are its file's (design.md 15), which for a member defined out of its class may be another
  // than its declaration's: the result's type and the default arguments written there are that one's.
  const TypeContext declared = fctx;
  std::optional<LocalStack> ofDefinition;
  Subst definitionArguments;
  if (ofSpecialization)
    constNamesOfSpecialization(def, fctx, ofDefinition);
  else
  {
    if (def->file && def->file != f->file)
    {
      ofDefinition = localsOf(fctx);
      ofDefinition->writtenIn = def->file;
      fctx.locals = &*ofDefinition;
      fctx.tokens = def->file->tokens;
      fctx.text = def->file->text;
    }
    constNameDefinitionParameters(f, definition, fctx, ofDefinition, definitionArguments);
  }
  FunctionDecl* const code = constantsBody(def);
  for (size_t i = 0; i < code->params.size(); ++i)
  {
    auto* p = static_cast<ParamDecl*>(code->params[i]);
    if (p->isPack)
    {
      // `Args&&... args`: the arguments from here on, each converted to its element's type.
      keepTypes = false;
      if (!constBindPack(p, i + 1 == code->params.size() ? declaredTypeOf(p, fctx.subst, depth + 1) : nullptr, i, args, fctx, depth, places, categories, env))
        return std::nullopt;
      break;
    }
    const Ty* unkept = nullptr;
    const Ty*& type = i < std::size(signature.params) ? signature.params[i] : unkept;
    typeOnce(type, [&] { return constParameterType(p, fctx, depth + 1); });
    const bool own = holdsDefault(p);
    if (!constBindParameter(p, type, i, args, own ? p->defaultValue : constDefaultLeftOut(f, i, args, given), own ? fctx : declared, depth, places,
                            categories, env))
      return std::nullopt;
  }
  size_t selfAt = env.size();
  if (self && *self && selfPlace)
  {
    // On an object the evaluation holds a place of: `this` refers to it there (what the
    // function changes is changed in it, `&this->value` is its address).
    ConstBinding alias{constThisSymbol, ConstValue::unset((*self)->type)};
    alias.type = (*self)->type;
    constAliasTo(alias, *selfPlace, f->flags & DF_Const);
    alias.writable = !(f->flags & DF_Const) && selfPlace->writable();
    env.push_back(std::move(alias));
  }
  else if (self && *self)
  {
    env.push_back(constBinding(constThisSymbol, **self, (*self)->type));
    env.back().value.basePart = (*self)->basePart;
    env.back().writable = !(f->flags & DF_Const);
  }
  typeOnce(signature.returns, [&] {
    const Ty* written = constWrittenResult(f, declared, depth + 1);
    // `auto` that is an object: of its class (a closure's its type), whose constructor copies or moves what is returned. Until
    // 2026-12-22 the value of what is returned was the result, silently.
    const Ty* object = written && !written->isReference() && containsAuto(written) ? constResultType(f, given ? *given : Subst{}) : nullptr;
    return isObjectType(object) ? object : written;
  });
  const Ty* returns = signature.returns;
  if (keepTypes)
    if (last = knownBody(); last && last->body == def) // (asked again: what ran since may have taken its place)
    {
      signature.of = f;
      last->signature = signature;
    }
  fctx.returnType = returns;
  fctx.returnPlace = returnPlace; // (a reference result asked for as a place: constCallPlace)
  fctx.namedReturn = returnPlace ? nullptr : constNamedReturn(code->body, returns, fctx, depth);
  bool isVoid = (returns && types.unqualified(returns)->kind == TyKind::Void) || (f->flags & DF_Destructor);
  std::optional<ConstValue> result;
  struct BodyOf { const FunctionDecl* outer = constBodyOf; ~BodyOf() { constBodyOf = outer; } } bodyOf; constBodyOf = def; // (`caller` defaults of the calls in it: constCallerLocation)
  ConstFlow flow = constStatement(code->body, fctx, env, result, depth + 1);
  if (self && *self && selfAt < env.size() && env[selfAt].symbol == constThisSymbol)
    *self = selfPlace ? constRead(*selfPlace) : std::optional<ConstValue>(env[selfAt].value);
  if (!constEndLocals(env, 0, depth, flow != ConstFlow::Failed)) // the by-value parameters
    return std::nullopt;
  if (returnPlace)
    return constReturnedPlace(flow, *returnPlace, result, returns, depth);
  if (isVoid && (flow == ConstFlow::Next || flow == ConstFlow::Returned))
    return ConstValue::integer(0, types.voidType()); // a helper run for what it checks (asserts)
  if (flow != ConstFlow::Returned || !result)
    return std::nullopt;
  return returns ? constConvertTo(result, returns, depth + 1) : result;
}

auto GlobalScope::Impl::constDefaultLeftOut(FunctionDecl* f, size_t i, const std::vector<ConstValue>& args, const Subst* subst) -> Expr*
{
  // (a specialization's parameters may be more than its template's, whose pack is several of them)
  if (i >= f->params.size() || (i < args.size() && !isDefaultArgumentMark(args[i])))
    return nullptr;
  return constDefaultOf(f, static_cast<ParamDecl*>(f->params[i]), subst);
}

auto GlobalScope::Impl::constParameterType(ParamDecl* p, const TypeContext& fctx, int depth) -> const Ty*
{
  const Ty* type = p->type ? convertType(p->type, fctx, depth) : nullptr;
  // An array parameter is a pointer to its element ([dcl.fct] 5: `const SIZE_T Sizes[]`, Unreal's TVariantStorage::MaxOf,
  // which its MaxSizeof calls with a local array): bound as the array it was given, a copy, its reads through the
  // pointer it is were no constant (until 2026-11-22: no TVariant's size, "the requires clause of DestructItems cannot
  // be evaluated" for Unreal's FCbAttachment).
  return type && (type->kind == TyKind::Array || type->kind == TyKind::Function) ? types.decay(type) : type; // (a function's: a pointer to it)
}

auto GlobalScope::Impl::constListBinds(const ConstValue& element, const Ty* reference, int depth) -> bool
{
  const Ty* own = element.type && !constIsBraceList(element) ? types.unqualified(types.stripRef(element.type)) : nullptr;
  const Ty* referenced = types.unqualified(types.stripRef(reference));
  return own && (own == referenced || constPartPath(own, referenced, depth + 1));
}

auto GlobalScope::Impl::constBindParameter(ParamDecl* p, const Ty* type, size_t i, const std::vector<ConstValue>& args, Expr* defaultValue, const TypeContext& fctx, int depth,
                                            const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::vector<ConstBinding>& env) -> bool
{
  const uint32_t name = p ? p->name : UINT32_MAX;
  bool given = i < args.size() && !isDefaultArgumentMark(args[i]); // (a DefaultArgumentExpr's mark: its default, design.md 32)
  // A list: a reference refers to its one element where that is of its type ([dcl.init.list] 3.9), at the place constArguments
  // found. Any other parameter is made of the list's value alone.
  if (const std::vector<ConstValue>* elements = given && constIsBraceList(args[i]) ? args[i].parts.get() : nullptr)
  {
    const bool bound = type && type->isReference() && elements->size() == 1 && constListBinds((*elements)[0], type, depth);
    std::optional<ConstPlace> at = places && i < places->size() ? (*places)[i] : std::nullopt;
    if (bound || at)
    {
      std::vector<ConstValue> values(args);
      std::vector<std::optional<ConstPlace>> found(i + 1);
      std::vector<uint8_t> category(i + 1);
      if (bound)
      {
        const ConstValue& element = (*elements)[0];
        found[i] = at ? at : constReferredPlace(element, depth);
        category[i] = element.elementCategory ? uint8_t(element.elementCategory - 1) : uint8_t(at ? 1 : 0);
        values[i] = element;
        values[i].elementCategory = 0;
        values[i].elementConst = false;
      }
      return constBindParameter(p, type, i, values, defaultValue, fctx, depth, &found, &category, env);
    }
  }
  // A bit-field given to a reference: a temporary of its value. Until 2026-12-22 the parameter referred to the field, and read
  // what was written to it meanwhile, silently.
  if (type && type->isReference() && given && places && i < places->size() && (*places)[i] && (*places)[i]->givesValue())
  {
    if (!constBindsBitField(type))
      return false;
    std::vector<uint8_t> value(i + 1); // (all of them values)
    return constBindParameter(p, type, i, args, defaultValue, fctx, depth, nullptr, &value, env);
  }
  // An object a reference refers to, its value at hand: where it is.
  if (type && type->isReference() && given && !(places && i < places->size() && (*places)[i]))
    if (std::optional<ConstPlace> at = constReferredPlace(args[i], depth))
    {
      std::vector<std::optional<ConstPlace>> found(i + 1);
      found[i] = std::move(at);
      return constBindParameter(p, type, i, args, defaultValue, fctx, depth, &found, categories, env);
    }
  // A reference to an array given one by its first element's address alone (`sum(pick(true))`, pick returning a reference to
  // an array): that array, where it is.
  if (type && type->isReference() && type->inner && types.unqualified(type->inner)->kind == TyKind::Array && given && !(places && i < places->size() && (*places)[i]))
    if (std::optional<ConstPlace> at = constArrayPlace(args[i], types.unqualified(type->inner), depth + 1))
    {
      env.push_back(constAlias(name, *at, type));
      env.back().decl = p;
      return true;
    }
  // A reference refers to the argument's object when that is of its type (or of a class derived
  // from it: the base part); anything else converts, a class object it makes being a temporary.
  std::optional<ConstPath> basePart;
  bool converted = false; // (to another type, so that a reference binds a temporary)
  if (type && type->isReference() && given && type->inner)
  {
    const Ty* want = types.unqualified(type->inner);
    const Ty* have = places && i < places->size() && (*places)[i] && (*places)[i]->type ? types.unqualified(types.stripRef((*places)[i]->type))
                   : args[i].type                                                     ? types.unqualified(types.stripRef(args[i].type))
                                                                                      : nullptr;
    // (An array's const is its elements': `const int (&a)[3]` refers to an int[3] as it is; `const i32* const&` given an i32* to
    // that pointer, their types being similar, [dcl.init.ref] 5.)
    if (have && (have == want || want->kind == TyKind::Void || (have->kind == TyKind::Array && unqualifiedDeep(have) == unqualifiedDeep(want)) ||
                 (have->isScalar() && types.referenceCompatible(have, type->inner))))
      basePart = ConstPath{};
    else if (have && have->kind == TyKind::Class && isObjectType(want))
      basePart = constBasePath(have, want, depth + 1);
    converted = have && !basePart;
  }
  bool prvalue = categories && i < categories->size() && (*categories)[i] == 0;
  // An array named as the argument of a class parameter that the class's constructor taking the array by reference makes
  // (`total(numbers)` of `i32 total(std::Span<const i32> s)`, `Span(T (&a)[N])`): that reference refers to the array where
  // it is, a local's place or a variable of static storage's (constArguments'), as `std::Span<const i32> s = numbers;`
  // makes it (constInitializeIn). The argument's value is its first element's address, as a pointer parameter takes it
  // (constValueIn), from which no constructor of the class made one: until 2026-12-02 no constant of a local array.
  auto fromArray = [&]() -> std::optional<ConstValue> {
    const ConstPlace* at = given && places && i < places->size() && (*places)[i] ? &*(*places)[i] : nullptr;
    const Ty* cls = type ? types.unqualified(types.stripRef(type)) : nullptr;
    if (!at || !at->type || !cls || cls->kind != TyKind::Class || types.unqualified(types.stripRef(at->type))->kind != TyKind::Array ||
        args[i].isObject())
      return std::nullopt;
    std::optional<ConstValue> held = constRead(*at);
    std::vector<std::optional<ConstPlace>> arrayPlace{*at};
    std::vector<uint8_t> lvalue{1};
    return constConstruct(cls, {held ? *held : ConstValue::unset(at->type)}, true, depth + 1, nullptr, nullptr, &arrayPlace, &lvalue);
  };
  // An array given where its place is known to a pointer parameter (of a constructor that fromArray's class, or a
  // variable's initializer, made from it: `Ptr(const i32* p)` given `numbers`): its first element's address there, as
  // constValueIn's conversion gives it, not a pointer into a copy of its value.
  auto decayed = [&]() -> std::optional<ConstValue> {
    const ConstPlace* at = given && places && i < places->size() && (*places)[i] ? &*(*places)[i] : nullptr;
    const Ty* want = type ? types.unqualified(type) : nullptr;
    const Ty* array = at && at->type ? types.unqualified(types.stripRef(at->type)) : nullptr;
    if (!at || !want || want->kind != TyKind::Pointer || !array || array->kind != TyKind::Array || !array->inner || !args[i].isObject() ||
        !constAddressable(constResolve(*at)))
      return std::nullopt;
    ConstTarget first = constStorageTarget(*at);
    first.path.push_back(0);
    return constConvertTo(ConstValue::address(types.pointer(array->inner), std::move(first)), type, depth + 1);
  };
  const Ty* own = given ? constObjectClass(args[i]) : nullptr;
  std::optional<ConstPlace> ownPlace = places && i < places->size() ? (*places)[i] : std::nullopt;
  const std::optional<uint8_t> category = categories && i < categories->size() ? std::optional<uint8_t>((*categories)[i]) : std::nullopt;
  std::optional<ConstValue> temporary; // what an object of another class, or an array, made for the reference
  if (type && type->isReference() && !basePart && own && own->kind == TyKind::Class &&
      (types.unqualified(type->inner)->kind == TyKind::Class || constOtherClass(own, type->inner)))
  {
    // `const Text& t` given an object of another class: what the program binds for it (constBoundFrom), what a conversion function
    // refers to, a part of that object mostly, or a temporary.
    if (std::optional<ConstBound> bound = constBoundFrom(type, ConstObject{args[i], category, ownPlace}, false, depth + 1))
    {
      if (bound->place)
      {
        env.push_back(constAlias(name, *bound->place, type));
        env.back().decl = p;
        return true;
      }
      if (!bound->made)
        return false;
      temporary = std::move(bound->made);
    }
  }
  // A base part of an object of no place the run holds: the object made one of its own, whose part the reference refers to.
  // Another instance of the object's template declares the same members, so the part's cannot be told from the object's
  // (`two(Rank<4>())` of `const Rank<2>&` with `struct Rank<N> : Rank<N - 1>`: until 2026-12-21 the parameter held the whole
  // object, whose `at` was the Rank<4>'s, at compile time alone).
  const bool partOfValue = basePart && !basePart->empty() && !(places && i < places->size() && (*places)[i]) && args[i].isObject() && args[i].type;
  if (type && type->isReference() && given && !args[i].isUnset() &&
      ((!basePart && types.unqualified(type->inner)->kind == TyKind::Class) || partOfValue ||
       (basePart && !(places && i < places->size() && (*places)[i]) && prvalue && args[i].isObject() && args[i].type && constDestroyRunsCode(args[i].type))))
  {
    // `const Text& t` given `Text("a")`, or a StringView where a `const String&` is wanted: a
    // temporary of the caller's full expression, which the function refers to (and may move
    // from), destroyed when that ends. One of a class derived from the reference's
    // (`trackedSidesOf(TrackedSquare{&log})` of `const Tracked&`) is the whole object and the
    // reference its base part: converted to the base, its virtual calls ran the base's functions and
    // its end the base's destructor alone (until 2026-11-09, a silent wrong answer).
    std::optional<ConstValue> v = basePart ? std::optional<ConstValue>(args[i]) : temporary ? temporary : fromArray();
    if (!v)
      v = constConvertTo(args[i], types.unqualified(type->inner), depth + 1);
    if (!v)
      return false;
    if (!basePart)
      temporary = v; // (converted once)
    std::optional<ConstPlace> at =
      v->isObject() && v->type && (partOfValue || constDestroyRunsCode(v->type)) ? constMaterialize(*v, basePart ? v->type : type->inner) : std::nullopt;
    if (at)
    {
      if (partOfValue && !prvalue)
        at->binding().owns = false; // (an object that lives on, held by its value)
      ConstBinding alias{name, ConstValue::unset(type)};
      alias.type = basePart && !basePart->empty() ? types.unqualified(type->inner) : at->type;
      alias.writable = !(type->inner && type->inner->isConst);
      alias.aliasEnv = at->env;
      alias.aliasIndex = at->index;
      if (basePart)
        alias.aliasPath = *basePart;
      env.push_back(std::move(alias));
      env.back().decl = p;
      return true;
    }
  }
  if (type && type->isReference() && places && i < places->size() && (*places)[i] && basePart)
  {
    // `int& out`, `const Point& p` given a local: a reference to it (to its base part).
    const ConstPlace& at = *(*places)[i];
    ConstBinding alias{name, ConstValue::unset(type)};
    alias.type = basePart->empty() ? (*places)[i]->type : types.unqualified(type->inner);
    constAliasTo(alias, at, isConstObject(type->inner));
    alias.aliasPath.append(basePart->begin(), basePart->end());
    env.push_back(std::move(alias));
    env.back().decl = p;
    return true;
  }
  if (type && type->isReference() && given && args[i].isUnset() && basePart && basePart->empty() && !(places && i < places->size() && (*places)[i]))
  {
    // A variable no constant expression reads, named as the argument (constArguments: `std::size(names)` of a global
    // array of no constexpr): the reference refers to it and reads nothing of it. Unset, so a read of it is no
    // constant, and no write: one changes no object the evaluation made (C++'s, a global that keeps its value).
    env.push_back(constBinding(name, args[i], type));
    env.back().decl = p;
    env.back().writable = false;
    env.back().referenceToTemporary = true;
    return true;
  }
  std::optional<ConstValue> v;
  const Ty* value = type && !type->isReference() ? types.unqualified(type) : nullptr;
  bool done = false;
  if (own && value && category && isObjectType(value))
  {
    // `Counted c` given an object: the prvalue itself, else a copy, a move or what converts it (`path(path(a, b), c)` with a
    // StringView parameter: the String the inner call made is a temporary of the caller's full expression).
    std::optional<ConstPlace> at = ownPlace;
    const bool runs = !(own == value || constSameLambda(own, value)) || constCopyRunsCode(value);
    if (at && at->changed && runs && *category == 1)
    {
      // An argument after it changed the object: its copy was made before that, of the value it had.
      const bool readOnly = !at->writable();
      at = constMaterialize(args[i], args[i].type);
      if (!at)
        return false;
      at->binding().owns = false;
      at->readOnly = readOnly;
    }
    else if (at && at->changed && runs && *category == 2)
    {
      if (constWhy().empty())
        constWhy() = "an argument moved into a parameter, which an argument after it changes";
      return false;
    }
    if (std::optional<std::optional<ConstValue>> made = constMakeFrom(value, ConstObject{args[i], category, at}, true, depth + 1))
    {
      v = std::move(*made);
      if (!v)
        return false;
      done = true;
    }
  }
  if (own && !done && value && own->kind == TyKind::Class && (value->isArithmetic() || value->kind == TyKind::Enum || value->kind == TyKind::Pointer))
  {
    if (ownPlace && ownPlace->changed)
    {
      if (constWhy().empty())
        constWhy() = "an argument converted for a parameter, which an argument after it changes";
      return false;
    }
    v = constScalarFrom(ConstObject{args[i], category, ownPlace}, value, depth + 1);
    if (!v)
      return false;
    done = true;
  }
  if (!done)
  {
    // (a default argument: `caller` in it, and in the defaults of the calls in it, is the location of the call being
    // bound, constSiteCall, of this parameter's function)
    ConstDefaultRun run{p ? p->parent : nullptr, constSiteCall, constSiteCtx, constBodyOf};
    const ConstDefaultRun* outerRun = constDefaultRun;
    if (!given && !constDefaultRun)
      constDefaultRun = &run;
    if (given)
      v = temporary ? temporary : fromArray();
    if (given && !v)
      v = decayed();
    if (given && !v)
      v = constConvertTo(args[i], type, depth + 1);
    else if (!given)
    {
      if (p && p->defaultValue)
        ranDefault(p);
      else if (const Decl* declared = defaultValue && fctx.locals ? fctx.locals->code : nullptr; declared && declared->kind == NodeKind::FunctionDecl)
        ranDeclaredDefault(static_cast<FunctionDecl*>(const_cast<Decl*>(declared)), i, fctx.subst);
      v = defaultValue ? constInitialize(type, defaultValue, fctx, depth + 1, nullptr, true) : std::nullopt;
    }
    constDefaultRun = outerRun;
  }
  if (!v)
    return false;
  // A reference's temporary, a prvalue's, one a conversion makes or a default argument's: an object of the caller's full
  // expression, whose address the function may take (`if (&this != &other)` of an assignment's operator, `x = 5;`), or one it
  // gives the reference to.
  if (type && type->isReference() && types.unqualified(type->inner)->kind != TyKind::Function && (!given || converted || prvalue)) // (a function is no object)
    if (std::optional<ConstPlace> at = constMaterialize(*v, type->inner))
    {
      env.push_back(constAlias(name, *at, type));
      env.back().decl = p;
      return true;
    }
  env.push_back(constBinding(name, *v, type));
  env.back().decl = p;
  // A by-value parameter is the callee's to destroy, once the evaluator knows it made it (a copy,
  // a prvalue, a default).
  env.back().owns = type && !type->isReference() && (!given || (categories && i < categories->size()));
  env.back().referenceToTemporary = type && type->isReference(); // (a value: of no place the run holds)
  if (type && type->kind == TyKind::RRef && !(type->inner && type->inner->isConst))
    env.back().writable = true; // (the temporary an rvalue reference binds: `take(3)` of `take(int&& x)`, which may change it)
  return true;
}

auto GlobalScope::Impl::isObjectType(const Ty* t) -> bool
{
  return t && (t->kind == TyKind::Class || t->kind == TyKind::Lambda) && !t->isBraceList();
}

auto GlobalScope::Impl::constSameLambda(const Ty* a, const Ty* b) -> bool
{
  a = a ? types.unqualified(types.stripRef(a)) : nullptr;
  b = b ? types.unqualified(types.stripRef(b)) : nullptr;
  return a && b && a->kind == TyKind::Lambda && b->kind == TyKind::Lambda && (a == b || (a->decl && a->decl == b->decl));
}

auto GlobalScope::Impl::constBindPack(ParamDecl* p, const Ty* packTy, size_t i, const std::vector<ConstValue>& args, const TypeContext& fctx, int depth,
                                       const std::vector<std::optional<ConstPlace>>* places, const std::vector<uint8_t>* categories, std::vector<ConstBinding>& env) -> bool
{
  if (!packTy || packTy->kind != TyKind::Pack || packTy->args.size() != (args.size() > i ? args.size() - i : 0))
    return false;
  std::vector<ConstValue> elements;
  std::vector<ConstPlace> elementPlaces;
  bool owns = false;
  for (size_t k = i; k < args.size(); ++k)
  {
    const Ty* type = packTy->args[k - i];
    // Until 2026-12-22 the argument's value: an object taken by value was neither copied by its class's constructor nor
    // destroyed, a temporary that a reference refers to not destroyed, silently.
    std::vector<ConstBinding> element;
    const bool bound = (isObjectType(type) || type->isReference()) &&
                       constBindParameter(p, type, k, args, nullptr, fctx, depth, places, categories, element) && element.size() == 1;
    ConstPlace at;
    if (bound && element.back().aliasEnv)
    {
      const ConstBinding& refers = element.back();
      at = ConstPlace{refers.aliasEnv, refers.aliasIndex, refers.aliasPath, refers.type};
      at.readOnly = !refers.writable;
      at.mutablePart = refers.aliasMutable;
      at.bits = refers.aliasBits;
    }
    if (bound && !at.env)
    {
      constMadeIn(element.back().value, element.back()); // (it stands in the pack, below)
      elements.push_back(std::move(element.back().value));
      owns = owns || element.back().owns;
    }
    else if (std::optional<ConstValue> e = isObjectType(type) ? std::nullopt : constConvertTo(args[k], type, depth + 1))
      elements.push_back(std::move(*e));
    else if (at.env)
      elements.push_back(ConstValue::unset(type));
    else
      return false;
    elementPlaces.push_back(std::move(at));
  }
  ConstBinding b{p->name, ConstValue::object(packTy, std::move(elements))};
  b.type = packTy;
  b.pack = true;
  b.packPlaces = std::move(elementPlaces);
  b.decl = p; // (what a pattern typed for one element names: constPatternFor)
  b.owns = owns;
  constSettle(b);
  env.push_back(std::move(b));
  return true;
}

auto GlobalScope::Impl::constBindLambdaParameter(ParamDecl* p, const Ty* type, size_t i, const std::vector<ConstValue>& args, const std::vector<std::optional<ConstPlace>>& places,
                                                  const std::vector<uint8_t>& categories, const TypeContext& fctx, int depth, std::vector<ConstBinding>& env) -> bool
{
  // `[](int& x) { ++x; }`, `[](const Shape& s) { return s.sides(); }` given a local: a reference to it or to its base part;
  // `[](Text text) { ... }`: a copy of the argument, made and destroyed as a function's parameter is.
  const bool object = isObjectType(type);
  if ((object || (type && type->isReference() && i < args.size())) &&
      constBindParameter(p, type, i, args, p->defaultValue, fctx, depth, &places, &categories, env))
    return true;
  std::optional<ConstValue> v = object           ? std::nullopt
                              : i < args.size() ? constConvertTo(args[i], type, 1)
                              : p->defaultValue ? constInitialize(type, p->defaultValue, fctx, 1, nullptr, true)
                                                : std::nullopt;
  if (!v)
  {
    // (a refusal says why: List<int>::sort's comparator was no constant without a word, thread I)
    if (constWhy().empty())
      constWhy() = "a lambda's parameter " + std::string(p->name == UINT32_MAX ? std::string_view("?") : symbols.name(p->name)) + " of type " +
                   (type ? types.toString(type, &symbols) : std::string("?")) +
                   (i < args.size() && args[i].type ? " given a " + types.toString(args[i].type, &symbols) : std::string(" without its argument"));
    return false;
  }
  env.push_back(constBinding(p->name, *v, type));
  if (type && type->isReference())
    env.back().writable = false; // a copy of what the argument names
  return true;
}

auto GlobalScope::Impl::constBindsBitField(const Ty* reference) -> bool
{
  if (reference->kind == TyKind::RRef || (reference->inner && reference->inner->isConst))
    return true;
  if (constWhy().empty())
    constWhy() = "a bit-field given to a reference of type " + types.toString(reference, &symbols) + ": a non-const lvalue reference binds none";
  return false;
}

auto GlobalScope::Impl::constAlias(uint32_t symbol, const ConstPlace& at, const Ty* declared) -> ConstBinding
{
  ConstBinding alias{symbol, ConstValue::unset(declared)};
  alias.type = at.type;
  constAliasTo(alias, at, isConstObject(declared->inner));
  return alias;
}

auto GlobalScope::Impl::constBinding(uint32_t symbol, const ConstValue& v, const Ty* declared) -> ConstBinding
{
  ConstBinding b{symbol, v};
  const Ty* t = declared ? types.unqualified(types.stripRef(declared)) : nullptr;
  // (A pointer's too: `int* p = nullptr` holds addresses later.)
  bool pointer = t && t->kind == TyKind::Pointer && t->isKnown() && !types.isDependent(t) && !containsAuto(t);
  b.type = t && (t->isArithmetic() || t->kind == TyKind::Enum || pointer) ? t : v.type;
  if (b.value.isObject())
  {
    if (declared && !declared->isReference())
      b.value.basePart = false; // (an object of its own)
    b.value.target = nullptr; // (it stands here)
    constSettle(b);
  }
  b.writable = !(declared && declared->isReference() && !(declared->inner && declared->inner->isConst)) &&
               !(declared && !declared->isReference() && declared->isConst);
  return b;
}

auto GlobalScope::Impl::constAssign(BinaryExpr* b, const TypeContext& ctx, int depth, std::optional<ConstPlace>* where) -> std::optional<ConstValue>
{
  // The right operand first, as C++17 orders it, where it is, a class's prvalue a temporary of the full expression; a scalar's
  // place where a function takes it (`total += count` of an operator+= taking `const i32&`).
  ConstOperand right;
  const Ty* assigned = b->lhs->ty ? types.unqualified(types.stripRef(b->lhs->ty)) : nullptr;
  const bool takes = constIsScalarOperand(b->rhs) && (b->call == OperatorCall::Function || !assigned || assigned->kind == TyKind::Class);
  // (`a = {5, 6}`: the parameter that the list makes, of the operator function or of the implicit assignment)
  const bool takesList = assigned && (assigned->kind == TyKind::Class || assigned->kind == TyKind::Lambda);
  auto* list = takesList && b->rhs->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(b->rhs) : nullptr;
  const Ty* listed = !list                                                        ? nullptr
                     : b->call == OperatorCall::Function                          ? constOperatorParameter(b, true, depth)
                     : b->call == OperatorCall::Builtin && P(b->op) == P::Assign ? types.rref(assigned)
                                                                                  : nullptr;
  std::optional<std::optional<ConstValue>> made = listed ? constListParameter(listed, list, ctx, depth, right) : std::nullopt;
  std::optional<ConstValue> r = made ? std::move(*made) : takes ? constScalarOperand(b->rhs, ctx, depth, right) : constOperand(b->rhs, ctx, depth, right);
  // `count = wrapper();`, `count += wrapper();`: the object converted before the left operand is evaluated, for an assignment to the
  // left operand's type, for another operator to the one scalar type that its class converts to.
  auto converted = [&](const Ty* left) -> std::optional<ConstValue> {
    const Ty* own = constObjectClass(*r);
    const ConstObject object = constOperandObject(*r, &right, b->rhs);
    const Ty* to = !left->isScalar() || P(b->op) == P::Assign ? left : scalarConversionOf(own);
    // (`count += wrapper()` of a class that converts to several: the R of the best built-in `L& operator+=(L&, R)`)
    if (!to && P(b->op) != P::Assign && !builtinOperands(P(b->op), left, conversionObject(constGivenTypes(object).first), nullptr, &to, nullptr))
      return std::nullopt;
    std::optional<ConstValue> v = constScalarFrom(object, to ? to : left, depth + 1);
    right = ConstOperand{std::nullopt, 0};
    return v;
  };
  auto wrapped = [&] {
    const Ty* own = r ? constObjectClass(*r) : nullptr;
    return own && own->kind == TyKind::Class;
  };
  std::optional<ConstPlace> place;
  if (IndexExpr* named = r && P(b->op) == P::Assign ? alternativeNamed(b->lhs) : nullptr)
  {
    // `u[X] = x` of a typed union (design.md 8.5): where u holds another alternative, or X is not assigned, x takes the place of
    // what u holds.
    bool replaced = false;
    place = constAssignedAlternative(named, constOperandObject(*r, &right, b->rhs), b, ctx, depth, replaced);
    if (where && replaced)
      *where = place;
    if (!place || replaced)
      return place ? constRead(*place) : std::nullopt;
    // (x is a temporary by then: an operator= that takes its parameter by value moves it)
    if (right.category == 0 && r->isObject() && r->type)
      right = {right.place ? right.place : constMaterialize(*r, r->type), 2};
  }
  if (assigned && assigned->isScalar() && b->call != OperatorCall::Function && wrapped())
    r = converted(assigned);
  // What the parameter of the operator function, or of the implicit assignment, makes of the right operand.
  else if (r && b->lhs->kind != NodeKind::NameExpr && assigned && !assigned->isScalar())
  {
    const Ty* parameter = constOperatorParameter(b, true, depth);
    if (const Ty* given = !parameter && b->call != OperatorCall::Function && P(b->op) == P::Assign && wrapped() && constOtherClass(constObjectClass(*r), assigned)
                            ? constGivenType(b->rhs) : nullptr)
      if (const GlobalScope::ObjectFrom from = assignedFrom(assigned, given, parameter); from.by == GlobalScope::ObjectFrom::By::Ambiguous || from.by == GlobalScope::ObjectFrom::By::Nothing)
        parameter = nullptr;
    if (!constMakeParameter(parameter, *r, right.place, right.category, ctx, depth))
      return std::nullopt;
  }
  std::optional<ConstValue> ranLeft;
  setCallPlaceRan(false);
  if (!place && r)
    place = constPlaceOf(b->lhs, ctx, depth + 1, true, &ranLeft);
  // `tie(a, b) = pair`: a class prvalue's operator runs on a temporary of the full expression, through
  // whose reference members it assigns what they refer to (the left operand evaluated once).
  if (!place && r && b->lhs->ty && !b->lhs->ty->isReference() && types.unqualified(b->lhs->ty)->kind == TyKind::Class)
  {
    if (!ranLeft && !constCallPlaceRan)
      ranLeft = constValue(b->lhs, ctx, depth + 1);
    if (ranLeft && ranLeft->isObject() && ranLeft->type)
      place = constMaterialize(*ranLeft, ranLeft->type);
  }
  if (!place || !place->writable())
    return std::nullopt;
  if (right.place && r->isObject() && !constPure(b->lhs))
    right.place->changed = constChangedSince(*right.place, *r);
  std::optional<ConstValue> old = P(b->op) == P::Assign ? std::optional<ConstValue>(ConstValue{}) : constRead(*place);
  if (!old)
    return std::nullopt;
  P op = P(b->op);
  // An object's own operator (`optional = position`, `total += amount`): run on it.
  const Ty* target = place->type ? types.unqualified(types.stripRef(place->type)) : nullptr;
  if (target && target->kind == TyKind::Class)
  {
    // The right operand as overload resolution sees it: an lvalue as `T&` (argumentType), so that
    // `y = x` copies and only `y = move(x)` moves.
    // Braces as the walk and the code generator present them, by their elements' types (braceListType): until 2026-12-23
    // `text = {}` chose no operator= and wrote a new object over the old one.
    const bool braces = b->rhs->kind == NodeKind::BraceInitExpr;
    const Ty* list = braces ? braceListType(b->rhs, initializerListDecl(), types) : nullptr;
    const Ty* rightType = list                                                                             ? list
                        : b->rhs->ty && b->rhs->ty->isKnown() && !types.isDependent(b->rhs->ty) ? b->rhs->ty
                                                                                                : constTypeOfValue(*r);
    Subst subst;
    Expr* source = nullptr;
    const uint8_t category = constCategory(b->lhs, source);
    const Ty* object = constObjectOf(b->lhs, ConstValue::unset(target), place); // (`move(a) += b` runs an operator+=(...) &&)
    // The function that the checker chose for the operands as they are written, or none, for the implicit assignment; else the one
    // that their values choose.
    const bool decided = !verifyInterpreterDecisions();
    FunctionDecl* const chosen = decided ? constOperatorCallee(b, subst, depth) : nullptr;
    const bool implicit = decided && b->call == OperatorCall::Builtin && op == P::Assign;
    FunctionDecl* f = chosen     ? b->calleeMember ? chosen : nullptr
                      : implicit ? nullptr
                                 : constClassOperator(target, op, {argumentType(b->rhs, rightType, types)}, subst, depth, true, object);
    // (the class's implicit copy or move assignment, as the walk chooses it: until 2026-12-22 `a = b` ran the class's
    // `template<class U> operator=(const U&)`, or a base's that the implicit one hides, where the program calls neither)
    if (ClassDecl* def = f && !chosen && op == P::Assign ? classDefinition(target) : nullptr;
        def && (!callableAssignment(def, f) || implicitAssignmentBeats(def, target, f, subst, argumentType(b->rhs, rightType, types))))
      f = nullptr;
    ConstOperand result; // (what its operator function returns: `a += b` is a only where that is a reference to it)
    if (chosen && !f)
    {
      if (!constDefinition(chosen))
        return std::nullopt;
      const std::vector<std::optional<ConstPlace>> places{place, right.place};
      const std::vector<uint8_t> categories{category, right.category};
      std::optional<ConstValue> given = constCallOperator(chosen, subst, {*old, *r}, nullptr, depth + 1, nullptr, &places, &categories, &result);
      if (where)
        *where = result.place;
      return given;
    }
    if (op != P::Assign && !chosen && (f || constMayCallFree(b)))
      if (std::optional<std::optional<ConstValue>> called = constFreeOverInherited(op, f, subst, {object, argumentType(b->rhs, rightType, types)},
                                                                                   {*old, *r}, {{place, category}, right}, ctx, depth, &result))
      {
        if (where)
          *where = result.place;
        return *called;
      }
    if (f && !constDefaulted(f) && constDefinition(f))
    {
      // Run on the object where it is, the right operand referred to where it is (`name = String(text)`), so that
      // `this == &other` compares and a move empties its source.
      std::vector<std::optional<ConstPlace>> places{right.place};
      std::vector<uint8_t> categories{right.category};
      if (!f->templateParams.empty() && !chosen)
      {
        // `tie(a, b) = pair`: an operator= template (Tuple's from a Pair), its own parameters deduced
        // from the right operand, as an operator() template's are (it was no candidate here, so a
        // class assigned only by one was no constant).
        CallExpr call{};
        call.kind = NodeKind::CallExpr;
        call.token = b->token;
        call.args = Span<Expr*>{&b->rhs, 1};
        LocalStack own(f);
        if (!constBindTemplate(f, {}, &call, {*r}, ctx, depth, subst, own, &categories))
          return std::nullopt;
      }
      std::optional<ConstValue> self = constRead(*place);
      if (!self)
        return std::nullopt;
      std::optional<ConstValue> given = constCallOperator(f, subst, {*r}, &self, depth + 1, &*place, &places, &categories, &result);
      if (!given || !self)
        return std::nullopt;
      if (where)
        *where = result.place;
      return given;
    }
    if (op != P::Assign)
      return std::nullopt; // `a += b` of a class without its operator+=
    if (f && !constDefaulted(f))
      return std::nullopt; // (deleted, or its body is not known)
    if (right.place && right.place->changed)
      r = constRead(*right.place); // (the operator takes it by reference: as the left operand's evaluation left it)
    if (r && braces && !(r->type && types.unqualified(types.stripRef(r->type)) == target))
    {
      // `e = {a, b}` of an implicit or defaulted operator=, which takes a temporary of the class that the braces make: until
      // 2026-12-23 no member's operator= ran, nor the old object's members' destructors.
      r = constConvertTo(r, target, depth + 1);
      right = {r ? constMaterialize(*r, target) : std::nullopt, 0};
    }
    if (!r)
      return std::nullopt;
    if (const std::optional<ConstUnion> u = r->type && types.unqualified(types.stripRef(r->type)) != target ? constUnion(target, depth) : std::nullopt)
    {
      // `u = x` of a value of an alternative's type (design.md 8.5): that alternative is set.
      size_t found = 0;
      const size_t which = constAlternativeFor(*u, types.typedUnionValueType(r->type), found);
      if (found > 1 || (found == 1 && !constSetAlternative(*u, *place, which, constOperandObject(*r, &right, b->rhs), depth)))
        return std::nullopt;
      if (found == 1)
      {
        if (where)
          *where = place;
        return constRead(*place);
      }
    }
    if (const std::optional<ConstObject> x = constAssignRunsCode(target) ? constBaseObject(constOperandObject(*r, &right, braces ? nullptr : b->rhs), target, depth)
                                                                         : std::nullopt)
    {
      // An implicit or defaulted operator= (`y = x` of a struct holding a String, or of one derived from it): member by
      // member, the right operand's parts referred to where they are (a move empties them).
      if (!constAssignObject(*place, target, *x, depth + 1))
        return std::nullopt;
      if (where)
        *where = place;
      return constRead(*place);
    }
    const ConstObject given{*r, right.category, right.place, constGivenType(b->rhs)};
    if (const std::optional<bool> assigned = constAssignConverted(*place, target, given, f, subst, depth + 1))
    {
      if (where)
        *where = place;
      return *assigned ? constRead(*place) : std::nullopt;
    }
  }
  if (target && target->kind == TyKind::Enum && op != P::Assign && b->call == OperatorCall::Function && b->callee && b->calleeMember)
  {
    // The enum's own (`Dir& operator+=(Dir other)`), run on it.
    Expr* source = nullptr;
    const ConstOperand object{place, constCategory(b->lhs, source)};
    const std::vector<std::optional<ConstPlace>> places{right.place};
    const std::vector<uint8_t> categories{right.category};
    ConstOperand result;
    ConstValue self = *old;
    std::optional<ConstValue> given = constEnumMethod(b->callee, self, {*r}, depth + 1, &object, &places, &categories, &result);
    if (where)
      *where = result.place;
    return given;
  }
  if (target && target->kind == TyKind::Enum && op != P::Assign && b->call == OperatorCall::Function && b->callee)
  {
    // `flags |= other` with an operator|=(Flags&, Flags) declared: that function, as the checker
    // chose it (Walker::enumOperator) and codegen calls it, given the left operand where it is
    // (language/enum_operand_calls_user_defined_operator); a template's under the arguments the operands deduce
    // (`zoom += 2` of OpenTTD's `template <typename E, enable_if_t<...> = true> E& operator+=(E&, int)`, which the
    // checker chooses since 2026-12-01: language/enum_operand_calls_operator_template).
    Subst args;
    const Ty* left = b->lhs->ty && b->lhs->ty->isKnown() && !types.isDependent(b->lhs->ty) ? argumentType(b->lhs, b->lhs->ty, types) : types.lref(target);
    const Ty* rightType = b->rhs->ty && b->rhs->ty->isKnown() && !types.isDependent(b->rhs->ty) ? argumentType(b->rhs, b->rhs->ty, types) : constTypeOfValue(*r);
    if (!constEnumOperatorArgs(b->callee, {left, rightType}, args))
      return std::nullopt;
    std::vector<std::optional<ConstPlace>> places{place, right.place};
    std::vector<uint8_t> categories{1, right.category};
    ConstOperand result;
    std::optional<ConstValue> given = constCallOperator(b->callee, args, {*old, *r}, nullptr, depth + 1, nullptr, &places, &categories, &result);
    if (where)
      *where = result.place;
    return given;
  }
  if (target && target->isScalar() && b->call != OperatorCall::Function && wrapped())
  {
    // (the left operand's type was not known before)
    if (!constOnlyNames(b->lhs))
      return std::nullopt;
    r = converted(target);
    if (!r)
      return std::nullopt;
  }
  std::optional<ConstValue> v = r;
  if (op != P::Assign)
  {
    std::optional<P> base = compoundAssignmentBase(op);
    if (!base)
      return std::nullopt;
    // (a bit-field operand promoted by its width: `u3 /= -2` divides ints)
    std::optional<ConstValue> lo = constOperandValue(b->lhs, old, ctx, depth), ro = constOperandValue(b->rhs, r, ctx, depth);
    if (!lo || !ro)
      return std::nullopt;
    v = old->isPointer()   ? constPointerArith(*base, *old, *r)
      : old->isAddress() ? constAddressArith(*base, *old, *r, depth)
                         : constArith().binary(*base, *lo, *ro);
  }
  v = v ? constConvertTo(v, place->type, depth + 1) : std::nullopt;
  if (v && target && target->kind == TyKind::Class && constObjectClass(*v) == target && constAssignRunsCode(target))
  {
    // (`flag = true` of a class with a constructor taking it: the object that it makes, assigned)
    const std::optional<ConstPlace> temporary = constMaterialize(*v, target);
    if (!constAssignObject(*place, target, ConstObject{*v, 0, temporary}, depth + 1))
      return std::nullopt;
    v = constRead(*place);
  }
  else if (!v || !constWrite(*place, *v))
    return std::nullopt;
  if (where)
    *where = place;
  return v;
}

auto GlobalScope::Impl::alternativeNamed(Expr* target) -> IndexExpr*
{
  while (target && target->kind == NodeKind::ParenExpr)
    target = static_cast<ParenExpr*>(target)->inner;
  auto* named = target && target->kind == NodeKind::IndexExpr ? static_cast<IndexExpr*>(target) : nullptr;
  const Ty* u = named && named->base && named->args.size() == 1 ? named->base->ty : nullptr;
  return u && Walker::typedUnionOf(types.unqualified(types.stripRef(u))) ? named : nullptr;
}

auto GlobalScope::Impl::constAssignedAlternative(IndexExpr* named, const ConstObject& x, const BinaryExpr* assignment, const TypeContext& ctx, int depth, bool& replaced)
  -> std::optional<ConstPlace>
{
  std::optional<ConstValue> ran;
  std::optional<ConstPlace> object = constPlaceOfObject(named->base, ctx, depth, true, &ran);
  if (!object && ran && ran->isObject() && ran->type)
    object = constMaterialize(*ran, ran->type);
  const std::optional<ConstUnion> u = object && object->writable() ? constUnion(object->type, depth) : std::nullopt;
  const std::optional<ConstValue> which = u ? constAlternativeNamed(named->args[0], ctx, depth + 1) : std::nullopt;
  const std::optional<ConstValue> whole = which ? constRead(*object) : std::nullopt;
  const std::optional<ConstValue> tag = whole ? constUnionTag(*whole, depth) : std::nullopt;
  if (!tag || which->kind != ConstValue::Kind::Int || which->i < 0 || !u->alternative(size_t(which->i)))
    return std::nullopt;
  const ConstPlace at = constAlternativePlace(*u, *object, size_t(which->i));
  const Ty* t = types.unqualified(at.type);
  // An operator= of its class for a value of another type assigns it where the class itself is not assigned; so does x of the type of
  // one of its alternatives where it is a typed union itself (`inner = x`).
  const Ty* const cls = constObjectClass(x.value);
  const bool another = cls != t, function = another && assignment->call == OperatorCall::Function && assignment->calleeMember;
  const Ty* const taken = function ? constOperatorParameter(assignment, true, depth) : nullptr;
  size_t found = 0;
  if (const std::optional<ConstUnion> inner = another && !function && x.value.type ? constUnion(t, depth) : std::nullopt)
    constAlternativeFor(*inner, types.typedUnionValueType(x.value.type), found);
  const bool own = function ? !(taken && types.unqualified(types.stripRef(taken)) == t) : found == 1;
  const bool none = static_cast<VariableDecl*>(u->decl->alternatives[size_t(which->i)])->voidAlternative;
  // (an object of another class: the checker's choice; any other value makes a temporary)
  const std::optional<bool> takes = tag->i != which->i || none || t->kind == TyKind::Array ? std::optional<bool>(false)
                                    : cls && another ? alternativeTakes(at.type, constGivenTypes(x).first, assignment, u->type)
                                                     : alternativeAssigned(at.type, another ? GlobalScope::Given::Ending : constGivenAs(x), u->type);
  const bool assigned = takes.value_or(false) || (own && tag->i == which->i && !none && !at.type->isConst);
  if (assigned)
    return at;
  replaced = true;
  return constReplaceAlternative(*u, *object, size_t(which->i), x, own, depth) ? std::optional<ConstPlace>(at) : std::nullopt;
}

auto GlobalScope::Impl::constEnumUnary(UnaryExpr* u, P op, const TypeContext& ctx, int depth, ConstOperand* result) -> std::optional<std::optional<ConstValue>>
{
  bool step = op == P::PlusPlus || op == P::MinusMinus;
  bool postfix = step && u->postfix;
  if (u->postfix && !step)
    return std::nullopt;
  const Ty* operand = argumentType(u->operand, u->operand->ty, types);
  if (u->call == OperatorCall::Function && u->callee && u->calleeMember && !verifyInterpreterDecisions())
  {
    // A kpp enum's own member operator (`Dir operator-() const`, `Dir& operator++()`), postfix given 0.
    ConstOperand object;
    std::optional<ConstValue> self = constScalarOperand(u->operand, ctx, depth, object);
    if (!self)
      return std::optional<ConstValue>();
    std::vector<ConstValue> args;
    if (postfix)
      args.push_back(ConstValue::integer(0, types.intType()));
    return std::optional<std::optional<ConstValue>>(constEnumMethod(u->callee, *self, args, depth + 1, &object, nullptr, nullptr, result));
  }
  FunctionDecl* f = u->call == OperatorCall::Function && !u->calleeMember ? u->callee : nullptr;
  if (verifyInterpreterDecisions())
  {
    // KPP_VERIFY_DECISIONS: this lookup's own, against the checker's.
    std::vector<const Ty*> argTypes{operand};
    if (postfix)
      argTypes.push_back(types.intType());
    FunctionDecl* own = constFreeFunction(opSymbols[uint32_t(op)], argTypes, ctx);
    const Ty* ft = own ? declaredTypeOf(own, nullptr, 0) : nullptr;
    if (ft && (ft->kind != TyKind::Function || ft->args.size() != argTypes.size() ||
               types.unqualified(types.stripRef(ft->args[0])) != types.unqualified(types.stripRef(operand))))
      own = nullptr;
    if (own != f && (!own || !f || constDefinition(own) != constDefinition(f)))
      fprintf(stderr, "%s: error: decision check (interpreter): it calls %s, the checker chose %s\n",
              ctx.function && ctx.function->file ? locationOf(ctx.function->file, u->token).c_str() : "<interpreter>",
              own ? debugName(own->name.last().symbol).c_str() : "the built-in operator", f ? debugName(f->name.last().symbol).c_str() : "the built-in operator");
    f = own;
  }
  if (!f)
    return std::nullopt; // the built-in operator
  // `!flags`, `~flags`, `++d`, `d++`: the operator function declared for the enumeration that the
  // checker chose (Walker::enumUnaryOperator, design.md 24), as codegen calls it, its operand where it
  // is for a reference parameter; postfix given 0 too (language/enum_operand_calls_user_defined_operator). A
  // template's under the arguments the operand deduces (OpenTTD's `++zoom` of `template <typename E, enable_if_t<...> =
  // true> E& operator++(E&)`; until 2026-12-01 the built-in increment: language/enum_operand_calls_operator_template).
  ConstOperand at;
  std::optional<ConstValue> v = constScalarOperand(u->operand, ctx, depth, at);
  if (!v)
    return std::optional<ConstValue>();
  Subst fnArgs;
  std::vector<const Ty*> argTypes{operand && operand->isKnown() && !types.isDependent(operand) ? operand
                                  : at.category == 1                                           ? types.lref(constTypeOfValue(*v))
                                                                                               : constTypeOfValue(*v)};
  if (postfix)
    argTypes.push_back(types.intType());
  if (!constEnumOperatorArgs(f, argTypes, fnArgs))
    return std::optional<ConstValue>();
  std::vector<ConstValue> args{*v};
  std::vector<std::optional<ConstPlace>> places{at.place};
  std::vector<uint8_t> categories{at.category};
  if (postfix)
  {
    args.push_back(ConstValue::integer(0, types.intType()));
    places.push_back(std::nullopt);
    categories.push_back(0);
  }
  return constCallOperator(f, fnArgs, args, nullptr, depth + 1, nullptr, &places, &categories, result);
}

auto GlobalScope::Impl::constUndecidedEnumOperator(P op, const std::vector<ConstValue>& operands, const TypeContext& ctx, int depth)
    -> std::optional<std::optional<ConstValue>>
{
  if (operands.empty() || operands.size() > 2 || isAssignmentOperator(op))
    return std::nullopt;
  std::vector<const Ty*> operandTypes;
  bool anyEnum = false;
  for (const ConstValue& v : operands)
  {
    const Ty* t = v.type ? types.unqualified(types.stripRef(v.type)) : nullptr;
    if (!t || !t->isKnown() || types.isDependent(t))
      return std::nullopt;
    anyEnum = anyEnum || (t->kind == TyKind::Enum && t->decl);
    operandTypes.push_back(t);
  }
  if (!anyEnum)
    return std::nullopt;
  if (operands.size() == 2 && (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq || op == P::GreaterEq ||
                               op == P::Spaceship))
    return constUndecidedEnumComparison(op, operands[0], operands[1], operandTypes[0], operandTypes[1], ctx, depth);
  uint32_t symbol = opSymbols[uint32_t(op)];
  // A kpp enum's own member operator, of the left operand's enumeration (`Dir operator-() const`, `Dir operator+(const Dir&)
  // const`), its object that value.
  const Ty* first = operandTypes[0];
  if (Scope* own = first->kind == TyKind::Enum && first->decl ? first->decl->ownScope : nullptr)
  {
    Lookup members;
    if (lookupInScope(own, symbol, members, depth + 1) && members.foundIn == own)
    {
      std::vector<FunctionDecl*> candidates;
      auto take = [&](Decl* d) {
        if (d && d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static) && d->templateParams.empty())
          candidates.push_back(static_cast<FunctionDecl*>(d));
      };
      if (members.overloads)
        for (const Entry& e : *members.overloads)
          take(e.decl);
      else
        take(members.decl);
      std::vector<const Ty*> argTypes(operandTypes.begin() + 1, operandTypes.end());
      bool ambiguous = false;
      FunctionDecl* f = candidates.empty() ? nullptr : chooseAmong(candidates, argTypes, nullptr, first, ambiguous);
      if (f && !ambiguous)
      {
        ConstValue self = operands[0];
        const ConstOperand object{std::nullopt, 1}; // (where it is is not known: not run where it may change it)
        return std::optional<std::optional<ConstValue>>(constEnumMethod(f, self, std::vector<ConstValue>(operands.begin() + 1, operands.end()), depth + 1, &object));
      }
    }
  }
  // A free one that takes the enumeration as it is (not through a conversion to some class), a template's under the
  // arguments the operands deduce, as enumOperator chooses it.
  FunctionDecl* f = constFreeFunction(symbol, operandTypes, ctx, true);
  Subst fnArgs;
  if (!f || enumOperatorCall(f, op, operandTypes) != EnumOperatorCall::Function || !constEnumOperatorArgs(f, operandTypes, fnArgs))
    return std::nullopt; // the built-in operator
  return std::optional<std::optional<ConstValue>>(constCallOn(f, fnArgs, operands, nullptr, depth + 1));
}

auto GlobalScope::Impl::constUndecidedEnumComparison(P op, const ConstValue& l, const ConstValue& r, const Ty* lt, const Ty* rt, const TypeContext& ctx,
                                                     int depth) -> std::optional<std::optional<ConstValue>>
{
  const std::optional<std::optional<ConstValue>> noConstant(std::in_place, std::nullopt);
  auto value = [](std::optional<ConstValue> v) { return std::optional<std::optional<ConstValue>>(std::move(v)); };
  bool equality = op == P::EqEq || op == P::NotEq;
  P written = op == P::NotEq ? P::EqEq : op;    // (the operator whose functions take the operands as written)
  P turned = equality ? P::EqEq : P::Spaceship; // (and whose functions take them reversed)
  // The operators of which that take first and second, as the walk finds them (Walker::operatorFunction): the first
  // operand's kpp enum's own member operator, unless a free one takes them strictly better, else the free one, or the free
  // ones tied where none is better. False where a member and a free one take them equally well, or two members do (C++'s
  // ambiguity, which the walk says where it reaches the comparison).
  struct Found
  {
    std::vector<FunctionDecl*> functions;
    Subst classArgs;
    bool member = false;
  };
  auto lookup = [&](P which, const Ty* first, const Ty* second, Found& found) -> bool
  {
    uint32_t symbol = opSymbols[uint32_t(which)];
    FunctionDecl* own = nullptr;
    Lookup members;
    if (Scope* scope = first->kind == TyKind::Enum && first->decl ? first->decl->ownScope : nullptr;
        scope && lookupInScope(scope, symbol, members, depth + 1) && members.foundIn == scope)
    {
      std::vector<FunctionDecl*> candidates;
      auto take = [&](Decl* d)
      {
        if (d && d->kind == NodeKind::FunctionDecl && !(d->flags & DF_Static) && d->templateParams.empty())
          candidates.push_back(static_cast<FunctionDecl*>(d));
      };
      if (members.overloads)
        for (const Entry& e : *members.overloads)
          take(e.decl);
      else
        take(members.decl);
      bool ambiguous = false;
      own = candidates.empty() ? nullptr : chooseAmong(candidates, {second}, nullptr, first, ambiguous);
      if (ambiguous)
        return false;
    }
    Subst classArgs;
    std::vector<FunctionDecl*> tied;
    FunctionDecl* free = constFreeFunction(symbol, {first, second}, ctx, true, &classArgs, &tied);
    if (own)
    {
      const int better = free ? compareFreeWithMember(free, classArgs, own, Subst{}, first, second) : -1;
      if (better == 0 || (!free && !tied.empty()))
        return false;
      if (better != 1)
      {
        found.functions = {own};
        found.member = true;
        return true;
      }
    }
    found.functions = free ? std::vector<FunctionDecl*>{free} : std::move(tied);
    found.classArgs = classArgs;
    return true;
  };
  Found forward;
  if (!lookup(written, lt, rt, forward))
    return noConstant;
  if (forward.member)
  {
    // (a kpp enum's own member operator that takes the operands as written: called, as the walk calls it)
    ConstValue self = l;
    std::optional<ConstValue> result = constEnumMethod(forward.functions[0], self, {r}, depth + 1);
    if (!result || op != P::NotEq)
      return value(std::move(result));
    return value(constRewrittenComparison(op, *result, false, ctx, depth));
  }
  std::vector<EnumComparisonCandidate> candidates;
  addEnumComparisonCandidates(candidates, written, forward.functions, forward.classArgs, false, false, false, lt, rt);
  if (!equality && op != P::Spaceship)
  {
    Found threeWay;
    if (!lookup(P::Spaceship, lt, rt, threeWay))
      return noConstant;
    addEnumComparisonCandidates(candidates, P::Spaceship, threeWay.functions, threeWay.classArgs, threeWay.member, false, true, lt, rt);
  }
  Found back;
  if (!lookup(turned, rt, lt, back))
    return noConstant;
  addEnumComparisonCandidates(candidates, turned, back.functions, back.classArgs, back.member, true, !equality, lt, rt);
  if (candidates.empty())
    return std::nullopt; // the built-in operator
  std::optional<size_t> chosen = chooseEnumComparison(op, candidates, lt, rt, nullptr);
  if (!chosen)
    return noConstant;
  const EnumComparisonCandidate& c = candidates[*chosen];
  if (!c.f)
    return std::nullopt; // the built-in operator
  const ConstValue& a = c.reversed ? r : l;
  const ConstValue& b = c.reversed ? l : r;
  std::optional<ConstValue> result;
  if (c.member)
  {
    ConstValue self = a;
    result = constEnumMethod(c.f, self, {b}, depth + 1);
  }
  else
    result = constCallOn(c.f, c.args, {a, b}, nullptr, depth + 1);
  if (!result || (op != P::NotEq && !c.reversed && !c.threeWay))
    return value(std::move(result));
  return value(constRewrittenComparison(op, *result, c.reversed, ctx, depth));
}

auto GlobalScope::Impl::constRewrittenComparison(P op, const ConstValue& result, bool reversed, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  if (op == P::EqEq || op == P::NotEq)
  {
    std::optional<bool> holds = constTruth(result, depth + 1);
    if (!holds)
      return std::nullopt;
    return ConstValue::integer(op == P::EqEq ? *holds : !*holds, types.boolType());
  }
  if (op == P::Spaceship)
  {
    if (!reversed)
      return result;
    // `0 <=> result`: an ordering's order the other way round (unordered, 2, staying unordered), of its type; a number's
    // order against 0 as the built-in `0 <=> n` gives it, the library's strong_ordering (Walker::turnedOrderType), as
    // codegen turns them (threeWayResultTurned)
    std::optional<int64_t> turned;
    const Ty* ot = nullptr;
    if (result.isScalar())
    {
      if (std::optional<int> order = constScalarOrder(ConstValue::integer(0, types.intType(32)), result))
        turned = *order;
      ot = orderingType();
    }
    else if (result.isObject() && result.parts && result.parts->size() == 1 && (*result.parts)[0].kind == ConstValue::Kind::Int)
    {
      int64_t order = (*result.parts)[0].i; // (the library's strong_ordering, its value)
      turned = order == 2 ? 2 : -order;
      ot = result.type ? types.unqualified(types.stripRef(result.type)) : nullptr;
    }
    if (!turned || !ot || ot->kind != TyKind::Class)
      return std::nullopt;
    return constConstruct(ot, {ConstValue::integer(*turned, types.intType(8))}, false, depth + 1);
  }
  const ConstValue zero = ConstValue::integer(0, types.intType(32));
  P cmp = !reversed ? op : op == P::Less ? P::Greater : op == P::Greater ? P::Less : op == P::LessEq ? P::GreaterEq : P::LessEq;
  return constBinaryValues(cmp, result, zero, ctx, depth + 1);
}

auto GlobalScope::Impl::constTurnedComparison(BinaryExpr* b, P op, const TypeContext& ctx, int depth) -> std::optional<std::optional<ConstValue>>
{
  Subst args;
  FunctionDecl* f = verifyInterpreterDecisions() ? nullptr : constOperatorCallee(b, args, depth);
  if (!f)
    return std::nullopt;
  // (the left operand is evaluated also after a right one that is no constant: constBinaryChain)
  Expr* written[2] = {b->rhs, b->lhs};
  std::optional<ConstValue> values[2];
  ConstOperand operands[2];
  bool failed = false;
  for (size_t i = 0; i < 2; ++i)
  {
    values[i] = constIsScalarOperand(written[i]) ? constScalarOperand(written[i], ctx, depth, operands[i])
                                                 : constOperandValue(written[i], constOperand(written[i], ctx, depth, operands[i]), ctx, depth);
    failed = failed || !values[i] ||
             (i == 0 && constOrderTells(Span<Expr*>{written, 2}) &&
              !constMakeParameter(constOperatorParameter(b, true, depth), *values[i], operands[i].place, operands[i].category, ctx, depth));
  }
  if (failed)
    return std::optional<ConstValue>();
  if (operands[0].place && values[0]->isObject() && !constPure(b->lhs))
    operands[0].place->changed = constChangedSince(*operands[0].place, *values[0]);
  return constRewrittenThrough(b, op, f, args, *values[1], *values[0], &operands[1], &operands[0], ctx, depth);
}

auto GlobalScope::Impl::constRewrittenThrough(const BinaryExpr* node, P op, FunctionDecl* f, const Subst& args, const ConstValue& l, const ConstValue& r,
                                              const ConstOperand* lo, const ConstOperand* ro, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  const bool reversed = node->rewrittenReversed;
  const ConstValue& a = reversed ? r : l;
  const ConstValue& b = reversed ? l : r;
  const ConstOperand* ao = reversed ? ro : lo;
  const ConstOperand* bo = reversed ? lo : ro;
  std::vector<std::optional<ConstPlace>> places{bo ? bo->place : std::nullopt};
  std::vector<uint8_t> categories{bo ? bo->category : uint8_t(0)};
  ConstOperand given{std::nullopt, 0};
  std::optional<ConstValue> compared;
  if (node->calleeMember)
  {
    if (ao && constChangesCopy(f, ao->category, ao->place))
      return std::nullopt;
    std::optional<ConstValue> self = a;
    compared = constCallOperator(f, args, {b}, &self, depth + 1, ao && ao->place ? &*ao->place : nullptr, &places, &categories, &given);
  }
  else
  {
    places.insert(places.begin(), ao ? ao->place : std::nullopt);
    categories.insert(categories.begin(), ao ? ao->category : uint8_t(0));
    compared = constCallOperator(f, args, {a, b}, nullptr, depth + 1, nullptr, &places, &categories, &given);
  }
  if (!compared || (op != P::EqEq && op != P::NotEq))
    return compared ? constRewrittenComparison(op, *compared, reversed, ctx, depth) : std::nullopt;
  const std::optional<bool> holds = constTruth(constOperandObject(*compared, &given), depth + 1);
  return holds ? std::optional<ConstValue>(ConstValue::integer(op == P::EqEq ? *holds : !*holds, types.boolType())) : std::nullopt;
}

auto GlobalScope::Impl::constEnumOperatorArgs(FunctionDecl* f, const std::vector<const Ty*>& operandTypes, Subst& out) -> bool
{
  out = Subst{};
  if (f->templateParams.empty())
    return true;
  for (const Ty* t : operandTypes)
    if (!t || !t->isKnown() || types.isDependent(t))
      return false;
  deduceCall(f, declaredTypeOf(f, nullptr, 0), operandTypes, out);
  fillDefaultTemplateArgs(f, out);
  for (Decl* p : f->templateParams)
    if (const Ty* bound = out.find(p); !bound || !bound->isKnown() || types.isDependent(bound))
      return false;
  return true;
}

auto GlobalScope::Impl::constIncrement(UnaryExpr* u, bool increment, const TypeContext& ctx, int depth, std::optional<ConstPlace>* where) -> std::optional<ConstValue>
{
  std::optional<ConstValue> ran;
  std::optional<ConstPlace> place = constPlaceOfObject(u->operand, ctx, depth, true, &ran); // (`++make()`: a temporary)
  if (!place || !place->writable())
    return std::nullopt;
  std::optional<ConstValue> old = constRead(*place);
  if (!old)
    return std::nullopt;
  if (old->isObject() && old->type && !old->type->isBraceList() && types.unqualified(types.stripRef(old->type))->kind == TyKind::Class)
  {
    // `++it` of an object: its class's operator++ (postfix: operator++(int), given 0) run on it where
    // it is, as codegen calls it, and what that function returns.
    P op = increment ? P::PlusPlus : P::MinusMinus;
    Subst subst;
    std::vector<const Ty*> argTypes;
    std::vector<ConstValue> args;
    if (u->postfix)
    {
      argTypes.push_back(types.intType());
      args.push_back(ConstValue::integer(0, types.intType()));
    }
    FunctionDecl* f = constClassOperator(old->type, op, argTypes, subst, depth, false, constObjectOf(u->operand, *old, place));
    std::vector<const Ty*> operandTypes{constObjectOf(u->operand, *old, place)};
    Expr* source = nullptr;
    const uint8_t category = constCategory(u->operand, source);
    std::vector<ConstValue> operands{*old};
    operandTypes.insert(operandTypes.end(), argTypes.begin(), argTypes.end());
    operands.insert(operands.end(), args.begin(), args.end());
    ConstOperand result;
    if (f || constMayCallFree(u))
      if (std::optional<std::optional<ConstValue>> called = constFreeOverInherited(op, f, subst, operandTypes, operands, {{place, category}, {std::nullopt, 0}}, ctx, depth, &result))
      {
        if (where)
          *where = result.place;
        return *called;
      }
    if (!f || !constDefinition(f))
    {
      if (constWhy().empty())
        constWhy() = std::string(u->postfix ? "a postfix " : "a prefix ") + std::string(punctuatorSpelling(op)) + " on " +
                     types.toString(types.unqualified(types.stripRef(old->type)), &symbols) + " without an operator function the evaluator can run";
      return std::nullopt;
    }
    std::optional<ConstValue> self = old;
    std::optional<ConstValue> r = constCallOperator(f, subst, args, &self, depth + 1, &*place, nullptr, nullptr, &result);
    if (where)
      *where = result.place;
    return r;
  }
  ConstValue one = ConstValue::integer(1, types.intType());
  std::optional<ConstValue> v = old->isPointer()   ? constPointerArith(increment ? P::Plus : P::Minus, *old, one)
                                : old->isAddress() ? constAddressMove(*old, increment ? 1 : -1, depth)
                                                   : constArith().binary(increment ? P::Plus : P::Minus, *old, one);
  v = v ? constConvertTo(v, place->type, depth + 1) : std::nullopt;
  if (!v || !constWrite(*place, *v))
    return std::nullopt;
  if (where && !u->postfix)
    *where = place;
  return u->postfix ? *old : *v;
}

auto GlobalScope::Impl::isAssignmentOperator(P op) -> bool
{
  switch (op)
  {
    case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign: case P::PercentAssign:
    case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign: case P::ShrAssign:
      return true;
    default:
      return false;
  }
}

auto GlobalScope::Impl::hasNestedLabel(Stmt* s, int depth) -> bool
{
  if (!s || depth > maxNestedLevels)
    return false;
  switch (s->kind)
  {
    case NodeKind::CaseStmt: case NodeKind::DefaultStmt: return depth > 1; // the body's own statements are at depth 1
    case NodeKind::BlockStmt:
      for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
        if (hasNestedLabel(inner, depth + 1))
          return true;
      return false;
    case NodeKind::IfStmt: return hasNestedLabel(static_cast<IfStmt*>(s)->then, depth + 1) || hasNestedLabel(static_cast<IfStmt*>(s)->else_, depth + 1);
    case NodeKind::ForStmt: return hasNestedLabel(static_cast<ForStmt*>(s)->body, depth + 1);
    case NodeKind::WhileStmt: return hasNestedLabel(static_cast<WhileStmt*>(s)->body, depth + 1);
    case NodeKind::DoStmt: return hasNestedLabel(static_cast<DoStmt*>(s)->body, depth + 1);
    case NodeKind::ForConstexprStmt:
    {
      // (the labels directly in one that stands directly in the switch's body are the switch's: constSwitchParts)
      Stmt* body = static_cast<ForConstexprStmt*>(s)->body;
      if (depth > 1)
        return hasNestedLabel(body, depth + 1);
      auto nested = [](Stmt* inner) { return inner && inner->kind != NodeKind::CaseStmt && inner->kind != NodeKind::DefaultStmt && hasNestedLabel(inner, 2); };
      const Span<Stmt*> inBlock = body && body->kind == NodeKind::BlockStmt ? static_cast<BlockStmt*>(body)->stmts : Span<Stmt*>{};
      return inBlock.empty() ? nested(body) : std::any_of(inBlock.begin(), inBlock.end(), nested);
    }
    default: return false; // a nested switch has labels of its own
  }
}

GlobalScope::Impl::ConstNamed::ConstNamed(uint32_t symbol, const Ty* t, uint32_t token)
{
  part.symbol = symbol;
  variable.kind = NodeKind::VariableDecl;
  variable.token = token;
  name.kind = NodeKind::NameExpr;
  name.token = token;
  name.name.parts = Span<NamePart>{&part, 1};
  name.resolved = &variable;
  name.ty = t;
}

auto GlobalScope::Impl::constElementIsOfVariable(const Ty* elementTy, const Ty* declared) -> bool
{
  if (!elementTy || elementTy->kind != TyKind::LRef || !declared)
    return !elementTy || !declared; // (of an unknown type: the loop's own rules, as an element of the variable's type)
  if (containsAuto(declared))
    return declared->kind != TyKind::RRef || !declared->inner->isConst; // (`auto&&` refers to an lvalue, `const auto&&` to none)
  return declared->kind != TyKind::RRef && types.unqualified(types.stripRef(declared)) == types.unqualified(types.stripRef(elementTy));
}

auto GlobalScope::Impl::constNameLoopVariable(VariableDecl* v, const Ty* declared, const Ty* elementTy, std::vector<ConstBinding>& env, const TypeContext& ctx, int depth) -> bool
{
  const size_t at = env.size() - 1;
  const Ty* seen = nullptr;
  if (declared && containsAuto(declared) && elementTy && elementTy->isKnown())
    if (seen = deduceVariable(v, declared, elementTy); !seen || !seen->isKnown() || containsAuto(seen))
      seen = nullptr;
  if (v->structuredBindings.empty())
  {
    // (`for (const Shape& s : squares) area(s);`: an argument of the declared type, no Square)
    env[at].decl = seen || (declared && !containsAuto(declared)) ? v : nullptr;
    env[at].seenAs = seen;
    return true;
  }
  return constBindNames(v, env, at, seen, ctx, depth); // `for (const auto& [key, value] : map)`: the names in the element
}

auto GlobalScope::Impl::constDeclareAlone(VariableDecl* v, Expr* init, const TypeContext& ctx, std::vector<ConstBinding>& env, int depth) -> ConstFlow
{
  const size_t mark = env.size();
  ConstTemps temps;
  ConstFlow flow = constDeclare(v, ctx, env, depth, init);
  if (!constEndTemps(temps, depth, flow != ConstFlow::Failed))
    flow = ConstFlow::Failed;
  constEndReferences(env, mark, temps);
  return flow;
}

auto GlobalScope::Impl::constRangeForIterators(RangeForStmt* r, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth, const ConstValue& begin, const ConstValue& end, const Ty* declared, uint32_t name) -> ConstFlow
{
  // (`auto __begin = range.begin(), __end = range.end();`, [stmt.ranged] 1: not const whatever the two give)
  auto held = [&](uint32_t symbol, ConstValue value) {
    value.type = types.unqualified(types.stripRef(value.type));
    env.push_back(constBinding(symbol, value, value.type));
    env.back().owns = true;
    return ConstPlace{&env, env.size() - 1, {}, value.type};
  };
  ConstPlace it = held(constIteratorSymbol, begin), last = held(0, end);
  const Ty* iterator = it.type;
  Subst derefSubst, stepSubst;
  FunctionDecl* deref = constClassOperator(iterator, P::Star, {}, derefSubst, depth, false, types.lref(iterator));
  FunctionDecl* step = constClassOperator(iterator, P::PlusPlus, {}, stepSubst, depth, false, types.lref(iterator));
  // `++it` by a free operator, a hidden friend of the iterator's class or of a base's (a free operator* the evaluator does not run).
  Subst freeArgs, freeStepArgs;
  const std::vector<const Ty*> operand{types.lref(iterator)};
  const bool freeStep = step ? constFreeBeatingInherited(P::PlusPlus, step, stepSubst, operand, ctx, freeStepArgs) != nullptr
                             : constFreeFunction(opSymbols[uint32_t(P::PlusPlus)], operand, ctx, true, &freeStepArgs) != nullptr;
  if (!deref || !constDefinition(deref) || (!freeStep && (!step || !constDefinition(step))) || constFreeBeatingInherited(P::Star, deref, derefSubst, operand, ctx, freeArgs))
  {
    if (constWhy().empty())
      constWhy() = "a range-for over iterators of " + types.toString(iterator, &symbols) + " without operator* and prefix operator++ the evaluator can run";
    return ConstFlow::Failed;
  }
  const Ty* elementTy = constResultType(deref, derefSubst);
  const bool ofVariable = constElementIsOfVariable(elementTy, declared);
  ConstNamed iteratorName(constIteratorSymbol, iterator, r->var->token);
  UnaryExpr dereference{}; // `*__begin`
  dereference.kind = NodeKind::UnaryExpr;
  dereference.token = r->var->token;
  dereference.op = uint32_t(P::Star);
  dereference.operand = &iteratorName.name;
  dereference.ty = elementTy;
  dereference.call = OperatorCall::Function;
  dereference.callee = deref;
  dereference.calleeMember = true;
  std::optional<LocalStack> names;
  TypeContext inner = ctx;
  constVariableNames(r->var, names, inner);
  for (;;)
  {
    if (++constSteps() > constStepBudget())
      return ConstFlow::Failed;
    ConstOperand left{it, 1}, right{last, 1};
    std::optional<ConstValue> a = constRead(it), b = constRead(last);
    std::optional<ConstValue> more = a && b ? constBinaryValues(P::NotEq, *a, *b, ctx, depth + 1, &left, &right) : std::nullopt;
    std::optional<bool> go = more ? constTruth(*more, depth + 1) : std::nullopt;
    if (!go)
      return ConstFlow::Failed;
    if (!*go)
      break;
    size_t bodyMark = env.size();
    std::optional<ConstValue> ran; // (what `*it` refers to, no place of the run)
    std::optional<ConstPlace> element = ofVariable ? constCallPlace(deref, derefSubst, {}, it, depth + 1, nullptr, nullptr, &ran) : std::nullopt; // `*it` refers to the element
    if (!ofVariable)
    {
      if (constDeclareAlone(static_cast<VariableDecl*>(r->var), &dereference, ctx, env, depth) == ConstFlow::Failed)
        return ConstFlow::Failed;
    }
    else if (declared && declared->isReference() && element)
    {
      ConstPlace resolved = constResolve(*element);
      ConstBinding alias{name, ConstValue::unset(declared)};
      alias.type = element->type;
      constAliasTo(alias, resolved, declared->inner && declared->inner->isConst);
      env.push_back(std::move(alias));
    }
    else
    {
      std::optional<ConstValue> value = ran;
      if (element)
        value = constRead(*element);
      else if (!ran)
      {
        std::optional<ConstValue> self = constRead(it);
        value = self ? constCallOn(deref, derefSubst, {}, &self, depth + 1, &it) : std::nullopt; // `*it` by value
      }
      if (!value || value->isUnset())
        return ConstFlow::Failed;
      const Ty* own = declared && !containsAuto(declared) ? declared : value->type;
      const uint8_t category = !elementTy || !elementTy->isReference() ? 0 : elementTy->kind == TyKind::RRef ? 2 : 1;
      if (const std::optional<std::optional<ConstValue>> made =
            own && !own->isReference() ? constMakeFrom(own, ConstObject{*value, category, element}, true, depth + 1) : std::nullopt)
        value = *made;
      else if (declared && !containsAuto(declared))
        value = constConvertTo(value, declared, depth + 1);
      if (!value)
        return ConstFlow::Failed;
      env.push_back(constBinding(name, *value, declared));
      env.back().owns = !(declared && declared->isReference());
      if (declared && declared->isReference())
        env.back().writable = false;
    }
    if (ofVariable && !constNameLoopVariable(static_cast<VariableDecl*>(r->var), declared, elementTy, env, ctx, depth))
      return ConstFlow::Failed;
    ConstFlow flow = constStatement(r->body, inner, env, result, depth + 1);
    if (!constEndLocals(env, bodyMark, depth, flow != ConstFlow::Failed))
      return ConstFlow::Failed;
    if (flow == ConstFlow::Returned || flow == ConstFlow::Failed)
      return flow;
    if (flow == ConstFlow::Break)
      break;
    std::optional<ConstValue> self = constRead(it);
    if (!self)
      return ConstFlow::Failed;
    if (freeStep)
    {
      std::optional<std::optional<ConstValue>> stepped = constFreeOverInherited(P::PlusPlus, step, stepSubst, operand, {*self}, {{it, 1}}, ctx, depth + 1);
      if (!stepped || !*stepped)
        return ConstFlow::Failed;
    }
    else if (!constCallOn(step, stepSubst, {}, &self, depth + 1, &it)) // `++it`, where it is
      return ConstFlow::Failed;
  }
  return ConstFlow::Next;
}

auto GlobalScope::Impl::constForConstexpr(ForConstexprStmt* f, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth) -> ConstFlow
{
  // `for constexpr` in a function run at compile time: its body once per element, the variable bound to the element
  // as the code generator binds it; break and continue as there (kovarex, 2026-11-22: "The constexpr for should actually
  // be allowed in constexpr functions"; `for constexpr (auto m : members(T)) return std::isConvertible<m.type, T>;` made
  // its function no constant).
  std::vector<std::pair<const Ty*, Stmt*>> elements;
  if (!constForConstexprBodies(f, ctx, elements, depth + 1))
    return ConstFlow::Failed;
  for (const auto& [element, body] : elements)
  {
    ConstLoopElement round(*this, f, element, ctx, env);
    ConstFlow flow = constStatement(body, round.ctx, env, result, depth + 1);
    if (flow == ConstFlow::Break)
      break;
    if (flow != ConstFlow::Next && flow != ConstFlow::Continue)
      return flow; // a return or a failure
  }
  return ConstFlow::Next;
}

auto GlobalScope::Impl::constForConstexprBodies(ForConstexprStmt* f, const TypeContext& ctx, std::vector<std::pair<const Ty*, Stmt*>>& out, int depth) -> bool
{
  std::vector<const Ty*> elements;
  if (!f->var || !constForConstexprElements(f, ctx, elements, depth + 1))
  {
    if (constWhy().empty())
      constWhy() = "a for constexpr whose elements are not known here";
    return false;
  }
  const bool copies = f->elementBodies.size() == elements.size();
  if (!copies && f->listed && elements.size() > 1)
  {
    // Its nodes hold the last element's types and functions: what runs here is no copy that constants run (constantsBody).
    if (constWhy().empty())
      constWhy() = "a for constexpr whose body is typed for another of its elements here";
    return false;
  }
  for (size_t i = 0; i < elements.size(); ++i)
    out.push_back({elements[i], copies ? f->elementBodies[i] : f->body});
  return true;
}

GlobalScope::Impl::ConstLoopElement::ConstLoopElement(Impl& impl, const ForConstexprStmt* f, const Ty* element, const TypeContext& around,
                                                      std::vector<ConstBinding>& env)
  : bound(around.subst ? *around.subst : Subst{}), locals(impl.localsOf(around)), ctx(around), hidden(env)
{
  auto* v = static_cast<TemplateParamDecl*>(f->var);
  bound.bind(v, element);
  locals.push(v->name, v); // (`m.type`)
  hidden.hide(v->name);
  ctx.subst = &bound;
  ctx.locals = &locals;
}

auto GlobalScope::Impl::constSwitchParts(BlockStmt* body, bool implicitBreaks, const TypeContext& ctx, std::vector<ConstBinding>& env,
                                         std::vector<ConstSwitchPart>& out, int depth) -> bool
{
  auto isLabel = [](Stmt* s) { return s && (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt); };
  auto partsOf = [](Stmt* s) { return s && s->kind == NodeKind::BlockStmt ? static_cast<BlockStmt*>(s)->stmts : Span<Stmt*>{}; };
  std::optional<LocalStack> declared; // (what the body declares before a loop is in scope in the loop's list)
  TypeContext seen = ctx;
  ConstHidden hidden(env);
  bool labelled = false;
  for (Stmt* s : body->stmts)
  {
    auto* loop = s && s->kind == NodeKind::ForConstexprStmt ? static_cast<ForConstexprStmt*>(s) : nullptr;
    const Span<Stmt*> written = loop ? partsOf(loop->body) : Span<Stmt*>{};
    if (!loop || !(isLabel(loop->body) || std::any_of(written.begin(), written.end(), isLabel)))
    {
      out.push_back({s});
      labelled = labelled || isLabel(s);
      if (!labelled || !implicitBreaks)
      {
        constDeclaredNames(s, ctx, declared, seen, hidden);
        constVariableNames(s, declared, seen);
      }
      continue;
    }
    labelled = true;
    std::vector<std::pair<const Ty*, Stmt*>> elements;
    if (!constForConstexprBodies(loop, seen, elements, depth + 1))
      return false;
    for (size_t round = 0; round < elements.size(); ++round)
    {
      const auto& [element, code] = elements[round];
      if (isLabel(code))
        out.push_back({code, loop, element, round});
      for (Stmt* inner : partsOf(code))
        out.push_back({inner, loop, element, round});
    }
  }
  return true;
}

auto GlobalScope::Impl::constForConstexprElements(ForConstexprStmt* f, const TypeContext& ctx, std::vector<const Ty*>& out, int depth) -> bool
{
  // The elements as Walker::forConstexprElements and the code generator list them.
  auto* v = static_cast<TemplateParamDecl*>(f->var);
  Node* list = f->list;
  if (list && list->kind == NodeKind::NamedType && static_cast<NamedType*>(list)->name.parts.size() == 1 &&
      static_cast<NamedType*>(list)->name.parts[0].hasTemplateArgs && symbols.name(static_cast<NamedType*>(list)->name.parts[0].symbol) == "types")
  {
    if (!v->isType)
      return false;
    for (Node* arg : static_cast<NamedType*>(list)->name.parts[0].templateArgs)
    {
      const Ty* t = arg && uint8_t(arg->kind) <= uint8_t(NodeKind::PackType) ? convertType(static_cast<Type*>(arg), ctx, depth + 1) : nullptr;
      if (!t || !t->isKnown() || types.isDependent(t) || mentionsUnknown(t))
        return false;
      if (arg->kind == NodeKind::PackType && t->kind == TyKind::Pack)
        out.insert(out.end(), t->args.begin(), t->args.end());
      else
        out.push_back(t);
    }
    return true;
  }
  if (v->isType || !list)
    return false;
  if (list->kind == NodeKind::BraceInitExpr)
  {
    const Ty* declared = v->valueType ? convertType(v->valueType, ctx, depth + 1) : nullptr;
    if (!declared)
      return false;
    for (Expr* e : static_cast<BraceInitExpr*>(list)->args)
    {
      std::optional<ConstValue> c = constValue(e, ctx, depth + 1);
      const Ty* t = declared->kind == TyKind::Auto ? (c && c->type ? types.unqualified(types.stripRef(c->type)) : nullptr) : declared;
      if (!c || !t)
        return false;
      if (c->kind == ConstValue::Kind::Int && t->isIntegral())
        out.push_back(types.valueType(t, c->i));
      else if (c->isFloat() && t->kind == TyKind::Float && declared->kind == TyKind::Auto)
        out.push_back(types.valueType(t, TypeTable::floatBits(c->f, t->bits)));
      else
        return false;
    }
    return true;
  }
  const Ty* cls = nullptr;
  ReflectionList which = ReflectionList::Members;
  return reflectionListType(list, ctx, cls, which, depth + 1) && reflectedElementsOf(cls, which, out, depth + 1);
}

auto GlobalScope::Impl::reflectionListNamed(std::string_view name) -> std::optional<ReflectionList>
{
  if (name == "members")
    return ReflectionList::Members;
  if (name == "alternatives")
    return ReflectionList::Alternatives;
  if (name == "methods")
    return ReflectionList::Methods;
  if (name == "ownMembers")
    return ReflectionList::OwnMembers;
  if (name == "enumerators")
    return ReflectionList::Enumerators;
  return std::nullopt;
}

auto GlobalScope::Impl::reflectionListType(Node* list, const TypeContext& ctx, const Ty*& cls, ReflectionList& which, int depth) -> bool
{
  // `members(T)`, `alternatives(U)` or `methods(T)`: the class it reflects on, when known here.
  if (!list || list->kind != NodeKind::CallExpr)
    return false;
  auto* c = static_cast<CallExpr*>(list);
  if (!c->callee || c->callee->kind != NodeKind::NameExpr || c->args.size() != 1 || !c->args[0] || c->args[0]->kind != NodeKind::NameExpr)
    return false;
  const QualifiedName& callee = static_cast<NameExpr*>(c->callee)->name;
  std::optional<ReflectionList> listed = callee.parts.size() == 1 && !callee.parts[0].hasTemplateArgs ? reflectionListNamed(symbols.name(callee.parts[0].symbol)) : std::nullopt;
  if (!listed)
    return false;
  which = *listed;
  auto* subject = static_cast<NameExpr*>(c->args[0]);
  if (subject->name.parts.size() == 1 && symbols.name(subject->name.parts[0].symbol).starts_with("__kpp_union"))
    // (the switch that the parser writes for a typed union's `u[]`, whose variable this is: Walker::reflectedType)
    cls = subject->ty && subject->ty->isKnown() && !types.isDependent(subject->ty) ? subject->ty : typeOfSignatureExpression(subject, ctx);
  else
  {
    NamedType named = typeNamedBy(subject);
    cls = convertType(&named, ctx, depth + 1);
  }
  cls = cls ? types.unqualified(types.stripRef(cls)) : nullptr;
  return cls && cls->kind == (which == ReflectionList::Enumerators ? TyKind::Enum : TyKind::Class) && !types.isDependent(cls) && !mentionsUnknown(cls);
}

auto GlobalScope::Impl::enumeratorDescriptorsOf(const Ty* enumType, std::vector<const Ty*>& out, int depth) -> bool
{
  // enumerators(E): one descriptor per value, its first enumerator's, in declaration order (as the generated str()
  // names a value); each a Member type of the enumerator whose inner type is E (design.md 8.3).
  Decl* def = enumType ? enumType->decl : nullptr;
  if (def && !def->ownScope)
  {
    Entry e{def, nullptr};
    if (Scope* s = scopeOfEntry(e, 0))
      def = s->owner;
  }
  if (!def || def->kind != NodeKind::EnumDecl || !static_cast<EnumDecl*>(def)->isDefinition)
    return false;
  auto* e = static_cast<EnumDecl*>(def);
  if (enumType != types.enumType(e))
    return false; // (an enumeration of a class template's instance: its values are the instance's)
  LocalStack ofEnumeration(e);
  TypeContext ctx = enumeratorsContext(e, ofEnumeration);
  std::vector<int64_t> seen;
  for (Decl* m : enumeratorsRead(e))
  {
    if (m->kind != NodeKind::EnumeratorDecl)
      continue;
    std::optional<ConstValue> v = constValueOfDecl(m, ctx, depth + 1);
    if (!v || v->kind != ConstValue::Kind::Int)
      return false;
    if (std::find(seen.begin(), seen.end(), v->i) != seen.end())
      continue;
    seen.push_back(v->i);
    out.push_back(types.member(enumType, m, enumType));
  }
  return true;
}

auto GlobalScope::Impl::constDescriptorValue(MemberExpr* m, const TypeContext& ctx, int depth) -> std::optional<ConstValue>
{
  // `e.value` of an enumerators(E) descriptor: its enumerator's value.
  if (!m->base || m->op != P::Dot || m->member.parts.size() != 1 || symbols.name(m->member.parts[0].symbol) != "value")
    return std::nullopt;
  const Ty* t = descriptorTypeOf(m->base, ctx);
  t = t ? types.stripRef(t) : nullptr;
  if (!t || t->kind != TyKind::Member || !t->decl || t->decl->kind != NodeKind::EnumeratorDecl)
    return std::nullopt;
  return constValueOfDecl(t->decl, ctx, depth + 1);
}

auto GlobalScope::Impl::methodDescriptor(FunctionDecl* f, const Ty* cls, const Subst* s) -> const Ty*
{
  const Ty* t = namedType(f, s);
  if (!t || t->kind != TyKind::Function)
    return nullptr;
  return types.member(types.memberPointer(t, cls), f, cls);
}

auto GlobalScope::Impl::reflectedElementsOf(const Ty* cls, ReflectionList list, std::vector<const Ty*>& out, int depth) -> bool
{
  // The descriptors members(T), alternatives(U) or methods(T) lists: a typed union's alternatives in order; a class's
  // bases' members first, then its own non-static named data members; the member functions declared in the class itself
  // that have an address, in declaration order (design.md 8.3, 8.5).
  if (depth > maxNestedLevels)
    return false;
  if (list == ReflectionList::Enumerators)
    return enumeratorDescriptorsOf(cls, out, depth);
  if (list == ReflectionList::Methods)
  {
    ClassDecl* def = classDefinition(cls);
    if (!def)
      return false;
    Subst s = substFor(cls);
    if (def->ownScope)
      recordMember(def->ownScope->id, METHOD_LIST_SYMBOL);
    for (Decl* d : membersRead(def))
    {
      if (d->kind != NodeKind::FunctionDecl || !d->templateParams.empty() ||
          (d->flags & (DF_Static | DF_Constructor | DF_Destructor | DF_Operator | DF_Conversion | DF_Default | DF_Delete | DF_Friend | DF_Typedef)))
        continue;
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->name.empty() || f->name.last().special != 0)
        continue;
      // (public ones alone: a generic loop cannot skip a private one by its name before naming its pointer, kovarex's
      // LuaBinder over classes with private helpers)
      if (!(f->access == Access::Public || (f->access == Access::Default && def->keyword != Kw::class_)))
        continue;
      const Ty* descriptor = methodDescriptor(f, cls, s.pairs.empty() ? nullptr : &s);
      if (!descriptor || types.isDependent(descriptor) || mentionsUnknown(descriptor))
        return false;
      out.push_back(descriptor);
    }
    return true;
  }
  if (list == ReflectionList::Alternatives)
  {
    ClassDecl* u = Walker::typedUnionOf(cls);
    if (!u)
      return false;
    Subst s = substFor(cls);
    for (Decl* alt : u->alternatives)
    {
      bool isVoid = alt->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(alt)->voidAlternative;
      out.push_back(types.member(isVoid ? types.voidType() : declaredTypeOf(alt, s.pairs.empty() ? nullptr : &s, 0), alt, cls));
    }
    return true;
  }
  ClassDecl* def = classDefinition(cls);
  if (!def)
    return false;
  if (!def->bases.empty() && list == ReflectionList::Members) // (ownMembers(T): the class's own alone, design.md 8.3)
  {
    ClassDecl* own = nullptr;
    for (const Ty* b : classBasesOf(cls, own, depth))
    {
      const Ty* bt = b ? types.unqualified(types.stripRef(b)) : nullptr;
      if (!own || !bt || bt->kind != TyKind::Class || types.isDependent(bt) || !reflectedElementsOf(bt, ReflectionList::Members, out, depth + 1))
        return false;
    }
  }
  Subst s = substFor(cls);
  for (Decl* d : membersRead(def))
    if (d->kind == NodeKind::VariableDecl && !(d->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(d)->name.empty() && !absentMember(d, s))
      out.push_back(types.member(declaredTypeOf(d, s.pairs.empty() ? nullptr : &s, 0), d, cls));
  return true;
}

auto GlobalScope::Impl::constRangeFor(RangeForStmt* r, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth) -> ConstFlow
{
  if (!r->var || r->var->kind != NodeKind::VariableDecl || !r->range || !r->body)
    return ConstFlow::Failed;
  auto* v = static_cast<VariableDecl*>(r->var);
  bool structured = !v->structuredBindings.empty(); // `for (const auto& [key, value] : map)`: names in each element
  if (!structured && v->name.parts.size() != 1)
    return ConstFlow::Failed;
  uint32_t name = structured ? constHiddenSymbol : v->name.parts[0].symbol;
  std::optional<ConstPlace> range;
  {
    // `auto&& range = r->range;`, a full expression of its own: the object it makes or names a part of lives for the loop, and
    // so does what references in that object are bound to, not its other temporaries ([stmt.ranged] 1).
    ConstTemps temps;
    std::optional<ConstValue> ran;
    setCallPlaceRan(false);
    range = constKeeping(true, [&] { return constPlaceOf(r->range, ctx, depth + 1, true, &ran); });
    if (!range && !ran && constCallPlaceRan && !constPure(r->range))
      return ConstFlow::Failed; // (it ran, and gave nothing: never run twice)
    // An array of static storage (`for (i32 n : numbers)`): its elements where it is, as a local array's, for its value
    // where a value is wanted is its first element's address (constValueIn).
    if (!range && r->range->ty && types.unqualified(types.stripRef(r->range->ty))->kind == TyKind::Array && constPure(r->range))
      range = constStaticPlace(r->range, ctx, depth + 1);
    if (range)
      constKeepBound(env, env.size(), 0, &*range);
    else
    {
      // (`for (const String& name : {a, String("b")})`: an InitializerList of objects of its own, as any `auto&&` holds)
      const Ty* list = r->range->kind == NodeKind::BraceInitExpr ? initializerListOfElements(static_cast<BraceInitExpr*>(r->range)) : nullptr;
      if (list && !(list->isKnown() && !types.isDependent(list) && !list->args.empty() && list->args[0]->kind == TyKind::Class))
        list = nullptr;
      std::optional<ConstValue> value = ran    ? ran
                                        : list ? constKeeping(true, [&] { return constInitialize(list, r->range, ctx, depth + 1); })
                                               : constKeeping(true, [&] { return constValue(r->range, ctx, depth + 1); });
      if (!value || !value->isObject())
        return ConstFlow::Failed;
      constKeepBound(env, env.size(), 0);
      env.push_back(constBinding(constRangeSymbol, *value, value->type)); // the temporary the loop holds
      Expr* source = nullptr;
      env.back().owns = constCategory(r->range, source) == 0;
      env.back().writable = env.back().owns && !(value->type && value->type->isConst);
      if (env.back().owns)
        constKeepListArrays(env, env.size() - 1, depth);
      range = ConstPlace{&env, env.size() - 1, {}, value->type};
    }
    if (constResolve(*range).env == &temps.list)
    {
      if (constWhy().empty())
        constWhy() = "a loop over a part of a temporary, whose lifetime ended";
      return ConstFlow::Failed;
    }
    if (!constEndTemps(temps, depth))
      return ConstFlow::Failed;
  }
  std::optional<ConstValue> held = constRead(*range);
  if (!held || !held->isObject())
    return ConstFlow::Failed;
  const Ty* ht = held->type ? types.unqualified(held->type) : nullptr;
  std::shared_ptr<const std::vector<ConstValue>> pointed; // the array begin() and end() point into
  std::optional<ConstValue> first;                        // or the element of the evaluation's own begin() points at
  size_t from = 0, to = 0;
  bool places = ht && ht->kind == TyKind::Array;
  const Ty* pointedType = nullptr; // (an element's type where begin() gives a pointer, const with it)
  const Ty* declared = v->type ? convertType(v->type, ctx, depth + 1) : nullptr;
  if (places)
    to = held->parts->size();
  else if (!ht || ht->isBraceList())
  {
    pointed = held->parts;
    to = pointed->size();
  }
  else if (ht->kind == TyKind::Class)
  {
    // The range as the loop holds it, `auto&& range`: const where its expression is, as the walk typed it (else as its place
    // is), whose begin() and end() overload resolution chooses, `begin() const` for a const one alone. (Until 2026-12-22 a
    // loop reading its elements, `for (const T& v : table)`, called `begin() const` of a table that is not const, silently.)
    const Ty* typed = r->range->ty && r->range->ty->isKnown() && !types.isDependent(r->range->ty) ? types.stripRef(r->range->ty) : nullptr;
    const Ty* object = types.qualified(ht, typed ? typed->isConst : !range->writable(), false);
    std::optional<ConstValue> b = constRangeEnd(*held, object, symBegin, *range, ctx, depth + 1);
    std::optional<ConstValue> e = constRangeEnd(*held, object, symEnd, *range, ctx, depth + 1);
    bool empty = b && e && b->kind == ConstValue::Kind::Int && e->kind == ConstValue::Kind::Int && b->i == 0 && e->i == 0; // two nulls
    if (b && b->type && types.unqualified(b->type)->kind == TyKind::Pointer)
      pointedType = types.unqualified(b->type)->inner;
    if (b && e && b->isObject() && e->isObject() && b->type && types.unqualified(b->type)->kind == TyKind::Class)
      return constRangeForIterators(r, ctx, env, result, depth, *b, *e, declared, name); // a Deque's, a Map's iterators
    if (b && e && b->isAddress() && e->isAddress() && (b->target->storage || (b->target->decl && b->target->decl->kind == NodeKind::VariableDecl)))
    {
      // Into an array of the evaluation's own (a local Array's), or of a variable of static storage (a Span of
      // `constexpr i32 numbers[]`): the elements there, which a reference loop variable refers to.
      const ConstTarget &bt = *b->target, &et = *e->target;
      if (bt.storage != et.storage || bt.decl != et.decl || bt.owner != et.owner || bt.args != et.args || bt.path.empty() ||
          bt.path.size() != et.path.size() || !std::equal(bt.path.begin(), bt.path.end() - 1, et.path.begin()) || bt.path.back() > et.path.back())
        return ConstFlow::Failed;
      first = b;
      from = bt.path.back();
      to = et.path.back();
    }
    else if (!empty && (!b || !e || !b->isPointer() || !e->isPointer() || b->parts != e->parts || b->i > e->i))
      return ConstFlow::Failed;
    else if (!empty)
    {
      pointed = b->parts;
      from = size_t(b->i);
      to = size_t(e->i);
    }
  }
  else
    return ConstFlow::Failed;
  auto scalar = [&](const Ty* t) { return !t->isReference() && (types.unqualified(t)->isArithmetic() || types.unqualified(t)->kind == TyKind::Enum); };
  std::optional<LocalStack> declaredNames;
  TypeContext inner = ctx;
  constVariableNames(v, declaredNames, inner);
  for (size_t i = from; i < to; ++i)
  {
    size_t bodyMark = env.size();
    ConstPlace at = *range;
    if (places)
    {
      at.path.push_back(i);
      at.type = ht->inner;
      at.bits = 0;
    }
    if (first)
    {
      std::optional<ConstValue> moved = constAddressMove(*first, int64_t(i - from), depth);
      std::optional<ConstPlace> element = !moved                  ? std::nullopt
                                          : moved->target->storage ? constStoragePlace(*moved, "a use of", depth)
                                                                   : constStaticTargetPlace(*moved->target, constPointedType(*moved, depth), depth);
      if (!element)
        return ConstFlow::Failed;
      at = *element;
    }
    // An element of another type than the variable's (`for (const Name& n : texts)`, `for (const f64& x : integers)`): the
    // variable declared with it, an lvalue.
    std::optional<ConstValue> value = places || first ? std::nullopt : std::optional<ConstValue>((*pointed)[i]);
    const Ty* elementTy = places || first ? at.type : value->type;
    bool ofVariable = true;
    if (elementTy && declared && !(scalar(declared) && scalar(elementTy)))
    {
      const bool readOnly = places || first ? at.isConstant() || constResolve(at).isConstant() : !pointedType || pointedType->isConst;
      elementTy = types.qualified(types.unqualified(types.stripRef(elementTy)), readOnly, false);
      ofVariable = constElementIsOfVariable(types.lref(elementTy), declared);
    }
    if (!ofVariable)
    {
      if (places || first)
        env.push_back(constAlias(constElementSymbol, at, types.lref(elementTy)));
      else
      {
        env.push_back(constBinding(constElementSymbol, *value, types.lref(elementTy)));
        env.back().writable = !elementTy->isConst;
      }
      ConstNamed element(constElementSymbol, elementTy, v->token);
      if (constDeclareAlone(v, &element.name, ctx, env, depth) == ConstFlow::Failed)
        return ConstFlow::Failed;
    }
    else if (declared && declared->isReference() && (places || first))
    {
      ConstPlace resolved = constResolve(at);
      ConstBinding alias{name, ConstValue::unset(declared)};
      alias.type = first ? at.type : ht->inner;
      constAliasTo(alias, resolved, declared->inner && declared->inner->isConst);
      env.push_back(std::move(alias));
    }
    else
    {
      std::optional<ConstValue> element = places || first ? constRead(at) : value;
      if (!element || element->isUnset())
        return ConstFlow::Failed;
      const Ty* own = declared && !containsAuto(declared) ? declared : element->type;
      const std::optional<ConstPlace> where = places || first ? std::optional<ConstPlace>(at) : std::nullopt;
      if (const std::optional<std::optional<ConstValue>> made =
            own && !own->isReference() ? constMakeFrom(own, ConstObject{*element, 1, where}, true, depth + 1) : std::nullopt)
        value = *made; // `for (String s : names)`: copied
      else
        value = declared && !containsAuto(declared) ? constConvertTo(element, declared, depth + 1) : element;
      if (!value)
        return ConstFlow::Failed;
      env.push_back(constBinding(name, *value, declared));
      env.back().owns = !(declared && declared->isReference());
      if (declared && declared->isReference())
        env.back().writable = false; // what begin() points at: a copy, which may only be read
    }
    if (ofVariable && !constNameLoopVariable(v, declared, elementTy ? types.lref(elementTy) : nullptr, env, ctx, depth))
      return ConstFlow::Failed;
    ConstFlow flow = constStatement(r->body, inner, env, result, depth + 1);
    if (!constEndLocals(env, bodyMark, depth, flow != ConstFlow::Failed))
      return ConstFlow::Failed;
    if (flow == ConstFlow::Returned || flow == ConstFlow::Failed)
      return flow;
    if (!places && pointed && ht && ht->kind == TyKind::Class)
    {
      std::optional<ConstValue> now = constRead(*range);
      if (!now || now->parts != held->parts)
        return ConstFlow::Failed; // the object iterated was changed: its pointers read the old array
    }
    if (flow == ConstFlow::Break)
      break;
  }
  return ConstFlow::Next;
}

auto GlobalScope::Impl::constDeclare(VariableDecl* v, const TypeContext& ctx, std::vector<ConstBinding>& env, int depth, Expr* given) -> ConstFlow
{
  Expr* const initializer = given ? given : v->init;
  bool structured = !v->structuredBindings.empty();
  if ((!structured && v->name.parts.size() != 1) || (v->flags & (DF_Static | DF_Typedef)))
    return ConstFlow::Failed;
  // `auto [a, b] = e;`: the hidden object bound as a variable is, then its names (constBindNames).
  uint32_t symbol = structured ? constHiddenSymbol : v->name.parts[0].symbol;
  const Ty* type = v->type ? convertType(v->type, ctx, depth + 1) : nullptr;
  auto named = [&](size_t at) {
    // The object's type as the code sees it (ConstBinding::seenAs): an `auto` stands for what the walk deduced, or for the
    // type of what is given, which v's declaration does not tell.
    const Ty* seen = structured || given ? type : nullptr;
    if (seen && containsAuto(seen))
      seen = !given ? v->cachedType.load(std::memory_order_acquire) : given->ty && given->ty->isKnown() ? deduceVariable(v, seen, given->ty, given) : nullptr;
    if (seen && (!seen->isKnown() || containsAuto(seen)))
      seen = nullptr;
    if (structured)
      return constBindNames(v, env, at, seen, ctx, depth) ? ConstFlow::Next : ConstFlow::Failed;
    if (at < env.size())
    {
      env[at].decl = v;
      env[at].seenAs = seen;
    }
    return ConstFlow::Next;
  };
  // (a reference's value: the object it refers to, where the value says)
  auto referring = [&](const ConstValue& value, const Ty* declared) {
    std::optional<ConstPlace> at = constReferredPlace(value, depth);
    env.push_back(at ? constAlias(symbol, *at, declared) : constBinding(symbol, value, declared));
  };
  if (!given)
    type = v->type ? constDeducedType(v, type) : nullptr;
  else if (type && !type->isReference() && containsAuto(type) && given->ty && given->ty->isKnown() && !types.isDependent(given->ty))
    type = types.qualified(types.unqualified(types.stripRef(given->ty)), type->isConst, type->isVolatile);
  if (structured && type && !type->isReference() && initializer && initializer->ty && types.unqualified(types.stripRef(initializer->ty))->kind == TyKind::Array)
  {
    // `auto [a, b] = arr;`: the hidden object a copy of the array ([dcl.struct.bind] 1), its
    // elements copied by their copy constructors (moved from an xvalue), cv from the declaration;
    // as a value the array decayed to its first element's address, no object to bind names into.
    Expr* source = nullptr;
    uint8_t category = constCategory(initializer, source);
    std::optional<ConstPlace> at = constPlaceOf(category == 2 && source ? source : initializer, ctx, depth + 1);
    if (!at && constPure(initializer))
      at = constStaticPlace(category == 2 && source ? source : initializer, ctx, depth + 1); // (an array of static storage: no constant until 2026-12-02)
    std::optional<ConstValue> whole = at ? constRead(*at) : std::nullopt;
    const Ty* array = whole && whole->isObject() && whole->type && types.unqualified(whole->type)->kind == TyKind::Array
                    ? types.qualified(types.unqualified(whole->type), type->isConst, type->isVolatile) : nullptr;
    const bool constant = !at || at->isConstant();
    const GlobalScope::Given given = category == 2 ? constant ? GlobalScope::Given::ConstEnding : GlobalScope::Given::Ending
                                                   : constant ? GlobalScope::Given::ConstLvalue : GlobalScope::Given::Lvalue;
    std::optional<ConstValue> copy = array ? constCopyGiven(array, *whole, at, given, depth + 1) : std::nullopt;
    if (!copy)
      return ConstFlow::Failed;
    env.push_back(constBinding(symbol, *copy, array));
    env.back().owns = true;
    return named(env.size() - 1);
  }
  if (type && type->isReference())
  {
    // `T& r = x;`: a reference to x's place; `const T& r = f();` and `T&& r = f();` keep the
    // temporary. `T& r(x);`, the parser's `T x(args)`, is bound to x as `T& r = x;` is, as codegen's
    // referenceInitializer binds it (until 2026-12-02 the cast `T&(x)` was no place, and a constexpr function
    // declaring one no constant: "a condition the compiler cannot evaluate yet").
    Expr* init = initializer;
    if (init && init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(init)->braced &&
        static_cast<FunctionalCastExpr*>(init)->type == v->type && static_cast<FunctionalCastExpr*>(init)->args.size() == 1)
      init = static_cast<FunctionalCastExpr*>(init)->args[0];
    if (Expr* one = constNamedBy(init, type, depth))
      init = one; // (`const Shape& s{circle};`)
    if (std::optional<ConstFlow> converted = constDeclareConverted(symbol, type, init, v->bracedInit || init != initializer, ctx, env, depth))
      return *converted == ConstFlow::Next ? named(env.size() - 1) : *converted;
    // `const Shape& s = Square{};`: the temporary is the whole object, which lives as long as s, and s its base part. Kept as
    // a value of the reference's type it was a Shape, whose functions s.sides() then ran, and its end ran Shape's
    // destructor alone (until 2026-11-09, a silent wrong answer).
    auto ofTemporary = [&](const ConstValue& whole) {
      const Ty* want = type->inner ? types.unqualified(type->inner) : nullptr;
      const Ty* have = whole.isObject() && whole.type && !whole.type->isBraceList() ? types.unqualified(types.stripRef(whole.type)) : nullptr;
      std::optional<ConstPath> basePart = constPartPath(have, want, 0);
      if (!basePart || basePart->empty())
        return false;
      const bool writable = type->kind == TyKind::RRef && !type->inner->isConst;
      env.push_back(constBinding(constHiddenSymbol, whole, have)); // (no name: the reference names it)
      env.back().owns = true;
      env.back().writable = writable;
      ConstBinding alias{symbol, ConstValue::unset(type)};
      alias.type = want;
      alias.writable = writable;
      alias.aliasEnv = &env;
      alias.aliasIndex = env.size() - 1;
      alias.aliasPath = *basePart;
      env.push_back(std::move(alias));
      return true;
    };
    std::optional<ConstValue> ran;
    setCallPlaceRan(false);
    size_t temporaries = constTempCount();
    std::optional<ConstPlace> at = init ? constKeeping(true, [&] { return constPlaceOf(init, ctx, depth + 1, true, &ran); }) : std::nullopt;
    if (const std::optional<ConstBound> bound = at ? constBoundAt(*at, init, type, init != initializer, depth) : std::nullopt)
    {
      const ConstFlow declared = constDeclareBound(symbol, type, *bound, env); // (a call's, whose type this instance gives)
      return declared == ConstFlow::Next ? named(env.size() - 1) : declared;
    }
    if (!at && ran)
    {
      // A call's reference result to a constant (`const int& r = next(c);`, next returning an
      // element of a global): its value, the call run once.
      if (type->inner)
        if (std::optional<ConstPlace> array = constArrayPlace(*ran, types.unqualified(type->inner), depth + 1))
        {
          env.push_back(constAlias(symbol, *array, type)); // (a reference to an array of static storage: the array)
          return named(env.size() - 1);
        }
      Expr* source = nullptr;
      const bool temporary = constCategory(init, source) == 0; // `const T& r = *proxies;`, whose operator* gives a T, which lives as r
      if (temporary && ofTemporary(*ran))
        return named(env.size() - 1);
      std::optional<ConstValue> value = constConvertTo(ran, type, depth + 1);
      if (!value)
        return ConstFlow::Failed;
      referring(*value, type);
      if (temporary)
      {
        env.back().owns = true;
        env.back().writable = type->kind == TyKind::RRef && !(type->inner && type->inner->isConst);
      }
      return named(env.size() - 1);
    }
    if (!at && constCallPlaceRan)
    {
      if (constWhy().empty())
        constWhy() = "a reference to the result of a call that refers to no object the evaluation holds";
      return ConstFlow::Failed; // it ran: never twice
    }
    if (!at && init && init->ty && type->inner && constPure(init))
    {
      // `const Range& r = FIRST;`: FIRST, whose address `&r` is. Of its type or a base's only: anything else converts
      // (`const StringView& v = NAME;` of a String NAME), the reference refers to a temporary.
      // (an array of static storage that `auto` deduces, `const auto& [a, b] = numbers;`, too: its value where a value
      // is wanted is its first element's address, constValueIn, into which no names bind)
      const Ty* want = types.unqualified(type->inner);
      const Ty* have = types.unqualified(types.stripRef(init->ty));
      if (have == want || (have->kind == TyKind::Array && (unqualifiedDeep(have) == unqualifiedDeep(want) || containsAuto(want))) ||
          constPartPath(have, want, depth + 1))
        at = constStaticPlace(init, ctx, depth + 1);
    }
    // `long&& r = i;` or `const double& d = i;` with i an int: a temporary of the reference's own
    // type, converted from i, which r's writes never reach ([dcl.init.ref] 5.4.2); never i's place
    // (r = 5 changed i, 55 where C++ gives 15; a constexpr local's constant showed it, 2026-11-06).
    // A class bound to its base is that part of the object's place (below).
    // So a bit-field's: `const u32& r = x.bits;` read the field as it was then, not as it was bound (until 2026-12-22, silently).
    if (at && at->type && type->inner)
    {
      if (const std::optional<std::optional<ConstValue>> value = constScalarFor(*at, type, depth))
      {
        if (!*value)
          return ConstFlow::Failed;
        env.push_back(constBinding(symbol, **value, types.unqualified(type->inner)));
        return named(env.size() - 1);
      }
    }
    if (at)
    {
      constKeepBound(env, env.size(), temporaries, &*at); // `const String& name = make().name;`: what was made lives as long as the reference
      // (as a parameter does: `Leaf<int>& l = two;` of two bases `Leaf<int>` and `Leaf<char>` means the one)
      std::optional<ConstPath> basePart = at->type && type->inner ? constBasePath(at->type, type->inner, 0) : std::nullopt;
      ConstBinding alias{symbol, ConstValue::unset(type)};
      alias.type = basePart && !basePart->empty() ? types.unqualified(type->inner) : at->type;
      constAliasTo(alias, *at, type->inner && type->inner->isConst);
      if (basePart)
        alias.aliasPath.append(basePart->begin(), basePart->end());
      env.push_back(std::move(alias));
      return named(env.size() - 1);
    }
    if (!((type->inner && isConstObject(type->inner)) || type->kind == TyKind::RRef) || !init)
      return ConstFlow::Failed; // a reference to no place the run holds
    if (const Ty* want = type->inner ? types.unqualified(type->inner) : nullptr; want && isObjectType(want) && init->ty)
      if (const Ty* have = types.unqualified(types.stripRef(init->ty)); have != want && have->kind == TyKind::Class)
        if (std::optional<ConstPath> basePart = constBasePath(have, want, 0); basePart && !basePart->empty())
          if (Expr* source = nullptr; constCategory(init, source) == 0)
          {
            temporaries = constTempCount();
            std::optional<ConstValue> whole = constKeeping(true, [&] { return constInitialize(have, init, ctx, depth + 1); });
            constKeepBound(env, env.size(), temporaries);
            return whole && ofTemporary(*whole) ? named(env.size() - 1) : ConstFlow::Failed;
          }
    temporaries = constTempCount();
    std::optional<ConstValue> value = constKeeping(true, [&] { return constInitialize(type, init, ctx, depth + 1); });
    if (!value)
      return ConstFlow::Failed;
    constKeepBound(env, env.size(), temporaries); // (`const Ref& r = Ref{make().name};`)
    referring(*value, type);
    Expr* source = nullptr;
    env.back().owns = constCategory(init, source) == 0; // `const T& r = make();`: the temporary lives as r
    if (env.back().owns && type->kind == TyKind::RRef && !(type->inner && type->inner->isConst))
      env.back().writable = true; // `String&& t = String("de");`: the temporary is t's to change (`move(t)` empties it), as a parameter's is
    const size_t held = env.size() - 1;
    return named(env[held].owns ? constKeepListArrays(env, held, depth) : held); // (`const InitializerList<T>& list = {a, b};`)
  }
  if (type && types.unqualified(type)->kind == TyKind::Array && !types.unqualified(type)->count && !v->init)
    return ConstFlow::Failed;
  if (type && types.unqualified(type)->kind == TyKind::Class)
  {
    // `List<int> l;`, `List<int> l{1, 2}`, `List<int> b = a;`: made where it lives (the target of
    // the constructor that makes it), so that a constructor pointing the object at itself (List's
    // sentinel) points at the local, which outlives the constructor. (Pushed before its initializer
    // is evaluated: its name is the local from its declarator on, as C++ has it.)
    env.push_back(constBinding(symbol, ConstValue::unset(types.unqualified(type)), type));
    size_t at = env.size() - 1;
    bool writable = env[at].writable;
    env[at].writable = true; // (a const one's constructor makes it too)
    env[at].owns = true;     // (the local's object: `this` addressable while the constructor runs)
    ConstPlace target{&env, at, {}, types.unqualified(type)};
    const size_t temporaries = constTempCount();
    std::optional<ConstValue> made = initializer ? constKeeping(true, [&] { return constInitialize(type, initializer, ctx, depth + 1, &target, !v->bracedInit); })
                                                 : constEmpty(type, false, depth + 1, &target);
    if (!made)
      return ConstFlow::Failed;
    env[at].value = *made;
    constSettle(env[at]);
    env[at].writable = writable;
    return named(constKeepListArrays(env, constKeepBound(env, at, temporaries), depth));
  }
  if (type && types.unqualified(type)->kind == TyKind::Array && types.unqualified(type)->count && v->init && v->init->kind == NodeKind::BraceInitExpr)
  {
    // `int arr[3] = {b, arr[0] + 1, b}`: the local is its name from its declarator on, each element there once made,
    // which the next reads ([dcl.init.aggr] 7), as a class's object above.
    env.push_back(constBinding(symbol, ConstValue::unset(types.unqualified(type)), type));
    size_t at = env.size() - 1;
    bool writable = env[at].writable;
    env[at].writable = true;
    env[at].owns = true;
    ConstPlace target{&env, at, {}, types.unqualified(type)};
    const size_t temporaries = constTempCount();
    std::optional<ConstValue> made = constKeeping(true, [&] { return constInitialize(type, v->init, ctx, depth + 1, &target); });
    if (!made)
      return ConstFlow::Failed;
    env[at].value = *made;
    constSettle(env[at]);
    env[at].writable = writable;
    return named(constKeepListArrays(env, constKeepBound(env, at, temporaries), depth));
  }
  // `T x;`: default-initialized (a scalar unset until assigned, a class from its defaults).
  const size_t temporaries = constTempCount();
  std::optional<ConstValue> value = initializer ? constKeeping(true, [&] { return constInitialize(type, initializer, ctx, depth + 1); })
                                    : type      ? constEmpty(type, false, depth + 1)
                                                : std::nullopt;
  if (!value)
    return ConstFlow::Failed;
  constKeepBound(env, env.size(), temporaries);
  env.push_back(constBinding(symbol, *value, type));
  env.back().owns = true;
  return named(constKeepListArrays(env, env.size() - 1, depth)); // (an array's elements by their defaults, a closure's captures)
}

auto GlobalScope::Impl::constDeclareBound(uint32_t symbol, const Ty* type, const ConstBound& bound, std::vector<ConstBinding>& env) -> ConstFlow
{
  if (bound.place)
  {
    const ConstPlace at = bound.temporary ? constKeepTemporary(*bound.place, env) : *bound.place;
    env.push_back(constAlias(symbol, at, type));
    return ConstFlow::Next;
  }
  if (!bound.made)
    return ConstFlow::Failed;
  env.push_back(constBinding(symbol, *bound.made, types.unqualified(type->inner)));
  env.back().owns = true;
  env.back().writable = type->kind == TyKind::RRef && !type->inner->isConst;
  return ConstFlow::Next;
}

auto GlobalScope::Impl::constDeclareConverted(uint32_t symbol, const Ty* type, Expr* init, bool direct, const TypeContext& ctx, std::vector<ConstBinding>& env,
                                              int depth) -> std::optional<ConstFlow>
{
  if (!init || !type->inner || containsAuto(type) || types.isDependent(type))
    return std::nullopt;
  if (constListedObject(init) && !isObjectType(types.unqualified(type->inner)))
  {
    ConstBound bound;
    bound.made = constListedFor(type, init, direct, ctx, depth);
    return constDeclareBound(symbol, type, bound, env);
  }
  if (init->kind == NodeKind::BraceInitExpr)
    return std::nullopt;
  // What the program binds for an object of another class: what a conversion function refers to, `const Text& t = wrapper;` with
  // `operator const Text&()`, or a temporary, which lives as long as the reference.
  bool other = false;
  if (const std::optional<ConstBound> bound = constBoundOf(init, type, direct, ctx, depth, other); other)
    return bound ? constDeclareBound(symbol, type, *bound, env) : ConstFlow::Failed;
  if (!init->ty || !init->ty->isKnown() || types.isDependent(init->ty))
    return std::nullopt;
  const Ty* want = types.unqualified(type->inner), *have = types.unqualified(types.stripRef(init->ty));
  auto object = [](const Ty* t) { return t->kind == TyKind::Class && t->isKnown() && !t->isBraceList(); };
  auto scalar = [](const Ty* t) { return t->isArithmetic() || t->kind == TyKind::Enum; };
  if (want == have || !(object(want) || scalar(want)) || !(object(have) || (scalar(have) && object(want))) ||
      (object(want) && object(have) && constBasePath(have, want, depth + 1)))
    return std::nullopt;
  const bool temporaryToo = type->kind == TyKind::RRef || type->inner->isConst;
  if (!temporaryToo)
    return std::nullopt;
  std::optional<ConstValue> value = constInitialize(want, init, ctx, depth + 1);
  if (!value)
    return ConstFlow::Failed;
  env.push_back(constBinding(symbol, *value, want));
  env.back().owns = true;
  env.back().writable = type->kind == TyKind::RRef && !type->inner->isConst;
  return ConstFlow::Next;
}

auto GlobalScope::Impl::constBindNames(VariableDecl* v, std::vector<ConstBinding>& env, size_t hidden, const Ty* seen, const TypeContext& ctx, int depth) -> bool
{
  if (hidden >= env.size())
    return false;
  env[hidden].symbol = constHiddenSymbol;
  env[hidden].hiddenOf = v;
  ConstPlace object = constResolve(ConstPlace{&env, hidden, {}, env[hidden].type});
  bool readOnly = object.readOnly || !env[hidden].writable;
  std::optional<ConstValue> held = constRead(object);
  if (!held || !held->isObject() || !held->type || held->type->isBraceList())
    return false;
  const Ty* whole = types.unqualified(types.stripRef(held->type));
  // A class's names are its data members in declaration order, those of the class declaring them
  // (the object's, or the one base that does: Walker::bindingType's rule).
  std::vector<Decl*> members;
  if (whole->kind == TyKind::Class)
    if (const Ty* holder = bindingMembersClass(whole))
      if (ClassDecl* def = classDefinition(holder))
      {
        const Subst s = substFor(holder);
        for (Decl* m : membersRead(def))
          if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->name.empty() && !absentMember(m, s))
            members.push_back(m); // (the named ones, as C++ numbers bindings: an unnamed bit field is no member)
      }
  for (size_t i = 0; i < v->structuredBindings.size(); ++i)
  {
    auto* b = static_cast<NameExpr*>(v->structuredBindings[i]);
    if (b->name.parts.size() != 1)
      return false;
    if (Decl* own = b->resolved; own && own->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(own)->tupleBinding)
    {
      // A tuple-like class's: `auto&& name = get<i>(object)`.
      if (constDeclare(static_cast<VariableDecl*>(own), ctx, env, depth) != ConstFlow::Next)
        return false;
      continue;
    }
    ConstPath path;
    const Ty* part = nullptr;
    if (whole->kind == TyKind::Array)
    {
      if (i >= whole->count)
        return false;
      path = {i};
      part = whole->inner;
    }
    else
    {
      std::optional<ConstPath> at = i < members.size() ? constFieldPath(whole, members[i], depth + 1) : std::nullopt;
      if (!at)
        return false;
      path = *at;
      part = constPartType(whole, path, path.size(), depth + 1);
    }
    if (!part)
      return false;
    ConstPlace member = object;
    member.path.append(path.begin(), path.end());
    member.type = part;
    member.bits = whole->kind == TyKind::Array ? 0 : constBitsOf(whole, members[i], depth + 1); // (a bit field's: a write wraps to its width)
    bool referenceMember = part->isReference();
    std::optional<ConstPlace> named = constThroughReference(member, depth); // (a reference member: the object it refers to)
    part = types.stripRef(part);
    if (!named)
    {
      // A reference member referring to a global: its value, read only.
      std::optional<ConstValue> held = constRead(member);
      std::optional<ConstValue> value = held && held->isAddress() ? constReadTarget(*held, depth + 1) : std::nullopt;
      if (!value)
        return false;
      env.push_back(constBinding(b->name.parts[0].symbol, *value, part));
      env.back().writable = false;
      env.back().decl = seen ? v : nullptr;
      env.back().seenAs = seen;
      continue;
    }
    ConstPlace at = constResolve(*named);
    ConstBinding alias{b->name.parts[0].symbol, ConstValue::unset(part)};
    alias.type = part;
    constAliasTo(alias, at, (readOnly && !referenceMember) || part->isConst);
    alias.aliasBits = member.bits;
    alias.decl = seen ? v : nullptr;
    alias.seenAs = seen;
    env.push_back(std::move(alias));
  }
  return true;
}

auto GlobalScope::Impl::constReturnBound(const ConstBound& bound, Expr* value, const TypeContext& ctx, std::optional<ConstValue>& result) -> ConstFlow
{
  std::optional<ConstPlace> at = bound.temporary ? std::nullopt : bound.place;
  if (at)
  {
    ConstPlace there = constResolve(*at);
    there.type = at->type;
    there.bits = at->bits;
    at = there;
    // (a reference parameter that holds its argument's value: the caller's full expression holds that)
    if (there.env == constTempList() || (there.env == ctx.env && (there.index >= ctx.env->size() || !(*ctx.env)[there.index].referenceToTemporary)))
      at.reset();
  }
  if (!at)
  {
    if (constWhy().empty())
      constWhy() = "a reference to an object that ends with the return statement (" + constWhereText(constHere(value)) + ")";
    return ConstFlow::Failed;
  }
  if (ctx.returnPlace && at->env != ctx.env)
  {
    *ctx.returnPlace = at;
    return ConstFlow::Returned;
  }
  result = constRead(*at);
  if (result && result->isObject() && at->env != ctx.env)
    result->target = std::make_shared<const ConstTarget>(constStorageTarget(*at));
  return result ? ConstFlow::Returned : ConstFlow::Failed;
}

auto GlobalScope::Impl::constStatement(Stmt* s, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth) -> ConstFlow
{
  if (!s)
    return ConstFlow::Next;
  // A body's statement is no default argument: a call in it is the site of its own callee's `caller` defaults.
  struct NoDefaultRun
  {
    const ConstDefaultRun* outer = constDefaultRun;
    ~NoDefaultRun() { constDefaultRun = outer; }
  } noDefaultRun;
  constDefaultRun = nullptr;
  // A statement of its own scope ends its locals; one of expressions (and a range-for, whose
  // range lives through the loop) ends its full expression's temporaries.
  bool scope = s->kind == NodeKind::BlockStmt || s->kind == NodeKind::IfStmt || s->kind == NodeKind::ForStmt || s->kind == NodeKind::WhileStmt ||
               s->kind == NodeKind::DoStmt || s->kind == NodeKind::SwitchStmt || s->kind == NodeKind::RangeForStmt;
  size_t mark = env.size();
  std::optional<ConstTemps> temps;
  if (!scope || s->kind == NodeKind::RangeForStmt)
    temps.emplace();
  ConstFlow flow = constStatementIn(s, ctx, env, result, depth);
  if (scope && !constEndLocals(env, mark, depth, flow != ConstFlow::Failed))
    flow = ConstFlow::Failed;
  if (temps && !constEndTemps(*temps, depth, flow != ConstFlow::Failed))
    flow = ConstFlow::Failed;
  if (temps)
    constEndReferences(env, mark, *temps);
  if (flow == ConstFlow::Failed)
  {
    ++failedStatements; // (keptCalls)
    if (!constFailedAt().file)
      constFailedAt() = ConstWhere{constRunningFile(), s->token}; // the innermost statement that failed
  }
  return flow;
}

auto GlobalScope::Impl::ConstHidden::hide(uint32_t symbol) -> void
{
  for (size_t i = 0; i < std::min(until, env.size()); ++i)
    if (env[i].symbol == symbol)
    {
      named.push_back({i, symbol});
      env[i].symbol = constOutOfSightSymbol;
    }
}

auto GlobalScope::Impl::ConstHidden::show() -> void
{
  for (const auto& [i, symbol] : named)
    if (i < env.size())
      env[i].symbol = symbol;
  named.clear();
}

auto GlobalScope::Impl::constDeclaredNames(Stmt* s, const TypeContext& base, std::optional<LocalStack>& names, TypeContext& inner, ConstHidden& hidden) -> void
{
  if (!s || s->kind != NodeKind::DeclStmt)
    return;
  for (Decl* d : static_cast<DeclStmt*>(s)->decls)
  {
    if (d->kind != NodeKind::UsingAliasDecl && d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl &&
        d->kind != NodeKind::UsingNameDecl && d->kind != NodeKind::UsingDirectiveDecl &&
        (d->kind != NodeKind::VariableDecl || !(d->flags & DF_Typedef)))
      continue;
    if (!names)
      names = localsOf(base);
    const size_t before = names->mark();
    pushVisibleLocalAlias(d, *names);
    inner.locals = &*names;
    for (size_t i = before; i < names->items.size() && d->kind != NodeKind::UsingDirectiveDecl; ++i)
      hidden.hide(names->items[i].symbol);
  }
}

auto GlobalScope::Impl::constVariableNames(Node* s, std::optional<LocalStack>& names, TypeContext& inner) -> void
{
  if (!s || !inner.locals)
    return;
  if (s->kind == NodeKind::DeclStmt)
  {
    for (Decl* d : static_cast<DeclStmt*>(s)->decls)
      constVariableNames(d, names, inner);
    return;
  }
  if (s->kind != NodeKind::VariableDecl || (static_cast<VariableDecl*>(s)->flags & DF_Typedef) || !hidesAName(static_cast<VariableDecl*>(s), *inner.locals))
    return;
  if (!names)
    names = localsOf(inner);
  pushNamesOf(static_cast<VariableDecl*>(s), *names, false);
  inner.locals = &*names;
}

auto GlobalScope::Impl::constStatementIn(Stmt* s, const TypeContext& ctx, std::vector<ConstBinding>& env, std::optional<ConstValue>& result, int depth) -> ConstFlow
{
  if (depth > 512)
    return ConstFlow::Failed;
  if (depth > 64 && !stackRoomLeft())
    return evaluationTrip("an evaluation nested deeper than the compiler's stack"), ConstFlow::Failed;
  if (++constSteps() > constStepBudget())
  {
    if (constWhy().empty())
      constWhy() = constBudgetWhy(constStepBudget(), "steps");
    return ConstFlow::Failed;
  }
  // (The locals a statement declares end with its scope: constStatement.)
  auto condition = [&](Node* c, const TypeContext& ctx) -> std::optional<bool> {
    if (!c || uint8_t(c->kind) < uint8_t(NodeKind::NameExpr))
      return std::nullopt; // a declaration as the condition
    ConstTemps temps; // a full expression of its own
    std::optional<bool> truth = constCondition(static_cast<Expr*>(c), ctx, depth + 1);
    return constEndTemps(temps, depth, truth.has_value()) ? truth : std::nullopt;
  };
  // `T x = e` as a condition: x joins env, its value the condition.
  auto declaredCondition = [&](Node* c, const TypeContext& ctx) -> std::optional<bool> {
    size_t before = env.size();
    if (constStatement(static_cast<DeclStmt*>(c), ctx, env, result, depth + 1) != ConstFlow::Next || env.size() != before + 1)
      return std::nullopt;
    const ConstBinding& b = env.back();
    if (b.aliasEnv)
      return std::nullopt; // (a reference declared as the condition)
    return constTruth(ConstObject{b.value, uint8_t(1), ConstPlace{&env, env.size() - 1, {}, b.type}}, depth + 1);
  };
  switch (s->kind)
  {
    case NodeKind::BlockStmt:
    {
      // A `using namespace Verse;` among them: the statements after it run with its namespace's names found too, as the
      // walk has them (`Vst::Box<i64, 3>::twice()`, whose class's arguments the qualifier gives; until 2026-12-02 none,
      // no constant: spec language/using_directive_in_a_body_names_a_class_template_qualifier). So with what a local
      // class, enumeration, alias, `using enum Kind;` or `using sp::Level;` names: until 2026-12-14 only a directive's,
      // and `i32(Scroll)` after `using enum Kind;` was a global `Scroll` of that name where one was declared, `K::B` of a
      // local `enum class K` the global K's, silently (spec language/block_declarations_name_at_compile_time_as_at_run_time).
      std::optional<LocalStack> declared;
      TypeContext inner = ctx;
      ConstHidden hidden(env);
      for (Stmt* statement : static_cast<BlockStmt*>(s)->stmts)
      {
        constDeclaredNames(statement, ctx, declared, inner, hidden);
        if (ConstFlow flow = constStatement(statement, inner, env, result, depth + 1); flow != ConstFlow::Next)
          return flow;
        constVariableNames(statement, declared, inner);
      }
      return ConstFlow::Next;
    }
    case NodeKind::ReturnStmt:
      if (!static_cast<ReturnStmt*>(s)->value)
      {
        result = ConstValue::integer(0, types.voidType()); // `return;` from a void function
        return ConstFlow::Returned;
      }
      if (ctx.returnType && ctx.returnType->isReference())
      {
        // `return wrapper;` as a `const Text&`: what the wrapper's conversion function refers to.
        bool other = false;
        if (const std::optional<ConstBound> bound = constBoundOf(static_cast<ReturnStmt*>(s)->value, ctx.returnType, false, ctx, depth + 1, other); other)
          return constReturnBound(bound ? *bound : ConstBound{}, static_cast<ReturnStmt*>(s)->value, ctx, result);
      }
      if (ctx.returnPlace)
      {
        // A reference result asked for as a place (`result[i] = x`): what the expression
        // designates, which must outlive the call (a part of the object it runs on).
        Expr* value = static_cast<ReturnStmt*>(s)->value;
        std::optional<ConstValue> ran;
        std::optional<ConstPlace> at = constPlaceOf(value, ctx, depth + 1, true, &ran);
        if (!at)
        {
          // No place the run holds: a variable's of static storage (`return tiles[i];`, `return first ? rail : road;`),
          // where it is, among the statics, so that a pointer made from what the call returns is the variable's address
          // (`constexpr const int* m = item(1).m;` pointed into a copy, silently, and `&item(1)` was no constant).
          if (std::optional<ConstPlace> variable = !ran && constPure(value) ? constStaticReferent(value, ctx, depth + 1) : std::nullopt)
          {
            *ctx.returnPlace = std::move(variable);
            return ConstFlow::Returned;
          }
          // A constant of another type (converted, a base's part), which no evaluation
          // changes, given as its value, which the caller takes so rather than run the call again
          // (`return table[c];` after `++c` ran twice: language/consteval_reference_call_runs_once).
          if (!ran && constPure(value) && constDesignatesConstant(value, ctx, depth + 1))
            ran = constValue(value, ctx, depth + 1);
          if (!ran)
            return ConstFlow::Failed;
          result = ran;
          return ConstFlow::Returned;
        }
        if (const std::optional<ConstBound> bound = constBoundAt(*at, value, ctx.returnType, false, depth))
          return constReturnBound(*bound, value, ctx, result); // (a call's, whose type this instance gives)
        ConstPlace resolved = constResolve(*at);
        resolved.type = at->type;
        resolved.bits = at->bits;
        // `const Base& base() const { return this; }`: the base's part of the object. (Until 2026-12-29 the place of all of it:
        // `derived.base()[3]` ran the derived class's own operator[], silently, and `derived.base() = other;` was no constant.)
        const Ty* const have = at->type ? types.unqualified(types.stripRef(at->type)) : nullptr;
        const Ty* const returned = ctx.returnType && ctx.returnType->isReference() ? ctx.returnType : nullptr;
        const Ty* const want = returned ? types.unqualified(types.stripRef(returned)) : nullptr;
        if (have != want)
          if (const std::optional<ConstPath> base = constPartPath(have, want, depth + 1))
          {
            resolved.path.append(base->begin(), base->end());
            resolved.type = want;
            resolved.bits = 0;
          }
        if (resolved.env == ctx.env)
        {
          // A reference parameter holding its argument's value (`max(1, 2)`'s): that value, which
          // the caller's full expression holds; a local of the call ends with it.
          if (resolved.index >= ctx.env->size() || !(*ctx.env)[resolved.index].referenceToTemporary)
            return ConstFlow::Failed;
          result = constRead(resolved);
          return result ? ConstFlow::Returned : ConstFlow::Failed;
        }
        if (resolved.env == constTempList())
        {
          if (constWhy().empty())
            constWhy() = "a reference to a temporary, which ends with the return statement (" + constWhereText(constHere(value)) + ")";
          return ConstFlow::Failed;
        }
        *ctx.returnPlace = resolved;
        return ConstFlow::Returned;
      }
      if (ctx.returnType && ctx.returnType->isReference() && constPolymorphic(ctx.returnType))
      {
        // A reference to an object of a class with virtual functions, its value asked for: with where the object is, which tells
        // its own class (`-shape.self()`, `self() const { return this; }`).
        Expr* value = static_cast<ReturnStmt*>(s)->value;
        std::optional<ConstValue> ran;
        setCallPlaceRan(false);
        std::optional<ConstPlace> at = constPlaceOf(value, ctx, depth + 1, true, &ran);
        if (!at && !ran && constPure(value))
          at = constObjectPlace(value, ctx, depth);
        if (!at && !ran && constCallPlaceRan)
          return ConstFlow::Failed; // (it ran, and gave nothing: never run twice)
        if (at)
        {
          const ConstPlace there = constResolve(*at);
          ran = constRead(there);
          if (ran && ran->isObject() && there.env != ctx.env)
            ran->target = std::make_shared<const ConstTarget>(constStorageTarget(there));
        }
        if (at || ran)
        {
          result = constConvertTo(ran, ctx.returnType, depth + 1);
          return result ? ConstFlow::Returned : ConstFlow::Failed;
        }
      }
      if (ctx.namedReturn && constOwnLocal(static_cast<ReturnStmt*>(s)->value, ctx))
      {
        // `return v;` of the named return variable (NRVO, guaranteed: kovarex, 2026-11-04): v is the
        // result, made where it is, with no copy or move constructor run (a class without them
        // returns so too), and not destroyed here: its destructor runs with the result's. An address of v that v itself holds
        // names the result where that gets its place (constMadeIn); one held elsewhere still names v's binding, which ends
        // here: a use of it is no constant (constLiveStorage, constAddressArith), where the program's would be the result.
        Expr* named = static_cast<ReturnStmt*>(s)->value;
        while (named->kind == NodeKind::ParenExpr)
          named = static_cast<ParenExpr*>(named)->inner;
        auto* n = static_cast<NameExpr*>(named);
        if (n->resolved == ctx.namedReturn)
          for (size_t i = ctx.env->size(); i-- > 0;)
            if ((*ctx.env)[i].symbol == n->name.parts[0].symbol)
            {
              ConstBinding& b = (*ctx.env)[i];
              result = b.value;
              constMadeIn(*result, b);
              b.owns = false;
              return ConstFlow::Returned;
            }
      }
      // `return c;` of a by-value parameter, or of a local that is no named return variable, moves it ([class.copy.elision]/3),
      // and `return r;` of `C&& r` moves from what r refers to; one of another class than the result's is taken for an rvalue too.
      if (Expr* named = static_cast<ReturnStmt*>(s)->value;
          ctx.returnType && !ctx.returnType->isReference() && (constOwnLocal(named, ctx) || constRvalueReferenceLocal(named, ctx)))
        if (std::optional<std::optional<ConstValue>> made = constCopyInit(named, ctx.returnType, ctx, depth + 1, true, true))
        {
          result = *made;
          return result ? ConstFlow::Returned : ConstFlow::Failed;
        }
      result = ctx.returnType ? constInitialize(ctx.returnType, static_cast<ReturnStmt*>(s)->value, ctx, depth + 1, nullptr, true)
                              : constValue(static_cast<ReturnStmt*>(s)->value, ctx, depth + 1);
      return result ? ConstFlow::Returned : ConstFlow::Failed;
    case NodeKind::ExprStmt:
    {
      // `total += i;`, `++count;`, `check(x);`: run for what it changes; an object it makes is a
      // temporary, destroyed with the statement.
      Expr* x = static_cast<ExprStmt*>(s)->expr;
      if (!x)
        return ConstFlow::Next;
      std::optional<ConstValue> v = constValue(x, ctx, depth + 1);
      if (!v)
        return ConstFlow::Failed;
      Expr* source = nullptr;
      if (v->isObject() && v->type && constDestroyRunsCode(v->type) && constCategory(x, source) == 0)
        constMaterialize(*v, v->type);
      return ConstFlow::Next;
    }
    case NodeKind::IfStmt:
    {
      auto* i = static_cast<IfStmt*>(s);
      if (i->ifConsteval) // `if consteval`: a compile-time evaluation's branch
        return constStatement(i->ifConsteval == 1 ? i->then : i->else_, ctx, env, result, depth + 1);
      if (i->init || (i->cond && i->cond->kind == NodeKind::DeclStmt))
      {
        // `if (init; cond)` and `if (T x = e)`: their variables live through both branches.
        size_t mark = env.size();
        std::optional<LocalStack> declared;
        TypeContext inner = ctx;
        if (i->init && constStatement(i->init, ctx, env, result, depth + 1) != ConstFlow::Next)
          return ConstFlow::Failed;
        constVariableNames(i->init, declared, inner);
        std::optional<bool> cond = i->cond && i->cond->kind == NodeKind::DeclStmt ? declaredCondition(i->cond, inner) : condition(i->cond, inner);
        if (!cond)
          return ConstFlow::Failed;
        constVariableNames(i->cond, declared, inner);
        ConstFlow flow = constStatement(*cond ? i->then : i->else_, inner, env, result, depth + 1);
        if (flow == ConstFlow::Failed || !constEndLocals(env, mark, depth))
          return ConstFlow::Failed;
        return flow;
      }
      std::optional<bool> cond = condition(i->cond, ctx);
      if (!cond)
        return ConstFlow::Failed;
      // An `else if` chain's plain links (no init, no declaration as the condition: nothing of theirs lives
      // through the branches) in this frame, not a recursion each: a chain of thousands of links is no
      // nesting (until 2026-11-10 one of 512 was "cannot evaluate"; D's note).
      while (!*cond && i->else_ && i->else_->kind == NodeKind::IfStmt)
      {
        auto* next = static_cast<IfStmt*>(i->else_);
        if (next->ifConsteval || next->init || (next->cond && next->cond->kind == NodeKind::DeclStmt))
          break;
        if (++constSteps() > constStepBudget()) // (as a statement of its own counts)
        {
          if (constWhy().empty())
            constWhy() = constBudgetWhy(constStepBudget(), "steps");
          return ConstFlow::Failed;
        }
        i = next;
        cond = condition(i->cond, ctx);
        if (!cond)
        {
          ++failedStatements; // (keptCalls)
          if (!constFailedAt().file)
            constFailedAt() = ConstWhere{constRunningFile(), i->token};
          return ConstFlow::Failed;
        }
      }
      return constStatement(*cond ? i->then : i->else_, ctx, env, result, depth + 1);
    }
    case NodeKind::ForStmt:
    case NodeKind::WhileStmt:
    case NodeKind::DoStmt:
    {
      Stmt* body = nullptr;
      Node* cond = nullptr;
      Expr* step = nullptr;
      bool testFirst = true;
      std::optional<LocalStack> declared, declaredByCondition;
      TypeContext head = ctx;
      if (s->kind == NodeKind::ForStmt)
      {
        auto* f = static_cast<ForStmt*>(s);
        if (f->init && constStatement(f->init, ctx, env, result, depth + 1) != ConstFlow::Next)
          return ConstFlow::Failed;
        constVariableNames(f->init, declared, head);
        body = f->body;
        cond = f->cond;
        step = f->step;
      }
      else if (s->kind == NodeKind::WhileStmt)
      {
        body = static_cast<WhileStmt*>(s)->body;
        cond = static_cast<WhileStmt*>(s)->cond;
      }
      else
      {
        body = static_cast<DoStmt*>(s)->body;
        cond = static_cast<DoStmt*>(s)->cond;
        testFirst = false;
      }
      TypeContext inner = head;
      constVariableNames(cond, declaredByCondition, inner);
      for (bool first = true;; first = false)
      {
        size_t iteration = env.size(); // (a variable the condition declares lives for one, the step included)
        if (cond && (testFirst || !first))
        {
          std::optional<bool> go = cond->kind == NodeKind::DeclStmt ? declaredCondition(cond, head) : condition(cond, head);
          if (!go)
            return ConstFlow::Failed;
          if (!*go)
            break;
        }
        size_t bodyMark = env.size();
        ConstFlow flow = constStatement(body, inner, env, result, depth + 1);
        if (!constEndLocals(env, bodyMark, depth, flow != ConstFlow::Failed))
          return ConstFlow::Failed;
        if (flow == ConstFlow::Break)
          break;
        if (flow == ConstFlow::Returned || flow == ConstFlow::Failed)
          return flow;
        if (step)
        {
          ConstTemps temps;
          if (!constValue(step, inner, depth + 1) || !constEndTemps(temps, depth))
            return ConstFlow::Failed;
        }
        if (!constEndLocals(env, iteration, depth))
          return ConstFlow::Failed;
        if (!cond && !testFirst)
          break; // `do ... while` with no condition: not C++
      }
      return ConstFlow::Next;
    }
    case NodeKind::SwitchStmt:
    {
      // The statements from the label the value picks (default when none does) to a break, the
      // labels on the way falling through.
      auto* sw = static_cast<SwitchStmt*>(s);
      if (sw->init && constStatement(sw->init, ctx, env, result, depth + 1) != ConstFlow::Next)
        return ConstFlow::Failed;
      std::optional<LocalStack> declared;
      TypeContext outer = ctx; // (with what sw->init declares)
      constVariableNames(sw->init, declared, outer);
      if (!sw->cond || uint8_t(sw->cond->kind) < uint8_t(NodeKind::NameExpr) || !sw->body || sw->body->kind != NodeKind::BlockStmt ||
          hasNestedLabel(sw->body))
        return ConstFlow::Failed;
      std::optional<ConstValue> value;
      {
        ConstTemps temps;
        const std::optional<ConstObject> given = constGiven(static_cast<Expr*>(sw->cond), outer, depth + 1);
        if (given)
          value = given->value;
        if (value && value->isObject())
          value = constUnionTag(*value, depth + 1); // `switch (u)` of a typed union: its tag picks the label (design.md 8.5)
        if (given && !value)
          value = constScalarFrom(*given, nullptr, depth + 1); // (an object's, by its conversion function)
        if (!constEndTemps(temps, depth, value.has_value()))
          return ConstFlow::Failed;
      }
      if (!value || value->isFloat())
        return ConstFlow::Failed;
      // Under --no-implicit-fallthrough each label begins a group of its own, and a group whose end is reached breaks
      // unless it ends with `fallthrough;` (design.md "No implicit fallthrough"): `case A: case B: x();` runs
      // nothing for A.
      // (Not a C header's: C's switch is C's, SwitchStmt::cRules.)
      bool implicitBreaks = noImplicitFallthroughOn() && !sw->cRules;
      // Until 2026-12-24 a for constexpr among the statements was one of them, whose labels nobody saw: `switch (n) { for
      // constexpr (i32 k : {1, 2, 4}) case k: return k; default: return 0; }`, and a statement with a typed union's `u[]`, ran
      // the default, or nothing, for every value in a constant, silently.
      std::vector<ConstSwitchPart> stmts;
      if (!constSwitchParts(static_cast<BlockStmt*>(sw->body), implicitBreaks, outer, env, stmts, depth + 1))
        return ConstFlow::Failed;
      auto isLabel = [&](size_t i) { return stmts[i].s && (stmts[i].s->kind == NodeKind::CaseStmt || stmts[i].s->kind == NodeKind::DefaultStmt); };
      // (what an element's statements declare is in scope up to the end of the element)
      auto beginsElement = [&](size_t i) { return stmts[i].loop && (i == 0 || stmts[i].loop != stmts[i - 1].loop || stmts[i].round != stmts[i - 1].round); };
      // What the body declares before a statement is in scope there, a label's value included, as the walk has it
      // (walkSwitchBody): in C++'s one block every declaration before it, those the jump to its label passes too; in kpp's
      // groups what the body declares before its first label (`using enum Kind;` before `case Motion:`), and a group's
      // own declarations before it. Until 2026-12-14 none (constDeclaredNames): `case Scroll:` after `using enum Kind;`
      // beside a global `Scroll` compared with that one, no constant.
      const size_t groupMark = env.size();
      ConstHidden hidden(env), hiddenInGroup(env);
      auto declaredBefore = [&](size_t end, std::optional<LocalStack>& names, TypeContext& seen)
      {
        for (size_t i = 0; i < end && !(implicitBreaks && isLabel(i)); ++i)
          if (!stmts[i].loop)
          {
            constDeclaredNames(stmts[i].s, outer, names, seen, hidden);
            constVariableNames(stmts[i].s, names, seen);
          }
      };
      size_t start = stmts.size(), fallback = stmts.size();
      std::optional<LocalStack> labelNames; // (what the labels' values see, gathered as the search goes)
      TypeContext seen = outer;
      struct ElementScope // of a for constexpr's element: its variable, and what its statements declare
      {
        ConstLoopElement element;
        std::optional<LocalStack> names;
        TypeContext seen;
        ConstHidden hidden;

        ElementScope(Impl& impl, const ConstSwitchPart& part, const TypeContext& around, std::vector<ConstBinding>& env)
          : element(impl, part.loop, part.element, around, env), seen(element.ctx), hidden(env) {}
      };
      std::optional<ElementScope> round;
      bool labelled = false;
      for (size_t i = 0; i < stmts.size() && start == stmts.size(); ++i)
      {
        Stmt* const statement = stmts[i].s;
        labelled = labelled || isLabel(i);
        if (!stmts[i].loop || beginsElement(i))
          round.reset();
        if (beginsElement(i))
          round.emplace(*this, stmts[i], seen, env);
        if (round)
        {
          constDeclaredNames(statement, round->element.ctx, round->names, round->seen, round->hidden);
          constVariableNames(statement, round->names, round->seen);
        }
        else if (!labelled || !implicitBreaks)
        {
          constDeclaredNames(statement, outer, labelNames, seen, hidden);
          constVariableNames(statement, labelNames, seen);
        }
        if (statement && statement->kind == NodeKind::DefaultStmt)
          fallback = i;
        if (!statement || statement->kind != NodeKind::CaseStmt)
          continue;
        auto* label = static_cast<CaseStmt*>(statement);
        const TypeContext& here = round ? round->seen : seen;
        if (label->rangeEnd)
        {
          // `case 1 ... 3:`, the values from its first to its last
          std::optional<ConstValue> first = constValue(label->value, here, depth + 1), last = first ? constValue(label->rangeEnd, here, depth + 1) : std::nullopt;
          std::optional<ConstValue> from = last ? constArith().binary(P::GreaterEq, *value, *first) : std::nullopt;
          std::optional<ConstValue> to = from ? constArith().binary(P::LessEq, *value, *last) : std::nullopt;
          if (!to)
            return ConstFlow::Failed;
          if (from->truthy() && to->truthy())
            start = i;
          continue;
        }
        // (`case A, B, C:`: any of its values picks it)
        for (size_t k = 0; k <= label->moreValues.size() && start == stmts.size(); ++k)
        {
          std::optional<ConstValue> v = constValue(k == 0 ? label->value : label->moreValues[k - 1], here, depth + 1);
          std::optional<ConstValue> same = v ? constArith().binary(P::EqEq, *value, *v) : std::nullopt;
          if (!same)
            return ConstFlow::Failed;
          if (same->truthy())
            start = i;
        }
      }
      if (start == stmts.size())
      {
        start = fallback;
        // A value that no case of a kpp enumeration's has: the program stops there (design.md 8.4), which is no constant.
        // (Until 2026-12-24 the constant went on after the switch.)
        const Ty* switched = value->type ? types.unqualified(types.stripRef(value->type)) : nullptr;
        if (start == stmts.size() && switched && switched->kind == TyKind::Enum)
          if (Decl* def = this->outer->definitionOf(switched->decl); def && def->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(def)->isKpp)
          {
            if (constWhy().empty())
              constWhy() = "an invalid value in a switch on " + this->outer->writtenName(def);
            return ConstFlow::Failed;
          }
      }
      std::optional<LocalStack> headNames, groupNames;
      TypeContext head = outer;
      round.reset();
      hidden.show(); // (the search for a label may have gone past the default's)
      declaredBefore(start, headNames, head);
      TypeContext inner = head;
      size_t roundMark = groupMark; // (each element of a for constexpr is a scope of its own, as the code generator has it)
      enum class Last { Label, Fallthrough, Statement } last = Last::Label;
      for (size_t i = start; i < stmts.size(); ++i)
      {
        bool label = isLabel(i);
        if (implicitBreaks && label && i != start && last != Last::Fallthrough)
          break;
        Stmt* const statement = stmts[i].s;
        if (round && (!stmts[i].loop || beginsElement(i)))
        {
          if (!constEndLocals(env, roundMark, depth))
            return ConstFlow::Failed;
          round.reset();
        }
        if (implicitBreaks && (stmts[i].loop ? beginsElement(i) : label))
        {
          // A group's names and variables end with it. (Until 2026-12-24 its variables went on into the group it falls into:
          // `case 1: i32 count = 7; fallthrough; case 2: sum += count;` added 7 where the count around the switch is 9, silently.)
          if (!constEndLocals(env, groupMark, depth))
            return ConstFlow::Failed;
          hiddenInGroup.show();
          groupNames.reset();
          inner = head;
        }
        if (stmts[i].loop && !round)
        {
          roundMark = env.size();
          round.emplace(*this, stmts[i], inner, env);
          size_t first = i; // (what the element declares before the label that was jumped to)
          while (!beginsElement(first))
            --first;
          for (size_t k = first; k < i; ++k)
          {
            constDeclaredNames(stmts[k].s, round->element.ctx, round->names, round->seen, round->hidden);
            constVariableNames(stmts[k].s, round->names, round->seen);
          }
        }
        if (round)
          constDeclaredNames(statement, round->element.ctx, round->names, round->seen, round->hidden);
        else
          constDeclaredNames(statement, head, groupNames, inner, hiddenInGroup);
        ConstFlow flow = constStatement(statement, round ? round->seen : inner, env, result, depth + 1);
        if (flow == ConstFlow::Break)
          break;
        if (flow != ConstFlow::Next)
          return flow; // a return, a failure, or a continue of the loop around the switch
        if (round)
          constVariableNames(statement, round->names, round->seen);
        else
          constVariableNames(statement, groupNames, inner);
        if (label)
          last = Last::Label;
        else if (statement && statement->kind == NodeKind::FallthroughStmt)
          last = Last::Fallthrough;
        else if (statement && statement->kind != NodeKind::EmptyStmt)
          last = Last::Statement;
      }
      return ConstFlow::Next;
    }
    case NodeKind::RangeForStmt:
    {
      return constRangeFor(static_cast<RangeForStmt*>(s), ctx, env, result, depth);
    }
    case NodeKind::ForConstexprStmt:
      return constForConstexpr(static_cast<ForConstexprStmt*>(s), ctx, env, result, depth);
    case NodeKind::BreakStmt: return ConstFlow::Break;
    case NodeKind::ContinueStmt: return ConstFlow::Continue;
    case NodeKind::CaseStmt:
    case NodeKind::DefaultStmt:
    case NodeKind::FallthroughStmt:
      return ConstFlow::Next; // labels, met while the statements after one run
    case NodeKind::DeclStmt:
      for (Decl* d : static_cast<DeclStmt*>(s)->decls)
      {
        if (d->kind == NodeKind::StaticAssertDecl || d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::EmptyDecl ||
            d->kind == NodeKind::UsingDirectiveDecl || d->kind == NodeKind::UsingNameDecl) // (names the walk bound where written)
          continue;
        // A local class or enumeration (`struct L { int a; int b = 9; };`): a type, nothing to run
        // (D, 2026-11-06: it stopped the evaluation, every constexpr function declaring one no constant).
        if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
          continue;
        // (a local typedef, `typedef int T;`, names a type as a local alias does: nothing to run; it stopped the evaluation)
        if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
          continue;
        // (each declarator a full expression of its own, [intro.execution] 5: `i32 a = make(5).n, b = make(8).n;`)
        if (d->kind != NodeKind::VariableDecl || constDeclareAlone(static_cast<VariableDecl*>(d), nullptr, ctx, env, depth) != ConstFlow::Next)
          return ConstFlow::Failed;
      }
      return ConstFlow::Next;
    case NodeKind::AssertStmt:
    {
      // A failing assert stops a constant evaluation, as C++'s does; where config::debug is false an
      // assert is nothing (a release_assert and a test's check stay).
      if (auto* a = static_cast<AssertStmt*>(s); !a->release && !a->testKind && !debug)
        return ConstFlow::Next;
      std::optional<bool> holds = constCondition(static_cast<AssertStmt*>(s)->cond, ctx, depth + 1);
      return holds && *holds ? ConstFlow::Next : ConstFlow::Failed;
    }
    case NodeKind::EmptyStmt:
      return ConstFlow::Next;
    case NodeKind::TryStmt:
      // Its block, as any block: a throw reached in it is no constant (C++20; it fails the evaluation
      // saying what is thrown), so no handler is ever entered here.
      return constStatement(static_cast<TryStmt*>(s)->body, ctx, env, result, depth + 1);
    default:
      return ConstFlow::Failed;
  }
}
