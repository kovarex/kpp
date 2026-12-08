#include "lib.h"

int main()
{
    lib::Numbers numbers;
    return numbers.at(1) == 2 && numbers.at(5) == -1 ? 0 : 1;
}
