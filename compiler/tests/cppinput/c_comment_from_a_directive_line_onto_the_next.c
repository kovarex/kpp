/* A block comment that starts on a directive's line and closes on a later line (curl.h's `#ifndef CURL_NO_OLDIES`,
   its comment "define this to test if your app builds with all the obsolete stuff removed!" closed on the next line):
   C removes comments before it reads directives, so the directive goes on to the end of the line the comment closes
   on, what stands after the comment there included, and the comment's other lines are no code. The converter blanked
   only the directive's first line for the parse, which left the comment's last line as code, and it read a #define's
   value and an #if's condition no further than their first line: an #if testing such a value, or with such a
   condition, chose its branch otherwise than C. */
#ifndef NO_OLDIES /* define this to test if your program builds with all
                     the obsolete names removed! */
#define OLD_LIMIT 3
#endif /* NO_OLDIES */

#define SUM 1 /* a value whose comment goes on
                 to the next line */ + 2

#if SUM == 3 /* a condition whose comment goes on
                to the next line */ && OLD_LIMIT == 3
#define CHECKED 1
#else
#define CHECKED 0
#endif

#if OLD_LIMIT == 3 /* the same, the condition false only with its last part
                      read */ && SUM == 4
#define WRONG 1
#else
#define WRONG 0
#endif

int main(void)
{
  if (OLD_LIMIT != 3)
    return 1;
  if (SUM != 3)
    return 2;
  if (!CHECKED)
    return 3;
  if (WRONG)
    return 4;
  return 0;
}
