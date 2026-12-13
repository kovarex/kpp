// cppinput: in a lambda's body MSVC's __FUNCTION__ and __func__ are its own texts for the lambda's call operator, which
// the conversion does not know: an error. It wrote the qualified name of the function around the lambda
// ("blender::name"), silently.
namespace blender {

const char *name()
{
	auto inner = []() { return __FUNCTION__; };
	return inner();
}

}

int main()
{
	return blender::name()[0] != 0 ? 0 : 1;
}
