/* An `if` or an `else` whose statement is an empty one, which kpp takes for a slip (`if (x);` is an error): written `{}`,
   the same nothing, also after a condition over several lines (the line before the `;` no `if`). curl's http.c has
   `if(` and a condition over three lines, a comment and `;`, then `else { ... }`, and a chain of `else if(...) ;` over
   lines leaving out the custom headers it sends itself; its hostcheck.c a sanity check's `if` over two lines. */
static int count_kept(const char *const *headers, int n)
{
  int kept = 0, i;
  for (i = 0; i < n; i++)
  {
    const char *h = headers[i];
    if (h[0] == 'H' &&
        /* sent already */
        h[1] == 'o')
      ;
    else if (h[0] == 'C' &&
             h[1] == 'o')
      /* sent later */;
    else if (h[0] == 'A')
      ;
    else
      kept++;
  }
  return kept;
}

static int checked(const char *pattern, const char *host)
{
  int result = 0;
  if (!pattern || !*pattern ||
      !host || !*host) /* sanity check */
    ;
  else
    result = 1;
  if (result)
    result++;
  else
    ;
  return result;
}

int main(void)
{
  static const char *const headers[] = {"Host: a", "Content-Type: b", "Accept: c", "X: d", "Hx: e"};
  if (count_kept(headers, 5) != 2)
    return 1;
  if (checked("", "h") != 0 || checked("a", "") != 0 || checked("a", "h") != 2)
    return 2;
  return 0;
}
