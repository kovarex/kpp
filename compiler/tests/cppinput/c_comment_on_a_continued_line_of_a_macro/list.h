/* A block comment on a continued line of a #define, its own lines ending with the body's backslashes (OpenSSL's
   list.h, whose DEFINE_LIST_OF_IMPL opens a comment on a line of its own, "let's be optimistic about size_t overflow
   here" on the next): C splices the lines before it removes comments, so the comment is the directive's and the
   body goes on after it. The converter took the line the comment opens on for code of its own, not the directive's,
   and kept the comment's line ends: the macro's body ended at the comment, so that the function a use defines was cut
   after its `return 1;`, never closed, and the rest of the file read inside its body. */
#define DEFINE_STEP(name)                            \
    static int name##_step(int x)                    \
    {                                                \
        if (x == 0)                                  \
            return 1;                                \
        /*                                           \
         * let's be optimistic: it can not overflow. \
         */                                          \
        x += 2;                                      \
        return x;                                    \
    }                                                \
    struct name##_step_st
