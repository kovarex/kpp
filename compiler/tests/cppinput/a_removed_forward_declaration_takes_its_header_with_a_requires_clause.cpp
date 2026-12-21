// cppinput: a forward declaration the conversion removes takes its template header with a requires clause, whatever the
// clause ends in: Unreal's UE_REQUIRES(...) closes the header with `> requires (...) && BoolIdentityConcept<true` and the
// `>` after the macro, on a line of its own, closes the concept's arguments. The headers of WeakFieldPtr.h's and
// PointerVariants.h's forward declared operator== stayed, and the class after them took them as its own ("TWeakFieldPtr
// takes 7 template arguments, 1 given").

namespace ue {
template <bool B>
concept BoolIdentity = B;

template <typename T>
class WeakPtr;

template <
	typename L,
	typename R
	> requires (!!(requires { ((L*)nullptr == (R*)nullptr); })) && ue::BoolIdentity<true
>
bool operator==(const WeakPtr<L>& a, const WeakPtr<R>& b);

template <typename L, typename R
	> requires (!!(requires { ((L*)nullptr == (const R*)nullptr); })) && ue::BoolIdentity<true
	>
bool operator==(const WeakPtr<L>& a, const R* b);

template <typename L>
	requires requires (L* p) { p == p; } || ue::BoolIdentity<false>
int count(const WeakPtr<L>& a);

template <typename T>
class WeakPtr {
public:
	explicit WeakPtr(T* p) : pointer(p) {}
	T* get() const { return pointer; }
private:
	T* pointer;
};

template <
	typename L,
	typename R
	> requires (!!(requires { ((L*)nullptr == (R*)nullptr); })) && ue::BoolIdentity<true
>
bool operator==(const WeakPtr<L>& a, const WeakPtr<R>& b) { return a.get() == b.get(); }

template <typename L, typename R
	> requires (!!(requires { ((L*)nullptr == (const R*)nullptr); })) && ue::BoolIdentity<true
	>
bool operator==(const WeakPtr<L>& a, const R* b) { return a.get() == b; }

template <typename L>
	requires requires (L* p) { p == p; } || ue::BoolIdentity<false>
int count(const WeakPtr<L>& a) { return a.get() ? 1 : 0; }
} // namespace ue

int main() {
	int x = 1, y = 2;
	ue::WeakPtr<int> a(&x), b(&y);
	const int* p = &x;
	return a == a && a == p && !(a == b) && count(a) == 1 ? 0 : 1;
}
