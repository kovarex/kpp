/* A goto that jumps forward past a local's initialization into its scope, to the cleanup at the function's end:
   SDL3's portal dialog, `if (!signal_id) goto incorrect_type; ... SignalCallback *data = SDL_malloc(...); ...
   incorrect_type: ...`. C allows it, the local holding no value at the label; C++ makes it ill-formed ([stmt.dcl] 3),
   as kpp does ("the goto to cleanup skips the initialization of a variable in scope at the label"). */
#include <stdlib.h>

struct callback
{
  int value;
};

static int run(int fail, int late)
{
  int result = 0;
  if (fail)
    goto cleanup;
  struct callback *data = malloc(sizeof(struct callback));
  if (!data)
    goto cleanup;
  data->value = 5;
  int doubled = data->value * 2;
  if (late)
    goto done;
  result = doubled;
  {
    int inner = 1;
    result += inner;
  }
done:
  free(data);
cleanup:
  return result;
}

static int count(int n)
{
  int steps = 0;
again:
  if (n <= 0)
    goto out;
  int half = n / 2;
  steps++;
  n = half;
  goto again;
out:
  return steps;
}

int main(void)
{
  return run(1, 0) == 0 && run(0, 1) == 0 && run(0, 0) == 11 && count(8) == 4 ? 0 : 1;
}
