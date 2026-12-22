// cppinput: a struct that is written as a class keeps its base public where the base's name is written anew, a trait of the library's
#include <map>
#include <string>
#include <type_traits>
#include <vector>
template <class T>
struct Value
{
	T storage;
	operator const T&() const { return storage; }
};
template <class T, bool Exclude = false>
struct Const : std::conditional_t<std::is_integral_v<T> || std::is_enum_v<T>, Value<T>, T>
{
	using super = std::conditional_t<std::is_integral_v<T> || std::is_enum_v<T>, Value<T>, T>;
	Const(T t) : super{t} {}
	int read() const { return reads; }
private:
	int reads = 5;
};
struct Named { int name = 7; };
struct Row : std::vector<int>, Named
{
	Row() : std::vector<int>{1, 2} {}
	int sum() const { return hidden; }
private:
	int hidden = 3;
};
template <typename Container, typename Key>
typename Container::mapped_type getOr(const Container& map, const Key& key)
{
	auto it = map.find(key);
	return it == map.end() ? typename Container::mapped_type{} : it->second;
}
int main()
{
	Const<std::map<std::string, int>> c{std::map<std::string, int>{{"a", 3}}};
	Const<int> i{4};
	Row row;
	std::vector<int>& cells = row;
	int bad = 0;
	if (getOr(c, "a") != 3 || getOr(c, "b") != 0 || i != 4 || c.read() != 5)
		bad += 1;
	if (cells.size() != 2 || row.name != 7 || row.sum() != 3)
		bad += 2;
	return bad;
}
