struct Thing
{
  int sides = 9;
};

int otherSides()
{
  return Thing().sides;
}
