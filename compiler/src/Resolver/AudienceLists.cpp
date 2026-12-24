// GlobalScope::Impl, lists of functions and classes as audiences (design.md 15, `private(Inserter::update, Belt)`; its
// declarations in AudienceLists.hpp, part of GlobalScopeImpl.hpp).
#include "GlobalScopeImpl.hpp"
#include <algorithm>

namespace
{
  // The definitions out of their class or namespace whose qualifier is being looked up on this thread for the place of their
  // code (codePlaceOf): the lookup asks for the place of that same code.
  thread_local std::vector<const Decl*> qualifiersLookedUp;

  bool sameFile(const ParsedFile* a, const ParsedFile* b)
  {
    return a == b || (a && b && a->path == b->path); // (a compile server's file parsed again is the same file)
  }

  // Whether d is of a lambda written outside any function, whose parent is what the declaration around the lambda is declared
  // in: its closure, a parameter, or the function its body's declarations belong to (LambdaExpr::ownFunction, which the parser
  // gives no end).
  bool ofLambdaOutside(const Decl* d)
  {
    const Decl* in = d->parent;
    if (in && in->kind != NodeKind::NamespaceDecl && in->kind != NodeKind::EnumDecl &&
        (in->kind != NodeKind::ClassDecl || static_cast<const ClassDecl*>(in)->isClosure))
      return false;
    if (d->kind == NodeKind::ClassDecl)
      return static_cast<const ClassDecl*>(d)->isClosure;
    return d->kind == NodeKind::ParamDecl || (d->kind == NodeKind::FunctionDecl && !d->endToken && static_cast<const FunctionDecl*>(d)->body);
  }
}

auto GlobalScope::Impl::qualifiedNameOf(const Decl* d) -> const QualifiedName*
{
  switch (d->kind)
  {
    case NodeKind::FunctionDecl: return &static_cast<const FunctionDecl*>(d)->name;
    case NodeKind::ClassDecl: return &static_cast<const ClassDecl*>(d)->name;
    case NodeKind::EnumDecl: return &static_cast<const EnumDecl*>(d)->name;
    case NodeKind::VariableDecl: return &static_cast<const VariableDecl*>(d)->name;
    case NodeKind::DeductionGuideDecl: return &static_cast<const DeductionGuideDecl*>(d)->name;
    case NodeKind::UsingNameDecl: return &static_cast<const UsingNameDecl*>(d)->name;
    case NodeKind::ExplicitInstantiationDecl: return instantiatedName(static_cast<const ExplicitInstantiationDecl*>(d));
    default: return nullptr;
  }
}

auto GlobalScope::Impl::listAudienceMade(ParsedFile& file, uint16_t list, Scope* s) -> const Audience*
{
  ParsedFile::AudienceList& written = file.audienceLists[list - 1];
  if (written.audience)
    return written.audience;
  if (s)
    for (const ParsedFile::AudienceList& other : file.audienceLists)
      if (other.audience && other.key == written.key && other.audience->scopeIn(s))
        return written.audience = other.audience;
  auto made = std::make_unique<Audience>();
  made->listIn = &file;
  made->list = list;
  made->name = written.shown;
  made->named.resize(written.names.size());
  made->found.resize(written.names.size());
  written.audience = made.get();
  std::lock_guard lock(audienceMutex);
  listAudiences.push_back(std::move(made));
  return written.audience;
}

auto GlobalScope::Impl::audienceMade(const Decl* d, Scope* s) -> const Audience*
{
  return d && d->audience == AUDIENCE_List && d->audienceList && d->file ? listAudienceMade(*d->file, d->audienceList, s) : audienceOfDecl(d);
}

auto GlobalScope::Impl::noteListedNames() -> void
{
  listedNames.clear();
  listedUsingEnums.clear();
  std::vector<std::pair<const Audience*, Scope*>> scopes;
  for (const auto& [audience, own] : audienceScopes)
    if (audience->listIn)
      scopes.push_back({audience, own});
  // (a file's lists in the order its index made them)
  std::stable_sort(scopes.begin(), scopes.end(), [](const auto& a, const auto& b) { return a.first->listIn->index < b.first->listIn->index; });
  for (const auto& [audience, own] : scopes)
  {
    std::vector<Scope*> namespaces; // (own's, and those around it whose names an inline namespace's are too)
    for (Scope* s = own->parent; s;)
    {
      namespaces.push_back(s);
      Scope* around = s->parent;
      s = around && std::find(around->inlineScopes.begin(), around->inlineScopes.end(), s) != around->inlineScopes.end() ? around : nullptr;
    }
    std::vector<uint32_t> names;
    for (uint32_t i = 0; i < own->shardCount; ++i)
      for (const auto& [symbol, entries] : own->shards[i].map)
        names.push_back(symbol);
    if (own->usingEnumState.load(std::memory_order_acquire) == 2)
      for (Scope* e : own->usingEnumScopes)
        for (uint32_t i = 0; i < e->shardCount; ++i)
          for (const auto& [symbol, entries] : e->shards[i].map)
            names.push_back(symbol);
    else if (!own->usingEnums.empty())
      for (Scope* s : namespaces)
        listedUsingEnums.push_back({s, own});
    for (uint32_t symbol : names)
      for (Scope* s : namespaces)
      {
        std::vector<ListedName>& there = listedNames[symbol];
        if (std::none_of(there.begin(), there.end(), [&](const ListedName& l) { return l.in == s && l.own == own; }))
          there.push_back({s, own});
      }
  }
}

auto GlobalScope::Impl::qualifierScopeOf(Decl* d) -> Scope*
{
  const QualifiedName* name = qualifiedNameOf(d);
  if (!name || name->parts.empty())
    return nullptr;
  if (name->parts.size() == 1)
    return name->global ? &root : nullptr;
  if (Decl* cls = d->kind == NodeKind::FunctionDecl ? owningClassOf(d) : nullptr)
    return cls->ownScope;
  if (auto it = specializationMembers.find(d); it != specializationMembers.end())
    return it->second; // (a specialization's static data member, or one of a class nested in it, which the primary may not have)
  QualifiedName qualifier = *name;
  qualifier.parts.count -= 1;
  const LocalStack ofDefinition(d);
  return lookupQualified(qualifier, lexicalScopeOf(d), &ofDefinition, 0).scope;
}

auto GlobalScope::Impl::declarationAt(const ParsedFile& file, Decl* around, uint32_t at) -> Decl*
{
  Span<Decl*> declared = file.decls;
  if (around && around->kind == NodeKind::NamespaceDecl)
    declared = static_cast<NamespaceDecl*>(around)->decls;
  else if (around && around->kind == NodeKind::ClassDecl)
    declared = static_cast<ClassDecl*>(around)->members;
  else if (around && around->kind == NodeKind::EnumDecl)
    declared = static_cast<EnumDecl*>(around)->members;
  else if (around)
    return around;
  // (the first to end past it: a template's parameters are before its first token, and what the parser adds to a class or an
  // enumeration ends with it)
  Decl* found = nullptr;
  for (Decl* d : declared)
    if (d->endToken > at && (!found || d->endToken < found->endToken))
      found = d;
  if (found && found->kind == NodeKind::FriendDecl && static_cast<FriendDecl*>(found)->decl)
    found = static_cast<FriendDecl*>(found)->decl;
  return found ? found : around;
}

auto GlobalScope::Impl::codePlaceOf(const Decl* code) -> CodePlace
{
  CodePlace out;
  std::vector<NamePart> path; // the innermost first
  const Decl* friendInClass = nullptr; // a friend function defined in a class, and the length of the path at it
  size_t friendLength = 0;
  Scope* in = nullptr; // the namespace the outermost declaration is defined out of
  Decl* d = const_cast<Decl*>(code);
  for (int depth = 0; d && d->kind != NodeKind::NamespaceDecl && depth < 256; ++depth)
  {
    if (d->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(d)->of)
    {
      d = static_cast<TemplateParamDecl*>(d)->of; // (its parent is what the template is declared in)
      continue;
    }
    if (auto guide = guideClasses.find(d); guide != guideClasses.end())
      d = guide->second;
    if (ofLambdaOutside(d) && d->file)
      if (Decl* around = declarationAt(*d->file, d->parent, d->token); around != d->parent)
      {
        d = around;
        continue;
      }
    out.outermost = d;
    const QualifiedName* name = qualifiedNameOf(d);
    if (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::DeductionGuideDecl ||
        (d->kind == NodeKind::ExplicitInstantiationDecl && name))
      path.push_back(name->empty() ? NamePart{} : name->last()); // (none: a lambda's function, an unnamed class)
    in = nullptr;
    if (d->flags & DF_Friend)
    {
      if (d->kind == NodeKind::FunctionDecl && !friendInClass)
        friendInClass = d, friendLength = path.size();
    }
    else if (name && d->kind != NodeKind::UsingNameDecl && (name->parts.size() > 1 || name->global))
    {
      qualifiersLookedUp.push_back(d);
      in = qualifierScopeOf(d);
      qualifiersLookedUp.pop_back();
      if (in && in->kind != ScopeKind::Namespace)
      {
        d = in->owner; // (a member defined out of its class, a class out of the one it is nested in)
        in = nullptr;
        continue;
      }
    }
    d = d->parent;
  }
  if (path.empty())
    return out;
  Scope* ns = in ? in : d && d->ownScope ? d->ownScope : &root;
  Scope* own = audienceHome(out.outermost);
  if (!own && out.outermost->filePrivate)
    own = filePrivateScopeIn(out.outermost->file, ns);
  out.places.push_back({own ? own : ns, std::vector<NamePart>(path.rbegin(), path.rend())});
  if (friendInClass)
  {
    // (the namespace's function too, private to its file where the namespace's declarations of it are)
    uint32_t symbol = functionSymbol(static_cast<const FunctionDecl*>(friendInClass)->name);
    Scope* mine = filePrivateScopeIn(friendInClass->file, ns);
    out.places.push_back({mine && symbol != UINT32_MAX && mine->find(symbol) ? mine : ns, std::vector<NamePart>(path.rend() - friendLength, path.rend())});
  }
  return out;
}

auto GlobalScope::Impl::samePlace(const Audience::Place& a, const Audience::Place& b) -> bool
{
  return a.home == b.home && std::equal(a.path.begin(), a.path.end(), b.path.begin(), b.path.end(), sameNamePart);
}

auto GlobalScope::Impl::placeHolds(const Audience::Place& named, const CodePlace& code) -> bool
{
  // (every destructor is the class's one; a lambda and an unnamed class are nobody that a name names)
  auto same = [](const NamePart& x, const NamePart& y)
  {
    if (x.special == 1 && y.special == 1)
      return true;
    return (x.special || x.symbol != UINT32_MAX) && sameNamePart(x, y);
  };
  return std::any_of(code.places.begin(), code.places.end(), [&](const Audience::Place& at)
                     { return named.home == at.home && named.path.size() <= at.path.size() && std::equal(named.path.begin(), named.path.end(), at.path.begin(), same); });
}

auto GlobalScope::Impl::listHolds(const Audience* a, const CodePlace& code) -> bool
{
  return std::any_of(a->listed.begin(), a->listed.end(), [&](const Audience::Place& listed) { return placeHolds(listed, code); });
}

auto GlobalScope::Impl::listOpenTo(const Audience* a, const CodePlace& code) -> bool
{
  std::vector<const Audience*> asking;
  return listHolds(a, code) || (code.outermost && listWithin(audienceOfDecl(code.outermost), a, asking));
}

auto GlobalScope::Impl::listWithin(const Audience* of, const Audience* a, std::vector<const Audience*>& asking) -> bool
{
  if (!of || !of->listIn || std::find(asking.begin(), asking.end(), of) != asking.end())
    return false;
  if (of == a)
    return true;
  if (!listsResolved)
    resolveAudienceList(const_cast<Audience&>(*of), false);
  asking.push_back(of);
  const bool each = !of->listed.empty() && std::all_of(of->listed.begin(), of->listed.end(), [&](const Audience::Place& p)
  {
    return listHolds(a, CodePlace{nullptr, {p}}) || listWithin(p.home->audience, a, asking);
  });
  asking.pop_back();
  return each;
}

auto GlobalScope::Impl::declaresName(const Decl* d, uint32_t symbol) const -> bool
{
  if (d->kind == NodeKind::UsingAliasDecl)
    return static_cast<const UsingAliasDecl*>(d)->name == symbol;
  if (d->kind == NodeKind::VariableDecl)
    for (Expr* b : static_cast<const VariableDecl*>(d)->structuredBindings)
      if (simpleName(static_cast<NameExpr*>(b)->name) == symbol)
        return true;
  const QualifiedName* name = qualifiedNameOf(d);
  return name && !name->empty() && functionSymbol(*name) == symbol;
}

auto GlobalScope::Impl::mayNameListed(uint32_t symbol, Scope* own, Scope* context, const LocalStack* locals, std::optional<CodePlace>& place) -> bool
{
  const Audience* a = own->audience;
  if (locals && locals->listsOf)
    return sameFile(locals->listsOf, a->listIn);
  const Decl* code = locals ? locals->code : nullptr;
  if (code && std::find(qualifiersLookedUp.begin(), qualifiersLookedUp.end(), code) != qualifiersLookedUp.end())
    return sameFile(code->file, a->listIn); // (`i32 State::run() {...}` beside `private(Belt) struct State {...}`: State's own code)
  bool known = locals && locals->codeKnown;
  if (!known)
    for (Scope* s = context; s && !code; s = s->parent)
      if (s->kind != ScopeKind::Namespace)
        code = s->owner;
  if (!place)
    place = codePlaceOf(code);
  // A declaration names itself, a function that calls itself, a class in its members, and the class or the enumeration it
  // defines for its type (`private(Belt) struct State {...} state;`).
  if (const Decl* self = place->outermost; self && audienceOfDecl(self) == a)
  {
    if (declaresName(self, symbol))
      return true;
    if (const std::vector<Entry>* entries = own->find(symbol); entries && self->kind == NodeKind::VariableDecl)
      for (const Entry& e : *entries)
        if (e.decl && sameFile(e.decl->file, self->file) && e.decl->token >= self->token && e.decl->endToken <= self->endToken)
          return true;
  }
  if (!listsResolved)
    resolveAudienceList(const_cast<Audience&>(*a), false);
  if (listOpenTo(a, *place))
    return true;
  if (!known)
    if (const std::vector<Entry>* entries = own->find(symbol); entries && !entries->empty())
      reportCheckerError(entries->front().decl->file, entries->front().decl->token,
                         "'" + std::string(symbols.name(symbol)) + "' is private to " + a->shown() +
                             ", and the compiler looks it up without knowing whose code names it: an error of the compiler's (design.md 15)");
  return false;
}

auto GlobalScope::Impl::lookupListed(uint32_t symbol, Scope* s, Scope* context, const LocalStack* locals, Lookup& out, int depth) -> bool
{
  if (depth > maxNestedLevels || !mayBeListed(symbol))
    return false;
  bool any = false;
  std::optional<CodePlace> place;
  auto join = [&](const ListedName& l)
  {
    Lookup one;
    if (l.in != s || !mayNameListed(symbol, l.own, context, locals, place) || !lookupInScope(l.own, symbol, one, depth + 1, false))
      return;
    one.foundIn = s;
    out = any ? sameNameTogether(out, one, depth) : one;
    any = true;
  };
  if (auto it = listedNames.find(symbol); it != listedNames.end())
    for (const ListedName& l : it->second)
      join(l);
  for (const ListedName& l : listedUsingEnums)
    if (!l.own->find(symbol))
      join(l);
  return any;
}

auto GlobalScope::Impl::isListedName(uint32_t symbol, const Decl* d) -> bool
{
  auto it = listedNames.find(symbol);
  return it != listedNames.end() && std::any_of(it->second.begin(), it->second.end(), [&](const ListedName& l)
                                                { Lookup one; return lookupInScope(l.own, symbol, one, 0, false) && one.decl == d; });
}

auto GlobalScope::Impl::filesOfCode(const Decl* d, std::vector<const ParsedFile*>& out) -> void
{
  auto add = [&](const ParsedFile* file)
  {
    if (file && std::find(out.begin(), out.end(), file) == out.end())
      out.push_back(file);
  };
  add(d->file);
  if (d->kind == NodeKind::FunctionDecl)
  {
    if (const Decl* cls = owningClassOf(const_cast<Decl*>(d)); cls && cls->ownScope)
      for (const FunctionDecl* f : cls->ownScope->outOfLineMembers)
        if (!f->name.empty() && sameNamePart(f->name.last(), static_cast<const FunctionDecl*>(d)->name.last()))
          add(f->file);
    return;
  }
  if (d->kind != NodeKind::ClassDecl || !d->ownScope)
    return;
  for (const FunctionDecl* f : d->ownScope->outOfLineMembers)
    add(f->file);
  for (Decl* m : membersRead(static_cast<ClassDecl*>(const_cast<Decl*>(d))))
    if (m->kind == NodeKind::ClassDecl)
      filesOfCode(m, out);
    else if (auto it = m->kind == NodeKind::VariableDecl ? variableDefinitions.find(m) : variableDefinitions.end(); it != variableDefinitions.end())
      add(it->second->file);
}

auto GlobalScope::Impl::listClashes(std::vector<std::string>& out, const std::function<bool(Decl*, Decl*)>& clash) -> void
{
  // (whether some code may name what is private to both)
  auto overlap = [&](const Audience& a, const Audience& b)
  {
    std::vector<const Audience*> asking;
    auto open = [&](const Audience& to, const Audience::Place& p) { return listWithin(p.home->audience, &to, asking); };
    for (const Audience::Place& x : a.listed)
      for (const Audience::Place& y : b.listed)
      {
        const bool inner = x.path.size() >= y.path.size();
        if (listHolds(inner ? &b : &a, CodePlace{nullptr, {inner ? x : y}}) || open(b, x) || open(a, y))
          return true;
      }
    return false;
  };
  auto report = [&](uint32_t symbol, const Decl* a, const Decl* b)
  {
    const bool others = b->file->isLibrary || b->file->isImported || (!b->file->library.empty() && b->file->library != a->file->library);
    if (!others && declaredBefore(a, b))
      std::swap(a, b);
    const std::string place = locationOf(b->file, b->token), written = audienceWritten(b);
    out.push_back(locationOf(a->file, a->token) + ": error: '" + std::string(symbols.name(symbol)) + "' is declared " +
                  (audienceWritten(a).empty() ? "without private" : audienceWritten(a)) + " here and " +
                  (b->file->isLibrary    ? "in the standard library (" + place + ")"
                   : b->file->isImported ? "in the imported C headers (" + place + ")"
                   : others              ? "in the library " + b->file->library + " (" + place + ")"
                                         : (written.empty() ? "without private" : written) + " at " + place) +
                  ", and some code sees both, as a list of functions and classes hides no name: rename one of them, or write the same "
                  "private(...) on each declaration of one entity (design.md 15)");
  };
  for (size_t k = 0; k < audienceScopes.size(); ++k)
  {
    const auto& [audience, own] = audienceScopes[k];
    Scope* ns = own->parent;
    if (!audience->listIn || !ns || audience->listed.empty())
      continue;
    // The scopes of the namespace's other names that the list's code sees: the program's, those of the files it is written in
    // and of their packages and libraries, and those of the lists that name some of it too (each two lists once).
    std::vector<Scope*> seen{ns};
    std::vector<const ParsedFile*> files;
    for (const std::vector<Decl*>& named : audience->named)
      for (const Decl* d : named)
        filesOfCode(d, files);
    // (and of what is private to a list whose functions and classes all may name them, this one's names too: listOpenTo)
    for (const auto& [other, theirs] : audienceScopes)
      if (std::vector<const Audience*> asking; listWithin(other, audience, asking))
        for (uint32_t i = 0; i < theirs->shardCount; ++i)
          for (const auto& [symbol, entries] : theirs->shards[i].map)
            for (const Entry& e : entries)
              if (e.decl)
                filesOfCode(e.decl, files);
    auto add = [&](Scope* theirs)
    {
      if (theirs && std::find(seen.begin(), seen.end(), theirs) == seen.end())
        seen.push_back(theirs);
      return false;
    };
    for (const ParsedFile* file : files)
    {
      add(filePrivateScopeIn(file, ns));
      eachAudienceScopeIn(file, ns, add);
    }
    for (size_t j = k + 1; j < audienceScopes.size(); ++j)
      if (const auto& [other, theirs] = audienceScopes[j]; other->listIn && theirs->parent == ns && overlap(*audience, *other))
        add(theirs);
    for (uint32_t i = 0; i < own->shardCount; ++i)
      for (const auto& [symbol, entries] : own->shards[i].map)
        for (Scope* theirs : seen)
          if (const std::vector<Entry>* around = theirs->find(symbol))
            for (const Entry& mine : entries)
              if (auto it = std::find_if(around->begin(), around->end(), [&](const Entry& e) { return mine.decl && e.decl && clash(mine.decl, e.decl); });
                  it != around->end())
                report(symbol, mine.decl, it->decl);
  }
}

auto GlobalScope::Impl::resolveAudienceLists() -> void
{
  std::stable_sort(listFiles.begin(), listFiles.end(), [](const ParsedFile* a, const ParsedFile* b) { return a->index < b->index; });
  for (ParsedFile* file : listFiles)
    for (size_t i = 0; i < file->audienceLists.size(); ++i)
      if (const Audience* a = file->audienceLists[i].audience; a && a->list == i + 1)
        resolveAudienceList(const_cast<Audience&>(*a), true);
  listsResolved = true;
}

auto GlobalScope::Impl::resolveAudienceList(Audience& a, bool report) -> void
{
  if (a.lookingUp)
    return; // (a list that names what is private to itself: asked while its names are looked up)
  a.lookingUp = true;
  for (size_t i = 0; i < a.found.size(); ++i)
    if (!a.found[i])
      a.found[i] = resolveListedName(a, i, report);
  a.lookingUp = false;
}

auto GlobalScope::Impl::resolveListedName(Audience& a, size_t number, bool report) -> bool
{
  const ParsedFile& file = *a.listIn;
  const ParsedFile::AudienceList& list = file.audienceLists[a.list - 1];
  const ParsedFile::AudienceList::Name& n = list.names[number];
  auto refuse = [&](const std::string& why)
  {
    if (report && list.in && list.in->kind == NodeKind::ClassDecl)
      a.wrong.push_back({number, why});
    else if (report)
      reportCheckerError(&file, n.token, refusedInList(n, why));
    return false;
  };
  // Looked up from where the list is written: the file's view of the namespace or of the global scope, the scope of the class
  // a label is in.
  Scope* from = !list.in ? file.privateScope : list.in->kind == NodeKind::NamespaceDecl ? static_cast<NamespaceDecl*>(list.in)->view : list.in->ownScope;
  if (!from)
    return refuse("which is not declared");
  LocalStack code = list.in && list.in->kind != NodeKind::NamespaceDecl ? LocalStack(list.in) : LocalStack(&file);
  code.listsOf = &file;
  TokenScope tokenScope(file.tokens, file.text);
  const NamePart& last = n.name.last();
  const uint32_t symbol = functionSymbol(n.name); // (none: a destructor's name)
  std::vector<Decl*> found;
  auto add = [&](const Lookup& l)
  {
    if (l.overloads)
      for (const Entry& e : *l.overloads)
        found.push_back(e.decl);
    else if (l.decl)
      found.push_back(l.decl);
  };
  Scope* in = n.name.global ? &root : nullptr;
  if (n.name.parts.size() > 1)
  {
    QualifiedName qualifier = n.name;
    qualifier.parts.count -= 1;
    Lookup l = lookupQualified(qualifier, from, &code, 0);
    if (l.absent)
      return true; // (a false `when`'s, design.md 19: nobody in this configuration)
    if (l.ambiguousWith)
      return refuse("whose qualifier is ambiguous");
    if (!l.scope)
      return refuse("which is not declared");
    in = l.scope;
  }
  if (in && in->kind != ScopeKind::Namespace)
  {
    // A member of a class or an enumeration, declared there: every overload of the name.
    const std::string className(in->owner ? accessName(in->owner) : std::string());
    auto* cls = in->owner && in->owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(in->owner) : nullptr;
    const bool constructor = cls && !last.special && !cls->name.empty() && last.symbol == cls->name.last().symbol;
    if (constructor || last.special == 1)
    {
      for (Decl* m : cls ? membersRead(cls) : Span<Decl*>{})
        if (m->flags & (constructor ? DF_Constructor : DF_Destructor))
          found.push_back(m);
      if (found.empty())
        return refuse("and " + className + " declares no " + (constructor ? "constructor" : "destructor"));
    }
    else if (const std::vector<Entry>* entries = symbol != UINT32_MAX ? in->find(symbol) : nullptr)
      for (const Entry& e : *entries)
        found.push_back(e.decl);
    if (found.empty())
    {
      Lookup base;
      if (symbol != UINT32_MAX && lookupMember(in, symbol, base, 0) && base.decl && base.foundIn && base.foundIn != in && base.foundIn->owner)
        return refuse("which " + className + " has from its base: write '" + accessName(base.foundIn->owner) + "::" + namePartText(last) + "'");
      if (base.absent)
        return true;
      return refuse("which is not declared");
    }
  }
  else
  {
    Lookup l;
    if (symbol != UINT32_MAX)
    {
      if (in)
        lookupInScopeOrPrivate(in, from, symbol, l, 0, &code);
      else
        l = lookupUnqualified(symbol, from, &code, 0);
    }
    if (!l.decl)
    {
      if (l.absent)
        return true;
      std::string hidden = symbol != UINT32_MAX ? hiddenBy(symbol, &file, in ? in : from, in) : std::string();
      return refuse(hidden.empty() ? "which is not declared" : "which is private to " + hidden);
    }
    if (l.ambiguousWith)
      return refuse("which is ambiguous: " + locationOf(l.decl->file, l.decl->token) + " and " + locationOf(l.ambiguousWith->file, l.ambiguousWith->token));
    add(l);
    // (functions private to the file, its package or its library: the wider ones of the name beside them, as a call there has
    // them, privateBesideGlobals)
    if (Scope* own = l.foundIn; own && (own->privateTo || own->audience) && own->parent)
    {
      bool functions = std::all_of(found.begin(), found.end(), [](const Decl* d) { return d->kind == NodeKind::FunctionDecl; });
      auto join = [&](Scope* wider)
      {
        const std::vector<Entry>* entries = functions && wider != own ? wider->find(symbol) : nullptr;
        if (entries && std::all_of(entries->begin(), entries->end(), [](const Entry& e) { return e.decl->kind == NodeKind::FunctionDecl; }))
          for (const Entry& e : *entries)
            found.push_back(e.decl);
        return false;
      };
      eachAudienceScopeIn(&file, own->parent, join);
      join(own->parent);
    }
  }
  std::vector<Decl*> entities;
  for (size_t i = 0; i < found.size() && found.size() < 65536; ++i)
  {
    Decl* d = found[i];
    if (d->kind == NodeKind::UsingNameDecl && !static_cast<UsingNameDecl*>(d)->isEnum) // (what it names)
    {
      if (Lookup target = usingTarget(static_cast<UsingNameDecl*>(d), 0); target.decl && target.decl != d)
        add(target);
      else
        return refuse("which is not declared");
    }
    else if (d->kind == NodeKind::FunctionDecl || d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
      entities.push_back(d);
    else if (d->kind == NodeKind::UsingAliasDecl || (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)))
      return refuse("an alias: write the class it stands for");
    else
      return refuse("which is no function and no class");
  }
  for (Decl* d : entities)
    for (const Audience::Place& place : codePlaceOf(d).places)
      if (std::none_of(a.listed.begin(), a.listed.end(), [&](const Audience::Place& p) { return samePlace(p, place); }))
        a.listed.push_back(place);
  a.named[number] = std::move(entities);
  return true;
}
