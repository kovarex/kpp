/* A struct tag that a function of the library names too, written renamed (`struct guard_struct`, as
   c_tag_and_variable_of_one_name), in the body of a macro written out at its uses: curl's sigpipe.h has `struct
   sigpipe_ignore { ... };`, `#define SIGPIPE_VARIABLE(x) struct sigpipe_ignore x` and `static void sigpipe_ignore(struct
   Curl_easy *data, struct sigpipe_ignore *ig)`, and easy.c, multi.c and conncache.c call `SIGPIPE_VARIABLE(pipe_st);`
   then `sigpipe_ignore(data, &pipe_st);`. The rename went to the tokens of the file, not to the macro's body written at
   a use, so the variable's type was `struct sigpipe_ignore`, which no struct is, and the call an error ("a pointer
   (sigpipe_ignore*) does not convert to sigpipe_ignore_struct*", 5 in curl). An argument's tag is renamed once. */
struct guard
{
  int depth;
};

#define GUARD_VARIABLE(x) struct guard x
#define GUARD_OF(type, x) type x

static void guard(struct guard *g, int depth)
{
  g->depth = depth;
}

int main(void)
{
  GUARD_VARIABLE(outer);
  GUARD_OF(struct guard, inner);
  guard(&outer, 2);
  guard(&inner, 3);
  return outer.depth == 2 && inner.depth == 3 ? 0 : 1;
}
