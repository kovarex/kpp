// cppinput: a quote or an apostrophe in a comment of a macro's text (which the conversion keeps) opens no literal in the
// scans of that text beside its expansion's (a_quote_in_a_macros_comment_opens_no_literal): the spaces of a function-like
// macro's text, made one each outside its literals, were made one in the string after `/* it's */` ("don't stop"), and a
// macro constant's NULL, written nullptr outside its literals, was written so in the string after `/* the "NULL */`.
#define SPACED(x) /* it's */ "don't  stop" x
#define NULL_TEXT_SIZE /* the "NULL */ sizeof("NULL")

int main()
{
  if (sizeof(SPACED("")) != 12)
    return 1;
  if (NULL_TEXT_SIZE != 5)
    return 2;
  return 0;
}
