struct directory_entry
{
  int steps;
};

int Steps()
{
  directory_entry entry = {3};
  return entry.steps;
}
