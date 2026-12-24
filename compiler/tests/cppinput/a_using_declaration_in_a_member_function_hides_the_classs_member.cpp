// A using-declaration in a member function's body is what a bare call after it names, not the class's member of the name
// ([basic.lookup.unqual]: the innermost scope first): it has no `this->`. OpenImageIO's ImageCacheImpl::heapsize() says
// `using pvt::heapsize;` and adds up `heapsize(m_searchpath)` and others, and its footprint() the same: until 2026-12-22
// those were `this->heapsize(m_searchpath)`, 20 errors of kpp's check, and where the member takes the arguments too, as
// size(int) here, another function's value, silently. After the block of the declaration the member is the name's again,
// and a member that a class's own using-declaration brings from its base keeps its `this->`.
#include <string>
#include <vector>

namespace pvt {
template<class T> size_t heapsize(const T& t) { return sizeof(t); }
template<> inline size_t heapsize<std::string>(const std::string& s) { return s.size(); }
template<class T> size_t heapsize(const std::vector<T>& v) { return v.size() * sizeof(T); }
inline int size(int n) { return 100 * n; }
}

struct Base
{
  int depth(int n) const { return n + 1; }
};

class Cache : Base
{
public:
  using Base::depth;

  size_t heapsize() const;
  int size(int n) const { return n; }
  int both(int n) const
  {
    int inner = 0;
    {
      using pvt::size;
      inner = size(n);
    }
    return inner + size(n) + depth(n);
  }

private:
  std::string path = "textures";
  std::vector<double> tiles = {1, 2, 3};
};

size_t Cache::heapsize() const
{
  using pvt::heapsize;
  auto tail = [&] { return heapsize(tiles); };
  size_t size = heapsize(path);
  return size + tail();
}

int main()
{
  Cache cache;
  return cache.heapsize() == 32 && cache.size(3) == 3 && cache.both(3) == 307 ? 0 : 1;
}
