// cppinput: GCC's constructor attribute on a function's forward declaration, before its name or after its parameters, by
// itself or through a macro: the conversion drops the declaration, and the definition takes the attribute, without which
// the function never runs. A definition that has it keeps its own, and a parameter named constructor is no attribute.
#include <cstdio>

#define AT_START __attribute__((constructor))
#define RUNS_AT_START AT_START

static int order = 0;

static void after_its_parameters() __attribute__((constructor));
static void __attribute__((__constructor__, unused)) before_its_name();
AT_START static void by_a_macro();
void by_a_macro_of_a_macro() RUNS_AT_START;
[[gnu::constructor]] void in_brackets();
static void on_both() __attribute__((constructor));
static int only_called(int constructor);

namespace registry
{
void in_a_namespace() __attribute__((constructor));

void in_a_namespace() { printf("in_a_namespace %d\n", ++order); }
}

static void after_its_parameters() { printf("after_its_parameters %d\n", ++order); }
static void before_its_name() { printf("before_its_name %d\n", ++order); }
static void by_a_macro() { printf("by_a_macro %d\n", ++order); }
void by_a_macro_of_a_macro() { printf("by_a_macro_of_a_macro %d\n", ++order); }
void in_brackets() { printf("in_brackets %d\n", ++order); }
static __attribute__((constructor)) void on_both() { printf("on_both %d\n", ++order); }
static AT_START void on_the_definition() { printf("on_the_definition %d\n", ++order); }
static int only_called(int constructor) { return constructor * 2; }

int main()
{
  printf("main %d %d\n", order, only_called(4));
  return 0;
}
