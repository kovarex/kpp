// kir's debug information: the metadata nodes of a module's text as the DI classes of LLVM's that a DWARF writer reads
// (KirDwarf.cpp), with their names and meanings, made from a node's text when first asked (Module::debugNode). As in
// LLVM, nodes that are not distinct and are alike (the same text, the nodes they name alike) are one node: kpp writes
// some of them more than once (a file, a pointer type, an enumerator), and a writer that keys files and types by node
// writes each once, as LLVM's does.
#pragma once

#include "Kir/Kir.hpp"
#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/BinaryFormat/Dwarf.h"

#include <optional>

namespace kir
{
  struct Metadata
  {
    enum Kind : uint8_t
    {
      MDTupleKind,
      DILocationKind,
      DIExpressionKind,
      DIGlobalVariableExpressionKind,
      // DINode:
      DIEnumeratorKind,
      DISubrangeKind,
      // DIScope:
      DIFileKind,
      DICompileUnitKind,
      // DIType:
      DIBasicTypeKind,
      DIDerivedTypeKind,
      DICompositeTypeKind,
      DISubroutineTypeKind,
      // DILocalScope:
      DISubprogramKind,
      DILexicalBlockKind,
      DILexicalBlockFileKind,
      // (another scope: a namespace, a module)
      DIOtherScopeKind,
      // DIVariable:
      DILocalVariableKind,
      DIGlobalVariableKind,
      // (any other node)
      DIOtherKind,
    };

    Metadata(Kind kind, uint32_t number) : kind(kind), number(number) {}
    Kind kind;
    uint32_t number; // (the first of the nodes alike)
    Kind getMetadataID() const { return kind; }
  };

  struct MDTuple : Metadata
  {
    using Metadata::Metadata;
    llvm::ArrayRef<Metadata*> elements; // (null for `null`)
    static bool classof(const Metadata* node) { return node->kind == MDTupleKind; }
  };

  struct DINode : Metadata
  {
    using Metadata::Metadata;
    uint16_t tag = 0;

    // LLVM's DINode::DIFlags and DISubprogram::DISPFlags.
    enum DIFlags : uint32_t
    {
#define HANDLE_DI_FLAG(ID, NAME) Flag##NAME = ID,
#include "llvm/IR/DebugInfoFlags.def"
      FlagAccessibility = FlagPrivate | FlagProtected | FlagPublic,
    };
    enum DISPFlags : uint32_t
    {
#define HANDLE_DISP_FLAG(ID, NAME) SPFlag##NAME = ID,
#include "llvm/IR/DebugInfoFlags.def"
    };

    uint16_t getTag() const { return tag; }
    static bool classof(const Metadata* node) { return node->kind >= DIEnumeratorKind && node->kind <= DIOtherKind; }
  };

  struct DIFile;

  struct DIScope : DINode
  {
    using DINode::DINode;
    DIFile* file = nullptr;
    llvm::StringRef name;

    DIFile* getFile() const;
    llvm::StringRef getName() const { return name; }
    // The scope it is in (a type's, a subprogram's, a lexical block's; none for a file, a unit or another scope).
    DIScope* getScope() const;
    static bool classof(const Metadata* node) { return node->kind >= DIFileKind && node->kind <= DIOtherScopeKind; }
  };

  struct DIFile : DIScope
  {
    using DIScope::DIScope;
    llvm::StringRef filename, directory;

    llvm::StringRef getFilename() const { return filename; }
    llvm::StringRef getDirectory() const { return directory; }
    static bool classof(const Metadata* node) { return node->kind == DIFileKind; }
  };

  inline DIFile* DIScope::getFile() const { return kind == DIFileKind ? const_cast<DIFile*>(static_cast<const DIFile*>(this)) : file; }

  struct DIType;
  struct DICompositeType;
  struct DIDerivedType;
  struct DIGlobalVariableExpression;

  struct DICompileUnit : DIScope
  {
    using DIScope::DIScope;
    enum DebugEmissionKind : uint8_t
    {
      NoDebug = 0,
      FullDebug,
      LineTablesOnly,
      DebugDirectivesOnly,
    };
    llvm::StringRef producer;
    unsigned language = 0;
    DebugEmissionKind emissionKind = NoDebug;
    llvm::ArrayRef<Metadata*> retainedTypes;
    llvm::ArrayRef<DICompositeType*> enumTypes;
    llvm::ArrayRef<DIGlobalVariableExpression*> globals;

    llvm::StringRef getProducer() const { return producer; }
    unsigned getSourceLanguage() const { return language; }
    llvm::StringRef getFilename() const { return file ? file->filename : llvm::StringRef(); }
    DebugEmissionKind getEmissionKind() const { return emissionKind; }
    llvm::ArrayRef<Metadata*> getRetainedTypes() const { return retainedTypes; }
    llvm::ArrayRef<DICompositeType*> getEnumTypes() const { return enumTypes; }
    llvm::ArrayRef<DIGlobalVariableExpression*> getGlobalVariables() const { return globals; }
    static bool classof(const Metadata* node) { return node->kind == DICompileUnitKind; }
  };

  struct DIType : DIScope
  {
    using DIScope::DIScope;
    DIScope* scope = nullptr;
    uint64_t size = 0, offset = 0;
    uint32_t flags = 0;
    unsigned line = 0;

    uint64_t getSizeInBits() const { return size; }
    uint64_t getOffsetInBits() const { return offset; }
    DIFlags getFlags() const { return DIFlags(flags); }
    unsigned getLine() const { return line; }
    bool isForwardDecl() const { return flags & FlagFwdDecl; }
    bool isArtificial() const { return flags & FlagArtificial; }
    bool isStaticMember() const { return flags & FlagStaticMember; }
    bool isBitField() const { return flags & FlagBitField; }
    bool isObjectPointer() const { return flags & FlagObjectPointer; }
    static bool classof(const Metadata* node) { return node->kind >= DIBasicTypeKind && node->kind <= DISubroutineTypeKind; }
  };

  struct DIBasicType : DIType
  {
    using DIType::DIType;
    unsigned encoding = 0;

    unsigned getEncoding() const { return encoding; }
    static bool classof(const Metadata* node) { return node->kind == DIBasicTypeKind; }
  };

  struct DIDerivedType : DIType
  {
    using DIType::DIType;
    DIType* baseType = nullptr;
    Metadata* extraData = nullptr; // (a pointer to member's class)
    bool hasConstant = false;      // (a static member's value: `extraData: i32 5`; a bit field's storage's offset, a virtual
    int64_t constant = 0;          //   base's offset of its vbptr: an integer of extraData too)
    unsigned constantBits = 0;     // (the integer's width: 32 of `i32 5`)

    DIType* getBaseType() const { return baseType; }
    DIType* getClassType() const;
    // A static member's constant, where it has one (LLVM's getConstant, a ConstantInt).
    std::optional<int64_t> getConstantValue() const { return hasConstant ? std::optional<int64_t>(constant) : std::nullopt; }
    // A bit field's storage unit's offset in bits (LLVM's getStorageOffsetInBits).
    std::optional<uint64_t> getStorageOffsetInBits() const
    {
      return tag == llvm::dwarf::DW_TAG_member && isBitField() && hasConstant ? std::optional<uint64_t>(uint64_t(constant)) : std::nullopt;
    }
    // A virtual base's offset of the vbptr (LLVM's getVBPtrOffset), 0 where none is written.
    uint32_t getVBPtrOffset() const { return tag == llvm::dwarf::DW_TAG_inheritance && hasConstant ? uint32_t(constant) : 0; }
    static bool classof(const Metadata* node) { return node->kind == DIDerivedTypeKind; }
  };

  struct DICompositeType : DIType
  {
    using DIType::DIType;
    DIType* baseType = nullptr;
    llvm::ArrayRef<DINode*> elements;
    llvm::StringRef identifier;

    DIType* getBaseType() const { return baseType; }
    llvm::ArrayRef<DINode*> getElements() const { return elements; }
    llvm::StringRef getIdentifier() const { return identifier; }
    static bool classof(const Metadata* node) { return node->kind == DICompositeTypeKind; }
  };

  struct DISubroutineType : DIType
  {
    using DIType::DIType;
    llvm::ArrayRef<DIType*> types; // (the returned type first, null for void; a null last: `...`)
    unsigned cc = 0;               // (a DW_CC_*, 0: the normal one)

    llvm::ArrayRef<DIType*> getTypeArray() const { return types; }
    unsigned getCC() const { return cc; }
    static bool classof(const Metadata* node) { return node->kind == DISubroutineTypeKind; }
  };

  inline DIType* DIDerivedType::getClassType() const { return llvm::dyn_cast_or_null<DIType>(extraData); }

  struct DILocalScope : DIScope
  {
    using DIScope::DIScope;
    // The scope itself, or a lexical block file's scope (kpp writes none).
    DILocalScope* getNonLexicalBlockFileScope() const;
    static bool classof(const Metadata* node) { return node->kind >= DISubprogramKind && node->kind <= DILexicalBlockFileKind; }
  };

  struct DISubprogram : DILocalScope
  {
    using DILocalScope::DILocalScope;
    DIScope* scope = nullptr;
    llvm::StringRef linkageName;
    unsigned line = 0, scopeLine = 0;
    DISubroutineType* type = nullptr;
    uint32_t flags = 0, spFlags = 0;
    DISubprogram* declaration = nullptr; // (a member function's declaration in its class)
    unsigned virtualIndex = 0;
    int thisAdjustment = 0;

    llvm::StringRef getLinkageName() const { return linkageName; }
    unsigned getLine() const { return line; }
    unsigned getScopeLine() const { return scopeLine; }
    DISubroutineType* getType() const { return type; }
    DIFlags getFlags() const { return DIFlags(flags); }
    DISubprogram* getDeclaration() const { return declaration; }
    unsigned getVirtuality() const { return spFlags & (SPFlagVirtual | SPFlagPureVirtual); } // (a DW_VIRTUALITY_*)
    unsigned getVirtualIndex() const { return virtualIndex; }
    int getThisAdjustment() const { return thisAdjustment; }
    bool isThunk() const { return flags & FlagThunk; }
    bool isArtificial() const { return flags & FlagArtificial; }
    bool isLocalToUnit() const { return spFlags & SPFlagLocalToUnit; }
    bool isDefinition() const { return spFlags & SPFlagDefinition; }
    static bool classof(const Metadata* node) { return node->kind == DISubprogramKind; }
  };

  struct DILexicalBlockBase : DILocalScope
  {
    using DILocalScope::DILocalScope;
    DILocalScope* scope = nullptr;

    DILocalScope* getScope() const { return scope; }
    static bool classof(const Metadata* node) { return node->kind == DILexicalBlockKind || node->kind == DILexicalBlockFileKind; }
  };

  struct DILexicalBlock : DILexicalBlockBase
  {
    using DILexicalBlockBase::DILexicalBlockBase;
    unsigned line = 0, column = 0;

    unsigned getLine() const { return line; }
    unsigned getColumn() const { return column; }
    static bool classof(const Metadata* node) { return node->kind == DILexicalBlockKind; }
  };

  inline DIScope* DIScope::getScope() const
  {
    if (const auto* type = llvm::dyn_cast<DIType>(this))
      return type->scope;
    if (const auto* subprogram = llvm::dyn_cast<DISubprogram>(this))
      return subprogram->scope;
    if (const auto* block = llvm::dyn_cast<DILexicalBlockBase>(this))
      return block->scope;
    return nullptr;
  }

  inline DILocalScope* DILocalScope::getNonLexicalBlockFileScope() const
  {
    const DILocalScope* scope = this;
    while (scope && scope->kind == DILexicalBlockFileKind)
      scope = static_cast<const DILexicalBlockBase*>(scope)->scope;
    return const_cast<DILocalScope*>(scope);
  }

  struct DILocation : Metadata
  {
    using Metadata::Metadata;
    unsigned line = 0, column = 0;
    DILocalScope* scope = nullptr;
    DILocation* inlinedAt = nullptr;
    bool implicit = false;

    unsigned getLine() const { return line; }
    unsigned getColumn() const { return column; }
    DILocalScope* getScope() const { return scope; }
    DILocation* getInlinedAt() const { return inlinedAt; }
    DIFile* getFile() const { return scope ? scope->getFile() : nullptr; }
    static bool classof(const Metadata* node) { return node->kind == DILocationKind; }
  };

  struct DIVariable : DINode
  {
    using DINode::DINode;
    llvm::StringRef name;
    DIScope* scope = nullptr;
    DIFile* file = nullptr;
    unsigned line = 0;
    DIType* type = nullptr;

    llvm::StringRef getName() const { return name; }
    DIScope* getScope() const { return scope; }
    DIFile* getFile() const { return file; }
    unsigned getLine() const { return line; }
    DIType* getType() const { return type; }
    static bool classof(const Metadata* node) { return node->kind == DILocalVariableKind || node->kind == DIGlobalVariableKind; }
  };

  struct DILocalVariable : DIVariable
  {
    using DIVariable::DIVariable;
    unsigned arg = 0;
    uint32_t flags = 0;

    unsigned getArg() const { return arg; }
    bool isParameter() const { return arg != 0; }
    DILocalScope* getScope() const { return llvm::dyn_cast_or_null<DILocalScope>(scope); }
    bool isArtificial() const { return flags & FlagArtificial; }
    static bool classof(const Metadata* node) { return node->kind == DILocalVariableKind; }
  };

  struct DIGlobalVariable : DIVariable
  {
    using DIVariable::DIVariable;
    llvm::StringRef linkageName;
    bool local = false, definition = true;
    DIDerivedType* declaration = nullptr; // (a static data member's: its member in the class)

    bool isLocalToUnit() const { return local; }
    DIDerivedType* getStaticDataMemberDeclaration() const { return declaration; }
    bool isDefinition() const { return definition; }
    static bool classof(const Metadata* node) { return node->kind == DIGlobalVariableKind; }
  };

  struct DIExpression : Metadata
  {
    using Metadata::Metadata;
    // An operation and its operands (LLVM's DIExpression::ExprOperand).
    struct ExprOperand
    {
      uint64_t op = 0;
      unsigned argCount = 0;
      uint64_t args[2] = {};

      uint64_t getOp() const { return op; }
      uint64_t getArg(unsigned i) const { return args[i]; }
      unsigned getNumArgs() const { return argCount; }
    };
    llvm::ArrayRef<ExprOperand> operations;

    llvm::ArrayRef<ExprOperand> expr_ops() const { return operations; }
    static bool classof(const Metadata* node) { return node->kind == DIExpressionKind; }
  };

  struct DIGlobalVariableExpression : Metadata
  {
    using Metadata::Metadata;
    DIGlobalVariable* variable = nullptr;
    DIExpression* expression = nullptr;

    DIGlobalVariable* getVariable() const { return variable; }
    DIExpression* getExpression() const { return expression; }
    static bool classof(const Metadata* node) { return node->kind == DIGlobalVariableExpressionKind; }
  };

  struct DISubrange : DINode
  {
    using DINode::DINode;
    bool constantCount = false; // (a count of a variable or an expression otherwise: none known)
    int64_t count = -1;

    // The count where it is a constant (LLVM's getCount, a ConstantInt).
    std::optional<int64_t> getCountValue() const { return constantCount ? std::optional<int64_t>(count) : std::nullopt; }
    static bool classof(const Metadata* node) { return node->kind == DISubrangeKind; }
  };

  struct DIEnumerator : DINode
  {
    using DINode::DINode;
    llvm::StringRef name;
    uint64_t value = 0;
    bool unsignedValue = false;

    llvm::StringRef getName() const { return name; }
    llvm::APInt getValue() const { return llvm::APInt(64, value, !unsignedValue); }
    bool isUnsigned() const { return unsignedValue; }
    static bool classof(const Metadata* node) { return node->kind == DIEnumeratorKind; }
  };
}
