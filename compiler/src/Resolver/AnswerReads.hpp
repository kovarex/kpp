#pragma once
// Part of the resolver: GlobalScopeImpl.hpp includes it.

// What computing a cached answer read, kept once for all who ask for the answer (CollectUses::keep): the record of one who asked names it
// (USE_KeptAnswer). Until 2026-12-29 each took the whole list, with what the answers asked on the way had read: for one file that solves
// a linear system with Eigen a compile server noted 8 million reads, 2.2 million of them different within their units.
struct AnswerReads
{
  AnswerReads(PackedReads own, uint32_t bits, bool few, uint32_t toldCount) : own(std::move(own)), bits(bits), toldCount(toldCount), few(few) {}
  AnswerReads(const AnswerReads&) = delete;
  AnswerReads& operator=(const AnswerReads&) = delete;

  static const AnswerReads* make(PackedReads own, uint32_t bits, bool few, const std::vector<uint64_t>& told)
  {
    void* at = ::operator new(sizeof(AnswerReads) + told.size() * sizeof(uint64_t));
    auto* made = new (at) AnswerReads(std::move(own), bits, few, uint32_t(told.size()));
    std::uninitialized_copy(told.begin(), told.end(), reinterpret_cast<uint64_t*>(made + 1));
    return made;
  }
  static void free(const AnswerReads* reads)
  {
    reads->~AnswerReads();
    ::operator delete(const_cast<AnswerReads*>(reads));
  }

  // What each asker is told itself (packedUse), as it does something with it at once (Impl::replayUses) or is asked for it as a unit: the
  // bodies run, the instances asked for, the errors, the layouts measured, ... (toldToEach). Each once, in the order they were met, those
  // of the answers asked on the way among them.
  Span<const uint64_t> told() const { return {reinterpret_cast<const uint64_t*>(this + 1), toldCount}; }

  // The rest, which only an edit asks for: names, declared types, scopes' relations, classes' member lists, and the answers asked on the
  // way, by their own reads.
  PackedReads own;
  // The bits of all that an asker reads through it, but for what it is told itself (Dependencies::bitOf).
  uint32_t bits;
  uint32_t toldCount;
  // An edit's last question about it, and the answer (AnswersAsked).
  mutable std::atomic<uint64_t> asked{0};
  // own holds so few that each asker takes them itself: they are not more than the name of this.
  bool few;
};

// The reads of the answers that a GlobalScope keeps, each for as long as an answer, a unit's record or other reads name them: a compile
// server frees the others between its builds (Impl::releaseReads).
struct KeptReads
{
  KeptReads() = default;
  ~KeptReads()
  {
    for (Shard& shard : shards)
      for (const AnswerReads* reads : shard.reads)
        AnswerReads::free(reads);
  }
  KeptReads(const KeptReads&) = delete;
  KeptReads& operator=(const KeptReads&) = delete;

  const AnswerReads* keep(const AnswerReads* reads)
  {
    static std::atomic<uint32_t> threads{0};
    static thread_local const uint32_t thread = threads.fetch_add(1, std::memory_order_relaxed);
    Shard& shard = shards[thread % std::size(shards)];
    std::lock_guard lock(shard.mutex);
    shard.reads.push_back(reads);
    return reads;
  }
  size_t count()
  {
    size_t all = 0;
    for (Shard& shard : shards)
    {
      std::lock_guard lock(shard.mutex);
      all += shard.reads.size();
    }
    return all;
  }
  // Frees those that the question of this number has not met (eachAnswerOnce).
  void freeUnmet(uint64_t number)
  {
    std::atomic<size_t> met{0};
    parallelFor(std::size(shards), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
    {
      std::lock_guard lock(shards[i].mutex);
      std::erase_if(shards[i].reads, [&](const AnswerReads* reads)
      {
        const bool gone = reads->asked.load(std::memory_order_relaxed) != number << 1;
        if (gone)
          AnswerReads::free(reads);
        return gone;
      });
      met.fetch_add(shards[i].reads.size(), std::memory_order_relaxed);
    });
    left = met;
  }

  struct Shard
  {
    std::mutex mutex;
    std::vector<const AnswerReads*> reads;
  };
  Shard shards[64];
  size_t left = 0; // how many the last freeing left
};

// The numbers of the questions that edits ask about answers (AnswerReads::asked).
inline std::atomic<uint64_t> answerQuestions{0};

// Whether an answer read something an edit asks for, itself or through the answers that it asked. ASKED has name(RecordedName) and
// use(kind, what), which say it of one entry; names: whether any name is asked for. Each answer's own list is gone through once, whoever
// names it, on every thread at once: its first asker leaves there what was found.
template<typename ASKED>
class AnswersAsked
{
public:
  explicit AnswersAsked(const ASKED& asked) : asked(asked) {}

  // The question is another now: wanted, the bits of what is asked for.
  void ask(uint32_t bits)
  {
    wanted = bits;
    number = answerQuestions.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  bool operator()(const void* reads) const { return (*this)(static_cast<const AnswerReads*>(reads)); }
  bool operator()(const AnswerReads* first) const
  {
    if (!(first->bits & wanted))
      return false;
    if (const uint64_t known = first->asked.load(std::memory_order_relaxed); known >> 1 == number)
      return (known & 1) != 0;
    struct Step
    {
      const AnswerReads* reads;
      size_t others; // where those that it names begin
    };
    std::vector<Step> steps; // from the first down to the one looked at
    std::vector<const AnswerReads*> others;
    const auto holds = [&](const AnswerReads* reads)
    {
      steps.push_back({reads, others.size()});
      if (asked.names())
        for (RecordedName n : reads->own.names())
          if (asked.name(n))
            return true;
      for (auto [kind, what] : reads->own.uses())
        if (kind == USE_KeptAnswer)
          others.push_back(static_cast<const AnswerReads*>(what));
        else if (asked.use(kind, what))
          return true;
      return false;
    };
    bool found = holds(first);
    while (!found && !steps.empty())
    {
      if (others.size() == steps.back().others)
      {
        steps.back().reads->asked.store(number << 1, std::memory_order_relaxed);
        steps.pop_back();
        continue;
      }
      const AnswerReads* next = others.back();
      others.pop_back();
      if (next->bits & wanted)
      {
        const uint64_t known = next->asked.load(std::memory_order_relaxed);
        found = known >> 1 == number ? (known & 1) != 0 : holds(next);
      }
    }
    for (const Step& step : steps)
      step.reads->asked.store(number << 1 | 1, std::memory_order_relaxed);
    return found;
  }

private:
  const ASKED& asked;
  uint32_t wanted = 0;
  uint64_t number = 0;
};

// Each answer that first's reads name, itself among them, once for a question's number, those that may hold one of the wanted bits alone:
// f(reads). (On every thread at once: which one meets an answer is chance.)
template<typename F>
void eachAnswerOnce(const AnswerReads* first, uint64_t number, uint32_t wanted, F&& f)
{
  // (looked at before it is taken: hundreds of thousands of units name the same few)
  const auto passed = [&](const AnswerReads* reads)
  {
    return (wanted != ~uint32_t(0) && !(reads->bits & wanted)) || reads->asked.load(std::memory_order_relaxed) == number << 1 ||
           reads->asked.exchange(number << 1, std::memory_order_relaxed) == number << 1;
  };
  if (passed(first))
    return;
  std::vector<const AnswerReads*> pending;
  for (const AnswerReads* reads = first;;)
  {
    f(reads);
    for (auto [kind, what] : reads->own.uses())
      if (kind == USE_KeptAnswer && !passed(static_cast<const AnswerReads*>(what)))
        pending.push_back(static_cast<const AnswerReads*>(what));
    if (pending.empty())
      return;
    reads = pending.back();
    pending.pop_back();
  }
}
