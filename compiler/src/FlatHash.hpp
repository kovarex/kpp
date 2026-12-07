#pragma once
// Open-addressing hash tables for the compiler's busiest tables (FlatMap, FlatSet): the entries in one vector in the
// order they were added, and an index of buckets (a fingerprint, the distance from the home bucket, the entry's place)
// probed linearly, Robin Hood style. std::unordered_map allocates a node per entry, chains a bucket's nodes, and
// hashes every key again when it grows (NameHash over names of hundreds of bytes): 13.6% of codegen's CPU in the
// game's debug build went to its tables.
// Unlike std's: an insertion may move every entry (no reference, pointer or iterator to one, nor a string_view of its
// key, outlives the next insertion), and an erasure moves the last entry into the erased one's place. A map's key is
// not const through an iterator: never change or move it. Iteration follows the entries: the order they were added
// in, while nothing is erased.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

template<typename Key, typename Mapped, typename Hash, typename Equal>
class FlatTable
{
public:
  static constexpr bool isMap = !std::is_void_v<Mapped>;
  using key_type = Key;
  using value_type = std::conditional_t<isMap, std::pair<Key, std::conditional_t<isMap, Mapped, char>>, Key>;
  using iterator = value_type*;
  using const_iterator = const value_type*;
  using size_type = size_t;

  FlatTable() = default;
  FlatTable(std::initializer_list<value_type> values)
  {
    for (const value_type& v : values)
      this->insert(v);
  }
  template<typename It>
  FlatTable(It first, It last)
  {
    this->insert(first, last);
  }

  iterator begin() { return this->entries.data(); }
  iterator end() { return this->entries.data() + this->entries.size(); }
  const_iterator begin() const { return this->entries.data(); }
  const_iterator end() const { return this->entries.data() + this->entries.size(); }
  size_t size() const { return this->entries.size(); }
  bool empty() const { return this->entries.empty(); }

  void clear()
  {
    this->entries.clear();
    this->hashes.clear();
    std::fill(this->buckets.begin(), this->buckets.end(), Bucket{});
  }

  void reserve(size_t count)
  {
    this->entries.reserve(count);
    this->hashes.reserve(count);
    if (count > this->capacity())
      this->rehash(count);
  }

  template<typename K>
  iterator find(const K& key)
  {
    size_t at = this->locate(key, this->hashOf(key));
    return at == npos ? this->end() : this->begin() + this->buckets[at].entry;
  }
  template<typename K>
  const_iterator find(const K& key) const { return const_cast<FlatTable*>(this)->find(key); }
  template<typename K>
  size_t count(const K& key) const { return this->locate(key, this->hashOf(key)) == npos ? 0 : 1; }
  template<typename K>
  bool contains(const K& key) const { return this->count(key) != 0; }

  std::pair<iterator, bool> insert(const value_type& value) { return this->place(keyOf(value), [&] { return value; }); }
  std::pair<iterator, bool> insert(value_type&& value)
  {
    const Key& key = keyOf(value);
    return this->place(key, [&] { return std::move(value); });
  }
  template<typename It>
  void insert(It first, It last)
  {
    for (; first != last; ++first)
      this->insert(value_type(*first));
  }

  template<typename... Args>
  std::pair<iterator, bool> emplace(Args&&... args)
  {
    value_type value(std::forward<Args>(args)...);
    return this->insert(std::move(value));
  }

  template<typename K, typename... Args>
    requires isMap
  std::pair<iterator, bool> try_emplace(K&& key, Args&&... args)
  {
    return this->place(key, [&] {
      return value_type(std::piecewise_construct, std::forward_as_tuple(std::forward<K>(key)), std::forward_as_tuple(std::forward<Args>(args)...));
    });
  }

  template<typename K>
    requires isMap
  auto& operator[](K&& key) { return this->try_emplace(std::forward<K>(key)).first->second; }

  template<typename K>
    requires isMap
  auto& at(const K& key)
  {
    iterator it = this->find(key);
    if (it == this->end())
      throw std::out_of_range("FlatTable::at: no such key");
    return it->second;
  }
  template<typename K>
    requires isMap
  const auto& at(const K& key) const
  {
    return const_cast<FlatTable*>(this)->at(key);
  }

  template<typename K>
    requires(!std::is_convertible_v<const K&, const_iterator>)
  size_t erase(const K& key)
  {
    size_t at = this->locate(key, this->hashOf(key));
    if (at == npos)
      return 0;
    this->eraseBucket(at);
    return 1;
  }
  // The entry after the erased one's place: the entry moved there (the last one), or end.
  iterator erase(const_iterator it)
  {
    size_t index = size_t(it - this->begin());
    this->eraseBucket(this->bucketOfEntry(index));
    return this->begin() + index;
  }

  // Erases the entries pred holds for (std::erase_if's); the number erased.
  template<typename Pred>
  friend size_t erase_if(FlatTable& table, Pred pred)
  {
    size_t erased = 0;
    for (iterator it = table.begin(); it != table.end();)
      if (pred(*it))
      {
        it = table.erase(it);
        ++erased;
      }
      else
        ++it;
    return erased;
  }

  void swap(FlatTable& other) noexcept
  {
    this->entries.swap(other.entries);
    this->hashes.swap(other.hashes);
    this->buckets.swap(other.buckets);
    std::swap(this->shift, other.shift);
  }

private:
  // distance: 0 empty, else 1 + how far the bucket is from its entry's home bucket; fingerprint: 8 bits of the hash.
  struct Bucket
  {
    uint32_t distanceAndFingerprint = 0;
    uint32_t entry = 0;
  };
  static constexpr uint32_t oneStep = 1u << 8;
  static constexpr size_t npos = size_t(-1);

  static const Key& keyOf(const value_type& value)
  {
    if constexpr (isMap)
      return value.first;
    else
      return value;
  }

  // The hash mixed (a pointer's std::hash is the pointer itself, its low bits always zero): the home bucket is its top
  // bits, the fingerprint bits 32 to 39 (apart from those in a table of up to 2^24 buckets).
  template<typename K>
  uint64_t hashOf(const K& key) const
  {
    uint64_t h = uint64_t(Hash()(key));
    return h * 0x9E3779B97F4A7C15ull;
  }
  static uint32_t firstStep(uint64_t h) { return oneStep | uint32_t((h >> 32) & 0xFF); }
  size_t home(uint64_t h) const { return size_t(h >> this->shift); }
  size_t next(size_t at) const { return at + 1 == this->buckets.size() ? 0 : at + 1; }
  size_t capacity() const { return this->buckets.size() - this->buckets.size() / 8; } // (filled to 7/8 at most)

  template<typename K>
  size_t locate(const K& key, uint64_t h) const
  {
    if (this->entries.empty())
      return npos;
    uint32_t want = firstStep(h);
    for (size_t at = this->home(h);; at = this->next(at), want += oneStep)
    {
      const Bucket& b = this->buckets[at];
      if (b.distanceAndFingerprint == want && Equal()(keyOf(this->entries[b.entry]), key))
        return at;
      if (b.distanceAndFingerprint < want)
        return npos;
    }
  }

  template<typename K, typename Make>
  std::pair<iterator, bool> place(const K& key, Make make)
  {
    uint64_t h = this->hashOf(key);
    if (size_t at = this->locate(key, h); at != npos)
      return {this->begin() + this->buckets[at].entry, false};
    if (this->entries.size() + 1 > this->capacity())
      this->rehash(this->entries.size() + 1);
    this->entries.push_back(make());
    this->hashes.push_back(h);
    this->placeBucket(Bucket{firstStep(h), uint32_t(this->entries.size() - 1)}, this->home(h));
    return {this->end() - 1, true};
  }

  // Robin Hood: the bucket takes the first place whose bucket is nearer its home than this one is to its own, which
  // moves on in its turn.
  void placeBucket(Bucket bucket, size_t at)
  {
    while (this->buckets[at].distanceAndFingerprint >= bucket.distanceAndFingerprint)
    {
      bucket.distanceAndFingerprint += oneStep;
      at = this->next(at);
    }
    while (bucket.distanceAndFingerprint != 0)
    {
      std::swap(bucket, this->buckets[at]);
      bucket.distanceAndFingerprint += bucket.distanceAndFingerprint ? oneStep : 0;
      at = this->next(at);
    }
  }

  void rehash(size_t count)
  {
    size_t size = 16;
    while (size - size / 8 < count)
      size *= 2;
    this->buckets.assign(size, Bucket{});
    this->shift = 64;
    for (size_t s = size; s > 1; s >>= 1)
      --this->shift;
    for (size_t i = 0; i < this->entries.size(); ++i)
      this->placeBucket(Bucket{firstStep(this->hashes[i]), uint32_t(i)}, this->home(this->hashes[i]));
  }

  size_t bucketOfEntry(size_t index) const
  {
    for (size_t at = this->home(this->hashes[index]);; at = this->next(at))
      if (this->buckets[at].distanceAndFingerprint && this->buckets[at].entry == index)
        return at;
  }

  // Backward shift: the buckets after the erased one move one place nearer their home, until one is at home or
  // empty; then the last entry takes the erased one's place.
  void eraseBucket(size_t at)
  {
    size_t index = this->buckets[at].entry;
    for (size_t following = this->next(at); this->buckets[following].distanceAndFingerprint >= 2 * oneStep; following = this->next(following))
    {
      this->buckets[at] = this->buckets[following];
      this->buckets[at].distanceAndFingerprint -= oneStep;
      at = following;
    }
    this->buckets[at] = Bucket{};
    size_t last = this->entries.size() - 1;
    if (index != last)
    {
      this->buckets[this->bucketOfEntry(last)].entry = uint32_t(index);
      this->entries[index] = std::move(this->entries[last]);
      this->hashes[index] = this->hashes[last];
    }
    this->entries.pop_back();
    this->hashes.pop_back();
  }

  std::vector<value_type> entries;
  std::vector<uint64_t> hashes; // each entry's, mixed (hashOf), for growing without hashing a key again
  std::vector<Bucket> buckets;
  int shift = 64;
};

template<typename Key, typename Mapped, typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
using FlatMap = FlatTable<Key, Mapped, Hash, Equal>;
template<typename Key, typename Hash = std::hash<Key>, typename Equal = std::equal_to<Key>>
using FlatSet = FlatTable<Key, void, Hash, Equal>;
