// cppinput: MSVC's __FUNCTION__ in a class template's member names the instance's arguments (`S<int>::name`), and its
// __func__ and __FUNCTION__ in an operator function spell the operator its own way: texts the conversion does not know,
// errors. It wrote "S::name", and "Box::operator#13", its own key for the operator, silently.
template<typename T>
struct S
{
	const char *name() const { return __FUNCTION__; }
};

struct Box
{
	int v = 0;
	bool operator==(const Box &other) const { return __func__[0] != 0 && v == other.v; }
};

int main()
{
	S<int> s;
	Box a, b;
	return s.name()[0] != 0 && a == b ? 0 : 1;
}
