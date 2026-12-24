// GlobalScope::Impl, lists of functions and classes as audiences (design.md 15, `private(Inserter::update, Belt)`): part of the
// class's body, included in it in GlobalScopeImpl.hpp, its definitions in AudienceLists.cpp.
  // ---------------- lists of functions and classes as audiences ----------------

  std::vector<std::unique_ptr<Audience>> listAudiences; // as the index made them, under audienceMutex
  std::vector<ParsedFile*> listFiles; // the files that write a list, under deferredMutex; in file order from finishIndex on

  // The audience file's list of that number is, made with the first declaration under it in the namespace s: one for the
  // file's blocks of s that write the same list, so that what they declare under it is one set of names. s null: the list of
  // a class's label, which makes nothing hidden.
  const Audience* listAudienceMade(ParsedFile& file, uint16_t list, Scope* s);
  // d's audience (audienceOfDecl) where the index declares d in the namespace s: a list's is made here.
  const Audience* audienceMade(const Decl* d, Scope* s);

  // The names private to a list, for the lookups: each with a namespace whose name it is (the one it is declared in, and
  // those around it that it is a named inline namespace of) and the scope of that list's names there, in file order.
  struct ListedName
  {
    Scope* in;
    Scope* own;
  };
  std::unordered_map<uint32_t, std::vector<ListedName>> listedNames;
  // The lists' scopes with a `using enum` whose enumeration finishIndex has not looked up yet: any name may be one of theirs.
  std::vector<ListedName> listedUsingEnums;
  // Collects them from the index: as finishIndex begins, and again once every `using enum` says which enumerators it names.
  void noteListedNames();
  // Whether symbol may be private to a list, so that a lookup of it asks (lookupListed).
  bool mayBeListed(uint32_t symbol) const
  {
    return !listedUsingEnums.empty() || (!listedNames.empty() && listedNames.find(symbol) != listedNames.end());
  }

  // Where some code is, as a list names functions and classes.
  struct CodePlace
  {
    const Decl* outermost = nullptr; // its outermost declaration, a namespace's
    // Its functions and classes from there down, `Inserter`, `update`, `Helper`: empty where it is in none (a global's
    // initializer). Two for a friend function defined in a class, C++'s: the class's code and the namespace's function.
    std::vector<Audience::Place> places;
  };
  CodePlace codePlaceOf(const Decl* code);
  // The name that d is written with, its qualifier included: null for a declaration that has none of this form.
  static const QualifiedName* qualifiedNameOf(const Decl* d);
  // The declaration of around's (a namespace's, a class's or an enumeration's; null: the file's) that the token at is in, a
  // variable with its initializer, a function with its default arguments: what is written there outside any function has
  // around for its parent. around where there is none.
  static Decl* declarationAt(const ParsedFile& file, Decl* around, uint32_t at);
  // The class, the enumeration or the namespace that d is defined out of, by its name's qualifier (`i32 Manager::run() {...}`);
  // null where it has none, or one that names nothing.
  Scope* qualifierScopeOf(Decl* d);
  static bool samePlace(const Audience::Place& a, const Audience::Place& b);
  // Whether code is of the function or the class at the place named, or of one in it.
  static bool placeHolds(const Audience::Place& named, const CodePlace& code);
  // Whether list a names the function or the class that code is of, or one around it.
  static bool listHolds(const Audience* a, const CodePlace& code);
  // Whether code may name what is private to list a: a holds it, or it is of a declaration private itself to a list, each
  // function and class of which may. Those alone use that declaration, so what it names reaches no other code.
  bool listOpenTo(const Audience* a, const CodePlace& code);
  // Whether each function and class of the list of may name what is private to list a. asking: the lists being asked about,
  // so that two lists which only name what is private to each other open nothing.
  bool listWithin(const Audience* of, const Audience* a, std::vector<const Audience*>& asking);
  // Whether d declares symbol.
  bool declaresName(const Decl* d, uint32_t symbol) const;
  // Whether the code that asks for symbol, a name in the scope own of a list's names, may name it: the code locals tell
  // (LocalStack::code; where they do not know it, that of the class around context), whose place is kept in place.
  bool mayNameListed(uint32_t symbol, Scope* own, Scope* context, const LocalStack* locals, std::optional<CodePlace>& place);
  // The declarations of symbol in the namespace s that are private to lists which the code asking is of: they hide nothing
  // and nothing hides them, so that a lookup joins them to what it finds at s (sameNameTogether). False: none.
  bool lookupListed(uint32_t symbol, Scope* s, Scope* context, const LocalStack* locals, Lookup& out, int depth);
  // Whether d is what a list's names have as symbol: a declaration private to it, or an enumerator of its `using enum`.
  bool isListedName(uint32_t symbol, const Decl* d);

  // Looks up the names of every list, once every class and function is indexed (by finishIndex): one that names no function
  // and no class is an error. From then on the lists are only read.
  void resolveAudienceLists();
  bool listsResolved = false;
  // Those of a's list it has not found yet: also before, by a lookup of finishIndex's that asks for a name private to it.
  void resolveAudienceList(Audience& a, bool report);
  // Adds the functions and classes that a name of a's list names, its number there from 0. False: it names none, an error where
  // report (a class's label's of the class's walk: Audience::wrong).
  bool resolveListedName(Audience& a, size_t number, bool report);
  static std::string refusedInList(const ParsedFile::AudienceList::Name& n, const std::string& why)
  {
    return "private's list of functions and classes names '" + n.text + "', " + why + " (design.md 15)";
  }

  // Two declarations of one name in one namespace whose audiences overlap, one of them a list: a list hides no name and
  // nothing hides its names, so that some code sees both. An error in out for each two that clash says are one entity, or two
  // that cannot share a name.
  void listClashes(std::vector<std::string>& out, const std::function<bool(Decl*, Decl*)>& clash);
  // The files the code of d is written in, a function's or a class's a list names: its declaration's, and those of the
  // definitions of a class's members out of it.
  void filesOfCode(const Decl* d, std::vector<const ParsedFile*>& out);
