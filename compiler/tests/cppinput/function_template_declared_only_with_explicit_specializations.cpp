// cppinput: a function template only declared, which its explicit specializations define (Unreal's UnrealNames.cpp,
// `template<ENameCase Sensitivity> FNameHash HashName(FNameStringView Name);`), keeps its declaration: it is the template
// they specialize. It went as a forward declaration, and the specializations were functions of no template.
enum class ECase { Ignore, Sensitive };

struct FHash
{
  unsigned Shard;
  unsigned Slot;
};

// Declared only: the explicit specializations below define it for each value.
template<ECase Sensitivity>
FHash HashName(int Name);

template<>
FHash HashName<ECase::Ignore>(int Name)
{
  return FHash{unsigned(Name), 1};
}

template<>
FHash HashName<ECase::Sensitive>(int Name)
{
  return FHash{unsigned(Name) * 2, 3};
}

template<ECase Sensitivity>
struct FValue
{
  FValue(int InName) : Hash(HashName<Sensitivity>(InName)) {}

  FHash Hash;
};

int main()
{
  FValue<ECase::Ignore> A(5);
  FValue<ECase::Sensitive> B(5);
  return A.Hash.Shard == 5 && B.Hash.Shard == 10 && B.Hash.Slot == 3 ? 0 : 1;
}
