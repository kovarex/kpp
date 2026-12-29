// cppinput: a parameter whose type is an alias of a name that many classes have an alias of, each of the next one's: whether an argument finds the function is asked once for each alias, not for each path through them, which does not end
#include "run.h"

struct Box
{
    int v;
};

static int weigh(const Box& b, Step3<Step4<End>>::Type by)
{
    return b.v + by;
}

int main()
{
    Box b{4};
    return run(b) == 5 ? 0 : 1;
}
