// cppinput: an operator!= whose expression calls its base's operator!= where its operator== calls the base's operator==
// (Imath's Euler<T>, a Vec3<T> with an order: `Vec3<T>::operator!=(other) || order() != other.order()` beside
// `Vec3<T>::operator==(other) && order() == other.order()`, member templates of a class template, declared in the class
// over several lines and defined below it) is dropped with its declaration, a != b being !(a == b): the base's != is
// the negation of its == (one that is not, kept, is an error in kpp). The converter kept both for review ("a body of
// another form", "no body here"), an error in kpp.
template <class T>
class Vec3
{
public:
	T x, y, z;
	constexpr Vec3(T a, T b, T c) : x(a), y(b), z(c) {}
	template <class S>
	constexpr bool operator==(const Vec3<S>& v) const { return x == v.x && y == v.y && z == v.z; }
	template <class S>
	constexpr bool operator!=(const Vec3<S>& v) const { return x != v.x || y != v.y || z != v.z; }
};

template <class T>
class Euler : public Vec3<T>
{
public:
	constexpr Euler(T a, T b, T c, int order) : Vec3<T>(a, b, c), _order(order) {}
	constexpr int order() const { return _order; }

	/// Equality
	template <class S>
	constexpr bool
	operator== (const Euler<S>& other) const;

	/// Inequality
	template <class S>
	constexpr bool
	operator!= (const Euler<S>& other) const;

private:
	int _order;
};

template <class T>
template <class S>
constexpr inline bool
Euler<T>::operator== (const Euler<S>& other) const
{
	return Vec3<T>::operator==(other) && order() == other.order();
}

template <class T>
template <class S>
constexpr inline bool
Euler<T>::operator!= (const Euler<S>& other) const
{
	return Vec3<T>::operator!=(other) || order() != other.order();
}

int main()
{
	Euler<float> a(1, 2, 3, 0), b(1, 2, 3, 0), c(1, 2, 3, 1), d(1, 2, 4, 0);
	int failures = 0;
	if (a != b || !(a == b)) ++failures;
	if (!(a != c) || a == c) ++failures;
	if (!(a != d) || a == d) ++failures;
	return failures;
}
