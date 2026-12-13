// cppinput: a macro's name and its parenthesized arguments that two arguments of another macro put in side by side
// (Blender's `#define _VA_NARGS_GLUE(x, y) x y`, through which ELEM(v, ...) calls _VA_ELEM3 or _VA_ELEM4 by its number of
// arguments) are a call of that macro as C rescans them, also where an argument's macro names another macro (GHOST's
// `ELEM(dropType, dndTypePlainText, dndTypeOctetStream)`, `#define dndTypePlainText dnd_types_[dndTypePlainTextID]`):
// the call was left `_VA_ELEM3 (...)`, a name not declared.
#define _VA_NARGS_GLUE(x, y) x y
#define _VA_NARGS_RETURN_COUNT(_1_, _2_, _3_, _4_, _5_, count, ...) count
#define _VA_NARGS_EXPAND(args) _VA_NARGS_RETURN_COUNT args
#define _VA_NARGS_OVERLOAD_MACRO2(name, count) name##count
#define _VA_NARGS_OVERLOAD_MACRO1(name, count) _VA_NARGS_OVERLOAD_MACRO2(name, count)
#define _VA_NARGS_OVERLOAD_MACRO(name, count) _VA_NARGS_OVERLOAD_MACRO1(name, count)
#define VA_NARGS_COUNT(...) _VA_NARGS_EXPAND((__VA_ARGS__, 5, 4, 3, 2, 1, 0))
#define VA_NARGS_CALL_OVERLOAD(name, ...) _VA_NARGS_GLUE(_VA_NARGS_OVERLOAD_MACRO(name, VA_NARGS_COUNT(__VA_ARGS__)), (__VA_ARGS__))

#define _VA_ELEM2(v, a) ((v) == (a))
#define _VA_ELEM3(v, a, b) (_VA_ELEM2(v, a) || _VA_ELEM2(v, b))
#define _VA_ELEM4(v, a, b, c) (_VA_ELEM3(v, a, b) || _VA_ELEM2(v, c))
#define ELEM(...) VA_NARGS_CALL_OVERLOAD(_VA_ELEM, __VA_ARGS__)

int types[4] = {1, 2, 3, 4};
#define FIRST_ID 0
#define SECOND_ID 1
#define FIRST_TYPE types[FIRST_ID]
#define SECOND_TYPE types[SECOND_ID]

int pick(int type)
{
	if (ELEM(type, FIRST_TYPE, SECOND_TYPE))
		return 1;
	if (ELEM(type, 7, 8, 9))
		return 2;
	return 0;
}

int main()
{
	return pick(2) == 1 && pick(8) == 2 && pick(5) == 0 ? 0 : 1;
}
