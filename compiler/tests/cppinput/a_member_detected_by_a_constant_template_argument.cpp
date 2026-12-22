// cppinput: a class asks whether another has a static function `info` of one type by `Helper<Data (*)(), &T::info>*`, a parameter's type that does not form otherwise ([temp.deduct] 8), beside an overload that takes anything, as Unreal's GENERATE_MEMBER_FUNCTION_CHECK does: until 2026-12-22 the answer was yes of every class
struct Data { int id = 1; };
struct ByRef { static const Data& info() { static Data d; return d; } };
struct ByValue { static Data info() { return Data(); } };
struct Other { static int info() { return 3; } };
struct None { };
struct Member { Data info() { return Data(); } };
struct Variable { static int info; };
struct Overloaded { static Data info() { return Data(); } static Data info(int) { return Data(); } };
struct WithArgument { static Data info(int) { return Data(); } };

#define DECLARES(Name, Result, Arguments) \
  template <typename U> class Declares_##Name \
  { \
    template <typename T, T> struct Helper; \
    template <typename T> static unsigned char check(Helper<Result (*) Arguments, &T::Name>*); \
    template <typename T> static unsigned short check(...); \
  public: \
    static constexpr bool value = sizeof(check<U>(nullptr)) == sizeof(unsigned char); \
  };
DECLARES(info, Data, ())

// two overloads that each take one type of function
template <typename U> class Either
{
  template <typename T, T> struct Helper;
  template <typename T> static unsigned char check(Helper<const Data& (*)(), &T::info>*);
  template <typename T> static unsigned char check(Helper<Data (*)(), &T::info>*);
  template <typename T> static unsigned short check(...);
public:
  static constexpr bool value = sizeof(check<U>(nullptr)) == sizeof(unsigned char);
};

template <typename U> class DeclaresMember
{
  template <typename T, T> struct Helper;
  template <typename T> static unsigned char check(Helper<Data (T::*)(), &T::info>*);
  template <typename T> static unsigned short check(...);
public:
  static constexpr bool value = sizeof(check<U>(nullptr)) == sizeof(unsigned char);
};

template <typename T> int describe()
{
  if constexpr (Declares_info<T>::value)
    return T::info().id;
  else
    return -1;
}

int main()
{
  if (!Declares_info<ByValue>::value || !Declares_info<Overloaded>::value)
    return 1;
  if (Declares_info<ByRef>::value || Declares_info<Other>::value || Declares_info<None>::value || Declares_info<Member>::value ||
      Declares_info<Variable>::value || Declares_info<WithArgument>::value)
    return 2;
  if (!Either<ByRef>::value || !Either<ByValue>::value || Either<Other>::value || Either<None>::value)
    return 3;
  if (!DeclaresMember<Member>::value || DeclaresMember<ByValue>::value || DeclaresMember<None>::value || DeclaresMember<Overloaded>::value)
    return 4;
  return describe<ByValue>() == 1 && describe<Other>() == -1 && describe<None>() == -1 ? 0 : 5;
}
