namespace app
{
enum Fill { FULL = 100, HALF = 200 };
struct Header
{
  int height = 1000;
};
int weight(int value) { return value * 1000; }
int screen() { return weight(2) + Header().height + HALF; }
}
