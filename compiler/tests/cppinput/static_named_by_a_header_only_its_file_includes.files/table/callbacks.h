/* A table of the callbacks its one includer defines after including it, declared here as OpenTTD's settings table
 * declares them, and a function of the static variable and the anonymous namespace's function it defines before. */
struct Callback {
	int32_t base;
	int32_t (*apply)(int32_t value);
};

static int32_t Doubled(int32_t value);
static int32_t Tripled(int32_t value);

static const Callback _callbacks[] = {
	{1, Doubled},
	{2, Tripled},
};

inline int32_t Scaled(int32_t value)
{
	return Offset(value * _scale);
}
