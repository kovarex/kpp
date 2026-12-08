#include "lib.h"

int main()
{
    Counter counter(41);
    return counter.next() == 42 ? 0 : 1;
}
