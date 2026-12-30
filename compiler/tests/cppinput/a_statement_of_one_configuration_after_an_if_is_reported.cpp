// The statement of an if without braces that one configuration alone has: the other's if has the statement after the group,
// which no choice at the group says, so the merge of the configurations' conversions reports it. So is a switch's body, and
// so is a macro of several statements, whose first alone is the if's.
#ifdef DEBUG
#define ADD_BOTH() total += 1; total += 2
#else
#define ADD_BOTH() total += 3; total += 4
#endif

int total = 0;

void add(int n)
{
  if (n > 0)
#ifdef DEBUG
    total += 1;
#endif
  total += n;
}

void addKind(int n)
{
  switch (n)
#ifdef DEBUG
  {
    case 1: total += 1; break;
    default: break;
  }
#else
  {
    case 1: total += 2; break;
    default: break;
  }
#endif
}

void addBoth(int n)
{
  if (n > 0)
    ADD_BOTH();
}

int main() { return total; }
