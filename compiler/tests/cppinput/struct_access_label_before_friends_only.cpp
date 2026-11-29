// cppinput: a struct whose `private:` only friend declarations follow (Unreal's FDataDrivenPlatformInfo, `private: friend
// struct FDataDrivenPlatformInfoRegistry;`) stays a struct, the label gone: no access applies to a friend, and kpp refuses
// any label but `public:` in a struct
struct Info
{
  int value = 3;

private:
  friend class Registry;
};

class Registry
{
public:
  int read(const Info& info) const { return info.value + extra; }

private:
  int extra = 4;
};

int main()
{
  Info info;
  Registry registry;
  return registry.read(info) == 7 ? 0 : 1;
}
