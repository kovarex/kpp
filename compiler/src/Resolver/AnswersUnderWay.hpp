// GlobalScope::Impl, answers that hold while what cut them is computed: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in AnswersUnderWay.cpp.
  // ---- answers that something around them cut (docs/compile-speed.md, "Answers under way") ----
  // An answer that a computation around it cut (CachedEvaluation::cutFromOutside) is the one of the way its asker came, and no cache
  // keeps it for others. But whoever asks again on this thread while those computations go on comes by the same way, and is given it.
  // So is one that is not known, which no cache keeps either, until the outermost computation ends. Until 2026-12-30 each asker computed
  // such an answer anew, with all that it asks: two templates `operator<<(Archive&, T&)` that each ask whether another `<<` takes a T
  // (Unreal's TModels_V<CInsertable<FArchive&>, T>) are candidates of each other's question, which each part of the overload resolution
  // asked again, 144 times for one insertion.
  struct AnswerUnderWay
  {
    // Whether what cut it still goes on.
    bool holds() const { return cutsAt(this->level).evaluation == this->evaluation; }
    // Whether an asker is told by it all that computing it would tell: one that is not known, why it is none (constWhy, constUnevaluated).
    bool tellsWhy() const;

    int level = 0;           // the innermost of the computations that cut it, by its level (CachedEvaluation),
    uint64_t evaluation = 0; // and its number (CutsAt)
    std::vector<int> cuts;   // the levels of all of them
    uint64_t number = 0;     // of its reads (replayUses)
    std::vector<CollectedUse> uses;
    Nesting needed;
    bool known = false;
    bool layout = false; // it needed a class's layout (layoutNeeded)
    bool cycle = false;  // it met a variable template's value again that is being computed (valueCycles)
    // (one that is not known: why, as it was before and after)
    std::string whyBefore, why;
    const ParsedFile* unevaluatedBefore = nullptr;
    const ParsedFile* unevaluated = nullptr;
    uint32_t tokenBefore = 0;
    uint32_t token = 0;
  };
  struct TypeUnderWay : AnswerUnderWay
  {
    const Decl* decl;
    Subst subst;
    bool exact;
    const Ty* type;
  };
  struct ValueUnderWay : AnswerUnderWay
  {
    std::vector<const void*> key;
    std::optional<ConstValue> value;
  };
  // This thread's, by the hashes of what is asked: made at the first one, emptied where its outermost computation ends (forgetUnderWay).
  struct AnswersUnderWay
  {
    std::unordered_multimap<size_t, TypeUnderWay> types;
    std::unordered_multimap<size_t, ValueUnderWay> values;
  };
  static thread_local std::unique_ptr<AnswersUnderWay> answersUnderWay;
  static void forgetUnderWay();

  // What is noted as the computation of an answer begins (its CachedEvaluation just made), for such an answer to be kept of it.
  struct BegunUnderWay
  {
    BegunUnderWay();
    // Sets `into` to all but the question and the answer. False: it is none that may be kept so.
    bool ends(AnswerUnderWay& into, const CachedEvaluation& level, const CollectUses& collected, bool known) const;

    uint64_t clock = cutClock;
    uint64_t lookups = lookupCuts;
    uint64_t cycles = valueCycles;
    std::string why;
    const ParsedFile* unevaluated;
    uint32_t token;
  };
  // The answer that this thread has for the question, null for none.
  static const TypeUnderWay* typeUnderWay(size_t hash, const Decl* d, const Subst& subst, bool exact);
  static const ValueUnderWay* valueUnderWay(size_t hash, const std::vector<const void*>& key);
  // Its asker is cut where its computation was, has read what that read and nests as deep; false (a trip): deeper than a bound.
  bool replayUnderWay(const AnswerUnderWay& answer);
