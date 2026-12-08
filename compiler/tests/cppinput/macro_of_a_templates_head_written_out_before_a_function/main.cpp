#include "lib.h"

int main()
{
    lib::Array<int, 3> array;
    return lib::size(array) == 3 ? 0 : 1;
}
