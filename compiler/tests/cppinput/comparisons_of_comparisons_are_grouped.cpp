// cppinput: a comparison of a comparison, `p != nullptr != wanted`, is written with the parentheses that kpp asks for, as C++ groups it
struct Key
{
	int value = 0;
	const int* at = nullptr;
	bool found(bool wanted) const { return at != nullptr != wanted; }
	int size() const { return value; }
};
#define IS_SET(p) ((p) != nullptr)
template <typename T>
bool ordered(T a, T b, bool wanted)
{
	return a < b == wanted == true;
}
template <typename T>
constexpr int sizeOf = sizeof(T);
template <typename T>
bool within(int n, int most, bool wanted)
{
	return 1 + sizeOf<T> * n < most == wanted == true;
}
template <typename T>
int scaled(int n)
{
	return 1 + sizeOf<T> * n;
}
template <int Low, int High>
struct Range
{
	static const bool empty = Low == High == true;
};
int main()
{
	int bad = 0;
	int one = 1;
	const Key key{1, &one};
	const Key none;
	bool wanted = true;
	if (key.found(true) || !key.found(false) || !none.found(true))
		bad += 1;
	if (key.at != nullptr != wanted)
		bad += 2;
	bool chained = none.at == nullptr == wanted == false;
	if (chained)
		bad += 4;
	if ((none.at == nullptr) == wanted == false || wanted == (none.at != nullptr) == wanted)
		bad += 8;
	if (IS_SET(key.at) != wanted != false || key.size() == none.size() == wanted)
		bad += 16;
	if (!ordered(1, 2, true) || ordered(2, 1, true) || !ordered(2, 1, false))
		bad += 32;
	if (one < 2 == wanted == false || Range<1, 2>::empty || !Range<2, 2>::empty)
		bad += 64;
	if (!within<int>(2, 10, true) || within<int>(2, 9, true) || !within<int>(2, 9, false) || scaled<int>(2) != 9)
		bad += 128;
	return bad;
}
