// cppinput: whether a class has such a member, asked through an alias template (`using InfoOf = Helper<Data (*)(), &T::info>`:
// a parameter's type, a result, a default template argument, a partial specialization's argument, a requirement) and of a
// member that is private: a type that does not form, or a name that may not be used there, is a substitution failure
// ([temp.deduct] 8), beside an overload that takes anything
#include <type_traits>
#include <utility>
struct Data { int id = 1; };
struct Yes
{
  static Data info() { return Data(); }
  int field = 1;
  typedef int Id;
  int size() const { return 1; }
  static constexpr int count = 2;
};
struct Wrong
{
  static int info() { return 3; }
  char field = 2;
  typedef char Id;
  char size() const { return 1; }
  static constexpr int count = -2;
};
struct None { };
struct Ask;
class Secret
{
  static Data info() { return Data(); }
  int field = 1;
  typedef int Id;
  int size() const { return 1; }
  static constexpr int count = 2;
  friend struct Ask;
public:
  int all() const { return info().id + field + size() + count + Id(1); }
};
template<typename T, T> struct Helper { typedef void Type; };
template<int N> struct Size { typedef void Type; };

template<typename T> using InfoOf = Helper<Data (*)(), &T::info>;
template<typename T> using SizeOf = decltype(std::declval<const T&>().size());
template<typename T> using FieldSize = Size<sizeof(T::field)>;
template<typename T> using PointerToInfo = InfoOf<T>*;
template<typename T> using Counted = char (*)[T::count];
template<typename T> using IdOf = typename T::Id;
template<typename T> using IfInt = std::enable_if_t<sizeof(T::field) == 4, int>;

struct Beside { char many[2]; };
// through an alias template, in a parameter's type
template<typename T> char info(InfoOf<T>*);
template<typename T> Beside info(...);
template<typename T> char size(SizeOf<T>*);
template<typename T> Beside size(...);
template<typename T> char field(FieldSize<T>*);
template<typename T> Beside field(...);
template<typename T> char pointer(PointerToInfo<T>);
template<typename T> Beside pointer(...);
template<typename T> char counted(Counted<T>);
template<typename T> Beside counted(...);
template<typename T> char id(IdOf<T>*);
template<typename T> Beside id(...);
template<typename T> char dropped(std::void_t<FieldSize<T>>*);
template<typename T> Beside dropped(...);
// in the result, in a default template argument, in a constant parameter's type
template<typename T> InfoOf<T>* result(int);
template<typename T> Beside result(...);
template<typename T, typename = InfoOf<T>> char defaulted(int);
template<typename T> Beside defaulted(...);
template<typename T, IfInt<T> = 0> char constant(int);
template<typename T> Beside constant(...);
// in a partial specialization, in a requirement, as the argument of a template template parameter
template<typename T, typename = void> struct InfoClass { static constexpr bool value = false; };
template<typename T> struct InfoClass<T, std::void_t<InfoOf<T>>> { static constexpr bool value = true; };
template<typename T, typename = void> constexpr bool infoVariable = false;
template<typename T> constexpr bool infoVariable<T, std::void_t<InfoOf<T>>> = true;
template<typename T> concept HasInfo = requires { typename InfoOf<T>; };
template<typename, template<typename> class Op, typename T> struct Detector { static constexpr bool value = false; };
template<template<typename> class Op, typename T> struct Detector<std::void_t<Op<T>>, Op, T> { static constexpr bool value = true; };
// written out, for the private member
template<typename T> char directInfo(Helper<Data (*)(), &T::info>*);
template<typename T> Beside directInfo(...);
template<typename T> char directId(typename T::Id*);
template<typename T> Beside directId(...);
template<typename T> char directField(Size<sizeof(T::field)>*);
template<typename T> Beside directField(...);
template<typename T, typename = decltype(T::info())> char call(int);
template<typename T> Beside call(...);
template<typename T, Data (*)() = &T::info> char address(int);
template<typename T> Beside address(...);
template<typename T, typename = void> struct CallClass { static constexpr bool value = false; };
template<typename T> struct CallClass<T, std::void_t<decltype(T::info())>> { static constexpr bool value = true; };
template<typename T, typename = void> struct IdClass { static constexpr bool value = false; };
template<typename T> struct IdClass<T, std::void_t<typename T::Id>> { static constexpr bool value = true; };
// a friend of the class may name them
struct Ask
{
  template<typename T> static char info(Helper<Data (*)(), &T::info>*);
  template<typename T> static Beside info(...);
  template<typename T> static char id(typename T::Id*);
  template<typename T> static Beside id(...);
};

template<typename T> int through()
{
  int answers = 0;
  for (bool one : {sizeof(info<T>(nullptr)) == 1, sizeof(size<T>(nullptr)) == 1, sizeof(field<T>(nullptr)) == 1, sizeof(pointer<T>(nullptr)) == 1,
                   sizeof(counted<T>(nullptr)) == 1, sizeof(id<T>(nullptr)) == 1, sizeof(dropped<T>(nullptr)) == 1,
                   !std::is_same_v<decltype(result<T>(0)), Beside>, sizeof(defaulted<T>(0)) == 1, sizeof(constant<T>(0)) == 1, InfoClass<T>::value,
                   infoVariable<T>, HasInfo<T>, Detector<void, InfoOf, T>::value, Detector<void, SizeOf, T>::value})
    answers = answers * 2 + one;
  return answers;
}

template<typename T> int direct()
{
  int answers = 0;
  for (bool one : {sizeof(directInfo<T>(nullptr)) == 1, sizeof(directId<T>(nullptr)) == 1, sizeof(directField<T>(nullptr)) == 1, sizeof(call<T>(0)) == 1,
                   sizeof(address<T>(0)) == 1, CallClass<T>::value, IdClass<T>::value})
    answers = answers * 2 + one;
  return answers;
}

int main()
{
  if (through<Yes>() != 32767 || through<None>() != 0 || through<Secret>() != 0)
    return 1;
  if (through<Wrong>() != 13057)
    return 2;
  if (direct<Yes>() != 127 || direct<None>() != 0 || direct<Secret>() != 0 || direct<Wrong>() != 59)
    return 3;
  if (sizeof(Ask::info<Secret>(nullptr)) != 1 || sizeof(Ask::id<Secret>(nullptr)) != 1)
    return 4;
  return Secret().all() == 6 ? 0 : 5;
}
