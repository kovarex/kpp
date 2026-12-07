# HashMap<K, V, Hasher, KeyEqual>, HashSet<T, Hasher, KeyEqual>, HashMultiMap<K, V, Hasher, KeyEqual>, HashMultiSet<T, Hasher, KeyEqual>

Unordered associative containers with unique keys, found through the hasher and the key equality,
`Hash<K>` (`hashOf(key)`) and `EqualTo<K>` (`==`) unless given (see common.md). **HashMap** holds
entries `Pair<K, V>`, **HashSet** values. Iteration visits every entry once, in an unspecified
order that may change with any insertion. **HashMultiMap** and **HashMultiSet** allow equal keys
(their section below).

Every entry lives at a fixed address from insertion until it is erased: inserting other entries,
even when the table grows, does not move it.

**FastHashMap<K, V> and FastHashSet<T>** have the same interface and differ in one rule: entries
are stored in the table itself, so whenever the table grows, all pointers and references to
entries are invalidated too (iterators already are). They are faster and smaller, and never
produced by the converter.

## Invalidation

| operation | iterators | pointers and references to entries |
|---|---|---|
| insert, emplace, try_emplace, operator[] that grows the table | all, except for dereferencing | none |
| the same without growing | none | none |
| erase | the erased entries' | the erased entries' |
| clear, assignment | all | all |
| reserve(n) that grows the table, rehash(n) that changes it | all, except for dereferencing | none (FastHashMap and FastHashSet: all) |

An iterator from before the table grew still reaches its entry (`*it`, `it->second`), as std::unordered_map's do,
whose iterators are its nodes, and as code relies on: `auto [it, created] = memo.try_emplace(key); if (created)
it->second = compute();` where compute inserts more. Moving it (`++it`) or comparing it with a newer one is not
allowed. FastHashMap's and FastHashSet's iterators are all invalidated by growing.

The table grows when an insertion would make `size()` exceed the table's limit for its current
number of buckets; `reserve(n)` makes room for n entries so that inserting up to n entries does
not grow it.

## Complexity

find, contains, count, insert, erase by key, operator[]: O(1) on average with a hash that spreads
the keys, O(n) in the worst case. Iterating over all entries: O(number of buckets + n). Growing:
O(n), amortized O(1) per insert.

## Members (HashMap; HashSet is the same with values for entries, without operator[] and at)

- `HashMap()`; `HashMap(n)`, `HashMap(n, hasher)`, `HashMap(n, hasher, keyEqual)`: empty, with
  room for n entries before the table grows, using copies of the hasher and key equality given;
  `HashMap({{k1, v1}, ...})`; `HashMap(first, last)` (the entries of a range, as insert(first,
  last)); copy and move (the hasher and key equality are copied too). `= {...}` replaces the
  entries with the listed ones, as the list constructor builds them.
- `hash_function()`, `key_eq()`: copies of the hasher and the key equality. Types `key_type`,
  `mapped_type` (HashMap), `value_type`, `hasher`, `key_equal`.
- `size()`, `empty()`, `begin()`, `end()` (forward iterators; `*it` is the entry; its key must not
  be changed).
- `find(key)`: an iterator to the entry, or `end()`. `contains(key)`, `count(key)` (0 or 1).
- `operator[](key)`: the value for key, inserting `Pair(key, V())` first when absent (the value
  value-initialized in its entry).
- `at(key)`: the value; throws OutOfRange when absent.
- `insert(entry)`: inserts when the key is absent; an existing entry is left alone, including its
  value. Returns `Pair<iterator, bool>` (the entry with the key, whether it was inserted).
- `emplace(args...)`, `try_emplace(key, args...)`, `try_emplace(hint, key, args...)`: as for Map. As there, operator[], emplace and
  try_emplace construct the value in its entry and need no copy or move constructor of V. emplace(key,
  value) of a K looks the key up first and builds the entry only when it is new; emplace of other
  arguments builds the whole entry in its node first, and destroys it when its key is there (FastHashMap builds it aside and moves it into its slot, and moves its entries when it grows,
  so there V needs a move constructor all the same). HashSet's emplace is the same.
- `insert_or_assign(key, value)`: inserts, or assigns the value of the existing entry.
- `==`: the same keys, each with an equal value, in any order (common.md). There is no ordering.
- `erase(key)`: returns the number removed (0 or 1); `erase(position)`: returns the next position.
- `insert(hint, entry)`, `emplace_hint(hint, args...)`: as insert and emplace, returning the
  entry's position (the hint is accepted and not needed).
- `insert(first, last)`: inserts copies of the entries of a range, one by one.
- `merge(other)`: moves into this map the entries of other whose keys are not present here; in a
  HashMap/HashSet they move node and all (pointers and references stay valid and now refer into
  this map), in the fast tables they are moved. The rest stay in other.
- `swap(other)`: exchanges the contents in O(1).
- `clear()`, `reserve(n)`.
- `rehash(n)` (std's): rebuilds the table for at least n buckets and at least what the entries need
  at the table's limit; it may shrink the table (`rehash(0)` fits it to the entries). Every entry
  stays; HashMap's and HashSet's keep their addresses, the fast tables' move.
- kpp additions: `insert(key, value)` (inserts when absent, returns whether it did; an existing
  value is kept), `forEach(f)` calling f(key, value) for every entry.

The hash a key's slot and tag come from is the hasher's result, mixed once more unless the hasher
is the library's `Hash<K>` (whose `hashOf` overloads mix already), so a hasher written for C++ that
returns a key's bits nearly unchanged spreads the keys as well as `hashOf` does.

*Differences from C++*: there is no bucket interface (bucket_count, load_factor) beside rehash, no
heterogeneous lookup through a transparent hasher, and no allocator parameter; HashMap's fifth
template parameter is `bool stable` (false is FastHashMap), where C++ has the allocator.

## HashMultiMap<K, V, Hasher, KeyEqual>, HashMultiSet<T, Hasher, KeyEqual>

Unordered containers whose keys may repeat (std::unordered_multimap and std::unordered_multiset):
every insertion inserts. The entries of equal keys are kept together, in the order they were
inserted, so an iteration visits a key's entries one after another, in that order, and they are a
range of it. Every entry lives at a fixed address from insertion until it is erased. Invalidation is
HashMap's (the table above): an insertion that grows the table invalidates iterators except for
dereferencing, and no pointer or reference; erase invalidates only the erased entries'.

Complexity: find, contains, count, equal_range, and inserting or erasing one entry: O(1) on average,
as HashMap's lookups. erase(key): O(1 + the number erased). Iterating over all entries: O(number of
buckets + n).

Members (HashMultiMap; HashMultiSet is the same with values for entries, its iterators const):

- `HashMultiMap()`; `HashMultiMap(n)`, `HashMultiMap(n, hasher)`, `HashMultiMap(n, hasher, keyEqual)`:
  empty, with room for n entries before the table grows; `HashMultiMap({{k1, v1}, ...})` (every listed
  entry); `HashMultiMap(first, last)` (the entries of a range, as insert(first, last)); copy, and move,
  which leaves the source empty. `= {...}` replaces the entries with the listed ones.
- `hash_function()`, `key_eq()`; types `key_type`, `mapped_type` (HashMultiMap), `value_type`, `hasher`,
  `key_equal`.
- `size()`, `empty()`, `begin()`, `end()` (forward iterators; `*it` is the entry; its key must not be
  changed).
- `find(key)`: the first entry of key, or `end()`. `contains(key)`; `count(key)`: the number of entries
  of key.
- `equal_range(key)`: the entries of key, a `Pair` of iterators (both `end()` when there is none).
- `insert(entry)`, `emplace(args...)`: insert after the entries of the same key and return the new
  entry's position; emplace builds the entry in its node, neither copied nor moved. `insert(hint,
  entry)`, `emplace_hint(hint, args...)`: the same (the hint is accepted and not needed).
  `insert(first, last)`, `insert({...})`: each entry, one by one.
- `erase(key)`: removes every entry of key and returns their number; `erase(position)`: removes one and
  returns the position of the next (the next of its key, else the first of the next key);
  `erase(first, last)`: removes the range and returns last.
- `merge(other)`: moves every entry of other into this container, after the entries of the same key,
  node and all (pointers and references stay valid and now refer into this container); other ends up
  empty.
- `==`: the same keys, each with equal entries as often, in any order (common.md).
- `swap(other)`, `clear()`, `reserve(n)`, `rehash(n)`, as HashMap's.

*Differences from C++*: HashMap's (above), and a key's entries keep the order they were inserted in,
which C++ leaves unspecified (libstdc++ visits the newest first).
