// A call through a qualified or a template name whose argument is `*p` or `&p`, assigned to or subscripted (oneTBB's
// task_dispatcher.h, `task_accessor::isolation(*proxy) = ed.isolation;`): kpp's grammar reads a parenthesised
// declarator there (design.md 22), a local p, so the call is written in parentheses, as C++ reads it. A declaration of
// that form, whose type is a type's name, stays one.
struct task
{
  task* next = nullptr;
  int values[2] = {};
};

struct task_accessor
{
  static task*& next(task& t) { return t.next; }
  static int* values(task& t) { return t.values; }
  static task& self(task& t) { return t; }
};

template <typename T>
T*& first(T& t)
{
  return t.next;
}

task* global = nullptr;

int clear(task* p)
{
  if (p)
  {
    task_accessor::next(*p) = nullptr;
    first<task>(*p) = global;
    task_accessor::values(*p)[1] = 3;
    task_accessor::self(*p).values[0] = 2;
  }
  task_accessor::next(*global) = p;
  ::task (*copy) = p;
  return p->values[1] + copy->values[0];
}

int main()
{
  task t;
  task other;
  t.next = &other;
  global = &other;
  int sum = clear(&t);
  return sum == 5 && t.next == &other && other.next == &t ? 0 : 1;
}
