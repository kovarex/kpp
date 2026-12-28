// struct Emitter's members: errors, failures and their places; their declarations in
// Diagnostics.hpp, part of the struct's body in Codegen/Emitter.hpp. A translation unit of its own
// since 2026-11-05 (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"

auto codegen::Emitter::error(Node* at, const std::string& message, bool shown) -> void
{
  if (shown)
    errors.push_back(locationOf(at, fileOf(at), true) + ": error: " + message + instantiationNotes(at)); // every codegen error is labelled, the gaps too
  else
    ++hiddenErrors;
  attributeError(shown);
}

auto codegen::Emitter::attributeError(bool shown) -> void
{
  // A program function's own emission (not an instance's, a lambda's operator on demand, a
  // global's constructor or a shared text it happens to emit first): the function emitted again
  // gives the error again, at its place then.
  if (!owner.empty() && owner == emittingName && emittingNow.args.empty() && !emittingNow.classTy && emittingNow.depth == 0 &&
      emittingNow.name.empty() && emittingNow.requestedBy.empty() && onDemandNow.name.empty() && !emittingShared)
    erroring.emplace(owner, emittingNow.f);
  // A template instance's own emission (an item of a level, as rebuildLLVM emits it again): the same, by how it was emitted.
  else if (!owner.empty() && owner == emittingName && (!emittingNow.args.empty() || emittingNow.classTy) && onDemandNow.name.empty() &&
           !emittingShared)
  {
    erroringInstances.emplace(owner, emittingNow);
    if (shown)
      shownInstances.insert(owner);
  }
  else if (definingNow)
    erroredGlobals.push_back(*definingNow);
  else if (!startingUp)
    unattributedErrors = true;
  if (failingAtLayout)
    layoutErrors.insert(owner);
}

// (a --tests build renames the program's main, parser.cpp: to the reader it is main)
static std::string asShown(std::string name)
{
  if (name.rfind("__kpp_program_main(", 0) == 0)
    name.replace(0, 18, "main");
  return name;
}

auto codegen::Emitter::dataAt(Node* at) -> const DataDefining*
{
  const DataDefining* data = dataNow;
  while (data && at && data->use == at)
    data = data->user;
  return data;
}

auto codegen::Emitter::dataContext(const DataDefining& data) -> std::string
{
  return "the initializer of " + shownVariable(data.global.v, data.global.classTy);
}

auto codegen::Emitter::instantiationNotes(Node* at) -> std::string
{
  if (!currentChain || dataAt(at))
    return {};
  constexpr size_t shownFirst = 8, shownLast = 4;
  size_t total = 0;
  for (const RequestStep* step = currentChain.get(); step; step = step->outer.get())
    ++total;
  std::string notes;
  std::string what = asShown(!chainOwner.empty() ? chainOwner : !currentContext.empty() ? currentContext : currentFunctionName);
  size_t i = 0;
  for (const RequestStep* step = currentChain.get(); step; step = step->outer.get(), ++i)
  {
    std::string by = asShown(step->by);
    if (total > shownFirst + shownLast && i >= shownFirst && i < total - shownLast)
    {
      if (i == shownFirst)
        append(notes, "\nnote: (", decimal(total - shownFirst - shownLast), " more instantiations)");
      what = std::move(by);
      continue;
    }
    if (step->file)
    {
      // (at the line the file's edits since moved its statement to: a compile server keeps the instances with their chains)
      uint32_t offset = step->file->offsetNow(step->offset, step->fileEdits);
      if (offset == UINT32_MAX)
        notePlaceLost = true, offset = step->offset;
      size_t line = linesOf(step->file).line(offset);
      append(notes, "\n", sourceLocation(step->file->path, line), ": note: in instantiation of ", what, " requested here");
    }
    else
      append(notes, "\nnote: in instantiation of ", what, " requested by ", by);
    what = std::move(by);
  }
  return notes;
}

auto codegen::Emitter::locationOf(Node* at, ParsedFile* file, bool column) -> std::string
{
  size_t line = lineOf(at, file);
  if (!line)
    return "?";
  if (!column)
    return sourceLocation(file->path, line);
  // A member access's at its member's name (its node's token is the `.` or `->`).
  const std::vector<Token>& toks = *file->tokens;
  size_t token = std::min<size_t>(at->token, toks.size() - 1);
  if (at->kind == NodeKind::MemberExpr && token + 1 < toks.size() && toks[token + 1].getKind() == TokenKind::Identifier)
    ++token;
  const LineStarts& starts = linesOf(file);
  return sourceLocation(file->path, starts.line(toks[token].offset), starts.column(toks[token].offset));
}

auto codegen::Emitter::programLocationOf(Node* at, ParsedFile* file) -> std::string
{
  size_t line = lineOf(at, file);
  // (the path as the program's text gives it: --file-prefix-map's, no path of this machine in a release)
  return line ? programPathOf(file) + ":" + std::to_string(line) : std::string("?");
}

auto codegen::Emitter::fileOf(Node* at) -> ParsedFile*
{
  if (at && at->kind >= NodeKind::NamespaceDecl && at->kind <= NodeKind::ImportDecl && static_cast<Decl*>(at)->file)
    return static_cast<Decl*>(at)->file;
  return currentFile;
}

auto codegen::Emitter::lineOf(Node* at, ParsedFile* file) -> size_t
{
  if (!file || !file->tokens || !at || file->tokens->empty())
    return 0;
  const std::vector<Token>& toks = *file->tokens;
  const Token& t = toks[std::min<size_t>(at->token, toks.size() - 1)];
  return linesOf(file).line(t.offset);
}

auto codegen::Emitter::linesOf(const ParsedFile* file) -> const LineStarts&
{
  if (file == lastLinesFile)
    return *lastLines;
  const LineStarts*& mine = lineStarts[file];
  if (!mine)
  {
    std::lock_guard lock(sh.lineStartsMutex);
    std::unique_ptr<LineStarts>& made = sh.lineStarts[file];
    if (!made)
      made = std::make_unique<LineStarts>(file->text);
    mine = made.get();
  }
  lastLinesFile = file;
  lastLines = mine;
  return *mine;
}

auto codegen::Emitter::fail(Node* at, const std::string& message, bool shown) -> void
{
  failAndGoOn(at, message, shown);
  throw Unsupported{};
}

auto codegen::Emitter::takeErrorsBack(const ErrorsSoFar& before) -> void
{
  errors.resize(std::min(errors.size(), before.errors));
  hiddenErrors = before.hidden;
  unattributedErrors = before.unattributed;
  // (each of these has the function being emitted once, however many of its errors there are: one made since is its first)
  if (erroring.size() != before.erroring)
    erroring.erase(owner);
  if (erroringInstances.size() != before.erroringInstances)
    erroringInstances.erase(owner);
  if (shownInstances.size() != before.shownInstances)
    shownInstances.erase(owner);
  if (layoutErrors.size() != before.layoutErrors)
    layoutErrors.erase(owner);
  erroredGlobals.resize(std::min(erroredGlobals.size(), before.erroredGlobals));
}

auto codegen::Emitter::failAndGoOn(Node* at, const std::string& message, bool shown) -> void
{
  std::string where;
  if (const DataDefining* data = dataAt(at))
    where = " (in " + dataContext(*data) + ")";
  else if (!currentContext.empty())
    where = " (in " + currentContext + (currentRequestedByContext.empty() ? "" : ", requested by " + currentRequestedByContext) + ")";
  else if (!currentFunctionName.empty())
    where = " (in " + currentFunctionName + (currentRequestedBy.empty() ? "" : ", requested by " + currentRequestedBy) + ")";
  if (where.rfind(" (in __kpp_program_main(", 0) == 0)
    where.replace(5, 18, "main"); // (a --tests build renames the program's main, parser.cpp: to the reader it is main)
  // A value of unknown type in a function the checker reported an error in (`auto v = p.size()`
  // on an undeclared type's p) follows from that error too; and so does any failure on an
  // expression that holds an error the checker reported (`undefinedName(1)`, a call given
  // `NOT_A_NAME`): the build fails with that error already, and this one only repeats it (an
  // editor showed both). A failure elsewhere in the same function is shown.
  lastFailureAsked = shown;
  if (shown)
  {
    const std::vector<std::pair<Decl*, const Ty*>> none;
    const std::vector<std::pair<Decl*, const Ty*>>& args = currentArgs ? currentArgs->pairs : none;
    if (!at || judged.at != at || judged.file != currentFile || judged.classTy != currentClassTy || judged.message != message || judged.args != args)
      judged = {at, currentFile, currentClassTy, args, message,
                !((message.find("unknown type") != std::string::npos && global.checkerErrorIn(checkerChecked, checkedLambda)) || holdsCheckerError(at) ||
                  followsUndeclared(at, message))};
    shown = judged.shown;
  }
  lastFailure = message;
  lastFailureShown = shown;
  error(at, message + where, shown);
}

auto codegen::Emitter::holdsCheckerError(Node* at, uint32_t tokensAfter) -> bool
{
  // A constructor's initializers (`: targetData(input)`, failing at the constructor): an error the checker reported on
  // one of their arguments (`no constructor of SchedulableTargetData takes (Deserialiser&)`) is the one shown.
  if (at && at->kind == NodeKind::FunctionDecl && currentFile && global.checkerErrorIn(checkerChecked, checkedLambda))
    for (const FunctionDecl::CtorInit& init : static_cast<FunctionDecl*>(at)->ctorInits)
      for (Expr* a : init.args)
        if (a && holdsCheckerError(a, tokensAfter))
          return true;
  // A condition that declares a variable (`if (Plain p = plain)`, conditionValue): the checker's error is at the variable.
  if (at && at->kind == NodeKind::DeclStmt)
  {
    const Span<Decl*>& decls = static_cast<DeclStmt*>(at)->decls;
    const uint32_t token = decls.empty() ? at->token : decls[0]->token;
    return currentFile && global.checkerErrorWithin(currentFile, token, token, checkerChecked, checkedLambda);
  }
  // A variable's initializer and the value of a return (`i32* p = &constant;`, failing at the variable), alike.
  if (at && (at->kind == NodeKind::VariableDecl || at->kind == NodeKind::ReturnStmt))
  {
    Expr* value = at->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(at)->init : static_cast<ReturnStmt*>(at)->value;
    // (a `return;` that gives a result no value: Walker::checkGivesResult)
    if (!value && at->kind == NodeKind::ReturnStmt && currentFile && global.checkerErrorIn(checkerChecked, checkedLambda))
      return global.checkerErrorWithin(currentFile, at->token, at->token, checkerChecked, checkedLambda);
    return value && holdsCheckerError(value, tokensAfter);
  }
  // An enumerator that has no value, failing at its name: an error that the checker reported in its enumeration's values
  // (`enum Kind { A = i32(sizeof(Kind)) };`) is the one shown.
  if (at && at->kind == NodeKind::EnumeratorDecl)
  {
    const Decl* e = static_cast<EnumeratorDecl*>(at)->parent;
    return e && e->kind == NodeKind::EnumDecl &&
           std::any_of(static_cast<const EnumDecl*>(e)->enumerators.begin(), static_cast<const EnumDecl*>(e)->enumerators.end(), [&](Decl* d)
                       { return d->kind == NodeKind::EnumeratorDecl && global.checkerErrorOn(e->file, static_cast<EnumeratorDecl*>(d)->value, checkerChecked, checkedLambda); });
  }
  if (!at || at->kind < NodeKind::NameExpr || at->kind > NodeKind::ParenExpr || !currentFile || !global.checkerErrorIn(checkerChecked, checkedLambda))
    return false;
  uint32_t first = at->token, last = at->token;
  forEachNode(at, [&](Node* n)
  {
    first = std::min(first, n->token);
    // A member access's own member name is the token after its `.` or `->` (`e.str()`: "E has no member 'str'").
    last = std::max(last, n->kind == NodeKind::MemberExpr ? n->token + 1 : n->token);
  });
  return global.checkerErrorWithin(currentFile, first, last + tokensAfter, checkerChecked, checkedLambda);
}

auto codegen::Emitter::lambdaHoldsCheckerError(const Ty* t) -> bool
{
  auto* c = t && t->decl && t->decl->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(t->decl) : nullptr;
  LambdaExpr* l = lambdaOf(t);
  if (!l || !c->file)
    return false;
  uint32_t first = l->token, last = l->token;
  forEachNode(l, [&](Node* n)
  {
    first = std::min(first, n->token);
    last = std::max(last, n->kind == NodeKind::MemberExpr ? n->token + 1 : n->token); // (a member's name: holdsCheckerError)
  });
  return global.checkerErrorWithin(c->file, first, last);
}

auto codegen::Emitter::followsUndeclared(Node* at, const std::string& message) -> bool
{
  // Until 2026-12-22 a function whose result's type was mistyped (`Mter made(i32 value)`) was an error at each use in other functions too:
  // "a call to std::println with 3 arguments, which takes 1 (and the overload resolution let it through)" for `println("a ",
  // made(3).twice(), " b")`, "binding an unrelated class to a reference (Meter to const ?&)", "'append' of std::Vector<?> is no data member".
  if (!global.missingNameReported(checkerChecked, checkedLambda))
    return false;
  if (message.find('?') != std::string::npos || message.find("<unknown>") != std::string::npos)
    return true;
  // Nor is what fails in an instance made for a type that holds one, in the library's code mostly ("the condition of an if constexpr is
  // not a constant expression (in std::RbTree<...>::~RbTree())"), nor a declaration of such a type or whose initializer has the error.
  // (a lambda with an error in its text, a parameter of such a type, as an argument)
  auto unknown = [&](const Ty* t) { return (t && t->kind == TyKind::Lambda && lambdaHoldsCheckerError(t)) || global.holdsUnknown(t); };
  if (unknown(currentClassTy))
    return true;
  if (currentArgs)
    for (const auto& [p, bound] : currentArgs->pairs)
      if (unknown(bound))
        return true;
  if (at && at->kind == NodeKind::VariableDecl)
  {
    auto* v = static_cast<VariableDecl*>(at);
    if (global.holdsUnknown(declType(v)) || global.checkerErrorOn(currentFile, v->type, checkerChecked, checkedLambda) || // (`i32 values[missing(3)];`)
        global.checkerErrorOn(currentFile, v->bitfield, checkerChecked, checkedLambda))
      return true;
    at = v->init;
  }
  else if (at && at->kind == NodeKind::EnumeratorDecl)
    at = static_cast<EnumeratorDecl*>(at)->value;
  else if (at && at->kind == NodeKind::IfStmt)
    at = static_cast<IfStmt*>(at)->cond;
  else if (at && at->kind == NodeKind::ReturnStmt)
  {
    if (returnUnknown)
      return true;
    at = static_cast<ReturnStmt*>(at)->value;
  }
  auto isExpression = [](Node* n) { return n && n->kind >= NodeKind::NameExpr && n->kind <= NodeKind::ParenExpr; };
  if (!isExpression(at))
    return false;
  bool found = false;
  // (a braced list has no type of its own, whatever it holds: `Packet packet{};`, whose layout is what is not supported)
  forEachNode(at, [&](Node* n) { found = found || (isExpression(n) && n->kind != NodeKind::BraceInitExpr && unknown(static_cast<Expr*>(n)->ty)); });
  return found || global.checkerErrorOn(currentFile, at, checkerChecked, checkedLambda);
}

auto codegen::Emitter::followsUndeclared(const Ty* t) -> bool
{
  while (t && (t->isReference() || t->kind == TyKind::Pointer))
    t = t->inner;
  std::string members; // (of a qualified name: `shop::State`)
  for (; t && t->kind == TyKind::DependentMember; t = t->inner)
    members = "::" + sym(uint32_t(t->value)) + members;
  return t && t->decl && (t->decl->attributes & ATTR_Draft) && global.undeclaredReported(global.draftName(t->decl) + members);
}
