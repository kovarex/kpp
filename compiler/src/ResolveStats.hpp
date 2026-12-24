#pragma once
// Included by resolver.hpp, where it was.

// A hash map that allocates nothing while it is empty. A compile server keeps the statistics of each
// instance's walk, hundreds of thousands of them, and nearly all of their maps are empty.
template<typename K, typename V>
class LazyMap
{
public:
  using Map = std::unordered_map<K, V>;

  LazyMap() = default;
  LazyMap(const LazyMap& o) : map(o.empty() ? nullptr : std::make_unique<Map>(*o.map)) {}
  LazyMap(LazyMap&&) = default;
  LazyMap& operator=(const LazyMap& o)
  {
    if (this != &o)
      map = o.empty() ? nullptr : std::make_unique<Map>(*o.map);
    return *this;
  }
  LazyMap& operator=(LazyMap&&) = default;

  V& operator[](const K& key) { return made()[key]; }
  template<typename... Args>
  auto emplace(Args&&... args) { return made().emplace(std::forward<Args>(args)...); }
  bool empty() const { return !map || map->empty(); }
  size_t size() const { return map ? map->size() : 0; }
  // Without a map, iterators made of nothing, which are equal ([forward.iterators] 2): a check after an edit goes over the maps
  // of every instance, and a loop over an empty one must cost no more than the test of its pointer.
  typename Map::iterator begin() { return map ? map->begin() : typename Map::iterator(); }
  typename Map::iterator end() { return map ? map->end() : typename Map::iterator(); }
  typename Map::const_iterator begin() const { return map ? map->cbegin() : typename Map::const_iterator(); }
  typename Map::const_iterator end() const { return map ? map->cend() : typename Map::const_iterator(); }

private:
  Map& made()
  {
    if (!map)
      map = std::make_unique<Map>();
    return *map;
  }

  std::unique_ptr<Map> map;
};

struct ResolveStats
{
  struct Where { const ParsedFile* file = nullptr; uint32_t token = 0; };
  struct WhySite { const ParsedFile* file; uint32_t token; uint32_t count; };

  void add(const ResolveStats& o);

  // Type names (in declarations, casts, template arguments...).
  uint64_t typesResolved = 0, typesDependent = 0, typesUnresolved = 0, typesBuiltinByName = 0;
  // Identifiers in expressions.
  uint64_t namesLocal = 0, namesMember = 0, namesGlobal = 0, namesDependent = 0, namesUnresolved = 0;
  uint64_t qualifiedUnresolvedStd = 0; // std:: and other names that are not part of the corpus.
  uint64_t unresolvedMacroLike = 0;    // ALL_CAPS identifiers: almost always macros.
  LazyMap<uint32_t, uint32_t> unresolvedSymbols; // symbol -> count
  LazyMap<uint32_t, Where> unresolvedFirst; // symbol -> first occurrence
  const ParsedFile* file = nullptr; // Whose tokens its places are. Set before the walk, so first occurrences can be reported.

  // Member accesses `a.b` / `a->b` / `this->b`, bound through the type of the object.
  uint64_t membersBound = 0, membersDependent = 0, membersUnknownBase = 0, membersNotFound = 0;
  LazyMap<uint32_t, uint32_t> missingMembers; // symbol -> count (known class, no such member)
  LazyMap<uint32_t, Where> missingMembersFirst;
  LazyMap<uint32_t, uint32_t> unknownBaseMembers; // member name -> count, when the object type is unknown

  // Expressions.
  uint64_t exprsTyped = 0, exprsDependent = 0, exprsUnknown = 0;
  // Why an expression's type is unknown (first cause wins).
  uint64_t unknownName = 0, unknownBase = 0, unknownMember = 0, unknownOverload = 0, unknownDeduction = 0,
           unknownAutoReturn = 0, unknownUnsupported = 0, unknownOperator = 0, unknownAuto = 0;
  uint64_t callsResolved = 0, callsAmbiguousArity = 0;
  // Expressions typed while checking template bodies for an instantiation (also included above).
  uint64_t instExprsTyped = 0, instExprsDependent = 0, instExprsUnknown = 0;

  // --why: where expression types became unknown, keyed by cause << 56 | node kind << 32 | the
  // name or operator symbol of the expression whose typing failed.
  bool collectWhy = false;
  LazyMap<uint64_t, WhySite> why;
};
