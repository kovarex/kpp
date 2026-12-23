extern const char* kppNames[];
extern int kppCount;
extern int kppBlock[2];
int kppTwice(int x);

int checkFromC(void)
{
  kppCount += 1;
  kppBlock[1] += 5;
  return (kppNames[1][0] == 's' && !kppNames[2]) * 1000 + kppCount * 100 + 40 + kppTwice(kppBlock[0]);
}
