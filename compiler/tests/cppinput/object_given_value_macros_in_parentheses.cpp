// cppinput: a namespace-scope object given in parentheses only macros whose body is a value (Unreal's
// `template<> const FVector2f FVector2f::Unit45Deg(UE_INV_SQRT_2, UE_INV_SQRT_2);`, UE_INV_SQRT_2 a
// `(0.707...f)`): C++ preprocesses it into an object, and the conversion makes the macros constants, where kpp
// reads `T f(a)` at namespace scope as a function ("'UE_INV_SQRT_2' is a variable, not a type"); it is
// written as an object. A macro naming a type stays a parameter's type.
#define INV_SQRT_2 (0.70710678118654752440084436210485f)
#define HALF 0.5f
#define COUNT 3
#define NUMBER int

template <typename T>
struct Vec2
{
    T x, y;
    Vec2(T inX, T inY) : x(inX), y(inY) {}
    static const Vec2<T> unit45;
};

struct Grid
{
    int columns, rows;
    Grid(int c, int r) : columns(c), rows(r) {}
};

template<> const Vec2<float> Vec2<float>::unit45(INV_SQRT_2, INV_SQRT_2);
const Vec2<double> half(HALF, HALF);
const Grid grid(COUNT, COUNT);
int twice(NUMBER);

int twice(int value)
{
    return value * 2;
}

int main()
{
    return Vec2<float>::unit45.x > 0.7f && half.y == 0.5 && grid.rows == 3 && twice(2) == 4 ? 0 : 1;
}
