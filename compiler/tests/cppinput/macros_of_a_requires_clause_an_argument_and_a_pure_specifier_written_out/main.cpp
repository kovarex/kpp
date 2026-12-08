#include "lib.h"

class Counter : public lib::Source
{
  public:
    int next() override { return ++count; }

  private:
    int count = 0;
};

int main()
{
    Counter counter;
    lib::Source& source = counter;
    source.next();
    return lib::sum(source.next(), 1 LIB_TRACE_ARG(0)) == 3 ? 0 : 1;
}
