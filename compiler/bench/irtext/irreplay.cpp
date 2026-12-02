// irreplay: what building kpp's IR through LLVM's C++ API costs, against LLVM parsing kpp's IR text.
//
// For each module text (a .ll file kpp wrote): LLVM's parser reads it (timed, as kpp's back end does:
// -disable-auto-upgrade-debug-info), the verifier checks it, and a recorder turns the parsed module into a
// tape: a flat array of integers and a string table, which is what a kpp emitter writing a binary form
// instead of text would hand the back end. The replay then builds the module again from the tape, in a fresh
// LLVMContext that discards local value names, through the C++ API (timed): types, constants, metadata,
// attributes, globals, instructions and debug records, each made by the call an emitter would make.
//
//   irreplay [--check] [--codegen] [--bitcode] [--parse-only] [--rounds N] FILE.ll...
//   --check    the replay keeps the local names, and the two modules must print the same text
//   --codegen  both modules compiled at -O0 as kpp's back end compiles a debug module (timed); objects compared
//   --bitcode  the parsed module written as bitcode (untimed) and read back, eagerly (timed)
//   --parse-only  only the parse and the free (for a profile of the parser)
//
// Built against LLVM 19 (the version kpp's IR is written for).

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Bitcode/BitcodeReader.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DebugProgramInstruction.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm-c/Target.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Triple.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace llvm;

namespace
{
  [[noreturn]] void fail(const std::string& message)
  {
    fprintf(stderr, "irreplay: %s\n", message.c_str());
    exit(2);
  }

  // The records of the tape. Each starts with its tag; the table records (types, constants, metadata,
  // attribute lists, inline asm, comdats) may come anywhere before their first use, inside a body too.
  enum Tag : uint64_t
  {
    T_MODULE = 1,
    T_TYPE,
    T_COMDAT,
    T_GVAR,
    T_FUNC,
    T_ALIAS,
    T_CONST,
    T_MD,
    T_MD_FWD,
    T_ATTRS,
    T_ASM,
    T_GVAR_PROPS,
    T_FUNC_PROPS,
    T_BODY,
    T_BLOCK,
    T_INST,
    T_DBG,
    T_BODY_END,
    T_NAMED_MD,
    T_END,
  };

  // A value operand: its kind in the low 3 bits, its table index above them.
  enum RefKind : uint64_t
  {
    R_LOCAL = 0, // an argument or an instruction made before
    R_CONST = 1, // a constant (global values included)
    R_BLOCK = 2,
    R_FWD = 3,     // an instruction made later: the next word is its type
    R_MD = 4,      // metadata as a value
    R_MDLOCAL = 5, // a local as metadata as a value: the local's ref follows
    R_ASM = 6,
    R_NONE = 7,
  };

  enum TypeKind : uint64_t
  {
    TY_SIMPLE = 1,
    TY_INT,
    TY_PTR,
    TY_ARRAY,
    TY_VECTOR,
    TY_LITERAL_STRUCT,
    TY_NAMED_STRUCT,
    TY_OPAQUE_STRUCT,
    TY_FUNCTION,
  };

  enum ConstKind : uint64_t
  {
    C_INT = 1,
    C_FP,
    C_NULL,
    C_UNDEF,
    C_POISON,
    C_ZERO,
    C_TOKEN_NONE,
    C_DATA,
    C_ARRAY,
    C_STRUCT,
    C_VECTOR,
    C_EXPR_CAST,
    C_EXPR_BINARY,
    C_EXPR_GEP,
  };

  enum AttrKind : uint64_t
  {
    A_ENUM = 1,
    A_INT,
    A_TYPE,
    A_STRING,
  };

  struct Tape
  {
    std::vector<uint64_t> words;
    std::vector<std::string> strings;
    size_t bytes() const
    {
      size_t n = words.size() * sizeof(uint64_t);
      for (const std::string& s : strings)
        n += s.size();
      return n;
    }
  };

  uint64_t packFMF(const Instruction& I)
  {
    if (!isa<FPMathOperator>(I))
      return 0;
    FastMathFlags f = I.getFastMathFlags();
    return uint64_t(f.allowReassoc()) | uint64_t(f.noNaNs()) << 1 | uint64_t(f.noInfs()) << 2 | uint64_t(f.noSignedZeros()) << 3 |
           uint64_t(f.allowReciprocal()) << 4 | uint64_t(f.allowContract()) << 5 | uint64_t(f.approxFunc()) << 6;
  }

  void unpackFMF(Instruction* I, uint64_t bits)
  {
    if (!bits)
      return;
    FastMathFlags f;
    f.setAllowReassoc(bits & 1);
    f.setNoNaNs(bits & 2);
    f.setNoInfs(bits & 4);
    f.setNoSignedZeros(bits & 8);
    f.setAllowReciprocal(bits & 16);
    f.setAllowContract(bits & 32);
    f.setApproxFunc(bits & 64);
    I->setFastMathFlags(f);
  }

  // ---------------------------------------------------------------------------------------------------
  // The recorder: a parsed module to a tape.

  struct Recorder
  {
    explicit Recorder(Tape& tape, bool names) : tape(tape), names(names) {}

    Tape& tape;
    bool names; // the local names too (--check)
    DenseMap<Type*, uint64_t> typeIds;
    DenseMap<const Constant*, uint64_t> constIds;
    DenseMap<const Metadata*, uint64_t> mdIds; // from 1: 0 is null
    DenseSet<const MDNode*> inProgress;
    DenseMap<const MDNode*, uint64_t> reserved;
    DenseMap<void*, uint64_t> attrIds;
    DenseMap<const InlineAsm*, uint64_t> asmIds;
    DenseMap<const Comdat*, uint64_t> comdatIds;
    std::unordered_map<std::string, uint64_t> stringIds;
    DenseMap<unsigned, uint64_t> kindStrings;
    uint64_t nextType = 0, nextConst = 0, nextMd = 1, nextAttr = 0, nextAsm = 0, nextComdat = 0;
    // the function being recorded
    DenseMap<const Value*, uint64_t> localIds;
    DenseMap<const BasicBlock*, uint64_t> blockIds;
    uint64_t current = 0; // the local id of the instruction being recorded
    const Module* module = nullptr;

    void emit(std::initializer_list<uint64_t> words) { tape.words.insert(tape.words.end(), words); }
    void emit(uint64_t tag, const SmallVectorImpl<uint64_t>& fields)
    {
      tape.words.push_back(tag);
      tape.words.insert(tape.words.end(), fields.begin(), fields.end());
    }

    uint64_t str(StringRef s)
    {
      auto [it, added] = stringIds.emplace(s.str(), tape.strings.size());
      if (added)
        tape.strings.push_back(s.str());
      return it->second;
    }

    uint64_t type(Type* T)
    {
      if (auto it = typeIds.find(T); it != typeIds.end())
        return it->second;
      SmallVector<uint64_t, 8> f;
      switch (T->getTypeID())
      {
      case Type::IntegerTyID:
        f = {TY_INT, cast<IntegerType>(T)->getBitWidth()};
        break;
      case Type::PointerTyID:
        f = {TY_PTR, T->getPointerAddressSpace()};
        break;
      case Type::ArrayTyID:
      {
        uint64_t e = type(T->getArrayElementType());
        f = {TY_ARRAY, e, T->getArrayNumElements()};
        break;
      }
      case Type::FixedVectorTyID:
      {
        auto* V = cast<FixedVectorType>(T);
        uint64_t e = type(V->getElementType());
        f = {TY_VECTOR, e, V->getNumElements()};
        break;
      }
      case Type::StructTyID:
      {
        auto* S = cast<StructType>(T);
        if (S->isOpaque())
        {
          f = {TY_OPAQUE_STRUCT, str(S->getName())};
          break;
        }
        SmallVector<uint64_t, 8> elements;
        for (Type* e : S->elements())
          elements.push_back(type(e));
        if (S->isLiteral())
          f = {TY_LITERAL_STRUCT, S->isPacked(), elements.size()};
        else
          f = {TY_NAMED_STRUCT, str(S->getName()), S->isPacked(), elements.size()};
        f.append(elements.begin(), elements.end());
        break;
      }
      case Type::FunctionTyID:
      {
        auto* F = cast<FunctionType>(T);
        uint64_t r = type(F->getReturnType());
        SmallVector<uint64_t, 8> params;
        for (Type* p : F->params())
          params.push_back(type(p));
        f = {TY_FUNCTION, F->isVarArg(), r, params.size()};
        f.append(params.begin(), params.end());
        break;
      }
      case Type::VoidTyID:
      case Type::HalfTyID:
      case Type::BFloatTyID:
      case Type::FloatTyID:
      case Type::DoubleTyID:
      case Type::X86_FP80TyID:
      case Type::FP128TyID:
      case Type::PPC_FP128TyID:
      case Type::LabelTyID:
      case Type::MetadataTyID:
      case Type::TokenTyID:
      case Type::X86_MMXTyID:
      case Type::X86_AMXTyID:
        f = {TY_SIMPLE, T->getTypeID()};
        break;
      default:
        fail("unsupported type");
      }
      uint64_t id = nextType++;
      typeIds[T] = id;
      emit(T_TYPE, f);
      return id;
    }

    uint64_t constant(const Constant* C)
    {
      if (auto it = constIds.find(C); it != constIds.end())
        return it->second;
      if (isa<GlobalValue>(C))
        fail("a global value used before it was declared");
      SmallVector<uint64_t, 16> f;
      if (auto* I = dyn_cast<ConstantInt>(C))
      {
        const APInt& v = I->getValue();
        f = {C_INT, type(C->getType()), v.getNumWords()};
        f.append(v.getRawData(), v.getRawData() + v.getNumWords());
      }
      else if (auto* F = dyn_cast<ConstantFP>(C))
      {
        APInt v = F->getValueAPF().bitcastToAPInt();
        f = {C_FP, type(C->getType()), v.getNumWords()};
        f.append(v.getRawData(), v.getRawData() + v.getNumWords());
      }
      else if (isa<ConstantPointerNull>(C))
        f = {C_NULL, type(C->getType())};
      else if (isa<PoisonValue>(C))
        f = {C_POISON, type(C->getType())};
      else if (isa<UndefValue>(C))
        f = {C_UNDEF, type(C->getType())};
      else if (isa<ConstantAggregateZero>(C))
        f = {C_ZERO, type(C->getType())};
      else if (isa<ConstantTokenNone>(C))
        f = {C_TOKEN_NONE};
      else if (auto* D = dyn_cast<ConstantDataSequential>(C))
        f = {C_DATA, type(C->getType()), str(D->getRawDataValues())};
      else if (isa<ConstantArray>(C) || isa<ConstantStruct>(C) || isa<ConstantVector>(C))
      {
        SmallVector<uint64_t, 16> ops;
        for (const Use& u : C->operands())
          ops.push_back(constant(cast<Constant>(u.get())));
        f = {isa<ConstantArray>(C) ? C_ARRAY : isa<ConstantStruct>(C) ? C_STRUCT : C_VECTOR, type(C->getType()), ops.size()};
        f.append(ops.begin(), ops.end());
      }
      else if (auto* E = dyn_cast<ConstantExpr>(C))
      {
        if (E->isCast())
        {
          uint64_t op = constant(E->getOperand(0));
          f = {C_EXPR_CAST, E->getOpcode(), op, type(E->getType())};
        }
        else if (Instruction::isBinaryOp(E->getOpcode()))
        {
          uint64_t a = constant(E->getOperand(0)), b = constant(E->getOperand(1));
          f = {C_EXPR_BINARY, E->getOpcode(), a, b, E->getRawSubclassOptionalData()};
        }
        else if (E->getOpcode() == Instruction::GetElementPtr)
        {
          auto* G = cast<GEPOperator>(E);
          if (G->getInRange())
            fail("a getelementptr constant with inrange");
          SmallVector<uint64_t, 8> ops;
          for (const Use& u : E->operands())
            ops.push_back(constant(cast<Constant>(u.get())));
          f = {C_EXPR_GEP, type(G->getSourceElementType()), G->getNoWrapFlags().getRaw(), ops.size()};
          f.append(ops.begin(), ops.end());
        }
        else
          fail(std::string("unsupported constant expression ") + E->getOpcodeName());
      }
      else
        fail("unsupported constant");
      uint64_t id = nextConst++;
      constIds[C] = id;
      emit(T_CONST, f);
      return id;
    }

    uint64_t kind(unsigned k)
    {
      if (auto it = kindStrings.find(k); it != kindStrings.end())
        return it->second;
      SmallVector<StringRef, 32> all;
      module->getContext().getMDKindNames(all);
      return kindStrings[k] = str(all[k]);
    }

    uint64_t md(const Metadata* M)
    {
      if (!M)
        return 0;
      if (auto it = mdIds.find(M); it != mdIds.end())
        return it->second;
      if (auto* S = dyn_cast<MDString>(M))
      {
        uint64_t id = nextMd++;
        mdIds[M] = id;
        emit({T_MD, id, 0, str(S->getString())});
        return id;
      }
      if (auto* V = dyn_cast<ConstantAsMetadata>(M))
      {
        uint64_t c = constant(V->getValue());
        uint64_t id = nextMd++;
        mdIds[M] = id;
        emit({T_MD, id, 1, c});
        return id;
      }
      auto* N = dyn_cast<MDNode>(M);
      if (!N)
        fail("unsupported module-level metadata");
      if (inProgress.count(N))
      {
        auto [it, added] = reserved.try_emplace(N, 0);
        if (added)
        {
          it->second = nextMd++;
          emit({T_MD_FWD, it->second});
        }
        return it->second;
      }
      inProgress.insert(N);
      SmallVector<uint64_t, 24> f;
      f.push_back(N->getMetadataID());
      f.push_back(N->isDistinct());
      switch (N->getMetadataID())
      {
      case Metadata::MDTupleKind:
      {
        SmallVector<uint64_t, 16> ops;
        for (const MDOperand& op : N->operands())
          ops.push_back(md(op.get()));
        f.push_back(ops.size());
        f.append(ops.begin(), ops.end());
        break;
      }
      case Metadata::DILocationKind:
      {
        auto* L = cast<DILocation>(N);
        uint64_t scope = md(L->getRawScope()), inlined = md(L->getRawInlinedAt());
        f.append({L->getLine(), L->getColumn(), scope, inlined, L->isImplicitCode()});
        break;
      }
      case Metadata::DIExpressionKind:
      {
        auto* E = cast<DIExpression>(N);
        f.push_back(E->getNumElements());
        f.append(E->elements_begin(), E->elements_end());
        break;
      }
      case Metadata::DILocalVariableKind:
      {
        auto* V = cast<DILocalVariable>(N);
        uint64_t scope = md(V->getRawScope()), name = md(V->getRawName()), file = md(V->getRawFile()), ty = md(V->getRawType()),
                 annotations = md(V->getRawAnnotations());
        f.append({scope, name, file, V->getLine(), ty, V->getArg(), V->getFlags(), V->getAlignInBits(), annotations});
        break;
      }
      case Metadata::DISubprogramKind:
      {
        auto* S = cast<DISubprogram>(N);
        uint64_t scope = md(S->getRawScope()), name = md(S->getRawName()), linkage = md(S->getRawLinkageName()), file = md(S->getRawFile()),
                 ty = md(S->getRawType()), containing = md(S->getRawContainingType()), unit = md(S->getRawUnit()),
                 templates = md(S->getRawTemplateParams()), declaration = md(S->getRawDeclaration()), retained = md(S->getRawRetainedNodes()),
                 thrown = md(S->getRawThrownTypes()), annotations = md(S->getRawAnnotations()), target = md(S->getRawTargetFuncName());
        f.append({scope, name, linkage, file, S->getLine(), ty, S->getScopeLine(), containing, S->getVirtualIndex(), uint64_t(int64_t(S->getThisAdjustment())),
                  S->getFlags(), S->getSPFlags(), unit, templates, declaration, retained, thrown, annotations, target});
        break;
      }
      case Metadata::DIDerivedTypeKind:
      {
        auto* D = cast<DIDerivedType>(N);
        if (D->getPtrAuthData())
          fail("pointer authentication data");
        uint64_t name = md(D->getRawName()), file = md(D->getRawFile()), scope = md(D->getRawScope()), base = md(D->getRawBaseType()),
                 extra = md(D->getRawExtraData()), annotations = md(D->getRawAnnotations());
        std::optional<unsigned> space = D->getDWARFAddressSpace();
        f.append({D->getTag(), name, file, D->getLine(), scope, base, D->getSizeInBits(), D->getAlignInBits(), D->getOffsetInBits(),
                  space.has_value(), space.value_or(0), D->getFlags(), extra, annotations});
        break;
      }
      case Metadata::DICompositeTypeKind:
      {
        auto* D = cast<DICompositeType>(N);
        uint64_t name = md(D->getRawName()), file = md(D->getRawFile()), scope = md(D->getRawScope()), base = md(D->getRawBaseType()),
                 elements = md(D->getRawElements()), vtable = md(D->getRawVTableHolder()), templates = md(D->getRawTemplateParams()),
                 identifier = md(D->getRawIdentifier()), discriminator = md(D->getRawDiscriminator()), location = md(D->getRawDataLocation()),
                 associated = md(D->getRawAssociated()), allocated = md(D->getRawAllocated()), rank = md(D->getRawRank()),
                 annotations = md(D->getRawAnnotations());
        f.append({D->getTag(), name, file, D->getLine(), scope, base, D->getSizeInBits(), D->getAlignInBits(), D->getOffsetInBits(), D->getFlags(),
                  elements, D->getRuntimeLang(), vtable, templates, identifier, discriminator, location, associated, allocated, rank, annotations});
        break;
      }
      case Metadata::DIEnumeratorKind:
      {
        auto* E = cast<DIEnumerator>(N);
        const APInt& v = E->getValue();
        uint64_t name = md(E->getRawName());
        f.append({v.getBitWidth(), v.getNumWords()});
        f.append(v.getRawData(), v.getRawData() + v.getNumWords());
        f.append({E->isUnsigned(), name});
        break;
      }
      case Metadata::DIGlobalVariableKind:
      {
        auto* G = cast<DIGlobalVariable>(N);
        uint64_t scope = md(G->getRawScope()), name = md(G->getRawName()), linkage = md(G->getRawLinkageName()), file = md(G->getRawFile()),
                 ty = md(G->getRawType()), decl = md(G->getRawStaticDataMemberDeclaration()), templates = md(G->getRawTemplateParams()),
                 annotations = md(G->getRawAnnotations());
        f.append({scope, name, linkage, file, G->getLine(), ty, G->isLocalToUnit(), G->isDefinition(), decl, templates, G->getAlignInBits(), annotations});
        break;
      }
      case Metadata::DIGlobalVariableExpressionKind:
      {
        auto* G = cast<DIGlobalVariableExpression>(N);
        uint64_t variable = md(G->getRawVariable()), expression = md(G->getRawExpression());
        f.append({variable, expression});
        break;
      }
      case Metadata::DIFileKind:
      {
        auto* F = cast<DIFile>(N);
        uint64_t name = md(F->getRawFilename()), directory = md(F->getRawDirectory()), source = md(F->getRawSource());
        std::optional<DIFile::ChecksumInfo<MDString*>> checksum = F->getRawChecksum();
        uint64_t checksumValue = checksum ? md(checksum->Value) : 0;
        f.append({name, directory, checksum.has_value(), checksum ? uint64_t(checksum->Kind) : 0, checksumValue, source});
        break;
      }
      case Metadata::DISubrangeKind:
      {
        auto* S = cast<DISubrange>(N);
        uint64_t count = md(S->getRawCountNode()), lower = md(S->getRawLowerBound()), upper = md(S->getRawUpperBound()), stride = md(S->getRawStride());
        f.append({count, lower, upper, stride});
        break;
      }
      case Metadata::DIBasicTypeKind:
      {
        auto* B = cast<DIBasicType>(N);
        uint64_t name = md(B->getRawName());
        f.append({B->getTag(), name, B->getSizeInBits(), B->getAlignInBits(), B->getEncoding(), B->getFlags()});
        break;
      }
      case Metadata::DISubroutineTypeKind:
      {
        auto* S = cast<DISubroutineType>(N);
        uint64_t types = md(S->getRawTypeArray());
        f.append({S->getFlags(), S->getCC(), types});
        break;
      }
      case Metadata::DICompileUnitKind:
      {
        auto* U = cast<DICompileUnit>(N);
        uint64_t file = md(U->getRawFile()), producer = md(U->getRawProducer()), flags = md(U->getRawFlags()), split = md(U->getRawSplitDebugFilename()),
                 enums = md(U->getRawEnumTypes()), retained = md(U->getRawRetainedTypes()), globals = md(U->getRawGlobalVariables()),
                 imported = md(U->getRawImportedEntities()), macros = md(U->getRawMacros()), sysroot = md(U->getRawSysRoot()), sdk = md(U->getRawSDK());
        f.append({U->getSourceLanguage(), file, producer, U->isOptimized(), flags, U->getRuntimeVersion(), split, U->getEmissionKind(), enums, retained,
                  globals, imported, macros, U->getDWOId(), U->getSplitDebugInlining(), U->getDebugInfoForProfiling(), uint64_t(U->getNameTableKind()),
                  U->getRangesBaseAddress(), sysroot, sdk});
        break;
      }
      case Metadata::DILexicalBlockKind:
      {
        auto* B = cast<DILexicalBlock>(N);
        uint64_t scope = md(B->getRawScope()), file = md(B->getRawFile());
        f.append({scope, file, B->getLine(), B->getColumn()});
        break;
      }
      case Metadata::DILexicalBlockFileKind:
      {
        auto* B = cast<DILexicalBlockFile>(N);
        uint64_t scope = md(B->getRawScope()), file = md(B->getRawFile());
        f.append({scope, file, B->getDiscriminator()});
        break;
      }
      case Metadata::DINamespaceKind:
      {
        auto* S = cast<DINamespace>(N);
        uint64_t scope = md(S->getRawScope()), name = md(S->getRawName());
        f.append({scope, name, S->getExportSymbols()});
        break;
      }
      case Metadata::DITemplateTypeParameterKind:
      {
        auto* P = cast<DITemplateTypeParameter>(N);
        uint64_t name = md(P->getRawName()), ty = md(P->getRawType());
        f.append({name, ty, P->isDefault()});
        break;
      }
      case Metadata::DITemplateValueParameterKind:
      {
        auto* P = cast<DITemplateValueParameter>(N);
        uint64_t name = md(P->getRawName()), ty = md(P->getRawType()), value = md(P->getValue());
        f.append({P->getTag(), name, ty, P->isDefault(), value});
        break;
      }
      case Metadata::DILabelKind:
      {
        auto* L = cast<DILabel>(N);
        uint64_t scope = md(L->getRawScope()), name = md(L->getRawName()), file = md(L->getRawFile());
        f.append({scope, name, file, L->getLine()});
        break;
      }
      case Metadata::DIImportedEntityKind:
      {
        auto* E = cast<DIImportedEntity>(N);
        uint64_t scope = md(E->getRawScope()), entity = md(E->getRawEntity()), file = md(E->getRawFile()), name = md(E->getRawName()),
                 elements = md(E->getRawElements());
        f.append({E->getTag(), scope, entity, file, E->getLine(), name, elements});
        break;
      }
      default:
        fail("unsupported metadata kind " + std::to_string(N->getMetadataID()));
      }
      inProgress.erase(N);
      uint64_t id;
      if (auto it = reserved.find(N); it != reserved.end())
        id = it->second;
      else
        id = nextMd++;
      mdIds[N] = id;
      tape.words.push_back(T_MD);
      tape.words.push_back(id);
      tape.words.push_back(2);
      tape.words.insert(tape.words.end(), f.begin(), f.end());
      return id;
    }

    uint64_t attributes(AttributeList list)
    {
      if (list.isEmpty())
        return 0;
      if (auto it = attrIds.find(list.getRawPointer()); it != attrIds.end())
        return it->second;
      SmallVector<uint64_t, 32> f;
      SmallVector<uint64_t, 32> sets;
      unsigned count = 0;
      for (unsigned index : list.indexes())
      {
        AttributeSet set = list.getAttributes(index);
        if (!set.hasAttributes())
          continue;
        ++count;
        sets.push_back(index);
        sets.push_back(set.getNumAttributes());
        for (Attribute a : set)
          if (a.isStringAttribute())
            sets.append({A_STRING, str(a.getKindAsString()), str(a.getValueAsString())});
          else if (a.isTypeAttribute())
            sets.append({A_TYPE, uint64_t(a.getKindAsEnum()), a.getValueAsType() ? type(a.getValueAsType()) + 1 : 0});
          else if (a.isIntAttribute())
            sets.append({A_INT, uint64_t(a.getKindAsEnum()), a.getValueAsInt()});
          else if (a.isEnumAttribute())
            sets.append({A_ENUM, uint64_t(a.getKindAsEnum())});
          else
            fail("unsupported attribute " + a.getAsString());
      }
      f.push_back(count);
      f.append(sets.begin(), sets.end());
      uint64_t id = ++nextAttr; // (from 1: 0 is the empty list)
      attrIds[list.getRawPointer()] = id;
      emit(T_ATTRS, f);
      return id;
    }

    uint64_t inlineAsm(const InlineAsm* A)
    {
      if (auto it = asmIds.find(A); it != asmIds.end())
        return it->second;
      uint64_t ty = type(A->getFunctionType());
      uint64_t id = nextAsm++;
      asmIds[A] = id;
      emit({T_ASM, ty, str(A->getAsmString()), str(A->getConstraintString()), A->hasSideEffects(), A->isAlignStack(), uint64_t(A->getDialect()),
            A->canThrow()});
      return id;
    }

    uint64_t comdat(const Comdat* C)
    {
      if (!C)
        return 0;
      if (auto it = comdatIds.find(C); it != comdatIds.end())
        return it->second;
      uint64_t id = ++nextComdat;
      comdatIds[C] = id;
      emit({T_COMDAT, str(C->getName()), uint64_t(C->getSelectionKind())});
      return id;
    }

    void ref(const Value* V, SmallVectorImpl<uint64_t>& out)
    {
      if (!V)
      {
        out.push_back(R_NONE);
        return;
      }
      if (auto* C = dyn_cast<Constant>(V))
      {
        out.push_back(constant(C) << 3 | R_CONST);
        return;
      }
      if (auto* B = dyn_cast<BasicBlock>(V))
      {
        out.push_back(blockIds.lookup(B) << 3 | R_BLOCK);
        return;
      }
      if (auto* A = dyn_cast<InlineAsm>(V))
      {
        out.push_back(inlineAsm(A) << 3 | R_ASM);
        return;
      }
      if (auto* M = dyn_cast<MetadataAsValue>(V))
      {
        if (auto* L = dyn_cast<LocalAsMetadata>(M->getMetadata()))
        {
          out.push_back(R_MDLOCAL);
          ref(L->getValue(), out);
          return;
        }
        if (isa<DIArgList>(M->getMetadata()))
          fail("a DIArgList operand");
        out.push_back(md(M->getMetadata()) << 3 | R_MD);
        return;
      }
      auto it = localIds.find(V);
      if (it == localIds.end())
        fail("a local value of another function");
      if (it->second >= current)
      {
        uint64_t ty = type(V->getType());
        out.push_back(it->second << 3 | R_FWD);
        out.push_back(ty);
        return;
      }
      out.push_back(it->second << 3 | R_LOCAL);
    }

    void metadataOf(const GlobalObject& G, SmallVectorImpl<uint64_t>& f)
    {
      SmallVector<std::pair<unsigned, MDNode*>, 4> all;
      G.getAllMetadata(all);
      f.push_back(all.size());
      for (auto& [k, n] : all)
      {
        uint64_t s = kind(k);
        uint64_t m = md(n);
        f.append({s, m});
      }
    }

    void record(const Module& M)
    {
      module = &M;
      tape.words.clear();
      tape.strings.clear();
      emit({T_MODULE, str(M.getTargetTriple()), str(M.getDataLayoutStr()), str(M.getSourceFileName()), str(M.getModuleInlineAsm())});
      // every global value declared first, as an emitter would before it names one
      for (const GlobalVariable& G : M.globals())
      {
        uint64_t ty = type(G.getValueType());
        uint64_t id = nextConst++;
        constIds[&G] = id;
        emit({T_GVAR, str(G.getName()), ty, G.isConstant(), uint64_t(G.getLinkage()), G.getAddressSpace(), uint64_t(G.getThreadLocalMode()),
              G.isExternallyInitialized()});
      }
      for (const Function& F : M.functions())
      {
        uint64_t ty = type(F.getFunctionType());
        uint64_t id = nextConst++;
        constIds[&F] = id;
        emit({T_FUNC, str(F.getName()), ty, uint64_t(F.getLinkage()), F.getAddressSpace()});
      }
      if (!M.alias_empty() || !M.ifunc_empty())
        fail("aliases or ifuncs");
      for (const GlobalVariable& G : M.globals())
      {
        SmallVector<uint64_t, 16> f;
        f.push_back(constIds[&G]);
        f.push_back(G.hasInitializer() ? constant(G.getInitializer()) + 1 : 0);
        f.push_back(G.getAlign() ? G.getAlign()->value() : 0);
        f.push_back(G.hasSection() ? str(G.getSection()) + 1 : 0);
        f.push_back(comdat(G.getComdat()));
        f.append({uint64_t(G.getVisibility()), uint64_t(G.getDLLStorageClass()), uint64_t(G.getUnnamedAddr()), G.isDSOLocal()});
        if (G.hasPartition() || G.hasAttributes())
          fail("a global with a partition or attributes");
        metadataOf(G, f);
        emit(T_GVAR_PROPS, f);
      }
      for (const Function& F : M.functions())
      {
        SmallVector<uint64_t, 16> f;
        f.push_back(constIds[&F]);
        f.push_back(F.getCallingConv());
        f.push_back(attributes(F.getAttributes()));
        f.push_back(comdat(F.getComdat()));
        f.push_back(F.hasSection() ? str(F.getSection()) + 1 : 0);
        f.push_back(F.getAlign() ? F.getAlign()->value() : 0);
        f.push_back(F.hasPersonalityFn() ? constant(F.getPersonalityFn()) + 1 : 0);
        f.append({uint64_t(F.getVisibility()), uint64_t(F.getDLLStorageClass()), uint64_t(F.getUnnamedAddr()), F.isDSOLocal()});
        if (F.hasPrefixData() || F.hasPrologueData() || F.hasGC() || F.hasPartition())
          fail("a function with prefix or prologue data, a GC or a partition");
        metadataOf(F, f);
        emit(T_FUNC_PROPS, f);
      }
      for (const Function& F : M.functions())
        if (!F.isDeclaration())
          body(F);
      for (const NamedMDNode& N : M.named_metadata())
      {
        SmallVector<uint64_t, 16> f;
        f.push_back(str(N.getName()));
        SmallVector<uint64_t, 16> ops;
        for (const MDNode* op : N.operands())
          ops.push_back(md(op));
        f.push_back(ops.size());
        f.append(ops.begin(), ops.end());
        emit(T_NAMED_MD, f);
      }
      emit({T_END});
    }

    void call(const CallBase& C, SmallVectorImpl<uint64_t>& f)
    {
      f.push_back(type(C.getFunctionType()));
      ref(C.getCalledOperand(), f);
      f.push_back(C.arg_size());
      for (const Use& a : C.args())
        ref(a.get(), f);
      f.push_back(C.getCallingConv());
      f.push_back(attributes(C.getAttributes()));
      f.push_back(C.getNumOperandBundles());
      for (unsigned b = 0; b < C.getNumOperandBundles(); ++b)
      {
        OperandBundleUse u = C.getOperandBundleAt(b);
        f.push_back(str(u.getTagName()));
        f.push_back(u.Inputs.size());
        for (const Use& in : u.Inputs)
          ref(in.get(), f);
      }
    }

    void debugRecord(const DbgRecord& R, bool trailing)
    {
      auto* V = dyn_cast<DbgVariableRecord>(&R);
      if (!V)
        fail("a debug label record");
      if (V->isDbgAssign() || V->hasArgList())
        fail("a dbg_assign record or a DIArgList location");
      SmallVector<uint64_t, 8> f;
      f.push_back(trailing);
      f.push_back(uint64_t(V->getType()));
      Metadata* location = V->getRawLocation();
      if (auto* L = dyn_cast<LocalAsMetadata>(location))
      {
        f.push_back(0);
        ref(L->getValue(), f);
      }
      else if (auto* C = dyn_cast<ConstantAsMetadata>(location))
      {
        f.push_back(0);
        ref(C->getValue(), f);
      }
      else
      {
        f.push_back(1);
        f.push_back(md(location));
      }
      uint64_t variable = md(V->getRawVariable()), expression = md(V->getRawExpression()), at = md(V->getDebugLoc().getAsMDNode());
      f.append({variable, expression, at});
      emit(T_DBG, f);
    }

    void body(const Function& F)
    {
      localIds.clear();
      blockIds.clear();
      uint64_t n = 0, blocks = 0;
      for (const Argument& A : F.args())
        localIds[&A] = n++;
      for (const BasicBlock& B : F)
      {
        blockIds[&B] = blocks++;
        for (const Instruction& I : B)
          localIds[&I] = n++;
      }
      SmallVector<uint64_t, 8> head = {constIds[&F], blocks, n};
      if (names)
      {
        head.push_back(F.arg_size());
        for (const Argument& A : F.args())
          head.push_back(str(A.getName()));
      }
      emit(T_BODY, head);
      current = F.arg_size();
      for (const BasicBlock& B : F)
      {
        if (names)
          emit({T_BLOCK, str(B.getName())});
        else
          emit({T_BLOCK});
        for (const Instruction& I : B)
        {
          current = localIds[&I];
          for (const DbgRecord& R : I.getDbgRecordRange())
            debugRecord(R, false);
          instruction(I);
        }
        if (const DbgMarker* trailing = const_cast<BasicBlock&>(B).getTrailingDbgRecords())
          for (const DbgRecord& R : trailing->getDbgRecordRange())
            debugRecord(R, true);
      }
      emit({T_BODY_END});
    }

    uint64_t wrapFlags(const Instruction& I)
    {
      uint64_t bits = 0;
      if (auto* O = dyn_cast<OverflowingBinaryOperator>(&I))
        bits |= uint64_t(O->hasNoUnsignedWrap()) | uint64_t(O->hasNoSignedWrap()) << 1;
      if (auto* E = dyn_cast<PossiblyExactOperator>(&I))
        bits |= uint64_t(E->isExact()) << 2;
      if (auto* D = dyn_cast<PossiblyDisjointInst>(&I))
        bits |= uint64_t(D->isDisjoint()) << 3;
      if (auto* N = dyn_cast<PossiblyNonNegInst>(&I))
        bits |= uint64_t(N->hasNonNeg()) << 4;
      if (auto* T = dyn_cast<TruncInst>(&I))
        bits |= uint64_t(T->hasNoUnsignedWrap()) << 5 | uint64_t(T->hasNoSignedWrap()) << 6;
      return bits | packFMF(I) << 8;
    }

    void instruction(const Instruction& I)
    {
      SmallVector<uint64_t, 24> f;
      unsigned op = I.getOpcode();
      f.push_back(op);
      switch (op)
      {
      case Instruction::Ret:
      {
        const Value* v = cast<ReturnInst>(I).getReturnValue();
        f.push_back(v != nullptr);
        if (v)
          ref(v, f);
        break;
      }
      case Instruction::Br:
      {
        auto& B = cast<BranchInst>(I);
        if (B.isConditional())
        {
          f.push_back(1);
          ref(B.getCondition(), f);
          f.append({blockIds.lookup(B.getSuccessor(0)), blockIds.lookup(B.getSuccessor(1))});
        }
        else
          f.append({0, blockIds.lookup(B.getSuccessor(0))});
        break;
      }
      case Instruction::Switch:
      {
        auto& S = cast<SwitchInst>(I);
        ref(S.getCondition(), f);
        f.append({blockIds.lookup(S.getDefaultDest()), S.getNumCases()});
        for (auto& c : S.cases())
        {
          uint64_t v = constant(c.getCaseValue());
          f.append({v, blockIds.lookup(c.getCaseSuccessor())});
        }
        break;
      }
      case Instruction::Invoke:
      {
        auto& C = cast<InvokeInst>(I);
        call(C, f);
        f.append({blockIds.lookup(C.getNormalDest()), blockIds.lookup(C.getUnwindDest())});
        break;
      }
      case Instruction::Call:
      {
        auto& C = cast<CallInst>(I);
        call(C, f);
        f.append({uint64_t(C.getTailCallKind()), packFMF(I)});
        break;
      }
      case Instruction::Resume:
      case Instruction::Freeze:
        ref(I.getOperand(0), f);
        break;
      case Instruction::Unreachable:
        break;
      case Instruction::CleanupRet:
      {
        auto& C = cast<CleanupReturnInst>(I);
        ref(C.getCleanupPad(), f);
        f.push_back(C.hasUnwindDest() ? blockIds.lookup(C.getUnwindDest()) + 1 : 0);
        break;
      }
      case Instruction::CatchRet:
      {
        auto& C = cast<CatchReturnInst>(I);
        ref(C.getCatchPad(), f);
        f.push_back(blockIds.lookup(C.getSuccessor()));
        break;
      }
      case Instruction::CatchSwitch:
      {
        auto& C = cast<CatchSwitchInst>(I);
        ref(C.getParentPad(), f);
        f.push_back(C.hasUnwindDest() ? blockIds.lookup(C.getUnwindDest()) + 1 : 0);
        f.push_back(C.getNumHandlers());
        for (const BasicBlock* h : C.handlers())
          f.push_back(blockIds.lookup(h));
        break;
      }
      case Instruction::CatchPad:
      case Instruction::CleanupPad:
      {
        auto& P = cast<FuncletPadInst>(I);
        ref(P.getParentPad(), f);
        f.push_back(P.arg_size());
        for (const Use& a : P.arg_operands())
          ref(a.get(), f);
        break;
      }
      case Instruction::FNeg:
        ref(I.getOperand(0), f);
        f.push_back(packFMF(I));
        break;
      case Instruction::Add:
      case Instruction::FAdd:
      case Instruction::Sub:
      case Instruction::FSub:
      case Instruction::Mul:
      case Instruction::FMul:
      case Instruction::UDiv:
      case Instruction::SDiv:
      case Instruction::FDiv:
      case Instruction::URem:
      case Instruction::SRem:
      case Instruction::FRem:
      case Instruction::Shl:
      case Instruction::LShr:
      case Instruction::AShr:
      case Instruction::And:
      case Instruction::Or:
      case Instruction::Xor:
        ref(I.getOperand(0), f);
        ref(I.getOperand(1), f);
        f.push_back(wrapFlags(I));
        break;
      case Instruction::Alloca:
      {
        auto& A = cast<AllocaInst>(I);
        f.push_back(type(A.getAllocatedType()));
        ref(A.getArraySize(), f);
        f.append({A.getAlign().value(), A.getAddressSpace(), uint64_t(A.isUsedWithInAlloca()) | uint64_t(A.isSwiftError()) << 1});
        break;
      }
      case Instruction::Load:
      {
        auto& L = cast<LoadInst>(I);
        f.push_back(type(L.getType()));
        ref(L.getPointerOperand(), f);
        f.append({L.getAlign().value(), L.isVolatile(), uint64_t(L.getOrdering()), L.getSyncScopeID()});
        break;
      }
      case Instruction::Store:
      {
        auto& S = cast<StoreInst>(I);
        ref(S.getValueOperand(), f);
        ref(S.getPointerOperand(), f);
        f.append({S.getAlign().value(), S.isVolatile(), uint64_t(S.getOrdering()), S.getSyncScopeID()});
        break;
      }
      case Instruction::GetElementPtr:
      {
        auto& G = cast<GetElementPtrInst>(I);
        f.push_back(type(G.getSourceElementType()));
        ref(G.getPointerOperand(), f);
        f.push_back(G.getNumIndices());
        for (const Use& i : G.indices())
          ref(i.get(), f);
        f.push_back(G.getNoWrapFlags().getRaw());
        break;
      }
      case Instruction::Fence:
      {
        auto& F = cast<FenceInst>(I);
        f.append({uint64_t(F.getOrdering()), F.getSyncScopeID()});
        break;
      }
      case Instruction::AtomicCmpXchg:
      {
        auto& X = cast<AtomicCmpXchgInst>(I);
        ref(X.getPointerOperand(), f);
        ref(X.getCompareOperand(), f);
        ref(X.getNewValOperand(), f);
        f.append({X.getAlign().value(), uint64_t(X.getSuccessOrdering()), uint64_t(X.getFailureOrdering()), X.getSyncScopeID(),
                  uint64_t(X.isVolatile()) | uint64_t(X.isWeak()) << 1});
        break;
      }
      case Instruction::AtomicRMW:
      {
        auto& X = cast<AtomicRMWInst>(I);
        f.push_back(uint64_t(X.getOperation()));
        ref(X.getPointerOperand(), f);
        ref(X.getValOperand(), f);
        f.append({X.getAlign().value(), uint64_t(X.getOrdering()), X.getSyncScopeID(), X.isVolatile()});
        break;
      }
      case Instruction::Trunc:
      case Instruction::ZExt:
      case Instruction::SExt:
      case Instruction::FPToUI:
      case Instruction::FPToSI:
      case Instruction::UIToFP:
      case Instruction::SIToFP:
      case Instruction::FPTrunc:
      case Instruction::FPExt:
      case Instruction::PtrToInt:
      case Instruction::IntToPtr:
      case Instruction::BitCast:
      case Instruction::AddrSpaceCast:
      {
        ref(I.getOperand(0), f);
        uint64_t ty = type(I.getType());
        f.append({ty, wrapFlags(I)});
        break;
      }
      case Instruction::ICmp:
      case Instruction::FCmp:
      {
        auto& C = cast<CmpInst>(I);
        f.push_back(C.getPredicate());
        ref(I.getOperand(0), f);
        ref(I.getOperand(1), f);
        f.push_back(packFMF(I));
        break;
      }
      case Instruction::PHI:
      {
        auto& P = cast<PHINode>(I);
        f.push_back(type(P.getType()));
        f.push_back(P.getNumIncomingValues());
        for (unsigned k = 0; k < P.getNumIncomingValues(); ++k)
        {
          ref(P.getIncomingValue(k), f);
          f.push_back(blockIds.lookup(P.getIncomingBlock(k)));
        }
        f.push_back(packFMF(I));
        break;
      }
      case Instruction::Select:
        ref(I.getOperand(0), f);
        ref(I.getOperand(1), f);
        ref(I.getOperand(2), f);
        f.push_back(packFMF(I));
        break;
      case Instruction::ExtractElement:
        ref(I.getOperand(0), f);
        ref(I.getOperand(1), f);
        break;
      case Instruction::InsertElement:
        ref(I.getOperand(0), f);
        ref(I.getOperand(1), f);
        ref(I.getOperand(2), f);
        break;
      case Instruction::ShuffleVector:
      {
        auto& S = cast<ShuffleVectorInst>(I);
        ref(S.getOperand(0), f);
        ref(S.getOperand(1), f);
        f.push_back(S.getShuffleMask().size());
        for (int m : S.getShuffleMask())
          f.push_back(uint64_t(int64_t(m)));
        break;
      }
      case Instruction::ExtractValue:
      {
        auto& E = cast<ExtractValueInst>(I);
        ref(E.getAggregateOperand(), f);
        f.push_back(E.getNumIndices());
        f.append(E.idx_begin(), E.idx_end());
        break;
      }
      case Instruction::InsertValue:
      {
        auto& E = cast<InsertValueInst>(I);
        ref(E.getAggregateOperand(), f);
        ref(E.getInsertedValueOperand(), f);
        f.push_back(E.getNumIndices());
        f.append(E.idx_begin(), E.idx_end());
        break;
      }
      case Instruction::LandingPad:
      {
        auto& L = cast<LandingPadInst>(I);
        f.append({type(L.getType()), L.isCleanup(), L.getNumClauses()});
        for (unsigned k = 0; k < L.getNumClauses(); ++k)
        {
          uint64_t c = constant(L.getClause(k));
          f.append({L.isCatch(k), c});
        }
        break;
      }
      case Instruction::VAArg:
      {
        ref(I.getOperand(0), f);
        f.push_back(type(I.getType()));
        break;
      }
      default:
        fail(std::string("unsupported instruction ") + I.getOpcodeName());
      }
      f.push_back(I.getDebugLoc() ? md(I.getDebugLoc().getAsMDNode()) : 0);
      SmallVector<std::pair<unsigned, MDNode*>, 4> attached;
      I.getAllMetadataOtherThanDebugLoc(attached);
      f.push_back(attached.size());
      for (auto& [k, n] : attached)
      {
        uint64_t s = kind(k), m = md(n);
        f.append({s, m});
      }
      if (names)
        f.push_back(str(I.getName()));
      emit(T_INST, f);
    }
  };

  // ---------------------------------------------------------------------------------------------------
  // The replay: a tape to a module, through the C++ API.

  struct Replay
  {
    Replay(const Tape& tape, LLVMContext& context, bool names) : tape(tape), ctx(context), names(names) {}

    const Tape& tape;
    LLVMContext& ctx;
    bool names;
    const uint64_t* p = nullptr;
    std::unique_ptr<Module> module;
    std::vector<Type*> types;
    std::vector<Constant*> consts;
    std::vector<Metadata*> mds{nullptr};
    std::vector<AttributeList> attrs{AttributeList()};
    std::vector<InlineAsm*> asms;
    std::vector<Comdat*> comdats{nullptr};
    std::vector<int> kinds; // per string id, the context's metadata kind (-1: not asked yet)
    // the body being built
    Function* function = nullptr;
    std::vector<BasicBlock*> blocks;
    std::vector<Value*> locals;
    DenseMap<uint64_t, Argument*> placeholders;
    size_t nextLocal = 0;
    BasicBlock* block = nullptr;
    size_t blockIndex = 0;
    SmallVector<DbgRecord*, 4> pendingRecords;

    uint64_t next() { return *p++; }
    StringRef string(uint64_t id) { return tape.strings[id]; }
    Metadata* m(uint64_t id) { return mds[id]; }
    MDString* s(uint64_t id) { return cast_or_null<MDString>(mds[id]); }
    unsigned kind(uint64_t stringId)
    {
      if (kinds.size() <= stringId)
        kinds.resize(tape.strings.size(), -1);
      if (kinds[stringId] < 0)
        kinds[stringId] = int(ctx.getMDKindID(string(stringId)));
      return unsigned(kinds[stringId]);
    }

    Value* value()
    {
      uint64_t w = next();
      switch (w & 7)
      {
      case R_LOCAL:
        return locals[w >> 3];
      case R_CONST:
        return consts[w >> 3];
      case R_BLOCK:
        return blocks[w >> 3];
      case R_FWD:
      {
        Type* t = types[next()];
        if (Value* made = locals[w >> 3])
          return made;
        Argument*& placeholder = placeholders[w >> 3];
        if (!placeholder)
          placeholder = new Argument(t);
        return placeholder;
      }
      case R_MD:
        return MetadataAsValue::get(ctx, mds[w >> 3]);
      case R_MDLOCAL:
        return MetadataAsValue::get(ctx, LocalAsMetadata::get(value()));
      case R_ASM:
        return asms[w >> 3];
      default:
        return nullptr;
      }
    }

    void typeRecord()
    {
      uint64_t k = next();
      Type* t = nullptr;
      switch (k)
      {
      case TY_SIMPLE:
        switch (Type::TypeID(next()))
        {
        case Type::VoidTyID:
          t = Type::getVoidTy(ctx);
          break;
        case Type::HalfTyID:
          t = Type::getHalfTy(ctx);
          break;
        case Type::BFloatTyID:
          t = Type::getBFloatTy(ctx);
          break;
        case Type::FloatTyID:
          t = Type::getFloatTy(ctx);
          break;
        case Type::DoubleTyID:
          t = Type::getDoubleTy(ctx);
          break;
        case Type::X86_FP80TyID:
          t = Type::getX86_FP80Ty(ctx);
          break;
        case Type::FP128TyID:
          t = Type::getFP128Ty(ctx);
          break;
        case Type::PPC_FP128TyID:
          t = Type::getPPC_FP128Ty(ctx);
          break;
        case Type::LabelTyID:
          t = Type::getLabelTy(ctx);
          break;
        case Type::MetadataTyID:
          t = Type::getMetadataTy(ctx);
          break;
        case Type::TokenTyID:
          t = Type::getTokenTy(ctx);
          break;
        case Type::X86_MMXTyID:
          t = Type::getX86_MMXTy(ctx);
          break;
        case Type::X86_AMXTyID:
          t = Type::getX86_AMXTy(ctx);
          break;
        default:
          fail("bad simple type");
        }
        break;
      case TY_INT:
        t = IntegerType::get(ctx, unsigned(next()));
        break;
      case TY_PTR:
        t = PointerType::get(ctx, unsigned(next()));
        break;
      case TY_ARRAY:
      {
        Type* e = types[next()];
        t = ArrayType::get(e, next());
        break;
      }
      case TY_VECTOR:
      {
        Type* e = types[next()];
        t = FixedVectorType::get(e, unsigned(next()));
        break;
      }
      case TY_LITERAL_STRUCT:
      case TY_NAMED_STRUCT:
      {
        StringRef name = k == TY_NAMED_STRUCT ? string(next()) : StringRef();
        bool packed = next();
        uint64_t n = next();
        SmallVector<Type*, 16> elements;
        for (uint64_t i = 0; i < n; ++i)
          elements.push_back(types[next()]);
        t = k == TY_NAMED_STRUCT ? StructType::create(ctx, elements, name, packed) : StructType::get(ctx, elements, packed);
        break;
      }
      case TY_OPAQUE_STRUCT:
        t = StructType::create(ctx, string(next()));
        break;
      case TY_FUNCTION:
      {
        bool varArg = next();
        Type* r = types[next()];
        uint64_t n = next();
        SmallVector<Type*, 16> params;
        for (uint64_t i = 0; i < n; ++i)
          params.push_back(types[next()]);
        t = FunctionType::get(r, params, varArg);
        break;
      }
      default:
        fail("bad type record");
      }
      types.push_back(t);
    }

    APInt apint(unsigned bits)
    {
      uint64_t words = next();
      APInt v(bits, ArrayRef<uint64_t>(p, words));
      p += words;
      return v;
    }

    void constRecord()
    {
      uint64_t k = next();
      Constant* c = nullptr;
      switch (k)
      {
      case C_INT:
      {
        Type* t = types[next()];
        c = ConstantInt::get(ctx, apint(t->getIntegerBitWidth()));
        break;
      }
      case C_FP:
      {
        Type* t = types[next()];
        c = ConstantFP::get(ctx, APFloat(t->getFltSemantics(), apint(t->getPrimitiveSizeInBits().getFixedValue())));
        break;
      }
      case C_NULL:
        c = ConstantPointerNull::get(cast<PointerType>(types[next()]));
        break;
      case C_UNDEF:
        c = UndefValue::get(types[next()]);
        break;
      case C_POISON:
        c = PoisonValue::get(types[next()]);
        break;
      case C_ZERO:
        c = ConstantAggregateZero::get(types[next()]);
        break;
      case C_TOKEN_NONE:
        c = ConstantTokenNone::get(ctx);
        break;
      case C_DATA:
      {
        Type* t = types[next()];
        StringRef data = string(next());
        if (auto* a = dyn_cast<ArrayType>(t))
          c = ConstantDataArray::getRaw(data, a->getNumElements(), a->getElementType());
        else
          c = ConstantDataVector::getRaw(data, cast<FixedVectorType>(t)->getNumElements(), cast<FixedVectorType>(t)->getElementType());
        break;
      }
      case C_ARRAY:
      case C_STRUCT:
      case C_VECTOR:
      {
        Type* t = types[next()];
        uint64_t n = next();
        SmallVector<Constant*, 16> ops;
        for (uint64_t i = 0; i < n; ++i)
          ops.push_back(consts[next()]);
        c = k == C_ARRAY ? ConstantArray::get(cast<ArrayType>(t), ops) : k == C_STRUCT ? ConstantStruct::get(cast<StructType>(t), ops) : ConstantVector::get(ops);
        break;
      }
      case C_EXPR_CAST:
      {
        unsigned op = unsigned(next());
        Constant* v = consts[next()];
        c = ConstantExpr::getCast(op, v, types[next()]);
        break;
      }
      case C_EXPR_BINARY:
      {
        unsigned op = unsigned(next());
        Constant* a = consts[next()];
        Constant* b = consts[next()];
        c = ConstantExpr::get(op, a, b, unsigned(next()));
        break;
      }
      case C_EXPR_GEP:
      {
        Type* t = types[next()];
        unsigned flags = unsigned(next());
        uint64_t n = next();
        Constant* base = consts[next()];
        SmallVector<Constant*, 8> idx;
        for (uint64_t i = 1; i < n; ++i)
          idx.push_back(consts[next()]);
        c = ConstantExpr::getGetElementPtr(t, base, idx, GEPNoWrapFlags::fromRaw(flags));
        break;
      }
      default:
        fail("bad constant record");
      }
      consts.push_back(c);
    }

    template<class T, class... A> MDNode* get(bool distinct, A... args)
    {
      return distinct ? (MDNode*)T::getDistinct(ctx, args...) : (MDNode*)T::get(ctx, args...);
    }

    void mdRecord()
    {
      uint64_t id = next();
      uint64_t form = next();
      if (mds.size() <= id)
        mds.resize(id + 1, nullptr);
      if (form == 0)
      {
        mds[id] = MDString::get(ctx, string(next()));
        return;
      }
      if (form == 1)
      {
        mds[id] = ConstantAsMetadata::get(consts[next()]);
        return;
      }
      unsigned k = unsigned(next());
      bool distinct = next();
      MDNode* node = nullptr;
      switch (k)
      {
      case Metadata::MDTupleKind:
      {
        uint64_t n = next();
        SmallVector<Metadata*, 16> ops;
        for (uint64_t i = 0; i < n; ++i)
          ops.push_back(m(next()));
        node = distinct ? MDTuple::getDistinct(ctx, ops) : MDTuple::get(ctx, ops);
        break;
      }
      case Metadata::DILocationKind:
      {
        unsigned line = unsigned(next()), column = unsigned(next());
        Metadata* scope = m(next());
        Metadata* inlined = m(next());
        bool implicit = next();
        node = distinct ? DILocation::getDistinct(ctx, line, column, scope, inlined, implicit) : DILocation::get(ctx, line, column, scope, inlined, implicit);
        break;
      }
      case Metadata::DIExpressionKind:
      {
        uint64_t n = next();
        ArrayRef<uint64_t> elements(p, n);
        p += n;
        node = get<DIExpression>(distinct, elements);
        break;
      }
      case Metadata::DILocalVariableKind:
      {
        Metadata* scope = m(next());
        MDString* name = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        Metadata* ty = m(next());
        unsigned arg = unsigned(next());
        auto flags = DINode::DIFlags(next());
        uint32_t align = uint32_t(next());
        Metadata* annotations = m(next());
        node = get<DILocalVariable>(distinct, scope, name, file, line, ty, arg, flags, align, annotations);
        break;
      }
      case Metadata::DISubprogramKind:
      {
        Metadata* scope = m(next());
        MDString* name = s(next());
        MDString* linkage = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        Metadata* ty = m(next());
        unsigned scopeLine = unsigned(next());
        Metadata* containing = m(next());
        unsigned virtualIndex = unsigned(next());
        int adjustment = int(int64_t(next()));
        auto flags = DINode::DIFlags(next());
        auto spFlags = DISubprogram::DISPFlags(next());
        Metadata* unit = m(next());
        Metadata* templates = m(next());
        Metadata* declaration = m(next());
        Metadata* retained = m(next());
        Metadata* thrown = m(next());
        Metadata* annotations = m(next());
        MDString* target = s(next());
        node = get<DISubprogram>(distinct, scope, name, linkage, file, line, ty, scopeLine, containing, virtualIndex, adjustment, flags, spFlags, unit, templates,
                                 declaration, retained, thrown, annotations, target);
        break;
      }
      case Metadata::DIDerivedTypeKind:
      {
        unsigned tag = unsigned(next());
        MDString* name = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        Metadata* scope = m(next());
        Metadata* base = m(next());
        uint64_t size = next();
        uint32_t align = uint32_t(next());
        uint64_t offset = next();
        bool hasSpace = next();
        unsigned space = unsigned(next());
        auto flags = DINode::DIFlags(next());
        Metadata* extra = m(next());
        Metadata* annotations = m(next());
        std::optional<unsigned> addressSpace = hasSpace ? std::optional<unsigned>(space) : std::nullopt;
        std::optional<DIDerivedType::PtrAuthData> auth;
        node = get<DIDerivedType>(distinct, tag, name, file, line, scope, base, size, align, offset, addressSpace, auth, flags, extra, annotations);
        break;
      }
      case Metadata::DICompositeTypeKind:
      {
        unsigned tag = unsigned(next());
        MDString* name = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        Metadata* scope = m(next());
        Metadata* base = m(next());
        uint64_t size = next();
        uint32_t align = uint32_t(next());
        uint64_t offset = next();
        auto flags = DINode::DIFlags(next());
        Metadata* elements = m(next());
        unsigned lang = unsigned(next());
        Metadata* vtable = m(next());
        Metadata* templates = m(next());
        MDString* identifier = s(next());
        Metadata* discriminator = m(next());
        Metadata* location = m(next());
        Metadata* associated = m(next());
        Metadata* allocated = m(next());
        Metadata* rank = m(next());
        Metadata* annotations = m(next());
        node = get<DICompositeType>(distinct, tag, name, file, line, scope, base, size, align, offset, flags, elements, lang, vtable, templates, identifier,
                                    discriminator, location, associated, allocated, rank, annotations);
        break;
      }
      case Metadata::DIEnumeratorKind:
      {
        unsigned bits = unsigned(next());
        APInt v = apint(bits);
        bool isUnsigned = next();
        MDString* name = s(next());
        node = get<DIEnumerator>(distinct, v, isUnsigned, name);
        break;
      }
      case Metadata::DIGlobalVariableKind:
      {
        Metadata* scope = m(next());
        MDString* name = s(next());
        MDString* linkage = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        Metadata* ty = m(next());
        bool local = next(), definition = next();
        Metadata* decl = m(next());
        Metadata* templates = m(next());
        uint32_t align = uint32_t(next());
        Metadata* annotations = m(next());
        node = get<DIGlobalVariable>(distinct, scope, name, linkage, file, line, ty, local, definition, decl, templates, align, annotations);
        break;
      }
      case Metadata::DIGlobalVariableExpressionKind:
      {
        Metadata* variable = m(next());
        Metadata* expression = m(next());
        node = get<DIGlobalVariableExpression>(distinct, variable, expression);
        break;
      }
      case Metadata::DIFileKind:
      {
        MDString* name = s(next());
        MDString* directory = s(next());
        bool hasChecksum = next();
        auto checksumKind = DIFile::ChecksumKind(next());
        MDString* checksumValue = s(next());
        MDString* source = s(next());
        std::optional<DIFile::ChecksumInfo<MDString*>> checksum;
        if (hasChecksum)
          checksum.emplace(checksumKind, checksumValue);
        node = get<DIFile>(distinct, name, directory, checksum, source);
        break;
      }
      case Metadata::DISubrangeKind:
      {
        Metadata* count = m(next());
        Metadata* lower = m(next());
        Metadata* upper = m(next());
        Metadata* stride = m(next());
        node = get<DISubrange>(distinct, count, lower, upper, stride);
        break;
      }
      case Metadata::DIBasicTypeKind:
      {
        unsigned tag = unsigned(next());
        MDString* name = s(next());
        uint64_t size = next();
        uint32_t align = uint32_t(next());
        unsigned encoding = unsigned(next());
        auto flags = DINode::DIFlags(next());
        node = get<DIBasicType>(distinct, tag, name, size, align, encoding, flags);
        break;
      }
      case Metadata::DISubroutineTypeKind:
      {
        auto flags = DINode::DIFlags(next());
        uint8_t cc = uint8_t(next());
        Metadata* typesArray = m(next());
        node = get<DISubroutineType>(distinct, flags, cc, typesArray);
        break;
      }
      case Metadata::DICompileUnitKind:
      {
        unsigned lang = unsigned(next());
        Metadata* file = m(next());
        MDString* producer = s(next());
        bool optimized = next();
        MDString* flags = s(next());
        unsigned runtime = unsigned(next());
        MDString* split = s(next());
        unsigned emission = unsigned(next());
        Metadata* enums = m(next());
        Metadata* retained = m(next());
        Metadata* globals = m(next());
        Metadata* imported = m(next());
        Metadata* macros = m(next());
        uint64_t dwo = next();
        bool splitInlining = next(), profiling = next();
        unsigned nameTable = unsigned(next());
        bool ranges = next();
        MDString* sysroot = s(next());
        MDString* sdk = s(next());
        node = DICompileUnit::getDistinct(ctx, lang, file, producer, optimized, flags, runtime, split, emission, enums, retained, globals, imported, macros, dwo,
                                          splitInlining, profiling, nameTable, ranges, sysroot, sdk);
        break;
      }
      case Metadata::DILexicalBlockKind:
      {
        Metadata* scope = m(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next()), column = unsigned(next());
        node = get<DILexicalBlock>(distinct, scope, file, line, column);
        break;
      }
      case Metadata::DILexicalBlockFileKind:
      {
        Metadata* scope = m(next());
        Metadata* file = m(next());
        unsigned discriminator = unsigned(next());
        node = get<DILexicalBlockFile>(distinct, scope, file, discriminator);
        break;
      }
      case Metadata::DINamespaceKind:
      {
        Metadata* scope = m(next());
        MDString* name = s(next());
        bool exportSymbols = next();
        node = get<DINamespace>(distinct, scope, name, exportSymbols);
        break;
      }
      case Metadata::DITemplateTypeParameterKind:
      {
        MDString* name = s(next());
        Metadata* ty = m(next());
        bool isDefault = next();
        node = get<DITemplateTypeParameter>(distinct, name, ty, isDefault);
        break;
      }
      case Metadata::DITemplateValueParameterKind:
      {
        unsigned tag = unsigned(next());
        MDString* name = s(next());
        Metadata* ty = m(next());
        bool isDefault = next();
        Metadata* v = m(next());
        node = get<DITemplateValueParameter>(distinct, tag, name, ty, isDefault, v);
        break;
      }
      case Metadata::DILabelKind:
      {
        Metadata* scope = m(next());
        MDString* name = s(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        node = get<DILabel>(distinct, scope, name, file, line);
        break;
      }
      case Metadata::DIImportedEntityKind:
      {
        unsigned tag = unsigned(next());
        Metadata* scope = m(next());
        Metadata* entity = m(next());
        Metadata* file = m(next());
        unsigned line = unsigned(next());
        MDString* name = s(next());
        Metadata* elements = m(next());
        node = get<DIImportedEntity>(distinct, tag, scope, entity, file, line, name, elements);
        break;
      }
      default:
        fail("bad metadata record");
      }
      if (Metadata* temporary = mds[id])
      {
        auto* t = cast<MDNode>(temporary);
        t->replaceAllUsesWith(node);
        MDNode::deleteTemporary(t);
      }
      mds[id] = node;
    }

    void attrsRecord()
    {
      uint64_t count = next();
      SmallVector<std::pair<unsigned, AttributeSet>, 8> sets;
      for (uint64_t i = 0; i < count; ++i)
      {
        unsigned index = unsigned(next());
        uint64_t n = next();
        AttrBuilder b(ctx);
        for (uint64_t j = 0; j < n; ++j)
          switch (next())
          {
          case A_STRING:
          {
            StringRef key = string(next());
            b.addAttribute(key, string(next()));
            break;
          }
          case A_TYPE:
          {
            auto k = Attribute::AttrKind(next());
            uint64_t t = next();
            b.addTypeAttr(k, t ? types[t - 1] : nullptr);
            break;
          }
          case A_INT:
          {
            auto k = Attribute::AttrKind(next());
            b.addRawIntAttr(k, next());
            break;
          }
          case A_ENUM:
            b.addAttribute(Attribute::AttrKind(next()));
            break;
          default:
            fail("bad attribute record");
          }
        sets.emplace_back(index, AttributeSet::get(ctx, b));
      }
      attrs.push_back(AttributeList::get(ctx, sets));
    }

    void metadataOf(GlobalObject* g)
    {
      uint64_t n = next();
      for (uint64_t i = 0; i < n; ++i)
      {
        unsigned k = kind(next());
        g->addMetadata(k, *cast<MDNode>(m(next())));
      }
    }

    void instruction()
    {
      unsigned op = unsigned(next());
      Instruction* I = nullptr;
      BasicBlock* B = block;
      switch (op)
      {
      case Instruction::Ret:
        I = ReturnInst::Create(ctx, next() ? value() : nullptr, B);
        break;
      case Instruction::Br:
        if (next())
        {
          Value* c = value();
          BasicBlock* t = blocks[next()];
          BasicBlock* f = blocks[next()];
          I = BranchInst::Create(t, f, c, B);
        }
        else
          I = BranchInst::Create(blocks[next()], B);
        break;
      case Instruction::Switch:
      {
        Value* c = value();
        BasicBlock* d = blocks[next()];
        uint64_t n = next();
        auto* S = SwitchInst::Create(c, d, unsigned(n), B);
        for (uint64_t i = 0; i < n; ++i)
        {
          auto* v = cast<ConstantInt>(consts[next()]);
          S->addCase(v, blocks[next()]);
        }
        I = S;
        break;
      }
      case Instruction::Invoke:
      case Instruction::Call:
      {
        auto* fnType = cast<FunctionType>(types[next()]);
        Value* callee = value();
        uint64_t n = next();
        SmallVector<Value*, 8> args;
        for (uint64_t i = 0; i < n; ++i)
          args.push_back(value());
        auto cc = CallingConv::ID(next());
        AttributeList list = attrs[next()];
        uint64_t bundleCount = next();
        SmallVector<OperandBundleDef, 1> bundles;
        for (uint64_t i = 0; i < bundleCount; ++i)
        {
          std::string tag = string(next()).str();
          uint64_t inputs = next();
          std::vector<Value*> in;
          for (uint64_t j = 0; j < inputs; ++j)
            in.push_back(value());
          bundles.emplace_back(std::move(tag), std::move(in));
        }
        CallBase* C;
        if (op == Instruction::Invoke)
        {
          BasicBlock* normal = blocks[next()];
          BasicBlock* unwind = blocks[next()];
          C = InvokeInst::Create(fnType, callee, normal, unwind, args, bundles, "", B);
        }
        else
        {
          auto* call = CallInst::Create(fnType, callee, args, bundles, "", B);
          call->setTailCallKind(CallInst::TailCallKind(next()));
          unpackFMF(call, next());
          C = call;
        }
        C->setCallingConv(cc);
        C->setAttributes(list);
        I = C;
        break;
      }
      case Instruction::Resume:
        I = ResumeInst::Create(value(), B);
        break;
      case Instruction::Freeze:
        I = new FreezeInst(value(), "", B);
        break;
      case Instruction::Unreachable:
        I = new UnreachableInst(ctx, B);
        break;
      case Instruction::CleanupRet:
      {
        Value* pad = value();
        uint64_t u = next();
        I = CleanupReturnInst::Create(pad, u ? blocks[u - 1] : nullptr, B);
        break;
      }
      case Instruction::CatchRet:
      {
        Value* pad = value();
        I = CatchReturnInst::Create(pad, blocks[next()], B);
        break;
      }
      case Instruction::CatchSwitch:
      {
        Value* parent = value();
        uint64_t u = next();
        uint64_t n = next();
        auto* S = CatchSwitchInst::Create(parent, u ? blocks[u - 1] : nullptr, unsigned(n), "", B);
        for (uint64_t i = 0; i < n; ++i)
          S->addHandler(blocks[next()]);
        I = S;
        break;
      }
      case Instruction::CatchPad:
      case Instruction::CleanupPad:
      {
        Value* parent = value();
        uint64_t n = next();
        SmallVector<Value*, 4> args;
        for (uint64_t i = 0; i < n; ++i)
          args.push_back(value());
        if (op == Instruction::CatchPad)
          I = CatchPadInst::Create(parent, args, "", B);
        else
          I = CleanupPadInst::Create(parent, args, "", B);
        break;
      }
      case Instruction::FNeg:
      {
        Value* v = value();
        I = UnaryOperator::Create(Instruction::FNeg, v, "", B);
        unpackFMF(I, next());
        break;
      }
      case Instruction::Add:
      case Instruction::FAdd:
      case Instruction::Sub:
      case Instruction::FSub:
      case Instruction::Mul:
      case Instruction::FMul:
      case Instruction::UDiv:
      case Instruction::SDiv:
      case Instruction::FDiv:
      case Instruction::URem:
      case Instruction::SRem:
      case Instruction::FRem:
      case Instruction::Shl:
      case Instruction::LShr:
      case Instruction::AShr:
      case Instruction::And:
      case Instruction::Or:
      case Instruction::Xor:
      {
        Value* a = value();
        Value* b = value();
        I = BinaryOperator::Create(Instruction::BinaryOps(op), a, b, "", B);
        flags(I, next());
        break;
      }
      case Instruction::Alloca:
      {
        Type* t = types[next()];
        Value* size = value();
        uint64_t align = next();
        unsigned space = unsigned(next());
        uint64_t bits = next();
        auto* A = new AllocaInst(t, space, size, Align(align), "", B);
        A->setUsedWithInAlloca(bits & 1);
        A->setSwiftError(bits & 2);
        I = A;
        break;
      }
      case Instruction::Load:
      {
        Type* t = types[next()];
        Value* ptr = value();
        uint64_t align = next();
        bool isVolatile = next();
        auto ordering = AtomicOrdering(next());
        auto scope = SyncScope::ID(next());
        I = new LoadInst(t, ptr, "", isVolatile, Align(align), ordering, scope, B);
        break;
      }
      case Instruction::Store:
      {
        Value* v = value();
        Value* ptr = value();
        uint64_t align = next();
        bool isVolatile = next();
        auto ordering = AtomicOrdering(next());
        auto scope = SyncScope::ID(next());
        I = new StoreInst(v, ptr, isVolatile, Align(align), ordering, scope, B);
        break;
      }
      case Instruction::GetElementPtr:
      {
        Type* t = types[next()];
        Value* ptr = value();
        uint64_t n = next();
        SmallVector<Value*, 4> idx;
        for (uint64_t i = 0; i < n; ++i)
          idx.push_back(value());
        auto* G = GetElementPtrInst::Create(t, ptr, idx, "", B);
        G->setNoWrapFlags(GEPNoWrapFlags::fromRaw(unsigned(next())));
        I = G;
        break;
      }
      case Instruction::Fence:
      {
        auto ordering = AtomicOrdering(next());
        I = new FenceInst(ctx, ordering, SyncScope::ID(next()), B);
        break;
      }
      case Instruction::AtomicCmpXchg:
      {
        Value* ptr = value();
        Value* cmp = value();
        Value* v = value();
        uint64_t align = next();
        auto success = AtomicOrdering(next());
        auto failure = AtomicOrdering(next());
        auto scope = SyncScope::ID(next());
        uint64_t bits = next();
        auto* X = new AtomicCmpXchgInst(ptr, cmp, v, Align(align), success, failure, scope, B);
        X->setVolatile(bits & 1);
        X->setWeak(bits & 2);
        I = X;
        break;
      }
      case Instruction::AtomicRMW:
      {
        auto operation = AtomicRMWInst::BinOp(next());
        Value* ptr = value();
        Value* v = value();
        uint64_t align = next();
        auto ordering = AtomicOrdering(next());
        auto scope = SyncScope::ID(next());
        bool isVolatile = next();
        auto* X = new AtomicRMWInst(operation, ptr, v, Align(align), ordering, scope, B);
        X->setVolatile(isVolatile);
        I = X;
        break;
      }
      case Instruction::Trunc:
      case Instruction::ZExt:
      case Instruction::SExt:
      case Instruction::FPToUI:
      case Instruction::FPToSI:
      case Instruction::UIToFP:
      case Instruction::SIToFP:
      case Instruction::FPTrunc:
      case Instruction::FPExt:
      case Instruction::PtrToInt:
      case Instruction::IntToPtr:
      case Instruction::BitCast:
      case Instruction::AddrSpaceCast:
      {
        Value* v = value();
        Type* t = types[next()];
        I = CastInst::Create(Instruction::CastOps(op), v, t, "", B);
        flags(I, next());
        break;
      }
      case Instruction::ICmp:
      case Instruction::FCmp:
      {
        auto predicate = CmpInst::Predicate(next());
        Value* a = value();
        Value* b = value();
        if (op == Instruction::ICmp)
          I = new ICmpInst(B, predicate, a, b);
        else
          I = new FCmpInst(B, predicate, a, b);
        unpackFMF(I, next());
        break;
      }
      case Instruction::PHI:
      {
        Type* t = types[next()];
        uint64_t n = next();
        auto* P = PHINode::Create(t, unsigned(n), "", B);
        for (uint64_t i = 0; i < n; ++i)
        {
          Value* v = value();
          P->addIncoming(v, blocks[next()]);
        }
        unpackFMF(P, next());
        I = P;
        break;
      }
      case Instruction::Select:
      {
        Value* c = value();
        Value* a = value();
        Value* b = value();
        I = SelectInst::Create(c, a, b, "", B);
        unpackFMF(I, next());
        break;
      }
      case Instruction::ExtractElement:
      {
        Value* v = value();
        Value* i = value();
        I = ExtractElementInst::Create(v, i, "", B);
        break;
      }
      case Instruction::InsertElement:
      {
        Value* v = value();
        Value* e = value();
        Value* i = value();
        I = InsertElementInst::Create(v, e, i, "", B);
        break;
      }
      case Instruction::ShuffleVector:
      {
        Value* a = value();
        Value* b = value();
        uint64_t n = next();
        SmallVector<int, 16> mask;
        for (uint64_t i = 0; i < n; ++i)
          mask.push_back(int(int64_t(next())));
        I = new ShuffleVectorInst(a, b, mask, "", B);
        break;
      }
      case Instruction::ExtractValue:
      {
        Value* agg = value();
        uint64_t n = next();
        SmallVector<unsigned, 4> idx;
        for (uint64_t i = 0; i < n; ++i)
          idx.push_back(unsigned(next()));
        I = ExtractValueInst::Create(agg, idx, "", B);
        break;
      }
      case Instruction::InsertValue:
      {
        Value* agg = value();
        Value* v = value();
        uint64_t n = next();
        SmallVector<unsigned, 4> idx;
        for (uint64_t i = 0; i < n; ++i)
          idx.push_back(unsigned(next()));
        I = InsertValueInst::Create(agg, v, idx, "", B);
        break;
      }
      case Instruction::LandingPad:
      {
        Type* t = types[next()];
        bool cleanup = next();
        uint64_t n = next();
        auto* L = LandingPadInst::Create(t, unsigned(n), "", B);
        L->setCleanup(cleanup);
        for (uint64_t i = 0; i < n; ++i)
        {
          next(); // (catch or filter: the clause's type says which)
          L->addClause(consts[next()]);
        }
        I = L;
        break;
      }
      case Instruction::VAArg:
      {
        Value* v = value();
        I = new VAArgInst(v, types[next()], "", B);
        break;
      }
      default:
        fail("bad instruction record");
      }
      if (uint64_t at = next())
        I->setDebugLoc(DebugLoc(cast<DILocation>(mds[at])));
      uint64_t attached = next();
      for (uint64_t i = 0; i < attached; ++i)
      {
        unsigned k = kind(next());
        I->setMetadata(k, cast<MDNode>(m(next())));
      }
      if (names)
        I->setName(string(next()));
      for (DbgRecord* r : pendingRecords)
        B->insertDbgRecordBefore(r, I->getIterator());
      pendingRecords.clear();
      locals[nextLocal++] = I;
    }

    void flags(Instruction* I, uint64_t bits)
    {
      if (isa<OverflowingBinaryOperator>(I))
      {
        I->setHasNoUnsignedWrap(bits & 1);
        I->setHasNoSignedWrap(bits & 2);
      }
      if (isa<PossiblyExactOperator>(I))
        I->setIsExact(bits & 4);
      if (auto* D = dyn_cast<PossiblyDisjointInst>(I))
        D->setIsDisjoint(bits & 8);
      if (isa<PossiblyNonNegInst>(I))
        I->setNonNeg(bits & 16);
      if (auto* T = dyn_cast<TruncInst>(I))
      {
        T->setHasNoUnsignedWrap(bits & 32);
        T->setHasNoSignedWrap(bits & 64);
      }
      unpackFMF(I, bits >> 8);
    }

    void debugRecord()
    {
      bool trailing = next();
      auto type = DbgVariableRecord::LocationType(next());
      Value* location = nullptr;
      Metadata* rawLocation = nullptr;
      if (next() == 0)
        location = value();
      else
        rawLocation = m(next());
      auto* variable = cast<DILocalVariable>(m(next()));
      auto* expression = cast<DIExpression>(m(next()));
      auto* at = cast_or_null<DILocation>(m(next()));
      DbgVariableRecord* r;
      if (location)
        r = type == DbgVariableRecord::LocationType::Declare ? DbgVariableRecord::createDVRDeclare(location, variable, expression, at)
                                                              : DbgVariableRecord::createDbgVariableRecord(location, variable, expression, at);
      else
        r = new DbgVariableRecord(rawLocation, variable, expression, at, type);
      if (trailing)
        block->insertDbgRecordBefore(r, block->end());
      else
        pendingRecords.push_back(r);
    }

    std::unique_ptr<Module> run()
    {
      p = tape.words.data();
      const uint64_t* end = p + tape.words.size();
      while (p < end)
        switch (next())
        {
        case T_MODULE:
        {
          StringRef triple = string(next()), layout = string(next()), source = string(next()), inlineAsm = string(next());
          module = std::make_unique<Module>(source, ctx);
          module->setTargetTriple(triple);
          module->setDataLayout(layout);
          module->setSourceFileName(source);
          if (!inlineAsm.empty())
            module->setModuleInlineAsm(inlineAsm);
          module->setIsNewDbgInfoFormat(true);
          break;
        }
        case T_TYPE:
          typeRecord();
          break;
        case T_COMDAT:
        {
          Comdat* c = module->getOrInsertComdat(string(next()));
          c->setSelectionKind(Comdat::SelectionKind(next()));
          comdats.push_back(c);
          break;
        }
        case T_GVAR:
        {
          StringRef name = string(next());
          Type* t = types[next()];
          bool isConstant = next();
          auto linkage = GlobalValue::LinkageTypes(next());
          unsigned space = unsigned(next());
          auto tls = GlobalValue::ThreadLocalMode(next());
          bool externallyInitialized = next();
          consts.push_back(new GlobalVariable(*module, t, isConstant, linkage, nullptr, name, nullptr, tls, space, externallyInitialized));
          break;
        }
        case T_FUNC:
        {
          StringRef name = string(next());
          auto* t = cast<FunctionType>(types[next()]);
          auto linkage = GlobalValue::LinkageTypes(next());
          unsigned space = unsigned(next());
          consts.push_back(Function::Create(t, linkage, space, name, module.get()));
          break;
        }
        case T_CONST:
          constRecord();
          break;
        case T_MD:
          mdRecord();
          break;
        case T_MD_FWD:
        {
          uint64_t id = next();
          if (mds.size() <= id)
            mds.resize(id + 1, nullptr);
          mds[id] = MDTuple::getTemporary(ctx, std::nullopt).release();
          break;
        }
        case T_ATTRS:
          attrsRecord();
          break;
        case T_ASM:
        {
          auto* t = cast<FunctionType>(types[next()]);
          StringRef text = string(next()), constraints = string(next());
          bool sideEffects = next(), alignStack = next();
          auto dialect = InlineAsm::AsmDialect(next());
          bool canThrow = next();
          asms.push_back(InlineAsm::get(t, text, constraints, sideEffects, alignStack, dialect, canThrow));
          break;
        }
        case T_GVAR_PROPS:
        {
          auto* g = cast<GlobalVariable>(consts[next()]);
          if (uint64_t init = next())
            g->setInitializer(consts[init - 1]);
          if (uint64_t align = next())
            g->setAlignment(Align(align));
          if (uint64_t section = next())
            g->setSection(string(section - 1));
          if (uint64_t c = next())
            g->setComdat(comdats[c]);
          g->setVisibility(GlobalValue::VisibilityTypes(next()));
          g->setDLLStorageClass(GlobalValue::DLLStorageClassTypes(next()));
          g->setUnnamedAddr(GlobalValue::UnnamedAddr(next()));
          g->setDSOLocal(next());
          metadataOf(g);
          break;
        }
        case T_FUNC_PROPS:
        {
          auto* f = cast<Function>(consts[next()]);
          f->setCallingConv(CallingConv::ID(next()));
          f->setAttributes(attrs[next()]);
          if (uint64_t c = next())
            f->setComdat(comdats[c]);
          if (uint64_t section = next())
            f->setSection(string(section - 1));
          if (uint64_t align = next())
            f->setAlignment(Align(align));
          if (uint64_t personality = next())
            f->setPersonalityFn(consts[personality - 1]);
          f->setVisibility(GlobalValue::VisibilityTypes(next()));
          f->setDLLStorageClass(GlobalValue::DLLStorageClassTypes(next()));
          f->setUnnamedAddr(GlobalValue::UnnamedAddr(next()));
          f->setDSOLocal(next());
          metadataOf(f);
          break;
        }
        case T_BODY:
        {
          function = cast<Function>(consts[next()]);
          uint64_t blockCount = next(), localCount = next();
          blocks.clear();
          for (uint64_t i = 0; i < blockCount; ++i)
            blocks.push_back(BasicBlock::Create(ctx, "", function));
          locals.assign(localCount, nullptr);
          nextLocal = 0;
          for (Argument& a : function->args())
            locals[nextLocal++] = &a;
          if (names)
          {
            uint64_t n = next();
            for (uint64_t i = 0; i < n; ++i)
              function->getArg(unsigned(i))->setName(string(next()));
          }
          blockIndex = 0;
          block = nullptr;
          break;
        }
        case T_BLOCK:
          block = blocks[blockIndex++];
          if (names)
            block->setName(string(next()));
          break;
        case T_INST:
          instruction();
          break;
        case T_DBG:
          debugRecord();
          break;
        case T_BODY_END:
          for (auto& [id, placeholder] : placeholders)
          {
            placeholder->replaceAllUsesWith(locals[id]);
            delete placeholder;
          }
          placeholders.clear();
          function = nullptr;
          break;
        case T_NAMED_MD:
        {
          NamedMDNode* n = module->getOrInsertNamedMetadata(string(next()));
          uint64_t count = next();
          for (uint64_t i = 0; i < count; ++i)
            n->addOperand(cast<MDNode>(m(next())));
          break;
        }
        case T_END:
          return std::move(module);
        default:
          fail("bad tape record");
        }
      fail("the tape has no end");
    }
  };

  // ---------------------------------------------------------------------------------------------------
  // The harness.

  using Clock = std::chrono::steady_clock;
  double seconds(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double>(b - a).count(); }

  std::string printed(const Module& m)
  {
    std::string text;
    raw_string_ostream out(text);
    m.print(out, nullptr);
    out.flush();
    return text;
  }

  // The module's object as kpp's back end makes a debug module's (backend.cpp; without its two passes of its own).
  std::string objectOf(Module& module, double& elapsed)
  {
    auto start = Clock::now();
    std::string error;
    const Target* target = TargetRegistry::lookupTarget(module.getTargetTriple(), error);
    if (!target)
      fail(error);
    Triple triple(module.getTargetTriple());
    TargetOptions options;
    options.FunctionSections = true;
    options.DataSections = true;
    options.EmitAddrsig = true;
    options.AllowFPOpFusion = FPOpFusion::Strict;
    options.MCOptions.MCRelaxAll = true;
    options.UseInitArray = !triple.isOSWindows() || !triple.isWindowsGNUEnvironment();
    std::unique_ptr<TargetMachine> machine(
      target->createTargetMachine(module.getTargetTriple(), "x86-64", "", options, Reloc::PIC_, std::nullopt, CodeGenOptLevel::None));
    {
      LoopAnalysisManager loops;
      FunctionAnalysisManager functions;
      CGSCCAnalysisManager cgscc;
      ModuleAnalysisManager modules;
      PassBuilder builder(machine.get());
      builder.registerModuleAnalyses(modules);
      builder.registerCGSCCAnalyses(cgscc);
      builder.registerFunctionAnalyses(functions);
      builder.registerLoopAnalyses(loops);
      builder.crossRegisterProxies(loops, functions, cgscc, modules);
      ModulePassManager pipeline = builder.buildO0DefaultPipeline(OptimizationLevel::O0);
      pipeline.run(module, modules);
    }
    SmallVector<char, 0> buffer;
    raw_svector_ostream out(buffer);
    legacy::PassManager codegen;
    codegen.add(new TargetLibraryInfoWrapperPass(TargetLibraryInfoImpl(triple)));
    if (machine->addPassesToEmitFile(codegen, out, nullptr, CodeGenFileType::ObjectFile, true))
      fail("the target cannot emit an object file");
    codegen.run(module);
    elapsed = seconds(start, Clock::now());
    return std::string(buffer.data(), buffer.size());
  }

  struct Times
  {
    double parse = 1e30, verify = 1e30, record = 1e30, replay = 1e30, verifyReplay = 1e30, freeParsed = 1e30, freeReplayed = 1e30, bitcodeRead = 1e30,
           freeBitcode = 1e30, codegenParsed = 1e30, codegenReplayed = 1e30;
    void min(const Times& t)
    {
      parse = std::min(parse, t.parse);
      verify = std::min(verify, t.verify);
      record = std::min(record, t.record);
      replay = std::min(replay, t.replay);
      verifyReplay = std::min(verifyReplay, t.verifyReplay);
      freeParsed = std::min(freeParsed, t.freeParsed);
      freeReplayed = std::min(freeReplayed, t.freeReplayed);
      bitcodeRead = std::min(bitcodeRead, t.bitcodeRead);
      freeBitcode = std::min(freeBitcode, t.freeBitcode);
      codegenParsed = std::min(codegenParsed, t.codegenParsed);
      codegenReplayed = std::min(codegenReplayed, t.codegenReplayed);
    }
    void add(const Times& t)
    {
      parse += t.parse;
      verify += t.verify;
      record += t.record;
      replay += t.replay;
      verifyReplay += t.verifyReplay;
      freeParsed += t.freeParsed;
      freeReplayed += t.freeReplayed;
      bitcodeRead += t.bitcodeRead;
      freeBitcode += t.freeBitcode;
      codegenParsed += t.codegenParsed;
      codegenReplayed += t.codegenReplayed;
    }
  };
}

int main(int argc, char** argv)
{
  bool check = false, codegen = false, bitcode = false, parseOnly = false;
  int rounds = 1;
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i)
  {
    std::string a = argv[i];
    if (a == "--check")
      check = true;
    else if (a == "--codegen")
      codegen = true;
    else if (a == "--bitcode")
      bitcode = true;
    else if (a == "--parse-only")
      parseOnly = true;
    else if (a == "--rounds" && i + 1 < argc)
      rounds = std::max(1, atoi(argv[++i]));
    else
      files.push_back(a);
  }
  if (files.empty())
    fail("usage: irreplay [--check] [--codegen] [--bitcode] [--rounds N] FILE.ll...");
  LLVMInitializeX86TargetInfo();
  LLVMInitializeX86Target();
  LLVMInitializeX86TargetMC();
  LLVMInitializeX86AsmPrinter();
  LLVMInitializeX86AsmParser();
  LLVMInitializeAArch64TargetInfo();
  LLVMInitializeAArch64Target();
  LLVMInitializeAArch64TargetMC();
  LLVMInitializeAArch64AsmPrinter();
  LLVMInitializeAArch64AsmParser();
  const char* options[] = {"irreplay", "-disable-auto-upgrade-debug-info"};
  cl::ParseCommandLineOptions(2, options);

  Times total{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  size_t textBytes = 0, tapeBytes = 0, instructions = 0, functions = 0;
  printf("%-28s %9s %8s %8s %8s %8s %8s %8s %8s %8s\n", "module", "text MB", "tape MB", "parse", "verify", "replay", "free(p)", "free(r)", "bitcode",
         "codegen");
  for (const std::string& file : files)
  {
    std::ifstream in(file, std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    Times best;
    size_t tapeSize = 0;
    for (int round = 0; round < rounds; ++round)
    {
      Times t;
      auto context = std::make_unique<LLVMContext>();
      SMDiagnostic diagnostic;
      auto a = Clock::now();
      std::unique_ptr<Module> parsed = parseIR(MemoryBufferRef(text, file), diagnostic, *context);
      auto b = Clock::now();
      if (!parsed)
      {
        diagnostic.print("irreplay", errs());
        return 1;
      }
      t.parse = seconds(a, b);
      if (parseOnly)
      {
        a = Clock::now();
        parsed.reset();
        context.reset();
        t.freeParsed = seconds(a, Clock::now());
        t.verify = t.record = t.replay = t.verifyReplay = t.freeReplayed = t.bitcodeRead = t.freeBitcode = t.codegenParsed = t.codegenReplayed = 0;
        best.min(t);
        continue;
      }
      a = Clock::now();
      if (verifyModule(*parsed, &errs()))
        fail(file + ": the parsed module does not verify");
      t.verify = seconds(a, Clock::now());
      if (round == 0)
        for (const Function& f : *parsed)
          if (!f.isDeclaration())
          {
            ++functions;
            instructions += f.getInstructionCount();
          }
      Tape tape;
      {
        a = Clock::now();
        Recorder recorder(tape, check);
        recorder.record(*parsed);
        t.record = seconds(a, Clock::now());
      }
      tapeSize = tape.bytes();
      auto replayContext = std::make_unique<LLVMContext>();
      replayContext->setDiscardValueNames(!check);
      a = Clock::now();
      std::unique_ptr<Module> replayed;
      {
        Replay replay(tape, *replayContext, check);
        replayed = replay.run();
      }
      t.replay = seconds(a, Clock::now());
      a = Clock::now();
      if (verifyModule(*replayed, &errs()))
        fail(file + ": the replayed module does not verify");
      t.verifyReplay = seconds(a, Clock::now());
      if (check && round == 0)
      {
        std::string x = printed(*parsed), y = printed(*replayed);
        if (x != y)
        {
          std::ofstream(file + ".parsed.txt") << x;
          std::ofstream(file + ".replayed.txt") << y;
          fail(file + ": the replayed module prints differently (" + file + ".parsed.txt, .replayed.txt)");
        }
      }
      if (bitcode)
      {
        SmallVector<char, 0> bits;
        {
          raw_svector_ostream out(bits);
          WriteBitcodeToFile(*parsed, out);
        }
        auto bitcodeContext = std::make_unique<LLVMContext>();
        a = Clock::now();
        Expected<std::unique_ptr<Module>> read = parseBitcodeFile(MemoryBufferRef(StringRef(bits.data(), bits.size()), file), *bitcodeContext);
        if (!read)
          fail(file + ": the bitcode does not read back: " + toString(read.takeError()));
        t.bitcodeRead = seconds(a, Clock::now());
        a = Clock::now();
        read->reset();
        bitcodeContext.reset();
        t.freeBitcode = seconds(a, Clock::now());
      }
      else
        t.bitcodeRead = t.freeBitcode = 0;
      if (codegen)
      {
        std::string x = objectOf(*parsed, t.codegenParsed);
        std::string y = objectOf(*replayed, t.codegenReplayed);
        if (x != y)
        {
          std::ofstream(file + ".parsed.o", std::ios::binary) << x;
          std::ofstream(file + ".replayed.o", std::ios::binary) << y;
          fail(file + ": the two objects differ");
        }
      }
      else
        t.codegenParsed = t.codegenReplayed = 0;
      a = Clock::now();
      parsed.reset();
      context.reset();
      t.freeParsed = seconds(a, Clock::now());
      a = Clock::now();
      replayed.reset();
      replayContext.reset();
      t.freeReplayed = seconds(a, Clock::now());
      best.min(t);
    }
    std::string name = file.substr(file.find_last_of('/') + 1);
    printf("%-28s %9.1f %8.1f %8.3f %8.3f %8.3f %8.3f %8.3f %8.3f %8.3f\n", name.c_str(), text.size() / 1e6, tapeSize / 1e6, best.parse, best.verify,
           best.replay, best.freeParsed, best.freeReplayed, best.bitcodeRead, best.codegenParsed);
    fflush(stdout);
    total.add(best);
    textBytes += text.size();
    tapeBytes += tapeSize;
  }
  printf("%-28s %9.1f %8.1f %8.3f %8.3f %8.3f %8.3f %8.3f %8.3f %8.3f\n", "total", textBytes / 1e6, tapeBytes / 1e6, total.parse, total.verify, total.replay,
         total.freeParsed, total.freeReplayed, total.bitcodeRead, total.codegenParsed);
  printf("functions %zu, instructions %zu; record (not part of either way) %.3f s; replayed module verified %.3f s; codegen of the replayed %.3f s\n",
         functions, instructions, total.record, total.verifyReplay, total.codegenReplayed);
  printf("replay / parse = %.3f; (replay + its free) / (parse + its free) = %.3f\n", total.replay / total.parse,
         (total.replay + total.freeReplayed) / (total.parse + total.freeParsed));
  return 0;
}
