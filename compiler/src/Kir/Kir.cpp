// kir's types, layouts, constants and instructions: what Kir.hpp declares and does not define in place.
#include "Kir.hpp"
#include "KirNames.hpp"

#include "llvm/Support/MathExtras.h"
#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace kir
{
  // Arena.

  void Arena::grow(size_t atLeast)
  {
    size_t size = blocks.empty() ? size_t(256) << 10 : std::min(blocks.back().second * 2, size_t(16) << 20);
    size = std::max(size, atLeast);
    char* block = static_cast<char*>(malloc(size));
    if (!block)
      throw std::bad_alloc();
    blocks.emplace_back(block, size);
    cursor = block;
    end = block + size;
    total += size;
  }

  void Arena::release()
  {
    for (auto& [block, size] : blocks)
      free(block);
    blocks.clear();
    cursor = end = nullptr;
    total = 0;
  }

  void Arena::reset()
  {
    if (blocks.empty())
      return;
    for (size_t i = 1; i < blocks.size(); ++i)
      free(blocks[i].first);
    blocks.resize(1);
    cursor = blocks[0].first;
    end = cursor + blocks[0].second;
    total = blocks[0].second;
  }

  // Types.

  bool TypeTable::Key::operator==(const Key& other) const
  {
    if (id != other.id || flag != other.flag || size != other.size || count != other.count)
      return false;
    for (uint32_t i = 0; i < count; ++i)
      if (types[i] != other.types[i])
        return false;
    return true;
  }

  size_t TypeTable::KeyHash::operator()(const Key& key) const
  {
    uint64_t hash = uint64_t(key.id) * 0x9E3779B97F4A7C15ull ^ (key.flag ? 0x5bd1e995 : 0) ^ key.size * 0xff51afd7ed558ccdull;
    for (uint32_t i = 0; i < key.count; ++i)
    {
      hash ^= uint64_t(uintptr_t(key.types[i])) + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
    }
    return size_t(hash ^ (hash >> 29));
  }

  struct TypeTable::Impl
  {
    std::unordered_map<Key, Type*, KeyHash> literals;
    std::unordered_map<std::string_view, StructType*> named;
    std::unordered_map<uint32_t, Type*> wideIntegers;
  };

  TypeTable::TypeTable(Arena& arena) : arena(arena), impl(new Impl)
  {
    voidTy = make(Type::VoidTyID);
    labelTy = make(Type::LabelTyID);
    metadataTy = make(Type::MetadataTyID);
    tokenTy = make(Type::TokenTyID);
    ptrTy = make(Type::PointerTyID);
    halfTy = make(Type::HalfTyID);
    bfloatTy = make(Type::BFloatTyID);
    floatTy = make(Type::FloatTyID);
    doubleTy = make(Type::DoubleTyID);
    fp80Ty = make(Type::X86_FP80TyID);
    fp128Ty = make(Type::FP128TyID);
  }

  TypeTable::~TypeTable() { delete impl; }

  Type* TypeTable::make(Type::TypeID id)
  {
    Type* type = arena.make<Type>();
    type->id = id;
    return type;
  }

  Type* TypeTable::integerType(uint32_t bits)
  {
    if (bits <= 128)
    {
      Type*& slot = smallIntegers[bits];
      if (!slot)
      {
        slot = make(Type::IntegerTyID);
        slot->bits = bits;
      }
      return slot;
    }
    Type*& slot = impl->wideIntegers[bits];
    if (!slot)
    {
      slot = make(Type::IntegerTyID);
      slot->bits = bits;
    }
    return slot;
  }

  Type* TypeTable::unique(const Key& key, Type* (*build)(TypeTable&, const Key&))
  {
    auto found = impl->literals.find(key);
    if (found != impl->literals.end())
      return found->second;
    Type* type = build(*this, key);
    Key kept = key;
    kept.types = type->id == Type::ArrayTyID || type->id == Type::FixedVectorTyID ? &type->element : type->contained;
    impl->literals.emplace(kept, type);
    return type;
  }

  Type* TypeTable::arrayType(Type* element, uint64_t count)
  {
    Key key{Type::ArrayTyID, false, count, &element, 1};
    return unique(key, [](TypeTable& table, const Key& key) {
      Type* type = table.make(Type::ArrayTyID);
      type->elements = key.size;
      type->element = key.types[0];
      return type;
    });
  }

  Type* TypeTable::vectorType(Type* element, uint64_t count)
  {
    Key key{Type::FixedVectorTyID, false, count, &element, 1};
    return unique(key, [](TypeTable& table, const Key& key) {
      Type* type = table.make(Type::FixedVectorTyID);
      type->elements = key.size;
      type->element = key.types[0];
      return type;
    });
  }

  Type* TypeTable::structType(ArrayRef<Type*> elements, bool packed)
  {
    Key key{Type::StructTyID, packed, 0, elements.data(), uint32_t(elements.size())};
    return unique(key, [](TypeTable& table, const Key& key) {
      Type* type = table.make(Type::StructTyID);
      type->packed = key.flag;
      type->count = key.count;
      type->contained = table.arena.array<Type*>(key.count);
      std::copy(key.types, key.types + key.count, type->contained);
      type->offsets = table.arena.array<uint64_t>(key.count);
      return type;
    });
  }

  Type* TypeTable::functionType(Type* result, ArrayRef<Type*> parameters, bool varArg)
  {
    // (the key's types: the result, then the parameters)
    Type* stack[16];
    std::vector<Type*> heap;
    Type** types = stack;
    if (parameters.size() + 1 > 16)
    {
      heap.resize(parameters.size() + 1);
      types = heap.data();
    }
    types[0] = result;
    std::copy(parameters.begin(), parameters.end(), types + 1);
    Key key{Type::FunctionTyID, varArg, 0, types, uint32_t(parameters.size() + 1)};
    return unique(key, [](TypeTable& table, const Key& key) {
      Type* type = table.make(Type::FunctionTyID);
      type->varArg = key.flag;
      type->count = key.count - 1;
      type->contained = table.arena.array<Type*>(key.count);
      std::copy(key.types, key.types + key.count, type->contained);
      return type;
    });
  }

  StructType* TypeTable::namedStruct(std::string_view name)
  {
    StructType*& slot = impl->named[name];
    if (!slot)
    {
      slot = static_cast<StructType*>(make(Type::StructTyID));
      slot->name = arena.copy(name);
      slot->opaque = true;
    }
    return slot;
  }

  void TypeTable::setBody(StructType* type, ArrayRef<Type*> elements, bool packed)
  {
    type->opaque = false;
    type->packed = packed;
    type->count = uint32_t(elements.size());
    type->contained = arena.array<Type*>(elements.size());
    std::copy(elements.begin(), elements.end(), type->contained);
    type->offsets = arena.array<uint64_t>(elements.size());
  }

  std::string Type::text() const
  {
    switch (id)
    {
      case HalfTyID: return "half";
      case BFloatTyID: return "bfloat";
      case FloatTyID: return "float";
      case DoubleTyID: return "double";
      case X86_FP80TyID: return "x86_fp80";
      case FP128TyID: return "fp128";
      case PPC_FP128TyID: return "ppc_fp128";
      case VoidTyID: return "void";
      case LabelTyID: return "label";
      case MetadataTyID: return "metadata";
      case X86_AMXTyID: return "x86_amx";
      case TokenTyID: return "token";
      case IntegerTyID: return "i" + std::to_string(bits);
      case PointerTyID: return "ptr";
      case FunctionTyID:
      {
        std::string text = contained[0]->text() + " (";
        for (uint32_t i = 0; i < count; ++i)
          text += (i ? ", " : "") + contained[i + 1]->text();
        if (varArg)
          text += count ? ", ..." : "...";
        return text + ")";
      }
      case StructTyID:
      {
        if (!name.empty())
          return "%" + std::string(name);
        if (count == 0)
          return packed ? "<{}>" : "{}";
        std::string text = packed ? "<{ " : "{ ";
        for (uint32_t i = 0; i < count; ++i)
          text += (i ? ", " : "") + contained[i]->text();
        return text + (packed ? " }>" : " }");
      }
      case ArrayTyID: return "[" + std::to_string(elements) + " x " + element->text() + "]";
      case FixedVectorTyID: return "<" + std::to_string(elements) + " x " + element->text() + ">";
      default: return "?";
    }
  }

  // Data layout: x86-64 SysV's, as LLVM 19's DataLayout has it for kpp's layout string.

  const char* DataLayout::text() { return "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128"; }

  namespace
  {
    uint8_t log2Of(uint64_t value) { return uint8_t(llvm::Log2_64(value)); }
    uint64_t alignTo(uint64_t value, uint8_t alignLog2) { return (value + (uint64_t(1) << alignLog2) - 1) & ~((uint64_t(1) << alignLog2) - 1); }
  }

  void DataLayout::layOut(Type* type)
  {
    switch (type->id)
    {
      case Type::IntegerTyID:
      {
        // (the alignment of the smallest integer the layout names that is at least as wide, else of the widest: i1 and
        // i8 1, i16 2, i32 4, i64 8, i128 16)
        uint32_t bits = type->bits;
        uint8_t align = bits <= 8 ? 0 : bits <= 16 ? 1 : bits <= 32 ? 2 : bits <= 64 ? 3 : 4;
        type->sizeInBits = bits;
        type->storeSize = (uint64_t(bits) + 7) / 8;
        type->abiAlignLog2 = type->prefAlignLog2 = align;
        type->allocSize = alignTo(type->storeSize, align);
        break;
      }
      case Type::HalfTyID:
      case Type::BFloatTyID:
        type->sizeInBits = 16;
        type->storeSize = type->allocSize = 2;
        type->abiAlignLog2 = type->prefAlignLog2 = 1;
        break;
      case Type::FloatTyID:
        type->sizeInBits = 32;
        type->storeSize = type->allocSize = 4;
        type->abiAlignLog2 = type->prefAlignLog2 = 2;
        break;
      case Type::DoubleTyID:
        type->sizeInBits = 64;
        type->storeSize = type->allocSize = 8;
        type->abiAlignLog2 = type->prefAlignLog2 = 3;
        break;
      case Type::X86_FP80TyID:
        type->sizeInBits = 80;
        type->storeSize = 10;
        type->allocSize = 16;
        type->abiAlignLog2 = type->prefAlignLog2 = 4;
        break;
      case Type::FP128TyID:
      case Type::PPC_FP128TyID:
        type->sizeInBits = 128;
        type->storeSize = type->allocSize = 16;
        type->abiAlignLog2 = type->prefAlignLog2 = 4;
        break;
      case Type::PointerTyID:
        type->sizeInBits = 64;
        type->storeSize = type->allocSize = 8;
        type->abiAlignLog2 = type->prefAlignLog2 = 3;
        break;
      case Type::ArrayTyID:
      {
        Type* element = type->element;
        if (!element->laidOut)
          layOut(element);
        type->allocSize = type->storeSize = element->allocSize * type->elements;
        type->sizeInBits = type->storeSize * 8;
        type->abiAlignLog2 = element->abiAlignLog2;
        type->prefAlignLog2 = element->prefAlignLog2;
        break;
      }
      case Type::FixedVectorTyID:
      {
        Type* element = type->element;
        if (!element->laidOut)
          layOut(element);
        type->sizeInBits = element->sizeInBits * type->elements;
        type->storeSize = (type->sizeInBits + 7) / 8;
        uint8_t align = type->storeSize ? log2Of(llvm::PowerOf2Ceil(type->storeSize)) : 0;
        type->abiAlignLog2 = type->prefAlignLog2 = align;
        type->allocSize = alignTo(type->storeSize, align);
        break;
      }
      case Type::StructTyID:
      {
        uint64_t size = 0;
        uint8_t align = 0;
        for (uint32_t i = 0; i < type->count; ++i)
        {
          Type* element = type->contained[i];
          if (!element->laidOut)
            layOut(element);
          uint8_t elementAlign = type->packed ? 0 : element->abiAlignLog2;
          size = alignTo(size, elementAlign);
          align = std::max(align, elementAlign);
          type->offsets[i] = size;
          size += element->allocSize;
        }
        size = alignTo(size, align);
        type->sizeInBits = size * 8;
        type->storeSize = type->allocSize = size;
        type->abiAlignLog2 = type->packed ? 0 : align;
        type->prefAlignLog2 = std::max<uint8_t>(3, type->packed ? 0 : align);
        break;
      }
      default:
        // (void, label, metadata, token, function: no size)
        break;
    }
    type->laidOut = true;
  }

  const StructLayout* DataLayout::getStructLayout(StructType* type) const
  {
    if (!type->laidOut)
      layOut(type);
    if (!type->structLayout)
    {
      type->structLayout = arena->make<StructLayout>();
      type->structLayout->type = type;
    }
    return type->structLayout;
  }

  unsigned StructLayout::getElementContainingOffset(uint64_t offset) const
  {
    // (the last element whose offset is at most `offset`: LLVM's upper_bound, minus one)
    const uint64_t* begin = type->offsets;
    const uint64_t* end = type->offsets + type->count;
    const uint64_t* at = std::upper_bound(begin, end, offset);
    return unsigned(at - begin) - 1;
  }

  llvm::Align DataLayout::getPreferredAlign(const GlobalVariable* global) const
  {
    llvm::MaybeAlign explicitAlign = global->getAlign();
    if (explicitAlign && global->hasSection())
      return *explicitAlign;
    Type* type = global->getValueType();
    llvm::Align align = getPrefTypeAlign(type);
    if (explicitAlign)
      align = *explicitAlign >= align ? *explicitAlign : std::max(*explicitAlign, getABITypeAlign(type));
    if (global->hasInitializer() && !explicitAlign && align < llvm::Align(16) && laid(type)->sizeInBits > 128)
      align = llvm::Align(16);
    return align;
  }

  int64_t DataLayout::getIndexedOffsetInType(Type* type, ArrayRef<Value*> indices) const
  {
    // (LLVM's gep_type_iterator: the first index steps over `type`, each next one into the type the one before named)
    int64_t result = 0;
    Type* at = type;
    for (size_t i = 0; i < indices.size(); ++i)
    {
      const auto* index = llvm::cast<ConstantInt>(indices[i]);
      if (i == 0)
      {
        if (int64_t n = index->getSExtValue())
          result += n * int64_t(getTypeAllocSize(at).getFixedValue());
        continue;
      }
      if (at->id == Type::StructTyID)
      {
        unsigned field = unsigned(index->getZExtValue());
        result += int64_t(getStructLayout(at)->getElementOffset(field));
        at = at->contained[field];
        continue;
      }
      Type* element = at->element;
      if (int64_t n = index->getSExtValue())
        result += n * int64_t(at->isVectorTy() ? getTypeStoreSize(element).getFixedValue()
                                               : getTypeAllocSize(element).getFixedValue());
      at = element;
    }
    return result;
  }

  // Values.

  llvm::StringRef Value::getName() const
  {
    if (kind <= GlobalVariableVal)
      return static_cast<const GlobalValue*>(this)->getName();
    return llvm::StringRef();
  }

  bool Constant::isNullValue() const
  {
    switch (kind)
    {
      case ConstantIntVal: return static_cast<const ConstantInt*>(this)->isZero();
      case ConstantFPVal:
      {
        const llvm::APFloat& value = static_cast<const ConstantFP*>(this)->value;
        return value.isZero() && !value.isNegative();
      }
      case ConstantPointerNullVal:
      case ConstantAggregateZeroVal:
      case ConstantTokenNoneVal: return true;
      default: return false;
    }
  }

  Constant* Constant::getAggregateElement(unsigned i) const
  {
    switch (kind)
    {
      case ConstantArrayVal:
      case ConstantStructVal:
      case ConstantVectorVal:
      {
        const auto* aggregate = static_cast<const ConstantAggregate*>(this);
        return i < aggregate->operandCount ? aggregate->operandList[i] : nullptr;
      }
      default: return nullptr; // (zeroinitializer, undef and data sequences: the caller's Module makes the element)
    }
  }

  unsigned ConstantAggregateZero::getElementCount() const
  {
    if (type->id == Type::StructTyID)
      return type->count;
    return unsigned(type->elements);
  }

  bool ConstantFP::isExactlyValue(double v) const
  {
    llvm::APFloat other(v);
    bool losesInfo = false;
    other.convert(value.getSemantics(), llvm::APFloat::rmNearestTiesToEven, &losesInfo);
    return value.bitwiseIsEqual(other);
  }

  uint64_t ConstantDataSequential::getElementByteSize() const
  {
    Type* element = type->element;
    if (!element->laidOut)
      DataLayout::layOut(element);
    return element->storeSize;
  }

  uint64_t ConstantDataSequential::getElementAsInteger(unsigned i) const
  {
    uint64_t size = getElementByteSize();
    uint64_t value = 0;
    memcpy(&value, data.data() + i * size, std::min<uint64_t>(size, 8));
    return value;
  }

  double ConstantDataSequential::getElementAsDouble(unsigned i) const
  {
    double value;
    memcpy(&value, data.data() + i * 8, 8);
    return value;
  }

  float ConstantDataSequential::getElementAsFloat(unsigned i) const
  {
    float value;
    memcpy(&value, data.data() + i * 4, 4);
    return value;
  }

  bool ConstantExpr::isCast() const { return getOpcode() >= Instruction::Trunc && getOpcode() <= Instruction::AddrSpaceCast; }

  unsigned Operator::getOpcode(const Value* value)
  {
    if (value->kind == Value::InstructionVal || value->kind == Value::ConstantExprVal)
      return value->subclassData;
    return Instruction::OpcodeCount; // (LLVM's UserOp1: no operator)
  }

  bool GlobalValue::isDeclaration() const
  {
    switch (kind)
    {
      case FunctionVal: return !static_cast<const Function*>(this)->defined;
      case GlobalVariableVal: return !static_cast<const GlobalVariable*>(this)->initializer;
      default: return false; // (an alias)
    }
  }

  Comdat* GlobalValue::getComdat() const
  {
    if (kind == GlobalAliasVal)
    {
      const GlobalObject* object = static_cast<const GlobalAlias*>(this)->getAliaseeObject();
      return object ? object->comdat : nullptr;
    }
    return static_cast<const GlobalObject*>(this)->comdat;
  }

  bool GlobalValue::canBenefitFromLocalAlias() const
  {
    // (LLVM 19's: AsmPrinter::getSymbolPreferLocal; a deduplicated comdat's local symbol may be discarded)
    Comdat* comdat = getComdat();
    bool deduplicated = comdat && comdat->getSelectionKind() != Comdat::NoDeduplicate;
    return hasDefaultVisibility() && isExternalLinkage(linkage) && !isDeclaration() && !deduplicated;
  }

  const GlobalObject* GlobalAlias::getAliaseeObject() const
  {
    const Constant* at = aliasee;
    for (unsigned depth = 0; at && depth < 64; ++depth)
      switch (at->kind)
      {
        case FunctionVal:
        case GlobalVariableVal: return static_cast<const GlobalObject*>(at);
        case GlobalAliasVal: at = static_cast<const GlobalAlias*>(at)->aliasee; break;
        case ConstantExprVal:
        {
          const auto* expression = static_cast<const ConstantExpr*>(at);
          unsigned opcode = expression->getOpcode();
          if (opcode != Instruction::GetElementPtr && opcode != Instruction::BitCast && opcode != Instruction::AddrSpaceCast)
            return nullptr;
          at = expression->operandList[0];
          break;
        }
        default: return nullptr;
      }
    return nullptr;
  }

  bool Argument::hasAttribute(Attribute::AttrKind kind) const { return parent->attributes.hasParamAttr(number, kind); }
  Type* Argument::getParamByValType() const { return parent->attributes.getParamByValType(number); }
  llvm::MaybeAlign Argument::getParamAlign() const { return parent->attributes.getParamAlignment(number); }

  // Intrinsics.

  namespace Intrinsic
  {
    namespace
    {
      struct Entry
      {
        ID id;
        std::string_view name;
      };

      const Entry entries[] = {
#define KIR_INTRINSIC(id, name) {id, name},
#include "KirIntrinsics.def"
#undef KIR_INTRINSIC
      };

      // A part of an overloaded intrinsic's name after its base: a type's mangling (p0, i64, f32, v4f32, s_..., a2i8,
      // bf16, f80).
      bool isTypePart(std::string_view part)
      {
        if (part.size() < 2)
          return false;
        char c = part[0];
        bool digit = part[1] >= '0' && part[1] <= '9';
        if ((c == 'p' || c == 'i' || c == 'f' || c == 'v' || c == 'a') && digit)
          return true;
        return part == "bf16" || part.substr(0, 2) == "s_" || part == "isVoid" || part == "x86amx" || part == "x86mmx";
      }
    }

    ID lookup(std::string_view name)
    {
      if (name.substr(0, 5) != "llvm.")
        return not_intrinsic;
      std::string_view rest = name.substr(5);
      const Entry* best = nullptr;
      for (const Entry& entry : entries)
      {
        if (entry.id == x86_other || entry.id == other_intrinsic)
          continue;
        if (rest.size() < entry.name.size() || rest.substr(0, entry.name.size()) != entry.name)
          continue;
        if (rest.size() != entry.name.size() && rest[entry.name.size()] != '.')
          continue;
        if (!best || entry.name.size() > best->name.size())
          best = &entry;
      }
      if (best)
      {
        // (what follows the base: types only, or the name is another intrinsic's: llvm.memcpy.inline is not memcpy)
        std::string_view tail = rest.substr(best->name.size());
        while (!tail.empty())
        {
          tail.remove_prefix(1);
          size_t dot = tail.find('.');
          std::string_view part = tail.substr(0, dot);
          if (!isTypePart(part))
          {
            best = nullptr;
            break;
          }
          tail = dot == std::string_view::npos ? std::string_view() : tail.substr(dot);
        }
        if (best)
          return best->id;
      }
      return rest.substr(0, 4) == "x86." ? x86_other : other_intrinsic;
    }

    const char* baseName(ID id)
    {
      for (const Entry& entry : entries)
        if (entry.id == id)
          return entry.name.data();
      return "";
    }
  }

  // Instructions.

  const char* Instruction::opcodeName(unsigned opcode)
  {
    switch (opcode)
    {
      case Ret: return "ret";
      case Br: return "br";
      case Switch: return "switch";
      case IndirectBr: return "indirectbr";
      case Invoke: return "invoke";
      case Resume: return "resume";
      case Unreachable: return "unreachable";
      case CleanupRet: return "cleanupret";
      case CatchRet: return "catchret";
      case CatchSwitch: return "catchswitch";
      case CallBr: return "callbr";
      case FNeg: return "fneg";
      case Add: return "add";
      case FAdd: return "fadd";
      case Sub: return "sub";
      case FSub: return "fsub";
      case Mul: return "mul";
      case FMul: return "fmul";
      case UDiv: return "udiv";
      case SDiv: return "sdiv";
      case FDiv: return "fdiv";
      case URem: return "urem";
      case SRem: return "srem";
      case FRem: return "frem";
      case Shl: return "shl";
      case LShr: return "lshr";
      case AShr: return "ashr";
      case And: return "and";
      case Or: return "or";
      case Xor: return "xor";
      case Alloca: return "alloca";
      case Load: return "load";
      case Store: return "store";
      case GetElementPtr: return "getelementptr";
      case Fence: return "fence";
      case AtomicCmpXchg: return "cmpxchg";
      case AtomicRMW: return "atomicrmw";
      case Trunc: return "trunc";
      case ZExt: return "zext";
      case SExt: return "sext";
      case FPToUI: return "fptoui";
      case FPToSI: return "fptosi";
      case UIToFP: return "uitofp";
      case SIToFP: return "sitofp";
      case FPTrunc: return "fptrunc";
      case FPExt: return "fpext";
      case PtrToInt: return "ptrtoint";
      case IntToPtr: return "inttoptr";
      case BitCast: return "bitcast";
      case AddrSpaceCast: return "addrspacecast";
      case CleanupPad: return "cleanuppad";
      case CatchPad: return "catchpad";
      case ICmp: return "icmp";
      case FCmp: return "fcmp";
      case PHI: return "phi";
      case Call: return "call";
      case Select: return "select";
      case VAArg: return "va_arg";
      case ExtractElement: return "extractelement";
      case InsertElement: return "insertelement";
      case ShuffleVector: return "shufflevector";
      case ExtractValue: return "extractvalue";
      case InsertValue: return "insertvalue";
      case LandingPad: return "landingpad";
      case Freeze: return "freeze";
      default: return "<invalid>";
    }
  }

  bool Instruction::isAtomic() const
  {
    switch (getOpcode())
    {
      case Fence:
      case AtomicCmpXchg:
      case AtomicRMW: return true;
      case Load:
      case Store: return static_cast<const MemoryInstruction*>(this)->ordering != llvm::AtomicOrdering::NotAtomic;
      default: return false;
    }
  }

  bool Instruction::mayThrow() const
  {
    switch (getOpcode())
    {
      case Call: return !static_cast<const CallBase*>(this)->doesNotThrow();
      case Resume: return true;
      default: return false;
    }
  }

  unsigned Instruction::getNumSuccessors() const
  {
    switch (getOpcode())
    {
      case Br: return static_cast<const BranchInst*>(this)->getNumSuccessors();
      case Switch: return static_cast<const SwitchInst*>(this)->caseCount + 1;
      case Invoke: return 2;
      default: return 0;
    }
  }

  BasicBlock* Instruction::getSuccessor(unsigned i) const
  {
    switch (getOpcode())
    {
      case Br: return static_cast<const BranchInst*>(this)->successors[i];
      case Switch:
      {
        const auto* switchInst = static_cast<const SwitchInst*>(this);
        return i == 0 ? switchInst->defaultDest : switchInst->caseDests[i - 1];
      }
      case Invoke:
      {
        const auto* invoke = static_cast<const InvokeInst*>(this);
        return i == 0 ? invoke->normalDest : invoke->unwindDest;
      }
      default: return nullptr;
    }
  }

  bool AllocaInst::isArrayAllocation() const
  {
    const auto* size = llvm::dyn_cast<ConstantInt>(getOperand(0));
    return !size || !size->isOne();
  }

  bool AllocaInst::isStaticAlloca() const
  {
    if (!llvm::isa<ConstantInt>(getOperand(0)))
      return false;
    return parent && parent->isEntryBlock();
  }

  std::optional<llvm::TypeSize> AllocaInst::getAllocationSize(const DataLayout& layout) const
  {
    llvm::TypeSize size = layout.getTypeAllocSize(allocatedType);
    if (const auto* count = llvm::dyn_cast<ConstantInt>(getOperand(0)))
      return llvm::TypeSize::getFixed(size.getFixedValue() * count->getZExtValue());
    return std::nullopt;
  }

  llvm::AtomicOrdering AtomicCmpXchgInst::getMergedOrdering() const
  {
    using llvm::AtomicOrdering;
    if (failureOrdering == AtomicOrdering::SequentiallyConsistent)
      return AtomicOrdering::SequentiallyConsistent;
    if (failureOrdering == AtomicOrdering::Acquire)
    {
      if (ordering == AtomicOrdering::Monotonic)
        return AtomicOrdering::Acquire;
      if (ordering == AtomicOrdering::Release)
        return AtomicOrdering::AcquireRelease;
    }
    return ordering;
  }

  bool GetElementPtrInst::hasAllZeroIndices() const
  {
    for (unsigned i = 1; i < operandCount; ++i)
    {
      const auto* index = llvm::dyn_cast<ConstantInt>(operandList[i]);
      if (!index || !index->isZero())
        return false;
    }
    return true;
  }

  bool GetElementPtrInst::hasAllConstantIndices() const
  {
    for (unsigned i = 1; i < operandCount; ++i)
      if (!llvm::isa<ConstantInt>(operandList[i]))
        return false;
    return true;
  }

  CmpInst::Predicate CmpInst::getSwappedPredicate(Predicate p)
  {
    switch (p)
    {
      case ICMP_EQ:
      case ICMP_NE: return p;
      case ICMP_SGT: return ICMP_SLT;
      case ICMP_SLT: return ICMP_SGT;
      case ICMP_SGE: return ICMP_SLE;
      case ICMP_SLE: return ICMP_SGE;
      case ICMP_UGT: return ICMP_ULT;
      case ICMP_ULT: return ICMP_UGT;
      case ICMP_UGE: return ICMP_ULE;
      case ICMP_ULE: return ICMP_UGE;
      case FCMP_FALSE:
      case FCMP_TRUE:
      case FCMP_OEQ:
      case FCMP_ONE:
      case FCMP_UEQ:
      case FCMP_UNE:
      case FCMP_ORD:
      case FCMP_UNO: return p;
      case FCMP_OGT: return FCMP_OLT;
      case FCMP_OLT: return FCMP_OGT;
      case FCMP_OGE: return FCMP_OLE;
      case FCMP_OLE: return FCMP_OGE;
      case FCMP_UGT: return FCMP_ULT;
      case FCMP_ULT: return FCMP_UGT;
      case FCMP_UGE: return FCMP_ULE;
      case FCMP_ULE: return FCMP_UGE;
      default: return p;
    }
  }

  CmpInst::Predicate CmpInst::getInversePredicate(Predicate p)
  {
    switch (p)
    {
      case ICMP_EQ: return ICMP_NE;
      case ICMP_NE: return ICMP_EQ;
      case ICMP_UGT: return ICMP_ULE;
      case ICMP_ULT: return ICMP_UGE;
      case ICMP_UGE: return ICMP_ULT;
      case ICMP_ULE: return ICMP_UGT;
      case ICMP_SGT: return ICMP_SLE;
      case ICMP_SLT: return ICMP_SGE;
      case ICMP_SGE: return ICMP_SLT;
      case ICMP_SLE: return ICMP_SGT;
      default:
        // (a float predicate's inverse: its bits flipped, LLVM's numbering)
        return Predicate(15 - unsigned(p));
    }
  }

  namespace
  {
    const AttributeSet* paramSet(const AttributeList& list, unsigned i) { return list.paramAttrs(i); }
  }

  bool CallBase::paramHasAttr(unsigned i, Attribute::AttrKind kind) const
  {
    if (attributes.hasParamAttr(i, kind))
      return true;
    const Function* function = getCalledFunction();
    return function && i < function->argCount && function->attributes.hasParamAttr(i, kind);
  }

  bool CallBase::hasFnAttr(Attribute::AttrKind kind) const
  {
    if (attributes.hasFnAttr(kind))
      return true;
    const Function* function = getCalledFunction();
    return function && function->attributes.hasFnAttr(kind);
  }

  bool CallBase::hasRetAttr(Attribute::AttrKind kind) const
  {
    if (attributes.hasRetAttr(kind))
      return true;
    const Function* function = getCalledFunction();
    return function && function->attributes.hasRetAttr(kind);
  }

  Type* CallBase::getParamByValType(unsigned i) const
  {
    if (const AttributeSet* set = paramSet(attributes, i); set && set->hasAttribute(Attribute::ByVal))
      return set->byValType;
    const Function* function = getCalledFunction();
    if (function && i < function->argCount)
      if (const AttributeSet* set = paramSet(function->attributes, i); set && set->hasAttribute(Attribute::ByVal))
        return set->byValType;
    return nullptr;
  }

  Type* CallBase::getParamElementType(unsigned i) const
  {
    if (const AttributeSet* set = paramSet(attributes, i); set && set->hasAttribute(Attribute::ElementType))
      return set->byValType;
    return nullptr;
  }

  // (the call's own attributes only, as LLVM 19's CallBase::getParamAlign and getParamStackAlign read them)
  llvm::MaybeAlign CallBase::getParamAlign(unsigned i) const { return attributes.getParamAlignment(i); }
  llvm::MaybeAlign CallBase::getParamStackAlign(unsigned i) const { return attributes.getParamStackAlignment(i); }

  bool IntrinsicInst::classof(const Value* value)
  {
    if (value->kind != InstructionVal || value->subclassData != Call)
      return false;
    const Function* function = static_cast<const CallInst*>(value)->getCalledFunction();
    return function && function->intrinsic != Intrinsic::not_intrinsic;
  }

  LandingPadInst* InvokeInst::getLandingPadInst() const
  {
    Instruction* first = unwindDest ? unwindDest->first : nullptr;
    return first && first->getOpcode() == LandingPad ? static_cast<LandingPadInst*>(first) : nullptr;
  }

  const Instruction* BasicBlock::getFirstNonPHI() const
  {
    for (const Instruction* at = first; at; at = at->next)
      if (at->getOpcode() != Instruction::PHI)
        return at;
    return nullptr;
  }

  void BasicBlock::insertBefore(Instruction* inst, Instruction* before)
  {
    inst->parent = this;
    if (!before)
    {
      inst->prev = last;
      inst->next = nullptr;
      if (last)
        last->next = inst;
      else
        first = inst;
      last = inst;
      return;
    }
    inst->next = before;
    inst->prev = before->prev;
    if (before->prev)
      before->prev->next = inst;
    else
      first = inst;
    before->prev = inst;
  }

  unsigned BasicBlock::successorCount() const { return last ? last->getNumSuccessors() : 0; }
  BasicBlock* BasicBlock::successor(unsigned i) const { return last->getSuccessor(i); }

  Instruction* ConstantExpr::getAsInstruction(Function& function) const
  {
    Arena& arena = function.parent->arena;
    unsigned opcode = getOpcode();
    Instruction* instruction = nullptr;
    if (opcode == Instruction::GetElementPtr)
    {
      auto* gep = arena.make<GetElementPtrInst>(type, nullptr);
      gep->sourceElementType = sourceElementType;
      if (inBounds)
        gep->flags |= Instruction::FlagInBounds;
      instruction = gep;
    }
    else if (opcode >= Instruction::Trunc && opcode <= Instruction::AddrSpaceCast)
      instruction = arena.make<CastInst>(type, opcode, nullptr);
    else if (opcode >= Instruction::Add && opcode <= Instruction::Xor)
      instruction = arena.make<BinaryOperator>(type, opcode, nullptr);
    else if (opcode == Instruction::ICmp || opcode == Instruction::FCmp)
    {
      auto* compare = arena.make<CmpInst>(type, opcode, nullptr);
      compare->predicate = CmpInst::Predicate(predicate);
      instruction = compare;
    }
    else
      return nullptr;
    instruction->operandCount = operandCount;
    instruction->operandList = arena.array<Value*>(operandCount);
    for (unsigned i = 0; i < operandCount; ++i)
      instruction->operandList[i] = operandList[i];
    return instruction;
  }

  // The module.

  Module::Module() : types(arena), layout(arena), names(new Names) {}

  struct Module::LocationTexts
  {
    std::unordered_map<std::string_view, uint32_t> first;
  };

  uint32_t Module::location(uint32_t number)
  {
    if (number == 0 || number >= metadata.size())
      return 0;
    if (locations.size() < metadata.size())
      locations.resize(metadata.size(), ~0u);
    uint32_t& known = locations[number];
    if (known != ~0u)
      return known;
    if (!locationTexts)
      locationTexts = new LocationTexts;
    return known = locationTexts->first.try_emplace(node(number), number).first->second;
  }

  uint32_t Module::locationLine(uint32_t number)
  {
    if (number == 0 || number >= metadata.size())
      return 0;
    if (locationLines.size() < metadata.size())
      locationLines.resize(metadata.size(), ~0u);
    uint32_t& known = locationLines[number];
    if (known != ~0u)
      return known;
    std::string_view text = node(number);
    size_t at = text.find("line: ");
    uint32_t line = 0;
    if (at != std::string_view::npos)
      for (at += 6; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at)
        line = line * 10 + uint32_t(text[at] - '0');
    return known = line;
  }

  Module::~Module()
  {
    delete locationTexts;
    for (Value* value : destroyed)
      if (value->kind == Value::ConstantIntVal)
        static_cast<ConstantInt*>(value)->~ConstantInt();
      else if (value->kind == Value::ConstantFPVal)
        static_cast<ConstantFP*>(value)->~ConstantFP();
    delete names;
  }

  GlobalValue* Module::getNamedValue(std::string_view name) const
  {
    GlobalValue** found = names->globals.find(name, NameHash::hash(name.data(), name.size()));
    return found ? *found : nullptr;
  }

  Function* Module::getFunction(std::string_view name) const { return llvm::dyn_cast_or_null<Function>(getNamedValue(name)); }

  GlobalVariable* Module::getNamedGlobal(std::string_view name) const
  {
    return llvm::dyn_cast_or_null<GlobalVariable>(getNamedValue(name));
  }

  const std::vector<uint32_t>* Module::getNamedMetadata(std::string_view name) const
  {
    for (const auto& [named, list] : namedMetadata)
      if (named == name)
        return &list;
    return nullptr;
  }

  ConstantInt* Module::constantInt(Type* type, uint64_t value, bool isSigned)
  {
    return constantInt(type, llvm::APInt(type->getScalarSizeInBits(), value, isSigned));
  }

  ConstantInt* Module::constantInt(Type* type, const llvm::APInt& value)
  {
    ConstantInt* constant = arena.make<ConstantInt>(type, value);
    if (value.getBitWidth() > 64)
      destroyed.push_back(constant);
    return constant;
  }

  Constant* Module::nullValue(Type* type)
  {
    switch (type->id)
    {
      case Type::IntegerTyID: return constantInt(type, 0);
      case Type::PointerTyID: return arena.make<ConstantPointerNull>(Value::ConstantPointerNullVal, type);
      case Type::TokenTyID: return arena.make<ConstantTokenNone>(Value::ConstantTokenNoneVal, type);
      case Type::HalfTyID:
      case Type::BFloatTyID:
      case Type::FloatTyID:
      case Type::DoubleTyID:
      case Type::X86_FP80TyID:
      case Type::FP128TyID:
      {
        const llvm::fltSemantics& semantics = type->id == Type::HalfTyID     ? llvm::APFloat::IEEEhalf()
                                              : type->id == Type::BFloatTyID ? llvm::APFloat::BFloat()
                                              : type->id == Type::FloatTyID  ? llvm::APFloat::IEEEsingle()
                                              : type->id == Type::DoubleTyID ? llvm::APFloat::IEEEdouble()
                                              : type->id == Type::X86_FP80TyID ? llvm::APFloat::x87DoubleExtended()
                                                                               : llvm::APFloat::IEEEquad();
        ConstantFP* constant = arena.make<ConstantFP>(type, llvm::APFloat::getZero(semantics));
        if (type->id == Type::X86_FP80TyID || type->id == Type::FP128TyID)
          destroyed.push_back(constant);
        return constant;
      }
      default: return arena.make<ConstantAggregateZero>(Value::ConstantAggregateZeroVal, type);
    }
  }

  // An aggregate as LLVM's ConstantArray::get, ConstantStruct::get, ConstantVector::get make it: zero, undef or
  // poison where every element is, data where every element is a number of a type data takes.
  static bool dataElementType(Type* type)
  {
    switch (type->id)
    {
      case Type::HalfTyID:
      case Type::BFloatTyID:
      case Type::FloatTyID:
      case Type::DoubleTyID: return true;
      case Type::IntegerTyID: return type->bits == 8 || type->bits == 16 || type->bits == 32 || type->bits == 64;
      default: return false;
    }
  }

  Constant* Module::data(Type* type, const char* bytes, size_t size)
  {
    bool zero = true;
    for (size_t i = 0; i < size; ++i)
      if (bytes[i])
      {
        zero = false;
        break;
      }
    if (zero)
      return arena.make<ConstantAggregateZero>(Value::ConstantAggregateZeroVal, type);
    std::string_view copy = arena.copy(std::string_view(bytes, size));
    return arena.make<ConstantDataSequential>(
      type->id == Type::ArrayTyID ? Value::ConstantDataArrayVal : Value::ConstantDataVectorVal, type, copy);
  }

  Constant* Module::aggregate(Type* type, ArrayRef<Constant*> elements)
  {
    if (elements.empty())
      return arena.make<ConstantAggregateZero>(Value::ConstantAggregateZeroVal, type);
    Constant** list = arena.array<Constant*>(elements.size());
    std::copy(elements.begin(), elements.end(), list);
    if (type->id == Type::StructTyID)
    {
      bool isZero = elements[0]->isNullValue();
      bool isUndef = llvm::isa<UndefValue>(elements[0]);
      bool isPoison = llvm::isa<PoisonValue>(elements[0]);
      if (isUndef || isZero)
        for (Constant* element : elements)
        {
          if (!element->isNullValue())
            isZero = false;
          if (!llvm::isa<PoisonValue>(element))
            isPoison = false;
          if (llvm::isa<PoisonValue>(element) || !llvm::isa<UndefValue>(element))
            isUndef = false;
        }
      if (isZero)
        return arena.make<ConstantAggregateZero>(Value::ConstantAggregateZeroVal, type);
      if (isPoison)
        return poison(type);
      if (isUndef)
        return undef(type);
      return arena.make<ConstantStruct>(Value::ConstantStructVal, type, list, unsigned(elements.size()));
    }
    // An array or a vector.
    Constant* first = elements[0];
    bool allPoison = llvm::isa<PoisonValue>(first), allUndef = llvm::isa<UndefValue>(first) && !allPoison,
         allZero = first->isNullValue();
    bool allNumbers = true;
    for (Constant* element : elements)
    {
      allPoison = allPoison && llvm::isa<PoisonValue>(element);
      allUndef = allUndef && llvm::isa<UndefValue>(element) && !llvm::isa<PoisonValue>(element);
      allZero = allZero && element->isNullValue() && element->kind == first->kind;
      allNumbers = allNumbers && (element->kind == Value::ConstantIntVal || element->kind == Value::ConstantFPVal);
    }
    if (allPoison)
      return poison(type);
    if (allUndef)
      return undef(type);
    if (allZero)
      return arena.make<ConstantAggregateZero>(Value::ConstantAggregateZeroVal, type);
    if (allNumbers && dataElementType(type->element))
    {
      Type* element = type->element;
      if (!element->laidOut)
        DataLayout::layOut(element);
      size_t size = size_t(element->storeSize);
      std::vector<char> bytes(size * elements.size());
      for (size_t i = 0; i < elements.size(); ++i)
      {
        llvm::APInt bits = elements[i]->kind == Value::ConstantIntVal
                             ? static_cast<ConstantInt*>(elements[i])->value
                             : static_cast<ConstantFP*>(elements[i])->value.bitcastToAPInt();
        uint64_t raw = bits.getZExtValue();
        memcpy(bytes.data() + i * size, &raw, size);
      }
      return data(type, bytes.data(), bytes.size());
    }
    Value::ValueTy kind = type->id == Type::ArrayTyID ? Value::ConstantArrayVal : Value::ConstantVectorVal;
    return arena.make<ConstantAggregate>(kind, type, list, unsigned(elements.size()));
  }

  PoisonValue* Module::poison(Type* type) { return arena.make<PoisonValue>(Value::PoisonValueVal, type); }
  UndefValue* Module::undef(Type* type) { return arena.make<UndefValue>(Value::UndefValueVal, type); }
}
