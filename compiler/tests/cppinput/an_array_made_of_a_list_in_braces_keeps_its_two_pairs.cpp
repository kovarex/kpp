// cppinput: `std::array<int, 2>({{a, b}})`, whose list already has the array's braces and those of its elements (Lyra's
// fTetWild, Simplification.cpp: `sm_queue.push(ElementInQueue(std::array<int, 2>({{e[1], e[0]}}), weight));`): it loses
// its parentheses alone, where a third pair of braces would be the first element's
#include <array>
#include <vector>

struct ElementInQueue
{
  std::array<int, 2> v_ids;
  double weight;
  ElementInQueue(const std::array<int, 2>& ids, double w) : v_ids(ids), weight(w) {}
};

struct Pair
{
  int first;
  int second;
};

int main()
{
  int e[2] = {3, 4};
  std::vector<ElementInQueue> queue;
  queue.push_back(ElementInQueue(std::array<int, 2>({{e[1], e[0]}}), 1.5));
  auto pairs = std::array<Pair, 2>({{{1, 2}, {5, 6}}});
  auto one = std::array<Pair, 1>({{7, 8}});
  auto listed = std::array<int, 2>({e[0], e[1]});
  auto single = std::array<int, 1>({{9}});
  const std::array<int, 2>& ids = queue[0].v_ids;
  return ids[0] == 4 && ids[1] == 3 && pairs[0].second == 2 && pairs[1].first == 5 && one[0].first == 7 && one[0].second == 8 &&
             listed[1] == 4 && single[0] == 9
           ? 0
           : 1;
}
