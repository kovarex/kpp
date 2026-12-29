// GlobalScope::Impl, answers that hold while what cut them is computed (its declarations in AnswersUnderWay.hpp, part of GlobalScopeImpl.hpp).
#include "GlobalScopeImpl.hpp"

constinit thread_local GlobalScope::Impl::CutsAt GlobalScope::Impl::cutLevels[maxNestedLevels + 2] = {};
constinit thread_local uint64_t GlobalScope::Impl::cutClock = 0;
constinit thread_local uint64_t GlobalScope::Impl::evaluationsBegun = 0;
constinit thread_local bool GlobalScope::Impl::anyUnderWay = false;
thread_local std::unique_ptr<GlobalScope::Impl::AnswersUnderWay> GlobalScope::Impl::answersUnderWay;

auto GlobalScope::Impl::forgetUnderWay() -> void
{
  anyUnderWay = false;
  answersUnderWay->types.clear();
  answersUnderWay->values.clear();
}

auto GlobalScope::Impl::AnswerUnderWay::tellsWhy() const -> bool
{
  const ConstWhere& at = constUnevaluated();
  return this->known || (constWhy() == this->whyBefore && at.file == this->unevaluatedBefore && at.token == this->tokenBefore);
}

GlobalScope::Impl::BegunUnderWay::BegunUnderWay() : why(constWhy()), unevaluated(constUnevaluated().file), token(constUnevaluated().token) {}

auto GlobalScope::Impl::BegunUnderWay::ends(AnswerUnderWay& into, const CachedEvaluation& level, const CollectUses& collected, bool known) const -> bool
{
  if (level.levels == 0 || level.levels > maxNestedLevels || level.tripped() || level.lookupCutFromOutside())
    return false;
  if (level.cutFromOutside())
  {
    // (the levels around it alone: what a computation inside it cut is its own)
    if (cycleCutAt <= 0)
      return false;
    for (int l = level.levels; l >= cycleCutAt; --l)
    {
      const CutsAt& at = cutsAt(l);
      if (at.other > this->clock)
        return false;
      if (at.own > this->clock)
        into.cuts.push_back(l);
    }
    if (into.cuts.empty())
      return false;
  }
  else if (known)
    return false; // (a cache's, or none's for a reason of its own)
  static thread_local uint64_t numbers = 0;
  into.level = into.cuts.empty() ? 1 : into.cuts.front();
  into.evaluation = cutsAt(into.level).evaluation;
  into.number = ++numbers;
  into.uses = collected.uses;
  into.needed = level.needed();
  into.known = known;
  into.layout = layoutNeeded;
  into.cycle = valueCycles != this->cycles;
  if (!known)
  {
    into.whyBefore = this->why;
    into.why = constWhy();
    into.unevaluatedBefore = this->unevaluated;
    into.tokenBefore = this->token;
    into.unevaluated = constUnevaluated().file;
    into.token = constUnevaluated().token;
  }
  if (!answersUnderWay)
    answersUnderWay = std::make_unique<AnswersUnderWay>();
  anyUnderWay = true;
  return true;
}

namespace
{
// The one of `answers` under this hash that holds and is `same`, those that hold no more taken out.
template<typename Answers, typename Same>
auto find(Answers& answers, size_t hash, const Same& same) -> const typename Answers::mapped_type*
{
  auto [it, end] = answers.equal_range(hash);
  while (it != end)
    if (!it->second.holds())
      it = answers.erase(it);
    else if (same(it->second) && it->second.tellsWhy())
      return &it->second;
    else
      ++it;
  return nullptr;
}
} // namespace

auto GlobalScope::Impl::typeUnderWay(size_t hash, const Decl* d, const Subst& subst, bool exact) -> const TypeUnderWay*
{
  if (!anyUnderWay)
    return nullptr;
  return find(answersUnderWay->types, hash, [&](const TypeUnderWay& a) { return a.decl == d && a.exact == exact && sameArguments(&a.subst, &subst); });
}

auto GlobalScope::Impl::valueUnderWay(size_t hash, const std::vector<const void*>& key) -> const ValueUnderWay*
{
  if (!anyUnderWay)
    return nullptr;
  return find(answersUnderWay->values, hash, [&](const ValueUnderWay& a) { return a.key == key; });
}

auto GlobalScope::Impl::replayUnderWay(const AnswerUnderWay& answer) -> bool
{
  for (int level : answer.cuts)
    cutEvaluation(level);
  if (answer.cycle)
    ++valueCycles;
  layoutNeeded = layoutNeeded || answer.layout;
  if (!answer.known)
  {
    constWhy() = answer.why;
    constUnevaluated() = ConstWhere{answer.unevaluated, answer.token};
  }
  replayUses(answer.uses, reinterpret_cast<const void*>(uintptr_t(answer.number * 2 + 1)));
  return cachedNestingFits(answer.needed);
}
