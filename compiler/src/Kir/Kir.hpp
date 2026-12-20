// kpp's IR in memory: the part of LLVM's IR that kpp's code generation writes, read from its text by KirReader.cpp
// for a back end that compiles it without an LLVM module (TPDE through third_party/tpde/tpde-kir). Its classes and
// their functions are named as LLVM's are, with the same meanings, so that the code TPDE has for LLVM's IR reads
// this one with few changes, and so that both compile a function to the same bytes.
//
// What is left out is what kpp never writes or a back end of one pass never reads: use lists (a value counts its uses
// and knows its first user), names of local values, metadata other than what DWARF needs (kept as each node's text,
// read when asked: KirDebug), anything ThinLTO or the optimizer reads.
#pragma once

#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Alignment.h"
#include "llvm/Support/AtomicOrdering.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/TypeSize.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ModulePieces.hpp"

namespace kir
{
  // A bump allocator: what a module or a function is made of lives until reset() or the arena's end.
  class Arena
  {
  public:
    Arena() = default;
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    ~Arena() { release(); }

    void* allocate(size_t size, size_t align)
    {
      uintptr_t at = (uintptr_t(cursor) + align - 1) & ~uintptr_t(align - 1);
      if (at + size > uintptr_t(end))
      {
        grow(size + align);
        at = (uintptr_t(cursor) + align - 1) & ~uintptr_t(align - 1);
      }
      cursor = reinterpret_cast<char*>(at + size);
      return reinterpret_cast<void*>(at);
    }

    template<typename T, typename... Args>
    T* make(Args&&... args)
    {
      return new (allocate(sizeof(T), alignof(T))) T(std::forward<Args>(args)...);
    }

    // n default-constructed (zeroed for plain types) Ts.
    template<typename T>
    T* array(size_t n)
    {
      if (n == 0)
        return nullptr;
      void* at = allocate(sizeof(T) * n, alignof(T));
      if constexpr (std::is_trivially_default_constructible_v<T>)
      {
        memset(at, 0, sizeof(T) * n);
        return static_cast<T*>(at);
      }
      else
      {
        T* items = static_cast<T*>(at);
        for (size_t i = 0; i < n; ++i)
          new (items + i) T();
        return items;
      }
    }

    std::string_view copy(std::string_view text)
    {
      char* at = static_cast<char*>(allocate(text.size() + 1, 1));
      memcpy(at, text.data(), text.size());
      at[text.size()] = 0;
      return std::string_view(at, text.size());
    }

    // Everything allocated forgotten; the first block kept for what comes next.
    void reset();
    size_t bytes() const { return total; }

  private:
    void grow(size_t atLeast);
    void release();

    std::vector<std::pair<char*, size_t>> blocks;
    char* cursor = nullptr;
    char* end = nullptr;
    size_t total = 0;
  };

  // A list's view as LLVM's ArrayRef, for code written against LLVM.
  template<typename T>
  using ArrayRef = llvm::ArrayRef<T>;

  struct Module;
  struct Function;
  struct BasicBlock;
  struct Instruction;
  struct Metadata; // (KirDebug.hpp)
  struct DIExpression;
  struct DILocalVariable;

  // Types. One object per distinct type in a module (TypeTable), so that two types are the same when their pointers are.
  struct Type
  {
    enum TypeID : uint8_t
    {
      HalfTyID,
      BFloatTyID,
      FloatTyID,
      DoubleTyID,
      X86_FP80TyID,
      FP128TyID,
      PPC_FP128TyID,
      VoidTyID,
      LabelTyID,
      MetadataTyID,
      X86_AMXTyID,
      TokenTyID,
      IntegerTyID,
      FunctionTyID,
      PointerTyID,
      StructTyID,
      ArrayTyID,
      FixedVectorTyID,
      ScalableVectorTyID,
      TypedPointerTyID,
      TargetExtTyID,
    };

    TypeID id = VoidTyID;
    bool packed = false;    // a struct's
    bool varArg = false;    // a function's
    bool opaque = false;    // a named struct without a body
    bool laidOut = false;   // size, alignments and offsets known
    uint32_t bits = 0;      // an integer's width
    uint32_t count = 0;     // a struct's elements; a function's parameters (contained[0] is its result)
    uint64_t elements = 0;  // an array's or vector's
    Type* element = nullptr; // an array's or vector's element type
    Type** contained = nullptr;
    std::string_view name;  // a named struct's (without its %)
    // Its layout under x86-64's data layout (DataLayout::layOut).
    uint64_t sizeInBits = 0;
    uint64_t storeSize = 0;
    uint64_t allocSize = 0;
    uint8_t abiAlignLog2 = 0;
    uint8_t prefAlignLog2 = 0;
    uint64_t* offsets = nullptr; // a struct's elements'
    struct StructLayout* structLayout = nullptr; // a struct's (DataLayout::getStructLayout)

    TypeID getTypeID() const { return id; }
    bool isVoidTy() const { return id == VoidTyID; }
    bool isHalfTy() const { return id == HalfTyID; }
    bool isBFloatTy() const { return id == BFloatTyID; }
    bool isFloatTy() const { return id == FloatTyID; }
    bool isDoubleTy() const { return id == DoubleTyID; }
    bool isX86_FP80Ty() const { return id == X86_FP80TyID; }
    bool isFP128Ty() const { return id == FP128TyID; }
    bool isPPC_FP128Ty() const { return id == PPC_FP128TyID; }
    bool isFloatingPointTy() const { return id <= PPC_FP128TyID; }
    bool isLabelTy() const { return id == LabelTyID; }
    bool isMetadataTy() const { return id == MetadataTyID; }
    bool isTokenTy() const { return id == TokenTyID; }
    bool isIntegerTy() const { return id == IntegerTyID; }
    bool isIntegerTy(unsigned width) const { return id == IntegerTyID && bits == width; }
    bool isFunctionTy() const { return id == FunctionTyID; }
    bool isPointerTy() const { return id == PointerTyID; }
    bool isPtrOrPtrVectorTy() const { return getScalarType()->isPointerTy(); }
    bool isStructTy() const { return id == StructTyID; }
    bool isArrayTy() const { return id == ArrayTyID; }
    bool isVectorTy() const { return id == FixedVectorTyID || id == ScalableVectorTyID; }
    bool isTargetExtTy() const { return id == TargetExtTyID; }
    bool isIntOrIntVectorTy() const { return getScalarType()->isIntegerTy(); }
    bool isIntOrIntVectorTy(unsigned width) const { return getScalarType()->isIntegerTy(width); }
    bool isFPOrFPVectorTy() const { return getScalarType()->isFloatingPointTy(); }
    bool isAggregateType() const { return id == StructTyID || id == ArrayTyID; }
    bool isFirstClassType() const { return id != FunctionTyID && id != VoidTyID; }
    bool isSingleValueType() const
    {
      return isFloatingPointTy() || id == IntegerTyID || id == PointerTyID || isVectorTy() || id == TargetExtTyID;
    }
    bool isSized() const
    {
      if (id == IntegerTyID || isFloatingPointTy() || id == PointerTyID || isVectorTy())
        return true;
      if (id == StructTyID)
        return !opaque;
      if (id == ArrayTyID)
        return element->isSized();
      return false;
    }

    unsigned getIntegerBitWidth() const { return bits; }
    unsigned getScalarSizeInBits() const;
    const Type* getScalarType() const { return isVectorTy() ? element : this; }
    Type* getScalarType() { return isVectorTy() ? element : this; }
    unsigned getPointerAddressSpace() const { return 0; }
    unsigned getNumContainedTypes() const { return id == StructTyID ? count : id == FunctionTyID ? count + 1 : element ? 1 : 0; }
    Type* getContainedType(unsigned i) const { return id == StructTyID || id == FunctionTyID ? contained[i] : element; }

    Type* getStructElementType(unsigned i) const { return contained[i]; }
    unsigned getStructNumElements() const { return count; }
    Type* getArrayElementType() const { return element; }
    uint64_t getArrayNumElements() const { return elements; }
    // (a function type's result and parameters: FunctionType's)

    // The type's name as LLVM prints it (types written in diagnostics).
    std::string text() const;
  };

  struct IntegerType : Type
  {
    unsigned getBitWidth() const { return bits; }
    static bool classof(const Type* type) { return type->id == IntegerTyID; }
  };

  struct PointerType : Type
  {
    unsigned getAddressSpace() const { return 0; }
    static bool classof(const Type* type) { return type->id == PointerTyID; }
  };

  struct StructType : Type
  {
    ArrayRef<Type*> elements() const { return ArrayRef<Type*>(contained, count); }
    unsigned getNumElements() const { return count; }
    Type* getElementType(unsigned i) const { return contained[i]; }
    Type* const* element_begin() const { return contained; }
    Type* const* element_end() const { return contained + count; }
    bool isPacked() const { return packed; }
    bool isOpaque() const { return opaque; }
    bool isLiteral() const { return name.empty(); }
    bool hasName() const { return !name.empty(); }
    llvm::StringRef getName() const { return llvm::StringRef(name.data(), name.size()); }
    static bool classof(const Type* type) { return type->id == StructTyID; }
  };

  struct ArrayType : Type
  {
    Type* getElementType() const { return element; }
    uint64_t getNumElements() const { return elements; }
    static bool classof(const Type* type) { return type->id == ArrayTyID; }
  };

  struct VectorType : Type
  {
    Type* getElementType() const { return element; }
    static bool classof(const Type* type) { return type->id == FixedVectorTyID || type->id == ScalableVectorTyID; }
  };

  struct FixedVectorType : VectorType
  {
    unsigned getNumElements() const { return unsigned(elements); }
    static bool classof(const Type* type) { return type->id == FixedVectorTyID; }
  };

  struct FunctionType : Type
  {
    Type* getReturnType() const { return contained[0]; }
    unsigned getNumParams() const { return count; }
    Type* getParamType(unsigned i) const { return contained[i + 1]; }
    ArrayRef<Type*> params() const { return ArrayRef<Type*>(contained + 1, count); }
    Type* const* param_begin() const { return contained + 1; }
    Type* const* param_end() const { return contained + 1 + count; }
    bool isVarArg() const { return varArg; }
    static bool classof(const Type* type) { return type->id == FunctionTyID; }
  };

  inline unsigned Type::getScalarSizeInBits() const
  {
    const Type* scalar = getScalarType();
    if (scalar->id == IntegerTyID)
      return scalar->bits;
    switch (scalar->id)
    {
      case HalfTyID:
      case BFloatTyID: return 16;
      case FloatTyID: return 32;
      case DoubleTyID: return 64;
      case X86_FP80TyID: return 80;
      case FP128TyID:
      case PPC_FP128TyID: return 128;
      case PointerTyID: return 64;
      default: return 0;
    }
  }

  // The types of a module: every literal type made once.
  class TypeTable
  {
  public:
    explicit TypeTable(Arena& arena);

    Type* voidType() { return voidTy; }
    Type* labelType() { return labelTy; }
    Type* metadataType() { return metadataTy; }
    Type* tokenType() { return tokenTy; }
    Type* pointerType() { return ptrTy; }
    Type* halfType() { return halfTy; }
    Type* bfloatType() { return bfloatTy; }
    Type* floatType() { return floatTy; }
    Type* doubleType() { return doubleTy; }
    Type* x86fp80Type() { return fp80Ty; }
    Type* fp128Type() { return fp128Ty; }
    Type* integerType(uint32_t bits);
    Type* arrayType(Type* element, uint64_t count);
    Type* vectorType(Type* element, uint64_t count);
    Type* structType(ArrayRef<Type*> elements, bool packed); // a literal one
    Type* functionType(Type* result, ArrayRef<Type*> parameters, bool varArg);
    // A named struct: made, opaque, at its first mention; given its body where the text defines it.
    StructType* namedStruct(std::string_view name);
    void setBody(StructType* type, ArrayRef<Type*> elements, bool packed);

  private:
    struct Key
    {
      Type::TypeID id;
      bool flag;
      uint64_t size;
      Type* const* types;
      uint32_t count;
      bool operator==(const Key& other) const;
    };
    struct KeyHash
    {
      size_t operator()(const Key& key) const;
    };

    Type* make(Type::TypeID id);
    Type* unique(const Key& key, Type* (*build)(TypeTable&, const Key&));

    Arena& arena;
    Type* voidTy;
    Type* labelTy;
    Type* metadataTy;
    Type* tokenTy;
    Type* ptrTy;
    Type* halfTy;
    Type* bfloatTy;
    Type* floatTy;
    Type* doubleTy;
    Type* fp80Ty;
    Type* fp128Ty;
    Type* smallIntegers[129] = {};
    struct Impl;
    Impl* impl;
    friend struct Impl;

  public:
    ~TypeTable();
  };

  // Struct offsets, as LLVM's StructLayout gives them.
  struct StructLayout
  {
    const Type* type;
    uint64_t getElementOffset(unsigned i) const { return type->offsets[i]; }
    uint64_t getElementOffsetInBits(unsigned i) const { return type->offsets[i] * 8; }
    llvm::ArrayRef<uint64_t> getMemberOffsets() const { return llvm::ArrayRef<uint64_t>(type->offsets, type->count); }
    llvm::TypeSize getSizeInBytes() const { return llvm::TypeSize::getFixed(type->allocSize); }
    llvm::TypeSize getSizeInBits() const { return llvm::TypeSize::getFixed(type->allocSize * 8); }
    llvm::Align getAlignment() const { return llvm::Align(uint64_t(1) << type->abiAlignLog2); }
    // The element at byte `offset` (StructLayout::getElementContainingOffset).
    unsigned getElementContainingOffset(uint64_t offset) const;
  };

  // x86-64's data layout ("e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128", SysV's, or
  // Windows' with "m:w", its names COFF's), the ones kpp's modules for TPDE give: sizes and alignments as LLVM's
  // DataLayout has them, the same for both.
  class DataLayout
  {
  public:
    explicit DataLayout(Arena& arena) : arena(&arena) {}

    // A type's sizes and alignments, worked out once (a struct's after its elements').
    static void layOut(Type* type);

    llvm::TypeSize getTypeSizeInBits(Type* type) const { return llvm::TypeSize::getFixed(laid(type)->sizeInBits); }
    llvm::TypeSize getTypeStoreSize(Type* type) const { return llvm::TypeSize::getFixed(laid(type)->storeSize); }
    llvm::TypeSize getTypeStoreSizeInBits(Type* type) const { return llvm::TypeSize::getFixed(laid(type)->storeSize * 8); }
    llvm::TypeSize getTypeAllocSize(Type* type) const { return llvm::TypeSize::getFixed(laid(type)->allocSize); }
    llvm::TypeSize getTypeAllocSizeInBits(Type* type) const { return llvm::TypeSize::getFixed(laid(type)->allocSize * 8); }
    llvm::Align getABITypeAlign(Type* type) const { return llvm::Align(uint64_t(1) << laid(type)->abiAlignLog2); }
    llvm::Align getPrefTypeAlign(Type* type) const { return llvm::Align(uint64_t(1) << laid(type)->prefAlignLog2); }
    const StructLayout* getStructLayout(StructType* type) const;
    const StructLayout* getStructLayout(Type* type) const { return getStructLayout(static_cast<StructType*>(type)); }
    // Where LLVM places a global variable (DataLayout::getPreferredAlign).
    llvm::Align getPreferredAlign(const struct GlobalVariable* global) const;
    // The byte offset of a GEP's constant indices into `type` (DataLayout::getIndexedOffsetInType).
    int64_t getIndexedOffsetInType(Type* type, ArrayRef<struct Value*> indices) const;
    unsigned getPointerSize(unsigned = 0) const { return 8; }
    unsigned getPointerSizeInBits(unsigned = 0) const { return 64; }
    unsigned getProgramAddressSpace() const { return 0; }
    unsigned getAllocaAddrSpace() const { return 0; }
    bool isLittleEndian() const { return true; }
    bool isBigEndian() const { return false; }
    // The text of the layout, as kpp's modules write it.
    const char* text() const { return coffNames ? windowsText : elfText; }
    static constexpr const char* elfText = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128";
    static constexpr const char* windowsText = "e-m:w-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128";
    bool coffNames = false; // Windows' (windowsText)

  private:
    static Type* laid(Type* type)
    {
      if (!type->laidOut)
        layOut(type);
      return type;
    }
    Arena* arena;
  };

  // Values.
  struct Value
  {
    // A value's kind, in LLVM's order of its ValueIDs, so that a class is a range of them.
    enum ValueTy : uint8_t
    {
      FunctionVal,
      GlobalAliasVal,
      GlobalIFuncVal,
      GlobalVariableVal,
      BlockAddressVal,
      ConstantExprVal,
      DSOLocalEquivalentVal,
      NoCFIValueVal,
      ConstantPtrAuthVal,
      ConstantArrayVal,
      ConstantStructVal,
      ConstantVectorVal,
      UndefValueVal,
      PoisonValueVal,
      ConstantAggregateZeroVal,
      ConstantDataArrayVal,
      ConstantDataVectorVal,
      ConstantIntVal,
      ConstantFPVal,
      ConstantTargetNoneVal,
      ConstantPointerNullVal,
      ConstantTokenNoneVal,
      ArgumentVal,
      BasicBlockVal,
      MetadataAsValueVal,
      InlineAsmVal,
      MemoryUseVal,
      MemoryDefVal,
      MemoryPhiVal,
      InstructionVal,
    };

    Value(ValueTy kind, Type* type) : kind(kind), type(type) {}

    ValueTy kind;
    uint8_t subclassData = 0; // an instruction's or constant expression's opcode
    uint16_t flags = 0;       // the subclass's (Instruction::Flag...)
    uint32_t uses = 0;        // operands that name it
    Type* type;
    const Instruction* firstUser = nullptr; // the instruction of its first use (instructions' and arguments' uses only)

    ValueTy getValueID() const { return kind; }
    Type* getType() const { return type; }
    bool hasOneUse() const { return uses == 1; }
    bool hasNUses(unsigned n) const { return uses == n; }
    bool hasNUsesOrMore(unsigned n) const { return uses >= n; }
    bool use_empty() const { return uses == 0; }
    unsigned getNumUses() const { return uses; }
    // The user of a value with one use (use_begin()->getUser(), *user_begin() in LLVM's code).
    const Instruction* getSingleUser() const { return uses == 1 ? firstUser : nullptr; }
    // A global value's name; empty for any other value (local values have none in kir).
    llvm::StringRef getName() const;
    bool hasName() const { return !getName().empty(); }
    // (Value::stripPointerCasts: kir has no pointer casts to strip.)
    const Value* stripPointerCasts() const { return this; }
    Value* stripPointerCasts() { return this; }
  };

  struct Constant : Value
  {
    using Value::Value;
    const Constant* stripPointerCasts() const { return this; }
    Constant* stripPointerCasts() { return this; }
    static bool classof(const Value* value) { return value->kind <= ConstantTokenNoneVal; }
    // A constant made only of zeros (Constant::isNullValue).
    bool isNullValue() const;
    bool isZeroValue() const { return isNullValue(); }
    // The element at index i of an aggregate constant, or null (Constant::getAggregateElement).
    Constant* getAggregateElement(unsigned i) const;
  };

  struct ConstantData : Constant
  {
    using Constant::Constant;
    static bool classof(const Value* value) { return value->kind >= UndefValueVal && value->kind <= ConstantTokenNoneVal; }
  };

  struct UndefValue : ConstantData
  {
    using ConstantData::ConstantData;
    static bool classof(const Value* value) { return value->kind == UndefValueVal || value->kind == PoisonValueVal; }
  };

  struct PoisonValue : UndefValue
  {
    using UndefValue::UndefValue;
    static bool classof(const Value* value) { return value->kind == PoisonValueVal; }
  };

  struct ConstantPointerNull : ConstantData
  {
    using ConstantData::ConstantData;
    static bool classof(const Value* value) { return value->kind == ConstantPointerNullVal; }
  };

  struct ConstantTokenNone : ConstantData
  {
    using ConstantData::ConstantData;
    static bool classof(const Value* value) { return value->kind == ConstantTokenNoneVal; }
  };

  struct ConstantAggregateZero : ConstantData
  {
    using ConstantData::ConstantData;
    static bool classof(const Value* value) { return value->kind == ConstantAggregateZeroVal; }
    unsigned getElementCount() const;
  };

  struct ConstantInt : ConstantData
  {
    ConstantInt(Type* type, const llvm::APInt& value) : ConstantData(ConstantIntVal, type), value(value) {}
    llvm::APInt value;

    const llvm::APInt& getValue() const { return value; }
    unsigned getBitWidth() const { return value.getBitWidth(); }
    uint64_t getZExtValue() const { return value.getZExtValue(); }
    int64_t getSExtValue() const { return value.getSExtValue(); }
    uint64_t getLimitedValue(uint64_t limit = ~uint64_t(0)) const { return value.getLimitedValue(limit); }
    bool isZero() const { return value.isZero(); }
    bool isOne() const { return value.isOne(); }
    bool isMinusOne() const { return value.isAllOnes(); }
    bool isNegative() const { return value.isNegative(); }
    IntegerType* getIntegerType() const { return static_cast<IntegerType*>(type); }
    static bool classof(const Value* value) { return value->kind == ConstantIntVal; }
  };

  struct ConstantFP : ConstantData
  {
    ConstantFP(Type* type, const llvm::APFloat& value) : ConstantData(ConstantFPVal, type), value(value) {}
    llvm::APFloat value;

    const llvm::APFloat& getValue() const { return value; }
    const llvm::APFloat& getValueAPF() const { return value; }
    bool isZero() const { return value.isZero(); }
    bool isNegative() const { return value.isNegative(); }
    bool isExactlyValue(double v) const;
    static bool classof(const Value* value) { return value->kind == ConstantFPVal; }
  };

  // A c"..." string or an array or vector of numbers: its elements' bytes in memory order (ConstantDataSequential).
  struct ConstantDataSequential : ConstantData
  {
    ConstantDataSequential(ValueTy kind, Type* type, std::string_view data) : ConstantData(kind, type), data(data) {}
    std::string_view data;

    llvm::StringRef getRawDataValues() const { return llvm::StringRef(data.data(), data.size()); }
    Type* getElementType() const { return type->element; }
    unsigned getNumElements() const { return unsigned(type->elements); }
    uint64_t getElementByteSize() const;
    uint64_t getElementAsInteger(unsigned i) const;
    double getElementAsDouble(unsigned i) const;
    float getElementAsFloat(unsigned i) const;
    bool isString() const { return type->element->isIntegerTy(8); }
    llvm::StringRef getAsString() const { return getRawDataValues(); }
    static bool classof(const Value* value) { return value->kind == ConstantDataArrayVal || value->kind == ConstantDataVectorVal; }
  };

  struct ConstantDataArray : ConstantDataSequential
  {
    using ConstantDataSequential::ConstantDataSequential;
    static bool classof(const Value* value) { return value->kind == ConstantDataArrayVal; }
  };

  struct ConstantDataVector : ConstantDataSequential
  {
    using ConstantDataSequential::ConstantDataSequential;
    static bool classof(const Value* value) { return value->kind == ConstantDataVectorVal; }
  };

  // A constant whose operands are constants: an aggregate or an expression.
  struct ConstantWithOperands : Constant
  {
    ConstantWithOperands(ValueTy kind, Type* type, Constant** operands, unsigned count)
      : Constant(kind, type), operandList(operands), operandCount(count) {}
    Constant** operandList;
    unsigned operandCount;

    unsigned getNumOperands() const { return operandCount; }
    Constant* getOperand(unsigned i) const { return operandList[i]; }
    ArrayRef<Constant*> operands() const { return ArrayRef<Constant*>(operandList, operandCount); }
    Constant* const* op_begin() const { return operandList; }
    Constant* const* op_end() const { return operandList + operandCount; }
    static bool classof(const Value* value) { return value->kind >= ConstantExprVal && value->kind <= ConstantVectorVal; }
  };

  struct ConstantAggregate : ConstantWithOperands
  {
    using ConstantWithOperands::ConstantWithOperands;
    static bool classof(const Value* value) { return value->kind >= ConstantArrayVal && value->kind <= ConstantVectorVal; }
  };

  struct ConstantArray : ConstantAggregate
  {
    using ConstantAggregate::ConstantAggregate;
    ArrayType* getType() const { return static_cast<ArrayType*>(type); }
    static bool classof(const Value* value) { return value->kind == ConstantArrayVal; }
  };

  struct ConstantStruct : ConstantAggregate
  {
    using ConstantAggregate::ConstantAggregate;
    StructType* getType() const { return static_cast<StructType*>(type); }
    static bool classof(const Value* value) { return value->kind == ConstantStructVal; }
  };

  struct ConstantVector : ConstantAggregate
  {
    using ConstantAggregate::ConstantAggregate;
    FixedVectorType* getType() const { return static_cast<FixedVectorType*>(type); }
    static bool classof(const Value* value) { return value->kind == ConstantVectorVal; }
  };

  struct GlobalValue;

  // A constant expression (`getelementptr (...)`, `ptrtoint (...)`, ...): an opcode of Instruction's, the operands, and
  // what its instruction would have besides (a GEP's source element type and inbounds, a compare's predicate).
  struct ConstantExpr : ConstantWithOperands
  {
    ConstantExpr(Type* type, unsigned opcode, Constant** operands, unsigned count)
      : ConstantWithOperands(ConstantExprVal, type, operands, count)
    {
      subclassData = uint8_t(opcode);
    }
    Type* sourceElementType = nullptr; // a GEP's
    bool inBounds = false;
    uint16_t predicate = 0;

    unsigned getOpcode() const { return subclassData; }
    bool isCast() const;
    // The expression as an instruction of `function`, which the caller places (ConstantExpr::getAsInstruction).
    Instruction* getAsInstruction(Function& function) const;
    static bool classof(const Value* value) { return value->kind == ConstantExprVal; }
  };

  // LLVM's GEPOperator and PtrToIntOperator over a constant expression or an instruction.
  struct Operator
  {
    static unsigned getOpcode(const Value* value);
  };

  struct InlineAsm : Value
  {
    InlineAsm(Type* pointerType, FunctionType* functionType, std::string_view text, std::string_view constraints)
      : Value(InlineAsmVal, pointerType), functionType(functionType), text(text), constraints(constraints) {}
    FunctionType* functionType;
    std::string_view text;
    std::string_view constraints;
    bool sideEffects = false;
    bool alignStack = false;
    bool intelDialect = false;
    bool canThrow = false;

    llvm::StringRef getAsmString() const { return llvm::StringRef(text.data(), text.size()); }
    llvm::StringRef getConstraintString() const { return llvm::StringRef(constraints.data(), constraints.size()); }
    FunctionType* getFunctionType() const { return functionType; }
    bool hasSideEffects() const { return sideEffects; }
    bool isAlignStack() const { return alignStack; }
    bool canThrowExceptions() const { return canThrow; }
    static bool classof(const Value* value) { return value->kind == InlineAsmVal; }
  };

  // Metadata as a value: a debug intrinsic's or llvm.* call's operand (`metadata !12`). Debug records are not
  // instructions in kir: KirDebug reads them.
  struct MetadataAsValue : Value
  {
    MetadataAsValue(Type* type, uint32_t node) : Value(MetadataAsValueVal, type), node(node) {}
    uint32_t node; // the node's number, ~0u for an inline one (`metadata !{}`, `metadata i32 0`)
    static bool classof(const Value* value) { return value->kind == MetadataAsValueVal; }
  };

  // Attributes: the ones that change code: parameter passing, a call's effects that the back end reads.
  struct Attribute
  {
    enum AttrKind : uint8_t
    {
      None,
      ZExt,
      SExt,
      InReg,
      ByVal,
      StructRet,
      NoAlias,
      NoCapture,
      NonNull,
      NoUndef,
      Returned,
      SwiftSelf,
      SwiftError,
      ImmArg,
      Alignment,
      StackAlignment,
      Dereferenceable,
      DereferenceableOrNull,
      ReadOnly,
      ReadNone,
      WriteOnly,
      NoReturn,
      NoUnwind,
      ReturnsTwice,
      UWTable,
      NoInline,
      AlwaysInline,
      OptimizeNone,
      Naked,
      Cold,
      Hot,
      NoRedZone,
      StackProtect,
      StackProtectReq,
      StackProtectStrong,
      NoBuiltin,
      Builtin,
      NoDuplicate,
      Convergent,
      WillReturn,
      MustProgress,
      NoFree,
      NoSync,
      NoRecurse,
      NoMerge,
      Speculatable,
      NoCfCheck,
      NullPointerIsValid,
      Memory,
      AllocSize,
      AllocKind,
      AllocAlign,
      AllocatedPointer,
      InAlloca,
      Preallocated,
      ElementType,
      NoFPClass,
      Range,
      Initializes,
      Writable,
      DeadOnUnwind,
      NoImplicitFloat,
      MinSize,
      OptimizeForSize,
      SanitizeAddress,
      Count,
    };
  };

  // One parameter's or the result's attributes, or a function's.
  struct AttributeSet
  {
    uint64_t kinds = 0; // bit per AttrKind (Count < 64)
    Type* byValType = nullptr;   // byval(T), sret(T), elementtype(T), preallocated(T), inalloca(T)
    uint64_t alignment = 0;      // align N (in bytes, 0 for none)
    uint64_t stackAlignment = 0; // alignstack(N)
    uint64_t dereferenceable = 0;

    bool hasAttribute(Attribute::AttrKind kind) const { return (kinds >> kind) & 1; }
    void add(Attribute::AttrKind kind) { kinds |= uint64_t(1) << kind; }
    bool empty() const { return kinds == 0; }
  };

  // A function's or a call's attributes: the function's, the result's and each parameter's.
  struct AttributeList
  {
    AttributeSet* sets = nullptr; // [0] the function's, [1] the result's, [2 + i] parameter i's
    unsigned count = 0;           // 2 + the parameters given any

    const AttributeSet* fnAttrs() const { return count > 0 ? &sets[0] : nullptr; }
    const AttributeSet* retAttrs() const { return count > 1 ? &sets[1] : nullptr; }
    const AttributeSet* paramAttrs(unsigned i) const { return 2 + i < count ? &sets[2 + i] : nullptr; }
    bool hasFnAttr(Attribute::AttrKind kind) const { return count > 0 && sets[0].hasAttribute(kind); }
    bool hasRetAttr(Attribute::AttrKind kind) const { return count > 1 && sets[1].hasAttribute(kind); }
    bool hasParamAttr(unsigned i, Attribute::AttrKind kind) const { return 2 + i < count && sets[2 + i].hasAttribute(kind); }
    Type* getParamByValType(unsigned i) const { return 2 + i < count ? sets[2 + i].byValType : nullptr; }
    Type* getParamStructRetType(unsigned i) const { return 2 + i < count ? sets[2 + i].byValType : nullptr; }
    llvm::MaybeAlign getParamAlignment(unsigned i) const
    {
      return 2 + i < count && sets[2 + i].alignment ? llvm::MaybeAlign(sets[2 + i].alignment) : llvm::MaybeAlign();
    }
    llvm::MaybeAlign getParamStackAlignment(unsigned i) const
    {
      return 2 + i < count && sets[2 + i].stackAlignment ? llvm::MaybeAlign(sets[2 + i].stackAlignment) : llvm::MaybeAlign();
    }
  };

  // Linkage, visibility and the like, as LLVM numbers them.
  struct GlobalValue : Constant
  {
    enum LinkageTypes : uint8_t
    {
      ExternalLinkage = 0,
      AvailableExternallyLinkage,
      LinkOnceAnyLinkage,
      LinkOnceODRLinkage,
      WeakAnyLinkage,
      WeakODRLinkage,
      AppendingLinkage,
      InternalLinkage,
      PrivateLinkage,
      ExternalWeakLinkage,
      CommonLinkage,
    };
    enum VisibilityTypes : uint8_t
    {
      DefaultVisibility = 0,
      HiddenVisibility,
      ProtectedVisibility,
    };
    enum DLLStorageClassTypes : uint8_t
    {
      DefaultStorageClass = 0,
      DLLImportStorageClass = 1,
      DLLExportStorageClass = 2,
    };
    enum ThreadLocalMode : uint8_t
    {
      NotThreadLocal = 0,
      GeneralDynamicTLSModel,
      LocalDynamicTLSModel,
      InitialExecTLSModel,
      LocalExecTLSModel,
    };
    enum class UnnamedAddr : uint8_t
    {
      None,
      Local,
      Global,
    };

    GlobalValue(ValueTy kind, Type* pointerType, Type* valueType, std::string_view name)
      : Constant(kind, pointerType), valueType(valueType), name(name) {}

    Type* valueType;
    std::string_view name;
    Module* parent = nullptr;
    LinkageTypes linkage = ExternalLinkage;
    VisibilityTypes visibility = DefaultVisibility;
    DLLStorageClassTypes dllStorage = DefaultStorageClass;
    ThreadLocalMode threadLocal = NotThreadLocal;
    UnnamedAddr unnamedAddr = UnnamedAddr::None;
    bool dsoLocal = false;
    uint32_t index = 0; // its place in the module's list of its kind
    // Its line in the module's text (KirSlice.cpp): a variable's or an alias's whole line, a function's `define` (up to
    // its body's `{`) or `declare` line.
    std::string_view line;
    // Read from pieces (ModulePieces): the base its piece's own metadata ids are numbered from (its line's, a function's
    // body's: Module::referenceAt), 0 where they are the module's.
    uint32_t textBase = 0;

    llvm::StringRef getName() const { return llvm::StringRef(name.data(), name.size()); }
    Type* getValueType() const { return valueType; }
    Module* getParent() const { return parent; }
    LinkageTypes getLinkage() const { return linkage; }
    void setLinkage(LinkageTypes l) { linkage = l; }
    VisibilityTypes getVisibility() const { return visibility; }
    bool hasDefaultVisibility() const { return visibility == DefaultVisibility; }
    bool hasHiddenVisibility() const { return visibility == HiddenVisibility; }
    bool hasProtectedVisibility() const { return visibility == ProtectedVisibility; }
    bool isDSOLocal() const { return dsoLocal; }
    bool isThreadLocal() const { return threadLocal != NotThreadLocal; }
    ThreadLocalMode getThreadLocalMode() const { return threadLocal; }
    UnnamedAddr getUnnamedAddr() const { return unnamedAddr; }
    bool hasGlobalUnnamedAddr() const { return unnamedAddr == UnnamedAddr::Global; }
    bool hasAtLeastLocalUnnamedAddr() const { return unnamedAddr != UnnamedAddr::None; }
    bool hasExternalLinkage() const { return linkage == ExternalLinkage; }
    bool hasAvailableExternallyLinkage() const { return linkage == AvailableExternallyLinkage; }
    bool hasLinkOnceLinkage() const { return linkage == LinkOnceAnyLinkage || linkage == LinkOnceODRLinkage; }
    bool hasLinkOnceODRLinkage() const { return linkage == LinkOnceODRLinkage; }
    bool hasWeakLinkage() const { return linkage == WeakAnyLinkage || linkage == WeakODRLinkage; }
    bool hasWeakODRLinkage() const { return linkage == WeakODRLinkage; }
    bool hasAppendingLinkage() const { return linkage == AppendingLinkage; }
    bool hasInternalLinkage() const { return linkage == InternalLinkage; }
    bool hasPrivateLinkage() const { return linkage == PrivateLinkage; }
    bool hasLocalLinkage() const { return linkage == InternalLinkage || linkage == PrivateLinkage; }
    bool hasExternalWeakLinkage() const { return linkage == ExternalWeakLinkage; }
    bool hasCommonLinkage() const { return linkage == CommonLinkage; }
    bool isWeakForLinker() const { return isWeakForLinker(linkage); }
    static bool isWeakForLinker(LinkageTypes linkage)
    {
      return linkage == WeakAnyLinkage || linkage == WeakODRLinkage || linkage == LinkOnceAnyLinkage ||
             linkage == LinkOnceODRLinkage || linkage == CommonLinkage || linkage == ExternalWeakLinkage;
    }
    static bool isLocalLinkage(LinkageTypes linkage) { return linkage == InternalLinkage || linkage == PrivateLinkage; }
    static bool isExternalLinkage(LinkageTypes linkage) { return linkage == ExternalLinkage; }
    // Whether a reference may go through a local alias of the symbol (GlobalValue::canBenefitFromLocalAlias).
    bool canBenefitFromLocalAlias() const;
    bool isDiscardableIfUnused() const
    {
      return linkage == LinkOnceAnyLinkage || linkage == LinkOnceODRLinkage || linkage == InternalLinkage ||
             linkage == PrivateLinkage || linkage == AvailableExternallyLinkage;
    }
    bool isDeclaration() const;
    bool isDeclarationForLinker() const { return linkage == AvailableExternallyLinkage || isDeclaration(); }
    bool isIntrinsic() const { return name.size() > 5 && memcmp(name.data(), "llvm.", 5) == 0; }
    // The comdat of a function or a global variable, an alias's that of the object it names (GlobalValue::getComdat).
    struct Comdat* getComdat() const;
    static bool classof(const Value* value) { return value->kind <= GlobalVariableVal; }
  };

  struct Comdat
  {
    enum SelectionKind : uint8_t
    {
      Any,
      ExactMatch,
      Largest,
      NoDeduplicate,
      SameSize,
    };
    std::string_view name;
    SelectionKind selection = Any;

    llvm::StringRef getName() const { return llvm::StringRef(name.data(), name.size()); }
    SelectionKind getSelectionKind() const { return selection; }
  };

  struct GlobalObject : GlobalValue
  {
    using GlobalValue::GlobalValue;
    std::string_view section;
    Comdat* comdat = nullptr;
    llvm::MaybeAlign alignment;
    uint32_t debug = 0; // its !dbg node's number (0 for none)

    bool hasSection() const { return !section.empty(); }
    llvm::StringRef getSection() const { return llvm::StringRef(section.data(), section.size()); }
    Comdat* getComdat() const { return comdat; }
    bool hasComdat() const { return comdat != nullptr; }
    llvm::MaybeAlign getAlign() const { return alignment; }
    void setAlignment(llvm::MaybeAlign a) { alignment = a; }
    static bool classof(const Value* value) { return value->kind == FunctionVal || value->kind == GlobalVariableVal; }
  };



  struct GlobalVariable : GlobalObject
  {
    GlobalVariable(Type* pointerType, Type* valueType, std::string_view name)
      : GlobalObject(GlobalVariableVal, pointerType, valueType, name) {}
    Constant* initializer = nullptr;
    bool constant = false;
    bool externallyInitialized = false;
    // The global's !dbg attachments (DIGlobalVariableExpression numbers): a global may have several.
    uint32_t* debugExpressions = nullptr;
    unsigned debugExpressionCount = 0;
    std::string_view initializerText; // its initializer as written (in line)

    bool hasInitializer() const { return initializer != nullptr; }
    Constant* getInitializer() const { return initializer; }
    bool isConstant() const { return constant; }
    bool isExternallyInitialized() const { return externallyInitialized; }
    static bool classof(const Value* value) { return value->kind == GlobalVariableVal; }
  };

  struct GlobalAlias : GlobalValue
  {
    GlobalAlias(Type* pointerType, Type* valueType, std::string_view name)
      : GlobalValue(GlobalAliasVal, pointerType, valueType, name) {}
    Constant* aliasee = nullptr;

    Constant* getAliasee() const { return aliasee; }
    // The global object the alias names, through constant expressions (GlobalAlias::getAliaseeObject).
    const GlobalObject* getAliaseeObject() const;
    static bool classof(const Value* value) { return value->kind == GlobalAliasVal; }
  };

  // Calling conventions, as LLVM numbers them (those kpp's modules name).
  namespace CallingConv
  {
    using ID = unsigned;
    enum : unsigned
    {
      C = 0,
      Fast = 8,
      Cold = 9,
      X86_StdCall = 64,
      X86_FastCall = 65,
      X86_ThisCall = 70,
      X86_64_SysV = 78,
      Win64 = 79,
      X86_VectorCall = 80,
    };
  }

  struct Argument : Value
  {
    Argument(Type* type, Function* parent, unsigned number) : Value(ArgumentVal, type), parent(parent), number(number) {}
    Function* parent;
    unsigned number;
    std::string_view name; // as the function's header names it (the reader's: getName gives none)

    unsigned getArgNo() const { return number; }
    Function* getParent() const { return parent; }
    bool hasAttribute(Attribute::AttrKind kind) const;
    bool hasByValAttr() const { return hasAttribute(Attribute::ByVal); }
    bool hasStructRetAttr() const { return hasAttribute(Attribute::StructRet); }
    Type* getParamByValType() const;
    llvm::MaybeAlign getParamAlign() const;
    static bool classof(const Value* value) { return value->kind == ArgumentVal; }
  };

  // Intrinsics: the llvm.* functions kpp's modules call, by a number of their own (Function::getIntrinsicID).
  namespace Intrinsic
  {
    enum ID : uint16_t
    {
      not_intrinsic = 0,
#define KIR_INTRINSIC(id, name) id,
#include "KirIntrinsics.def"
#undef KIR_INTRINSIC
      num_intrinsics,
    };
    // The ID of a function named `name` (llvm.memcpy.p0.p0.i64 is memcpy), not_intrinsic for any other.
    ID lookup(std::string_view name);
    const char* baseName(ID id);
  }

  struct BasicBlock;

  struct Function : GlobalObject
  {
    Function(Type* pointerType, FunctionType* type, std::string_view name)
      : GlobalObject(FunctionVal, pointerType, type, name) {}

    CallingConv::ID callingConv = CallingConv::C;
    AttributeList attributes;
    Constant* personality = nullptr;
    Argument* args = nullptr;
    unsigned argCount = 0;
    BasicBlock** blockList = nullptr;
    unsigned blockCount = 0;
    struct DebugRecord* debugRecords = nullptr; // in the order of the text
    unsigned debugRecordCount = 0;
    Intrinsic::ID intrinsic = Intrinsic::not_intrinsic;
    bool defined = false;           // a define (its body maybe not read yet: body)
    std::string_view body;          // the text of its body, `{` to `}`, read when asked (Module::readBody)
    uint32_t afterParameters = 0;   // where its line goes on after its parameters' `)`
    // What its body has, found while reading it.
    bool hasVectors = false;
    bool callsReturnsTwice = false;
    bool hasInlineAsm = false;

    FunctionType* getFunctionType() const { return static_cast<FunctionType*>(valueType); }
    Type* getReturnType() const { return getFunctionType()->getReturnType(); }
    bool isVarArg() const { return getFunctionType()->isVarArg(); }
    CallingConv::ID getCallingConv() const { return callingConv; }
    const AttributeList& getAttributes() const { return attributes; }
    bool hasFnAttribute(Attribute::AttrKind kind) const { return attributes.hasFnAttr(kind); }
    bool hasParamAttribute(unsigned i, Attribute::AttrKind kind) const { return attributes.hasParamAttr(i, kind); }
    bool hasRetAttribute(Attribute::AttrKind kind) const { return attributes.hasRetAttr(kind); }
    Type* getParamByValType(unsigned i) const { return attributes.getParamByValType(i); }
    llvm::MaybeAlign getParamAlign(unsigned i) const { return attributes.getParamAlignment(i); }
    llvm::MaybeAlign getParamStackAlign(unsigned i) const { return attributes.getParamStackAlignment(i); }
    bool hasPersonalityFn() const { return personality != nullptr; }
    Constant* getPersonalityFn() const { return personality; }
    bool doesNotThrow() const { return hasFnAttribute(Attribute::NoUnwind); }
    bool doesNotReturn() const { return hasFnAttribute(Attribute::NoReturn); }
    bool hasUWTable() const { return hasFnAttribute(Attribute::UWTable); }
    // Function::needsUnwindTableEntry
    bool needsUnwindTableEntry() const { return hasUWTable() || !doesNotThrow() || hasPersonalityFn(); }
    unsigned arg_size() const { return argCount; }
    Argument* getArg(unsigned i) const { return &args[i]; }
    llvm::ArrayRef<Argument> argList() const { return llvm::ArrayRef<Argument>(args, argCount); }
    Argument* arg_begin() const { return args; }
    Argument* arg_end() const { return args + argCount; }
    bool isIntrinsic() const { return intrinsic != Intrinsic::not_intrinsic || GlobalValue::isIntrinsic(); }
    Intrinsic::ID getIntrinsicID() const { return intrinsic; }
    size_t size() const { return blockCount; }
    bool empty() const { return blockCount == 0; }
    BasicBlock& getEntryBlock() const { return *blockList[0]; }
    unsigned getMaxBlockNumber() const { return blockCount; }
    // `for (BasicBlock& block : function)`, as LLVM's.
    struct iterator
    {
      BasicBlock* const* at;
      BasicBlock& operator*() const { return **at; }
      BasicBlock* operator->() const { return *at; }
      iterator& operator++()
      {
        ++at;
        return *this;
      }
      bool operator==(const iterator& other) const { return at == other.at; }
      bool operator!=(const iterator& other) const { return at != other.at; }
    };
    iterator begin() const { return iterator{blockList}; }
    iterator end() const { return iterator{blockList + blockCount}; }
    ArrayRef<BasicBlock*> blocks() const { return ArrayRef<BasicBlock*>(blockList, blockCount); }
    static bool classof(const Value* value) { return value->kind == FunctionVal; }
  };

  // Instructions.
  struct Instruction : Value
  {
    // Opcodes, as LLVM 19 numbers them (Instruction.def).
    enum Opcode : uint8_t
    {
      Ret = 1,
      Br,
      Switch,
      IndirectBr,
      Invoke,
      Resume,
      Unreachable,
      CleanupRet,
      CatchRet,
      CatchSwitch,
      CallBr,
      FNeg,
      Add,
      FAdd,
      Sub,
      FSub,
      Mul,
      FMul,
      UDiv,
      SDiv,
      FDiv,
      URem,
      SRem,
      FRem,
      Shl,
      LShr,
      AShr,
      And,
      Or,
      Xor,
      Alloca,
      Load,
      Store,
      GetElementPtr,
      Fence,
      AtomicCmpXchg,
      AtomicRMW,
      Trunc,
      ZExt,
      SExt,
      FPToUI,
      FPToSI,
      UIToFP,
      SIToFP,
      FPTrunc,
      FPExt,
      PtrToInt,
      IntToPtr,
      BitCast,
      AddrSpaceCast,
      CleanupPad,
      CatchPad,
      ICmp,
      FCmp,
      PHI,
      Call,
      Select,
      UserOp1,
      UserOp2,
      VAArg,
      ExtractElement,
      InsertElement,
      ShuffleVector,
      ExtractValue,
      InsertValue,
      LandingPad,
      Freeze,
      OpcodeCount,
    };
    // Instruction::flags bits.
    enum Flag : uint16_t
    {
      FlagVolatile = 1,
      FlagInBounds = 2,       // a GEP's
      FlagTail = 4,           // a call's tail or musttail
      FlagMustTail = 8,
      FlagCleanup = 16,       // a landingpad's
      FlagWeak = 32,          // a cmpxchg's
      FlagNoUnwindCall = 64,
    };

    Instruction(Type* type, unsigned opcode, BasicBlock* parent) : Value(InstructionVal, type), parent(parent)
    {
      subclassData = uint8_t(opcode);
    }

    BasicBlock* parent;
    Instruction* prev = nullptr;
    Instruction* next = nullptr;
    Value** operandList = nullptr;
    uint32_t operandCount = 0;
    uint32_t debugLocation = 0; // its !dbg DILocation's number, 0 for none
    uint32_t number = 0;        // TPDE's value number (val_idx_for_inst in tpde-llvm)
    uint32_t at = 0;            // where its text starts in its function's body (Function::body)

    unsigned getOpcode() const { return subclassData; }
    const char* getOpcodeName() const { return opcodeName(getOpcode()); }
    static const char* opcodeName(unsigned opcode);
    BasicBlock* getParent() const { return parent; }
    Function* getFunction() const;
    unsigned getNumOperands() const { return operandCount; }
    Value* getOperand(unsigned i) const { return operandList[i]; }
    void setOperand(unsigned i, Value* value) { operandList[i] = value; }
    ArrayRef<Value*> operands() const { return ArrayRef<Value*>(operandList, operandCount); }
    Value** op_begin() const { return operandList; }
    Value** op_end() const { return operandList + operandCount; }
    Instruction* getNextNode() const { return next; }
    Instruction* getPrevNode() const { return prev; }
    bool isTerminator() const { return getOpcode() >= Ret && getOpcode() <= CallBr; }
    bool isBinaryOp() const { return getOpcode() >= Add && getOpcode() <= Xor; }
    bool isUnaryOp() const { return getOpcode() == FNeg; }
    bool isCast() const { return getOpcode() >= Trunc && getOpcode() <= AddrSpaceCast; }
    bool isShift() const { return getOpcode() >= Shl && getOpcode() <= AShr; }
    bool isVolatile() const { return flags & FlagVolatile; }
    bool isAtomic() const;
    bool mayThrow() const;
    // The successors of a terminator.
    unsigned getNumSuccessors() const;
    BasicBlock* getSuccessor(unsigned i) const;
    static bool classof(const Value* value) { return value->kind == InstructionVal; }
  };

  // Each instruction's extra data lives in its subclass; none has a destructor (the arena frees them).
  struct UnaryInstruction : Instruction
  {
    using Instruction::Instruction;
    static bool classof(const Value* value);
  };

  struct UnaryOperator : UnaryInstruction
  {
    using UnaryInstruction::UnaryInstruction;
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == FNeg; }
  };

  struct BinaryOperator : Instruction
  {
    using Instruction::Instruction;
    static bool classof(const Value* value)
    {
      return value->kind == InstructionVal && value->subclassData >= Add && value->subclassData <= Xor;
    }
  };

  struct CastInst : UnaryInstruction
  {
    using UnaryInstruction::UnaryInstruction;
    Type* getSrcTy() const { return getOperand(0)->getType(); }
    Type* getDestTy() const { return getType(); }
    static bool classof(const Value* value)
    {
      return value->kind == InstructionVal && value->subclassData >= Trunc && value->subclassData <= AddrSpaceCast;
    }
  };

#define KIR_CAST(Name, Op) \
  struct Name : CastInst \
  { \
    using CastInst::CastInst; \
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Op; } \
  };
  KIR_CAST(TruncInst, Trunc)
  KIR_CAST(ZExtInst, ZExt)
  KIR_CAST(SExtInst, SExt)
  KIR_CAST(FPToUIInst, FPToUI)
  KIR_CAST(FPToSIInst, FPToSI)
  KIR_CAST(UIToFPInst, UIToFP)
  KIR_CAST(SIToFPInst, SIToFP)
  KIR_CAST(FPTruncInst, FPTrunc)
  KIR_CAST(FPExtInst, FPExt)
  KIR_CAST(PtrToIntInst, PtrToInt)
  KIR_CAST(IntToPtrInst, IntToPtr)
  KIR_CAST(BitCastInst, BitCast)
#undef KIR_CAST

  struct AllocaInst : UnaryInstruction
  {
    AllocaInst(Type* pointerType, BasicBlock* parent) : UnaryInstruction(pointerType, Alloca, parent) {}
    Type* allocatedType = nullptr;
    llvm::Align align;

    Type* getAllocatedType() const { return allocatedType; }
    const Value* getArraySize() const { return getOperand(0); }
    Value* getArraySize() { return getOperand(0); }
    llvm::Align getAlign() const { return align; }
    bool isArrayAllocation() const;
    // In the entry block, of a constant size (AllocaInst::isStaticAlloca).
    bool isStaticAlloca() const;
    // Its size in bytes, when constant (AllocaInst::getAllocationSize).
    std::optional<llvm::TypeSize> getAllocationSize(const DataLayout& layout) const;
    unsigned getAddressSpace() const { return 0; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Alloca; }
  };

  struct MemoryInstruction : Instruction
  {
    using Instruction::Instruction;
    llvm::Align align;
    llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
    uint8_t syncScope = 1; // 0 singlethread, 1 system (LLVM's SyncScope::ID)

    llvm::Align getAlign() const { return align; }
    llvm::AtomicOrdering getOrdering() const { return ordering; }
    uint8_t getSyncScopeID() const { return syncScope; }
    bool isSimple() const { return !isVolatile() && ordering == llvm::AtomicOrdering::NotAtomic; }
    bool isUnordered() const
    {
      return (ordering == llvm::AtomicOrdering::NotAtomic || ordering == llvm::AtomicOrdering::Unordered) && !isVolatile();
    }
  };

  struct LoadInst : MemoryInstruction
  {
    LoadInst(Type* type, BasicBlock* parent) : MemoryInstruction(type, Load, parent) {}
    Value* getPointerOperand() const { return getOperand(0); }
    unsigned getPointerAddressSpace() const { return 0; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Load; }
  };

  struct StoreInst : MemoryInstruction
  {
    StoreInst(Type* voidType, BasicBlock* parent) : MemoryInstruction(voidType, Store, parent) {}
    Value* getValueOperand() const { return getOperand(0); }
    Value* getPointerOperand() const { return getOperand(1); }
    unsigned getPointerAddressSpace() const { return 0; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Store; }
  };

  struct FenceInst : MemoryInstruction
  {
    FenceInst(Type* voidType, BasicBlock* parent) : MemoryInstruction(voidType, Fence, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Fence; }
  };

  struct AtomicCmpXchgInst : MemoryInstruction
  {
    AtomicCmpXchgInst(Type* type, BasicBlock* parent) : MemoryInstruction(type, AtomicCmpXchg, parent) {}
    llvm::AtomicOrdering failureOrdering = llvm::AtomicOrdering::NotAtomic;

    Value* getPointerOperand() const { return getOperand(0); }
    Value* getCompareOperand() const { return getOperand(1); }
    Value* getNewValOperand() const { return getOperand(2); }
    llvm::AtomicOrdering getSuccessOrdering() const { return ordering; }
    llvm::AtomicOrdering getFailureOrdering() const { return failureOrdering; }
    llvm::AtomicOrdering getMergedOrdering() const;
    bool isWeak() const { return flags & FlagWeak; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == AtomicCmpXchg; }
  };

  struct AtomicRMWInst : MemoryInstruction
  {
    enum BinOp : uint8_t
    {
      Xchg,
      Add,
      Sub,
      And,
      Nand,
      Or,
      Xor,
      Max,
      Min,
      UMax,
      UMin,
      FAdd,
      FSub,
      FMax,
      FMin,
      UIncWrap,
      UDecWrap,
    };
    AtomicRMWInst(Type* type, BasicBlock* parent) : MemoryInstruction(type, AtomicRMW, parent) {}
    BinOp operation = Xchg;

    BinOp getOperation() const { return operation; }
    Value* getPointerOperand() const { return getOperand(0); }
    Value* getValOperand() const { return getOperand(1); }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == AtomicRMW; }
  };

  struct GetElementPtrInst : Instruction
  {
    GetElementPtrInst(Type* pointerType, BasicBlock* parent) : Instruction(pointerType, GetElementPtr, parent) {}
    Type* sourceElementType = nullptr;

    Type* getSourceElementType() const { return sourceElementType; }
    Value* getPointerOperand() const { return getOperand(0); }
    ArrayRef<Value*> indices() const { return ArrayRef<Value*>(operandList + 1, operandCount - 1); }
    unsigned getNumIndices() const { return operandCount - 1; }
    bool isInBounds() const { return flags & FlagInBounds; }
    bool hasAllZeroIndices() const;
    bool hasAllConstantIndices() const;
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == GetElementPtr; }
  };

  struct CmpInst : Instruction
  {
    // Predicates, as LLVM numbers them.
    enum Predicate : uint8_t
    {
      FCMP_FALSE = 0,
      FCMP_OEQ = 1,
      FCMP_OGT = 2,
      FCMP_OGE = 3,
      FCMP_OLT = 4,
      FCMP_OLE = 5,
      FCMP_ONE = 6,
      FCMP_ORD = 7,
      FCMP_UNO = 8,
      FCMP_UEQ = 9,
      FCMP_UGT = 10,
      FCMP_UGE = 11,
      FCMP_ULT = 12,
      FCMP_ULE = 13,
      FCMP_UNE = 14,
      FCMP_TRUE = 15,
      FIRST_FCMP_PREDICATE = FCMP_FALSE,
      LAST_FCMP_PREDICATE = FCMP_TRUE,
      ICMP_EQ = 32,
      ICMP_NE = 33,
      ICMP_UGT = 34,
      ICMP_UGE = 35,
      ICMP_ULT = 36,
      ICMP_ULE = 37,
      ICMP_SGT = 38,
      ICMP_SGE = 39,
      ICMP_SLT = 40,
      ICMP_SLE = 41,
      FIRST_ICMP_PREDICATE = ICMP_EQ,
      LAST_ICMP_PREDICATE = ICMP_SLE,
      BAD_ICMP_PREDICATE = ICMP_SLE + 1,
    };
    CmpInst(Type* type, unsigned opcode, BasicBlock* parent) : Instruction(type, opcode, parent) {}
    Predicate predicate = ICMP_EQ;

    Predicate getPredicate() const { return predicate; }
    static bool isSigned(Predicate p) { return p >= ICMP_SGT && p <= ICMP_SLE; }
    static bool isUnsigned(Predicate p) { return p >= ICMP_UGT && p <= ICMP_ULE; }
    bool isSigned() const { return isSigned(predicate); }
    bool isUnsigned() const { return isUnsigned(predicate); }
    bool isEquality() const { return predicate == ICMP_EQ || predicate == ICMP_NE; }
    static Predicate getSwappedPredicate(Predicate p);
    static Predicate getInversePredicate(Predicate p);
    Predicate getSwappedPredicate() const { return getSwappedPredicate(predicate); }
    Predicate getInversePredicate() const { return getInversePredicate(predicate); }
    static bool classof(const Value* value)
    {
      return value->kind == InstructionVal && (value->subclassData == ICmp || value->subclassData == FCmp);
    }
  };

  struct ICmpInst : CmpInst
  {
    ICmpInst(Type* type, BasicBlock* parent) : CmpInst(type, ICmp, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == ICmp; }
  };

  struct FCmpInst : CmpInst
  {
    FCmpInst(Type* type, BasicBlock* parent) : CmpInst(type, FCmp, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == FCmp; }
  };

  struct SelectInst : Instruction
  {
    SelectInst(Type* type, BasicBlock* parent) : Instruction(type, Select, parent) {}
    Value* getCondition() const { return getOperand(0); }
    Value* getTrueValue() const { return getOperand(1); }
    Value* getFalseValue() const { return getOperand(2); }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Select; }
  };

  struct PHINode : Instruction
  {
    PHINode(Type* type, BasicBlock* parent) : Instruction(type, PHI, parent) {}
    BasicBlock** incomingBlocks = nullptr; // beside the operands, one each

    unsigned getNumIncomingValues() const { return operandCount; }
    Value* getIncomingValue(unsigned i) const { return operandList[i]; }
    void setIncomingValue(unsigned i, Value* value) { operandList[i] = value; }
    BasicBlock* getIncomingBlock(unsigned i) const { return incomingBlocks[i]; }
    void setIncomingBlock(unsigned i, BasicBlock* block) { incomingBlocks[i] = block; }
    BasicBlock** block_begin() const { return incomingBlocks; }
    BasicBlock** block_end() const { return incomingBlocks + operandCount; }
    int getBasicBlockIndex(const BasicBlock* block) const
    {
      for (unsigned i = 0; i < operandCount; ++i)
        if (incomingBlocks[i] == block)
          return int(i);
      return -1;
    }
    Value* getIncomingValueForBlock(const BasicBlock* block) const
    {
      int i = getBasicBlockIndex(block);
      return i < 0 ? nullptr : operandList[i];
    }
    // Every incoming value from `block` (a block may be named for several edges)
    void setIncomingValueForBlock(const BasicBlock* block, Value* value)
    {
      for (unsigned i = 0; i < operandCount; ++i)
        if (incomingBlocks[i] == block)
          operandList[i] = value;
    }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == PHI; }
  };

  // A call or an invoke: the arguments, then (for an invoke) nothing more; the callee is kept apart (calledOperand), as
  // the destinations of an invoke are.
  struct CallBase : Instruction
  {
    CallBase(Type* type, unsigned opcode, BasicBlock* parent) : Instruction(type, opcode, parent) {}
    FunctionType* functionType = nullptr;
    Value* callee = nullptr;
    CallingConv::ID callingConv = CallingConv::C;
    AttributeList attributes;
    bool bundles = false;
    Value* funclet = nullptr; // (its `[ "funclet"(token %p) ]` bundle's pad, the one bundle kir reads)

    FunctionType* getFunctionType() const { return functionType; }
    Value* getCalledOperand() const { return callee; }
    // The function called, when the callee is one (not through a pointer).
    Function* getCalledFunction() const { return llvm::dyn_cast_or_null<Function>(callee); }
    bool isInlineAsm() const { return callee && callee->kind == InlineAsmVal; }
    bool isIndirectCall() const { return !llvm::isa<Function>(callee) && !isInlineAsm(); }
    unsigned arg_size() const { return operandCount; }
    Value* getArgOperand(unsigned i) const { return operandList[i]; }
    ArrayRef<Value*> args() const { return ArrayRef<Value*>(operandList, operandCount); }
    Value** arg_begin() const { return operandList; }
    Value** arg_end() const { return operandList + operandCount; }
    CallingConv::ID getCallingConv() const { return callingConv; }
    const AttributeList& getAttributes() const { return attributes; }
    bool paramHasAttr(unsigned i, Attribute::AttrKind kind) const;
    bool hasFnAttr(Attribute::AttrKind kind) const;
    bool hasRetAttr(Attribute::AttrKind kind) const;
    Type* getParamByValType(unsigned i) const;
    Type* getParamElementType(unsigned i) const;
    llvm::MaybeAlign getParamAlign(unsigned i) const;
    llvm::MaybeAlign getParamStackAlign(unsigned i) const;
    bool doesNotReturn() const { return hasFnAttr(Attribute::NoReturn); }
    bool doesNotThrow() const { return hasFnAttr(Attribute::NoUnwind); }
    bool hasOperandBundles() const { return bundles; }
    bool isMustTailCall() const { return getOpcode() == Call && (flags & FlagMustTail); }
    bool isTailCall() const { return getOpcode() == Call && (flags & FlagTail); }
    Intrinsic::ID getIntrinsicID() const
    {
      Function* function = getCalledFunction();
      return function ? function->intrinsic : Intrinsic::not_intrinsic;
    }
    static bool classof(const Value* value)
    {
      return value->kind == InstructionVal && (value->subclassData == Call || value->subclassData == Invoke);
    }
  };

  struct CallInst : CallBase
  {
    CallInst(Type* type, BasicBlock* parent) : CallBase(type, Call, parent) {}
    bool isTailCall() const { return flags & FlagTail; }
    bool isMustTailCall() const { return flags & FlagMustTail; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Call; }
  };

  // A call of an intrinsic (llvm.memcpy, ...): getIntrinsicID names which.
  struct IntrinsicInst : CallInst
  {
    using CallInst::CallInst;
    static bool classof(const Value* value);
  };

  struct InvokeInst : CallBase
  {
    InvokeInst(Type* type, BasicBlock* parent) : CallBase(type, Invoke, parent) {}
    BasicBlock* normalDest = nullptr;
    BasicBlock* unwindDest = nullptr;

    BasicBlock* getNormalDest() const { return normalDest; }
    BasicBlock* getUnwindDest() const { return unwindDest; }
    struct LandingPadInst* getLandingPadInst() const;
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Invoke; }
  };

  struct ReturnInst : Instruction
  {
    ReturnInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, Ret, parent) {}
    Value* getReturnValue() const { return operandCount ? operandList[0] : nullptr; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Ret; }
  };

  struct BranchInst : Instruction
  {
    BranchInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, Br, parent) {}
    BasicBlock* successors[2] = {};

    bool isConditional() const { return operandCount == 1; }
    bool isUnconditional() const { return operandCount == 0; }
    Value* getCondition() const { return operandList[0]; }
    unsigned getNumSuccessors() const { return isConditional() ? 2 : 1; }
    BasicBlock* getSuccessor(unsigned i) const { return successors[i]; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Br; }
  };

  struct SwitchInst : Instruction
  {
    SwitchInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, Switch, parent) {}
    BasicBlock* defaultDest = nullptr;
    ConstantInt** caseValues = nullptr;
    BasicBlock** caseDests = nullptr;
    unsigned caseCount = 0;

    Value* getCondition() const { return operandList[0]; }
    BasicBlock* getDefaultDest() const { return defaultDest; }
    unsigned getNumCases() const { return caseCount; }
    ConstantInt* getCaseValue(unsigned i) const { return caseValues[i]; }
    BasicBlock* getCaseSuccessor(unsigned i) const { return caseDests[i]; }
    // LLVM's case iteration: cases() yields handles with getCaseValue / getCaseSuccessor.
    struct CaseHandle
    {
      const SwitchInst* inst;
      unsigned index;
      ConstantInt* getCaseValue() const { return inst->caseValues[index]; }
      BasicBlock* getCaseSuccessor() const { return inst->caseDests[index]; }
      unsigned getCaseIndex() const { return index; }
    };
    struct CaseIterator
    {
      const SwitchInst* inst;
      unsigned index;
      CaseHandle operator*() const { return CaseHandle{inst, index}; }
      CaseIterator& operator++()
      {
        ++index;
        return *this;
      }
      bool operator!=(const CaseIterator& other) const { return index != other.index; }
      bool operator==(const CaseIterator& other) const { return index == other.index; }
    };
    struct CaseRange
    {
      const SwitchInst* inst;
      CaseIterator begin() const { return CaseIterator{inst, 0}; }
      CaseIterator end() const { return CaseIterator{inst, inst->caseCount}; }
    };
    CaseRange cases() const { return CaseRange{this}; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Switch; }
  };

  struct UnreachableInst : Instruction
  {
    UnreachableInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, Unreachable, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Unreachable; }
  };

  struct ResumeInst : Instruction
  {
    ResumeInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, Resume, parent) {}
    Value* getValue() const { return operandList[0]; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Resume; }
  };

  struct LandingPadInst : Instruction
  {
    LandingPadInst(Type* type, BasicBlock* parent) : Instruction(type, LandingPad, parent) {}
    // Its clauses are its operands; each `catch` or `filter` (filterBits: bit i set where clause i filters).
    uint64_t filterBits = 0;

    bool isCleanup() const { return flags & FlagCleanup; }
    unsigned getNumClauses() const { return operandCount; }
    Constant* getClause(unsigned i) const { return static_cast<Constant*>(operandList[i]); }
    bool isCatch(unsigned i) const { return !isFilter(i); }
    bool isFilter(unsigned i) const { return i < 64 && ((filterBits >> i) & 1); }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == LandingPad; }
  };

  // Windows' exception handling (funclets): a catchswitch, its catchpads and cleanuppads, and their returns. kir reads them
  // so that a function that has them is in the module (TPDE leaves it to LLVM: backend.cpp's beyondTpde).
  // `%s = catchswitch within <parent> [label %h, ...] unwind label %u` (or `unwind to caller`): its operand the parent pad
  // (a token, `none` outside any funclet).
  struct CatchSwitchInst : Instruction
  {
    CatchSwitchInst(Type* tokenType, BasicBlock* parent) : Instruction(tokenType, CatchSwitch, parent) {}
    BasicBlock** handlers = nullptr;
    unsigned handlerCount = 0;
    BasicBlock* unwindDest = nullptr; // (null: unwind to caller)

    Value* getParentPad() const { return operandList[0]; }
    bool unwindsToCaller() const { return unwindDest == nullptr; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == CatchSwitch; }
  };

  // `%p = catchpad within %s [<args>]`, `%p = cleanuppad within <parent> [<args>]`: operand 0 its parent (the catchswitch,
  // or the parent pad), then its arguments.
  struct FuncletPadInst : Instruction
  {
    FuncletPadInst(Type* tokenType, unsigned opcode, BasicBlock* parent) : Instruction(tokenType, opcode, parent) {}
    Value* getParentPad() const { return operandList[0]; }
    unsigned arg_size() const { return operandCount - 1; }
    Value* getArgOperand(unsigned i) const { return operandList[i + 1]; }
    static bool classof(const Value* value)
    {
      return value->kind == InstructionVal && (value->subclassData == CatchPad || value->subclassData == CleanupPad);
    }
  };

  // `catchret from %p to label %b`: its operand the catchpad.
  struct CatchReturnInst : Instruction
  {
    CatchReturnInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, CatchRet, parent) {}
    BasicBlock* successor = nullptr;
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == CatchRet; }
  };

  // `cleanupret from %p unwind label %u` (or `unwind to caller`): its operand the cleanuppad.
  struct CleanupReturnInst : Instruction
  {
    CleanupReturnInst(Type* voidType, BasicBlock* parent) : Instruction(voidType, CleanupRet, parent) {}
    BasicBlock* unwindDest = nullptr; // (null: unwind to caller)
    bool unwindsToCaller() const { return unwindDest == nullptr; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == CleanupRet; }
  };

  struct ExtractValueInst : UnaryInstruction
  {
    ExtractValueInst(Type* type, BasicBlock* parent) : UnaryInstruction(type, ExtractValue, parent) {}
    unsigned* indexList = nullptr;
    unsigned indexCount = 0;

    Value* getAggregateOperand() const { return getOperand(0); }
    ArrayRef<unsigned> getIndices() const { return ArrayRef<unsigned>(indexList, indexCount); }
    ArrayRef<unsigned> indices() const { return getIndices(); }
    unsigned getNumIndices() const { return indexCount; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == ExtractValue; }
  };

  struct InsertValueInst : Instruction
  {
    InsertValueInst(Type* type, BasicBlock* parent) : Instruction(type, InsertValue, parent) {}
    unsigned* indexList = nullptr;
    unsigned indexCount = 0;

    Value* getAggregateOperand() const { return getOperand(0); }
    Value* getInsertedValueOperand() const { return getOperand(1); }
    ArrayRef<unsigned> getIndices() const { return ArrayRef<unsigned>(indexList, indexCount); }
    ArrayRef<unsigned> indices() const { return getIndices(); }
    unsigned getNumIndices() const { return indexCount; }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == InsertValue; }
  };

  struct ExtractElementInst : Instruction
  {
    ExtractElementInst(Type* type, BasicBlock* parent) : Instruction(type, ExtractElement, parent) {}
    Value* getVectorOperand() const { return getOperand(0); }
    Value* getIndexOperand() const { return getOperand(1); }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == ExtractElement; }
  };

  struct InsertElementInst : Instruction
  {
    InsertElementInst(Type* type, BasicBlock* parent) : Instruction(type, InsertElement, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == InsertElement; }
  };

  // A shuffle mask's element that names no element (LLVM's PoisonMaskElem).
  constexpr int PoisonMaskElem = -1;

  struct ShuffleVectorInst : Instruction
  {
    ShuffleVectorInst(Type* type, BasicBlock* parent) : Instruction(type, ShuffleVector, parent) {}
    int* maskList = nullptr;
    unsigned maskCount = 0;
    ArrayRef<int> getShuffleMask() const { return ArrayRef<int>(maskList, maskCount); }
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == ShuffleVector; }
  };

  struct FreezeInst : UnaryInstruction
  {
    FreezeInst(Type* type, BasicBlock* parent) : UnaryInstruction(type, Freeze, parent) {}
    static bool classof(const Value* value) { return value->kind == InstructionVal && value->subclassData == Freeze; }
  };

  inline bool UnaryInstruction::classof(const Value* value)
  {
    if (value->kind != InstructionVal)
      return false;
    unsigned op = value->subclassData;
    return op == FNeg || (op >= Trunc && op <= AddrSpaceCast) || op == Alloca || op == Load || op == ExtractValue ||
           op == Freeze || op == VAArg;
  }

  // A function's block: its instructions in a list of their own.
  struct BasicBlock
  {
    Function* parent = nullptr;
    Instruction* first = nullptr;
    Instruction* last = nullptr;
    uint32_t number = 0;   // its place in the function (BasicBlock::getNumber)
    std::string_view label;

    struct iterator
    {
      Instruction* at;
      Instruction& operator*() const { return *at; }
      Instruction* operator->() const { return at; }
      iterator& operator++()
      {
        at = at->next;
        return *this;
      }
      bool operator==(const iterator& other) const { return at == other.at; }
      bool operator!=(const iterator& other) const { return at != other.at; }
    };

    Function* getParent() const { return parent; }
    unsigned getNumber() const { return number; }
    iterator begin() const { return iterator{first}; }
    iterator end() const { return iterator{nullptr}; }
    bool empty() const { return first == nullptr; }
    Instruction* getTerminator() const { return last && last->isTerminator() ? last : nullptr; }
    Instruction& front() const { return *first; }
    Instruction& back() const { return *last; }
    const Instruction* getFirstNonPHI() const;
    bool isEntryBlock() const { return number == 0; }
    bool isLandingPad() const { return first && first->getOpcode() == Instruction::LandingPad; }
    // Whether its first instruction after its phis is a pad: a landingpad, catchswitch, catchpad or cleanuppad.
    bool isEHPad() const;
    // `inst` placed before `before` (at the end where before is null).
    void insertBefore(Instruction* inst, Instruction* before);
    // The successors of the block's terminator.
    unsigned successorCount() const;
    BasicBlock* successor(unsigned i) const;
  };

  inline Function* Instruction::getFunction() const { return parent ? parent->parent : nullptr; }

  // A debug record of a function's body (`#dbg_declare(ptr %v, !12, !DIExpression(), !13)`), which LLVM keeps on the
  // instruction it precedes: kir keeps the function's in a list (Function::debugRecords).
  struct DebugRecord
  {
    enum Kind : uint8_t
    {
      Declare,
      Value,
      Assign,
    };
    Kind kind = Declare;
    kir::Value* location = nullptr;     // the value described (a declare's: the variable's address); null for none
    uint32_t variable = 0;              // its DILocalVariable's number
    uint32_t debugLocation = 0;         // its DILocation's number
    std::string_view expression;        // its DIExpression, as written (`!DIExpression(DW_OP_deref)`)
    Instruction* instruction = nullptr; // the instruction it precedes
  };

  // A module: what one module text holds, read by KirReader (readModule).
  struct Module
  {
    Module();
    ~Module();
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    Arena arena;
    TypeTable types;
    DataLayout layout;
    std::string_view text;           // the module's text, which names point into (read from pieces: their head)
    const ModulePieces* pieces = nullptr; // read from pieces: those (their placeholders' tables)
    std::string definedAttributes;   // read from pieces: what the text has after each defined function's parameters
    std::string_view triple;
    std::string_view sourceFileName;
    std::string_view moduleAsm;      // `module asm` lines, joined
    std::vector<GlobalVariable*> globalVariables;
    std::vector<Function*> functions;
    std::vector<GlobalAlias*> aliases;
    std::vector<Comdat*> comdats;
    // Metadata: each numbered node's text (`!DILocation(...)`, `!{...}`, distinct or not), by number.
    struct Node
    {
      const char* at = nullptr;   // after `!N = ` (its `distinct` if any)
      uint32_t length = 0;
      uint32_t base = 0;          // read from pieces: the base of the piece it is in (referenceAt)
    };
    std::vector<Node> metadata;
    // Named metadata: `!llvm.dbg.cu = !{!3}` and the like: the numbers each lists.
    std::vector<std::pair<std::string_view, std::vector<uint32_t>>> namedMetadata;
    // The lines of its named types' definitions and of its attribute groups, in the order of the text (KirSlice.cpp).
    std::vector<std::string_view> typeLines;
    std::vector<std::string_view> attributeLines;

    const DataLayout& getDataLayout() const { return layout; }
    llvm::StringRef getTargetTriple() const { return llvm::StringRef(triple.data(), triple.size()); }
    llvm::StringRef getModuleInlineAsm() const { return llvm::StringRef(moduleAsm.data(), moduleAsm.size()); }
    llvm::StringRef getSourceFileName() const { return llvm::StringRef(sourceFileName.data(), sourceFileName.size()); }
    const std::vector<GlobalVariable*>& globals() const { return globalVariables; }
    const std::vector<Function*>& getFunctionList() const { return functions; }
    GlobalValue* getNamedValue(std::string_view name) const;
    Function* getFunction(std::string_view name) const;
    GlobalVariable* getNamedGlobal(std::string_view name) const;
    const std::vector<uint32_t>* getNamedMetadata(std::string_view name) const;
    // Debug information (KirDebug.hpp): a node's number as LLVM's uniquing would have it, the first of the nodes alike
    // (not distinct, the same text but for the numbers of the nodes they name, which are alike), so that two nodes
    // are one when their numbers are; and the node as LLVM's DI classes, made when first asked (null for none).
    uint32_t canonical(uint32_t number);
    Metadata* debugNode(uint32_t number);
    // An expression as a debug record or a global variable's expression writes it: a node's number (`!12`), or the
    // node itself (`!DIExpression(DW_OP_deref)`), made once per text.
    DIExpression* debugExpression(std::string_view text, uint32_t base = 0);
    // A node written in place of a reference (`file: !DIFile(...)`): the numbered one alike, or one made once per key.
    Metadata* debugInline(std::string_view text, uint32_t base = 0);
    // Locations (DILocation numbers, 0 for none): whether two are alike (LLVM's one node: the same fields, their scope the
    // same node), and a location's line. A location is not made canonical: there are many, and few are asked whether
    // they are alike.
    bool sameLocation(uint32_t a, uint32_t b);
    // Whether two local variables are alike (LLVM's one node), which are not made canonical either.
    bool sameVariable(const DILocalVariable* a, const DILocalVariable* b);
    uint32_t locationLine(uint32_t number);
    // A reference to a node at `at` (`!` and a number, or with pieces a placeholder: `!T` or `!G` and a key) in a text of the
    // module that goes on to `end` at least, whose own metadata ids are numbered from base (pieces::ownIdAt; 0 where they
    // are the module's): kind Number with the node's number, Null for a placeholder of a node none was made of (the text has
    // `null` there, padded to its width), None for no reference; length, the characters it takes.
    struct Reference
    {
      enum Kind : uint8_t { None, Number, Null } kind = None;
      uint32_t number = 0;
      uint32_t length = 0;
    };
    Reference referenceAt(const char* at, const char* end, uint32_t base) const
    {
      Reference reference;
      if (at >= end || *at != '!' || at + 1 >= end)
        return reference;
      if (pieces && pieces->placeholders && (at[1] == 'T' || at[1] == 'G'))
      {
        if (std::optional<uint64_t> key = pieces::placeholderAt(at - 1, size_t(end - at + 1), 1, at[1]))
        {
          uint32_t id = pieces::idIn(at[1] == 'G' ? pieces->globals : pieces->types, *key);
          reference.kind = id ? Reference::Number : Reference::Null;
          reference.number = id;
          reference.length = 18;
        }
        return reference;
      }
      if (at[1] < '0' || at[1] > '9')
        return reference;
      const char* p = at + 1;
      uint64_t number = 0;
      while (p < end && *p >= '0' && *p <= '9')
        number = number * 10 + uint64_t(*p++ - '0');
      uint32_t local = 0;
      if (base && pieces::ownIdAt(at, nullptr, end, local))
        number += base;
      reference.kind = Reference::Number;
      reference.number = uint32_t(number);
      reference.length = uint32_t(p - at);
      return reference;
    }

    // A numbered node's text, empty for none.
    std::string_view node(uint32_t number) const
    {
      return number < metadata.size() && metadata[number].at ? std::string_view(metadata[number].at, metadata[number].length)
                                                             : std::string_view();
    }

    // Values the reader and the back end make.
    ConstantInt* constantInt(Type* type, uint64_t value, bool isSigned = false);
    ConstantInt* constantInt(Type* type, const llvm::APInt& value);
    Constant* nullValue(Type* type);
    PoisonValue* poison(Type* type);
    UndefValue* undef(Type* type);
    // An aggregate of these elements as LLVM's ConstantArray::get, ConstantStruct::get and ConstantVector::get give
    // it (zero, undef, poison or data where the elements allow); data of these bytes (zero where they all are).
    Constant* aggregate(Type* type, ArrayRef<Constant*> elements);
    Constant* data(Type* type, const char* bytes, size_t size);

    struct Names;
    Names* names;
    // Values whose destructors free memory of their own (an APInt of more than 64 bits, x87's APFloat).
    std::vector<Value*> destroyed;

  private:
    struct DebugNodes;
    DebugNodes* debugNodes = nullptr;
    static void release(DebugNodes* nodes); // (KirDebug.cpp)
  };

  // Reads a module text that kpp's code generation wrote. On text it does not take (a construct kpp never writes, or
  // a mistake), it returns null with `error` set: the caller reads that module with LLVM.
  std::unique_ptr<Module> readModule(std::string_view text, std::string& error);
  // The same of a module's pieces (ModulePieces: the module of their text, read where each piece is), attributes given to
  // every function defined after its parameters, as the driver writes them into the text (driver::forTarget). The module
  // holds what the pieces hold: they outlive it.
  std::unique_ptr<Module> readModule(const ModulePieces& pieces, std::string_view attributes, std::string& error);

  // The text LLVM's back end reads to compile `functions` of `module` (as read) as it compiles them from the module's whole
  // text after keepOnly (backend.cpp), so that its object of them is the same (KirSlice.cpp); false with `why` set where
  // the module has what the slice cannot leave out (a debug node naming a global value), or a node it does not define.
  bool sliceFor(const Module& module, const std::vector<const Function*>& functions, std::string& slice, std::string& why);

  // Checks the module's functions where LLVM's verifier checks more than the reader (KirVerify.cpp): each value's
  // definition dominates its uses, phis match their blocks' predecessors, landing pads, switches' cases. False with
  // `error` naming the first function that fails, and why. It numbers each instruction by its place in its block
  // (Instruction::number), which TPDE's adaptor numbers again.
  bool verify(Module& module, std::string& error);
}
