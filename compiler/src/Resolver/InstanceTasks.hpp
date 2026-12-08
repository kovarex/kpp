// GlobalScope::Impl, class instances' member bodies checked as tasks: part of the class's body, included in it in GlobalScopeImpl.hpp,
// its definitions in InstanceTasks.cpp (resolver.cpp split, 2026-11-05, moved without a change).
  // ---- member bodies of class instances, checked as tasks (docs/compile-speed.md, "The front end in parallel") ----
  // While the files are resolved, instantiating a class queues the check of each member body
  // instead of checking it on the asking thread; every worker takes them after the files
  // (GlobalScope::checkQueuedMemberBodies). An instance's typing does not depend on when it is
  // checked (each instance is claimed once, its statistics and errors kept apart and sorted).
  // A template function's own (generic) walk, queued by its file's walk (Walker::walkDecl): the
  // walker's place there, and the file's statistics it adds to once the resolve is done.
  struct DeclWalk
  {
    FunctionDecl* f;
    Scope* scope;
    const Ty* thisType;
    LocalStack locals; // (whole: a local class's frame too, whose members come before the function's locals)
    const ParsedFile* file;
    ResolveStats* into;
  };
  struct MemberTask
  {
    const Ty* classTy;
    FunctionDecl* f;
    const ParsedFile* requestFile;
    uint32_t requestToken;
    int depth;
    InstanceRecord* functionInstance = nullptr; // or a function instance's queued check (its record holds the task)
    std::shared_ptr<DeclWalk> declWalk;         // or a template function's own walk
    const ParsedFile* rootFile = nullptr;       // Walker::rootFile
    uint32_t rootToken = UINT32_MAX;
    bool allMembers = false;                    // the whole instance: every member (an explicit instantiation), not those checked with the class
    InstanceRecord* claimedMember = nullptr;    // f's record, claimed by the use that queued it (Walker::demandMember)
  };
  // The statistics of the queued walks, added to their files' once every worker is done (adding is
  // order-independent: the counts sum, a first occurrence is the earliest place).
  std::mutex deferredStatsMutex;
  std::vector<std::pair<ResolveStats*, std::unique_ptr<ResolveStats>>> deferredStats;
  std::atomic<bool> queueMemberBodies{false};
  std::mutex memberTaskMutex;
  std::condition_variable memberTaskCv;
  std::deque<MemberTask> memberTasks;
  int memberTasksRunning = 0;
  void queueMemberBody(const MemberTask& t);
  void runMemberTask(const MemberTask& t);
  // KPP_TEST_TAKEOVER=NAME, a test of the take-over (the spec snippet kpp/queued_check_taken_over_by_another_thread_is_
  // waited_for): the queued check of an instance of a function named NAME is taken over by another thread before the
  // thread that queued it goes on (or a second has passed: no thread was free), and the thread that took it over waits
  // 50 ms before it runs it, the moment in which the queuing thread asks for its result while another holds it, which a
  // build meets about once in a hundred otherwise (Unreal Engine's BlankProgram).
  bool takeoverTested(const InstanceRecord* inst);
  void takeoverTestQueued(const InstanceRecord* inst);
  void takeoverTestTaken(const InstanceRecord* inst);
