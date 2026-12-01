/* Its declaration once, as a guard holds it (zstd.h's ZSTD_H_235446), but for its last line, which C reads at each
   #include. internal.h #defines api_is_error after its #include of this file, which pool.c includes before pool.h:
   C reads api_is_error here as the function's name in every file, as pool.h's #include of it reads nothing more. */
#ifndef API_H_MAIN
#define API_H_MAIN
int api_is_error(int code);
#endif
int api_version(void);
