// GlobalScope::Impl, class instances' member bodies checked as tasks (its declarations in InstanceTasks.hpp, part of GlobalScopeImpl.hpp): a translation unit
// of its own since 2026-11-05 (resolver.cpp split, stage 2), moved without a change.
#include "GlobalScopeImpl.hpp"

auto GlobalScope::Impl::queueMemberBody(MemberTask t) -> void
{
  {
    std::lock_guard lock(memberTaskMutex);
    memberTasks.push_back(std::move(t));
  }
  memberTaskCv.notify_one();
}

auto GlobalScope::Impl::queueInstance(InstanceRecord* inst) -> void
{
  // No thread's until one takes it. The claim named this thread, and one that takes it over names itself only once it runs it: in
  // between, this thread asking for its result (a constant evaluation of the call this walk typed) took it for its own recursion, and
  // the evaluator ran the template's own body, whose `requires { T::mark; }` is no instance's.
  inst->owner.store(std::thread::id());
  inst->queued.store(1);
  MemberTask task;
  task.instance = inst;
  queueMemberBody(std::move(task));
  takeoverTestQueued(inst);
}

auto GlobalScope::Impl::takeoverTested(const InstanceRecord* inst) -> bool
{
  static const char* name = std::getenv("KPP_TEST_TAKEOVER");
  if (!name || !inst->of || inst->of->kind != NodeKind::FunctionDecl)
    return false;
  const QualifiedName& named = static_cast<const FunctionDecl*>(inst->of)->name;
  return !named.empty() && named.last().symbol != UINT32_MAX && symbols.name(named.last().symbol) == name;
}

auto GlobalScope::Impl::takeoverTestQueued(const InstanceRecord* inst) -> void
{
  if (takeoverTested(inst))
    for (int waited = 0; waited < 1000 && inst->queued.load() == 1; ++waited)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

auto GlobalScope::Impl::takeoverTestTaken(const InstanceRecord* inst) -> void
{
  if (takeoverTested(inst))
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

auto GlobalScope::Impl::runMemberTask(const MemberTask& t) -> void
{
  if (const DeclWalk* dw = t.declWalk.get())
  {
    auto local = std::make_unique<ResolveStats>();
    local->fileIndex = dw->into->fileIndex;
    local->collectWhy = dw->into->collectWhy;
    Walker w(*this, *local, dw->locals, *dw->file->tokens, dw->file->text);
    w.file = dw->file;
    w.scope = dw->scope;
    w.thisType = dw->thisType;
    w.walkDecl(dw->f);
    std::lock_guard lock(deferredStatsMutex);
    deferredStats.push_back({dw->into, std::move(local)});
    return;
  }
  if (InstanceRecord* inst = t.instance)
  {
    // (unless one that needed its result took it over first)
    if (inst->queued.exchange(0) != 1)
      return;
    takeoverTestTaken(inst);
    runQueuedInstance(inst);
    return;
  }
  // The instance's members checked with the class (one task per class instance: per member, the
  // tasks' own setup cost more than they spread); the others where they are used (demandMember).
  checkInClass(t.ofClass, [&](Walker& w, Walker& sub, const Subst& subst) { w.checkClassMembers(sub, t.ofClass.classTy, subst, t.allMembers); });
}

auto GlobalScope::Impl::runQueuedInstance(InstanceRecord* inst) -> void
{
  if (const std::unique_ptr<ClassInstanceTask> t = std::move(inst->memberTask))
  {
    auto* f = static_cast<FunctionDecl*>(const_cast<Decl*>(inst->of));
    checkInClass(*t, [&](Walker& w, Walker& sub, const Subst& subst) { w.checkMemberBody(sub, f, subst, inst); });
    return;
  }
  const FunctionInstanceTask& ft = *inst->task;
  if (!ft.def->file || !ft.def->file->tokens)
  {
    markBuilt(inst->state); // nothing to check: built, as an inline check would leave it
    return;
  }
  ResolveStats scratch;
  Walker w(*this, scratch, LocalStack(ft.def), *ft.def->file->tokens, ft.def->file->text);
  w.file = ft.def->file;
  w.scope = ft.bodyScope;
  w.runFunctionInstance(inst, ft);
}

template<typename F>
auto GlobalScope::Impl::checkInClass(const ClassInstanceTask& t, F&& check) -> void
{
  auto* c = static_cast<ClassDecl*>(t.classTy->decl);
  if (!c->file || !c->file->tokens)
    return;
  ResolveStats scratch;
  Walker w(*this, scratch, LocalStack(c), *c->file->tokens, c->file->text);
  w.file = c->file;
  w.scope = c->ownScope;
  w.instantiationDepth = t.depth;
  const Subst subst = substFor(t.classTy);
  auto start = std::chrono::steady_clock::now();
  w.subCheck(c, subst, c->ownScope, types.pointer(t.classTy), [&](Walker& sub)
  {
    sub.requestFile = t.requestFile;
    sub.requestToken = t.requestToken;
    sub.rootFile = t.rootFile;
    sub.rootToken = t.rootToken;
    check(w, sub, subst);
  });
  instNanos += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
}
