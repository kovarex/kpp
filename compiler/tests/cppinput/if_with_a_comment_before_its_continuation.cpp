// cppinput: an #if whose condition goes on after a comment and a line continuation is read whole, the
// comment a space, as C's preprocessor reads it (curl's openssl.c: `#if (OPENSSL_VERSION_NUMBER >= 0x0090700fL)
// && /* 0.9.7 or later */ \`, the rest of the condition on the next line). The converter cut the condition at the
// comment, `... &&`, and stopped with an exception at the missing operand. A comment between two operands is a
// space too, and a line comment runs on over a continuation, as the lines are joined before comments go. C's
// conditional operator and character constants are read as C reads them.
#define VERSION_NUMBER 0x10101000L
#define FIRST_LETTER 'L'

#if (VERSION_NUMBER >= 0x0090700fL) && /* 0.9.7 or later */ \
  !defined(NO_ENGINE) && !defined(NO_CONSOLE)
int engine = 1;
#else
int engine = 0;
#endif

#if (VERSION_NUMBER >= 0x10100000L) && /* 1.1.0 or later */ \
    !(defined(OTHER_VERSION_NUMBER) && \
      OTHER_VERSION_NUMBER < 0x20700000L)
int extensions = 1;
#else
int extensions = 0;
#endif

#if VERSION_NUMBER /* the number */ > 0x20000000L
int future = 1;
#else
int future = 0;
#endif

#if VERSION_NUMBER >= 0x10100000L // a line comment that a continuation carries on \
  && 0
int lineComment = 1;
#else
int lineComment = 0;
#endif

#if VERSION_NUMBER >= 0x10000000L ? FIRST_LETTER == 'L' : 0
int conditional = 1;
#else
int conditional = 0;
#endif

#if '\n' == 10 && '\x41' == 'A' && '\101' == 65 && '\'' == 39 && '\\' == 92
int characters = 1;
#else
int characters = 0;
#endif

int main()
{
  return engine == 1 && extensions == 1 && future == 0 && lineComment == 1 && conditional == 1 && characters == 1 ? 0 : 1;
}
