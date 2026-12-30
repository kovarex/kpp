// An if, an else or a loop without braces whose statement is an #if group that differs by configuration: the merge of the
// configurations' conversions chooses it in braces, as its choice is several statements, of which the if would have the
// first alone.
int total = 0;

void add(int n) { total += n; }

void inAnIf(int n)
{
  if (n > 0)
#ifdef DEBUG
    add(1);
#else
    add(n > 0 ? 1 : 0);
#endif
  else
#ifdef DEBUG
    add(2);
#else
    add(1 + 1);
#endif
}

void inALoop(int n)
{
  for (int i = 0; i < n; ++i)
#ifdef DEBUG
    add(10);
#else
    add(5 + 5);
#endif
}

int main()
{
  inAnIf(0);
  if (total != 2)
    return 1;
  inAnIf(1);
  if (total != 3)
    return 2;
  inALoop(0);
  if (total != 3)
    return 3;
  inALoop(2);
  return total == 23 ? 0 : 4;
}
