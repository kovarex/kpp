// A std::variant written in a function's body, of no alias of its own, is the file's anonymous variant, as one of a
// parameter is (Blender's `Vector<std::variant<IndexRange, Span<int64_t>>> segments;`, `for (const
// std::variant<VkImageView, VkBufferView> &view : ...)`, `std::variant<const void *, GVArray>(data_src)`): a local, a
// container's element, a range-for's variable, a construction, in a namespace's function and a class's member
// function, its alternatives named from the global namespace, and one of the alternatives of a parameter's variant
// that union. A block's own alias of a variant keeps its own union. A union that only another file's function bodies
// name (settings.cpp's) is the type of nothing this file reads: a std::get on a member's variant that the converter
// cannot tell the variant of (an `auto` iterator's, as Blender's context.cc's on bContextStoreEntry::value) is still on
// the member's union alone.
#include <cstdio>
#include <string>
#include <variant>
#include <vector>

#include "pointer.h"

int setting_id(bool use_pointer);

struct Entry {
  int key = 0;
  std::variant<Pointer, std::string, long> value;
};

static const Pointer *find_pointer(const std::vector<Entry> &entries, int key)
{
  for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry) {
    if (entry->key == key && std::holds_alternative<Pointer>(entry->value)) {
      return &std::get<Pointer>(entry->value);
    }
  }
  return nullptr;
}

namespace geo {
struct Range {
  int start = 0;
  int size = 0;
};
struct Span {
  const int *data = nullptr;
  int size = 0;
};
}  // namespace geo

static int total(const std::variant<int, float> &value)
{
  return std::holds_alternative<int>(value) ? std::get<int>(value) : int(std::get<float>(value));
}

namespace geo {
static int sum_segments(const int *values)
{
  std::vector<std::variant<Range, Span>> segments;
  segments.push_back(Range{2, 3});
  segments.push_back(Span{values, 2});
  int sum = 0;
  for (const std::variant<Range, Span> &segment : segments) {
    if (const Range *range = std::get_if<Range>(&segment)) {
      sum += range->start * 10 + range->size;
    }
    else {
      const Span &span = std::get<Span>(segment);
      for (int i = 0; i < span.size; i++) {
        sum += span.data[i];
      }
    }
  }
  return sum;
}
}  // namespace geo

namespace shapes {
class Picker {
 public:
  int pick(bool wide) const
  {
    std::variant<geo::Range, long> choice = 4L;
    if (wide) {
      choice = geo::Range{6, 1};
    }
    if (std::holds_alternative<long>(choice)) {
      return int(std::get<long>(choice));
    }
    return std::get<geo::Range>(choice).start;
  }
};
}  // namespace shapes

static int with_alias(bool flag)
{
  using Choice = std::variant<int, bool>;
  Choice choice = flag;
  return std::holds_alternative<bool>(choice) ? 100 : std::get<int>(choice);
}

int main()
{
  std::variant<int, float> local = 2.5f;
  const int values[2] = {4, 5};
  auto pointer = std::variant<const int *, double>(&values[0]);
  shapes::Picker picker;
  printf("%d %d %d %d %d %d %d\n",
         total(local),
         total(7),
         geo::sum_segments(values),
         *std::get<const int *>(pointer),
         picker.pick(false),
         picker.pick(true),
         with_alias(true));
  std::vector<Entry> entries;
  entries.push_back(Entry{1, Pointer{3}});
  entries.push_back(Entry{2, std::string("text")});
  entries.push_back(Entry{1, Pointer{9}});
  printf("%d %d %d %d\n", find_pointer(entries, 1)->id, find_pointer(entries, 2) == nullptr ? 1 : 0, setting_id(true), setting_id(false));
  return 0;
}
