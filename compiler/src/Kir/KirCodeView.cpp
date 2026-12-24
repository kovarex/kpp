// The CodeView debug information of a kir module TPDE compiles into a COFF object (KirCodeView.hpp): LLVM 19's CodeViewDebug
// (llvm/lib/CodeGen/AsmPrinter/CodeViewDebug.cpp, and MCCodeView.cpp's line tables and def ranges; Apache-2.0 WITH
// LLVM-exception) ported function by function over kir's debug nodes (KirDebug.hpp), so that the types, functions and
// lines of TPDE's functions are the records LLVM writes for the same module. Where TPDE's code is not LLVM's, the records
// describe TPDE's: its frames (rbp set by every prologue, each declared alloca in a slot at an offset from it), its
// lexical blocks (one S_BLOCK32 for each contiguous piece of a block's code, which TPDE's layout splits more often than
// LLVM's), its line rows; and the module's global variables (TPDE's object defines them all: LLVM's half describes
// none), its constants and its classes' static members' values. Not written: inline sites (code kpp's inliner placed is
// at its own lines, as in KirDwarf).
#include "Kir/KirCodeView.hpp"

#include "Kir/Kir.hpp"
#include "Kir/KirDebug.hpp"

#include <tpde-kir/KirCompiler.hpp>
#include <tpde/AssemblerCoff.hpp>

#include <llvm/ADT/APSInt.h>
#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/MapVector.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/BinaryFormat/COFF.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/Config/llvm-config.h>
#include <llvm/DebugInfo/CodeView/CodeView.h>
#include <llvm/DebugInfo/CodeView/CodeViewRecordIO.h>
#include <llvm/DebugInfo/CodeView/ContinuationRecordBuilder.h>
#include <llvm/DebugInfo/CodeView/GlobalTypeTableBuilder.h>
#include <llvm/DebugInfo/CodeView/SymbolRecord.h>
#include <llvm/DebugInfo/CodeView/TypeIndex.h>
#include <llvm/DebugInfo/CodeView/TypeRecord.h>
#include <llvm/Support/Allocator.h>
#include <llvm/Support/BinaryStreamWriter.h>
#include <llvm/Support/ErrorHandling.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace
{
  namespace dw = llvm::dwarf;
  namespace cv = llvm::codeview;
  using cv::TypeIndex;

  // The most code one def range record covers (MCCodeView's MaxDefRange).
  constexpr uint32_t MAX_DEF_RANGE = 0xF000;

  // A .debug$S section as it is written, and its relocations: a SECREL or SECTION of a symbol (a function's, or the
  // symbol of its code's section) plus an offset.
  struct Section
  {
    struct Relocation
    {
      uint32_t offset, symbol, type;
      int32_t addend;
    };
    std::vector<uint8_t> bytes;
    std::vector<Relocation> relocations;

    uint32_t size() const { return uint32_t(this->bytes.size()); }
    void append(const void* data, size_t size)
    {
      const auto* from = static_cast<const uint8_t*>(data);
      this->bytes.insert(this->bytes.end(), from, from + size);
    }
    void u8(uint8_t value) { this->bytes.push_back(value); }
    void u16(uint16_t value) { this->append(&value, 2); }
    void u32(uint32_t value) { this->append(&value, 4); }
    void patch16(uint32_t at, uint16_t value) { std::memcpy(this->bytes.data() + at, &value, 2); }
    void patch32(uint32_t at, uint32_t value) { std::memcpy(this->bytes.data() + at, &value, 4); }

    void align4()
    {
      while (this->bytes.size() % 4)
        this->bytes.push_back(0);
    }

    // A name that ends a record, cut so that the record stays within CodeView's largest (emitNullTerminatedSymbolName).
    void name(llvm::StringRef text, unsigned maxFixedRecordLength = 0xF00)
    {
      text = text.take_front(cv::MaxRecordLength - maxFixedRecordLength - 1);
      this->append(text.data(), text.size());
      this->u8(0);
    }

    void secrel(uint32_t symbol, int32_t addend)
    {
      this->relocations.push_back({this->size(), symbol, llvm::COFF::IMAGE_REL_AMD64_SECREL, addend});
      this->u32(0);
    }

    void sectionIndex(uint32_t symbol)
    {
      this->relocations.push_back({this->size(), symbol, llvm::COFF::IMAGE_REL_AMD64_SECTION, 0});
      this->u16(0);
    }

    // A subsection: its kind and size (beginCVSubsection, endCVSubsection).
    uint32_t beginSubsection(cv::DebugSubsectionKind kind)
    {
      this->u32(uint32_t(kind));
      uint32_t at = this->size();
      this->u32(0);
      return at;
    }

    void endSubsection(uint32_t at)
    {
      this->patch32(at, this->size() - at - 4);
      this->align4();
    }

    // A symbol record: its length, padded to 4 bytes as LLVM's are (beginSymbolRecord, endSymbolRecord).
    uint32_t beginRecord(cv::SymbolKind kind)
    {
      uint32_t at = this->size();
      this->u16(0);
      this->u16(uint16_t(kind));
      return at;
    }

    void endRecord(uint32_t at)
    {
      this->align4();
      this->patch16(at, uint16_t(this->size() - at - 2));
    }

    void endScope(cv::SymbolKind kind)
    {
      this->u16(2);
      this->u16(uint16_t(kind));
    }
  };

  // A variable's declaration: its storage (an alloca, for a debug build's variables), the expression from there, and
  // whether it is in code kpp inlined (its declaration's location is).
  struct Declared
  {
    const kir::DILocalVariable* variable;
    const kir::DIExpression* expression;
    const kir::Value* address;
    const kir::DILocation* location;
  };

  // The names of scopes in a qualified name (getPrettyScopeName): a file, a unit or a lexical block has none.
  llvm::StringRef prettyScopeName(const kir::DIScope* scope)
  {
    if (scope->kind == kir::Metadata::DIOtherScopeKind)
      llvm::report_fatal_error("KirCodeView: a namespace, module or common block scope, which kir reads without its own scope");
    if (!llvm::isa<kir::DIType>(scope) && !llvm::isa<kir::DISubprogram>(scope))
      return llvm::StringRef();
    llvm::StringRef name = scope->getName();
    if (!name.empty())
      return name;
    switch (scope->getTag())
    {
      case dw::DW_TAG_enumeration_type:
      case dw::DW_TAG_class_type:
      case dw::DW_TAG_structure_type:
      case dw::DW_TAG_union_type:
        return "<unnamed-tag>";
      default:
        return llvm::StringRef();
    }
  }

  std::string formatNestedName(llvm::ArrayRef<llvm::StringRef> qualifiedNameComponents, llvm::StringRef typeName)
  {
    std::string fullyQualifiedName;
    for (llvm::StringRef component : llvm::reverse(qualifiedNameComponents))
    {
      fullyQualifiedName.append(component.data(), component.size());
      fullyQualifiedName.append("::");
    }
    fullyQualifiedName.append(typeName.data(), typeName.size());
    return fullyQualifiedName;
  }

  // A function template's name without its arguments, as MSVC's function ids have it.
  llvm::StringRef removeTemplateArgs(llvm::StringRef name)
  {
    if (name.empty() || name.back() != '>')
      return name;
    int openBrackets = 0;
    for (int i = int(name.size()) - 1; i >= 0; --i)
      if (name[i] == '>')
        ++openBrackets;
      else if (name[i] == '<')
      {
        --openBrackets;
        if (openBrackets == 0)
          return name.substr(0, i);
      }
    return name;
  }

  bool isNonTrivial(const kir::DICompositeType* type) { return (type->getFlags() & kir::DINode::FlagNonTrivial) == kir::DINode::FlagNonTrivial; }

  cv::FunctionOptions getFunctionOptions(const kir::DISubroutineType* type, const kir::DICompositeType* classType = nullptr,
                                         llvm::StringRef subprogramName = llvm::StringRef())
  {
    cv::FunctionOptions options = cv::FunctionOptions::None;
    const kir::DIType* returned = nullptr;
    if (llvm::ArrayRef<kir::DIType*> types = type->getTypeArray(); !types.empty())
      returned = types[0];
    if (const auto* returnedComposite = llvm::dyn_cast_or_null<kir::DICompositeType>(returned))
      if (isNonTrivial(returnedComposite) || classType)
        options |= cv::FunctionOptions::CxxReturnUdt;
    if (classType && isNonTrivial(classType) && subprogramName == classType->getName())
      options |= cv::FunctionOptions::Constructor;
    return options;
  }

  cv::CallingConvention dwarfCCToCodeView(unsigned dwarfCC)
  {
    switch (dwarfCC)
    {
      case dw::DW_CC_normal:
        return cv::CallingConvention::NearC;
      case dw::DW_CC_BORLAND_msfastcall:
        return cv::CallingConvention::NearFast;
      case dw::DW_CC_BORLAND_thiscall:
        return cv::CallingConvention::ThisCall;
      case dw::DW_CC_BORLAND_stdcall:
        return cv::CallingConvention::NearStdCall;
      case dw::DW_CC_BORLAND_pascal:
        return cv::CallingConvention::NearPascal;
      case dw::DW_CC_LLVM_vectorcall:
        return cv::CallingConvention::NearVector;
      default:
        return cv::CallingConvention::NearC;
    }
  }

  cv::MemberAccess translateAccessFlags(unsigned recordTag, unsigned flags)
  {
    switch (flags & kir::DINode::FlagAccessibility)
    {
      case kir::DINode::FlagPrivate:
        return cv::MemberAccess::Private;
      case kir::DINode::FlagPublic:
        return cv::MemberAccess::Public;
      case kir::DINode::FlagProtected:
        return cv::MemberAccess::Protected;
      default:
        return recordTag == dw::DW_TAG_class_type ? cv::MemberAccess::Private : cv::MemberAccess::Public;
    }
  }

  cv::MethodOptions translateMethodOptionFlags(const kir::DISubprogram* subprogram)
  {
    return subprogram->isArtificial() ? cv::MethodOptions::CompilerGenerated : cv::MethodOptions::None;
  }

  cv::MethodKind translateMethodKindFlags(const kir::DISubprogram* subprogram, bool introduced)
  {
    if (subprogram->getFlags() & kir::DINode::FlagStaticMember)
      return cv::MethodKind::Static;
    switch (subprogram->getVirtuality())
    {
      case dw::DW_VIRTUALITY_virtual:
        return introduced ? cv::MethodKind::IntroducingVirtual : cv::MethodKind::Virtual;
      case dw::DW_VIRTUALITY_pure_virtual:
        return introduced ? cv::MethodKind::PureIntroducingVirtual : cv::MethodKind::PureVirtual;
      default:
        return cv::MethodKind::Vanilla;
    }
  }

  cv::TypeRecordKind getRecordKind(const kir::DICompositeType* type)
  {
    return type->getTag() == dw::DW_TAG_class_type ? cv::TypeRecordKind::Class : cv::TypeRecordKind::Struct;
  }

  // The options a record type's forward declaration and definition both have.
  cv::ClassOptions getCommonClassOptions(const kir::DICompositeType* type)
  {
    cv::ClassOptions options = cv::ClassOptions::None;
    if (!type->getIdentifier().empty())
      options |= cv::ClassOptions::HasUniqueName;
    const kir::DIScope* immediateScope = type->getScope();
    if (immediateScope && llvm::isa<kir::DICompositeType>(immediateScope))
      options |= cv::ClassOptions::Nested;
    if (type->getTag() == dw::DW_TAG_enumeration_type)
    {
      if (immediateScope && llvm::isa<kir::DISubprogram>(immediateScope))
        options |= cv::ClassOptions::Scoped;
    }
    else
      for (const kir::DIScope* scope = immediateScope; scope; scope = scope->getScope())
        if (llvm::isa<kir::DISubprogram>(scope))
        {
          options |= cv::ClassOptions::Scoped;
          break;
        }
    return options;
  }

  bool shouldAlwaysEmitCompleteClassType(const kir::DICompositeType* type)
  {
    return type->getName().empty() && type->getIdentifier().empty() && !type->isForwardDecl();
  }

  bool shouldEmitUdt(const kir::DIType* type)
  {
    if (!type)
      return false;
    if (type->getTag() == dw::DW_TAG_typedef)
      if (const kir::DIScope* scope = type->getScope())
        switch (scope->getTag())
        {
          case dw::DW_TAG_structure_type:
          case dw::DW_TAG_class_type:
          case dw::DW_TAG_union_type:
            return false;
          default:
            break;
        }
    while (true)
    {
      if (!type || type->isForwardDecl())
        return false;
      const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(type);
      if (!derived)
        return true;
      type = derived->getBaseType();
    }
  }

  // DebugHandlerBase::getBaseTypeSize.
  uint64_t getBaseTypeSize(const kir::DIType* type)
  {
    const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(type);
    if (!derived)
      return type->getSizeInBits();
    unsigned tag = derived->getTag();
    if (tag != dw::DW_TAG_member && tag != dw::DW_TAG_typedef && tag != dw::DW_TAG_const_type && tag != dw::DW_TAG_volatile_type &&
        tag != dw::DW_TAG_restrict_type && tag != dw::DW_TAG_atomic_type && tag != dw::DW_TAG_immutable_type &&
        tag != dw::DW_TAG_template_alias)
      return derived->getSizeInBits();
    const kir::DIType* base = derived->getBaseType();
    if (!base)
      return 0;
    if (base->getTag() == dw::DW_TAG_reference_type || base->getTag() == dw::DW_TAG_rvalue_reference_type)
      return type->getSizeInBits();
    return getBaseTypeSize(base);
  }

  cv::SourceLanguage mapDWLangToCVLang(unsigned language)
  {
    switch (language)
    {
      case dw::DW_LANG_C:
      case dw::DW_LANG_C89:
      case dw::DW_LANG_C99:
      case dw::DW_LANG_C11:
        return cv::SourceLanguage::C;
      case dw::DW_LANG_C_plus_plus:
      case dw::DW_LANG_C_plus_plus_03:
      case dw::DW_LANG_C_plus_plus_11:
      case dw::DW_LANG_C_plus_plus_14:
        return cv::SourceLanguage::Cpp;
      default:
        return cv::SourceLanguage::Masm;
    }
  }

  // A version's numbers in a producer's name ("kpp 0.2.2822" is 0.2.2822.0).
  std::array<int, 4> parseVersion(llvm::StringRef name)
  {
    std::array<int, 4> version = {};
    int n = 0;
    for (char c : name)
      if (c >= '0' && c <= '9')
      {
        version[n] = std::min<int>(version[n] * 10 + (c - '0'), std::numeric_limits<uint16_t>::max());
      }
      else if (c == '.')
      {
        if (++n >= 4)
          return version;
      }
      else if (n > 0)
        return version;
    return version;
  }

  // What a debug record's expression adds to its storage's address: nothing, an offset, or a load of the variable's
  // address (LLVM's CodeView makes the variable a reference then); other expressions LLVM leaves the variable out for.
  enum class Shape
  {
    Offset,
    Dereference,
    Unwritable,
  };

  Shape shapeOf(const kir::DIExpression* expression, int64_t& offset)
  {
    offset = 0;
    if (!expression)
      return Shape::Offset;
    llvm::ArrayRef<kir::DIExpression::ExprOperand> operations = expression->expr_ops();
    if (operations.empty())
      return Shape::Offset;
    if (operations.size() == 1 && operations[0].getOp() == dw::DW_OP_deref && operations[0].getNumArgs() == 0)
      return Shape::Dereference;
    if (operations.size() == 1 && operations[0].getOp() == dw::DW_OP_plus_uconst)
    {
      offset = int64_t(operations[0].getArg(0));
      return Shape::Offset;
    }
    if (operations.size() == 2 && operations[0].getOp() == dw::DW_OP_constu && operations[1].getNumArgs() == 0)
    {
      if (operations[1].getOp() == dw::DW_OP_plus)
      {
        offset = int64_t(operations[0].getArg(0));
        return Shape::Offset;
      }
      if (operations[1].getOp() == dw::DW_OP_minus)
      {
        offset = -int64_t(operations[0].getArg(0));
        return Shape::Offset;
      }
    }
    return Shape::Unwritable;
  }

  class KirCodeView final : public tpde_kir::DebugWriter
  {
  public:
    KirCodeView(kir::Module& module, const kir::DICompileUnit& unit, std::vector<std::string>* unplaced)
      : module(module), unit(unit), unplaced(unplaced), typeTable(allocator)
    {
    }

    void function(const tpde_kir::DebugFunction& function) override
    {
      const auto* subprogram = llvm::dyn_cast_or_null<kir::DISubprogram>(this->module.debugNode(function.function->debug));
      if (!subprogram)
        return;
      Function& written = this->functions.emplace_back();
      written.function = function.function;
      written.subprogram = subprogram;
      written.section = function.section;
      written.start = function.start;
      written.end = function.start + function.size;
      written.bodyStart = function.has_frame ? function.body_start : function.start;
      written.hasFrame = function.has_frame;
      written.frameSize = function.frame_size;
      written.savedSize = function.saved_size;
      written.dynamicAlloca = function.dynamic_alloca;
      for (auto [offset, number] : function.rows)
      {
        if (offset < written.start || offset >= written.end)
          continue;
        const auto* location = llvm::cast<kir::DILocation>(this->module.debugNode(number));
        if (!written.rows.empty() && written.rows.back().offset == offset)
          written.rows.back().location = location;
        else
          written.rows.push_back({offset, location});
      }
      written.slots.assign(function.slots.begin(), function.slots.end());
      written.addresses.assign(function.addresses.begin(), function.addresses.end());
      written.references.assign(function.references.begin(), function.references.end());
    }

    void finish(tpde::elf::AssemblerElf&, const std::function<uint32_t(const kir::GlobalValue*)>&) override
    {
      llvm::report_fatal_error("KirCodeView: CodeView is written into COFF objects only");
    }

    void finish(tpde::coff::AssemblerCoff& assembler, const std::function<uint32_t(const kir::GlobalValue*)>& symbolOf) override
    {
      this->assembler = &assembler;
      this->sections.emplace_back(); // (the module's own .debug$S: sections[0])
      Section& main = this->sections[0].second;
      main.u32(llvm::COFF::DEBUG_SECTION_MAGIC);
      uint32_t compilerInfo = main.beginSubsection(cv::DebugSubsectionKind::Symbols);
      this->emitObjName(main);
      this->emitCompilerInformation(main);
      main.endSubsection(compilerInfo);

      this->collectGlobalVariableInfo(symbolOf);
      for (const Function& function : this->functions)
        this->emitDebugInfoForFunction(function, symbolOf);

      // The global variables' types (collectDebugInfoForGlobals), then the types the unit keeps (emitDebugInfoForRetainedTypes):
      // the complete records of classes that other modules' records name only by a forward reference.
      this->collectDebugInfoForGlobals();
      for (const kir::Metadata* retained : this->unit.getRetainedTypes())
        if (const auto* type = llvm::dyn_cast<kir::DIType>(retained))
          this->getTypeIndex(type);
      this->setCurrentSubprogram(nullptr);
      this->emitDebugInfoForGlobals();
      if (!this->globalUDTs.empty())
      {
        uint32_t symbolsEnd = main.beginSubsection(cv::DebugSubsectionKind::Symbols);
        this->emitDebugInfoForUDTs(main, this->globalUDTs);
        main.endSubsection(symbolsEnd);
      }
      this->emitFileChecksums(main);
      this->emitStringTable(main);
      this->emitBuildInfo(main);

      // The sections: the module's .debug$S, .debug$T, then a COMDAT .debug$S for each COMDAT that has functions or
      // variables, in the order of their first use (as LLVM's object writer numbers them: the associative sections after
      // the others, so the types come before every function's symbols, as in MSVC's and clang's objects).
      for (auto& [key, content] : this->sections)
      {
        tpde::SecRef section = this->createSection(".debug$S");
        if (key)
          assembler.make_associative(section, tpde::SymRef(key));
        this->fill(section, content);
        if (!key && !this->typeTable.empty())
        {
          Section types;
          types.u32(llvm::COFF::DEBUG_SECTION_MAGIC);
          for (llvm::ArrayRef<uint8_t> record : this->typeTable.records())
            types.append(record.data(), record.size());
          this->fill(this->createSection(".debug$T"), types);
        }
      }
    }

  private:
    struct Row
    {
      uint32_t offset;
      const kir::DILocation* location;
    };

    struct Function
    {
      const kir::Function* function;
      const kir::DISubprogram* subprogram;
      uint32_t section, start, end, bodyStart;
      bool hasFrame, dynamicAlloca;
      uint32_t frameSize, savedSize;
      std::vector<Row> rows;
      std::vector<std::pair<const kir::AllocaInst*, int32_t>> slots;
      std::vector<std::pair<const kir::Value*, int32_t>> addresses; // (slots that hold a declared address: DebugFunction's)
      std::vector<std::pair<const kir::Value*, int32_t>> references; // (slots that hold a declared reference: DebugFunction's)
    };

    // A global variable the unit describes: its symbol where TPDE's object defines it, or a constant's expression.
    struct GlobalVariable
    {
      const kir::DIGlobalVariable* variable;
      const kir::GlobalVariable* global;
      uint32_t symbol;
      const kir::DIExpression* constant;
    };

    struct LineEntry
    {
      uint32_t offset, file, line, column;
    };

    // A lexical block with code: its contiguous pieces, its variables, and the blocks in it that have code.
    struct Scope
    {
      std::vector<std::pair<uint32_t, uint32_t>> ranges;
      std::vector<const Declared*> variables;
      std::vector<const kir::DILocalScope*> children;
    };

    // Type lowering keeps a level, and lowers the complete record types it put off when it leaves the outermost
    // (TypeLoweringScope).
    struct TypeLoweringScope
    {
      explicit TypeLoweringScope(KirCodeView& writer) : writer(writer) { ++writer.typeEmissionLevel; }
      ~TypeLoweringScope()
      {
        if (this->writer.typeEmissionLevel == 1)
          this->writer.emitDeferredCompleteTypes();
        --this->writer.typeEmissionLevel;
      }
      TypeLoweringScope(const TypeLoweringScope&) = delete;
      TypeLoweringScope& operator=(const TypeLoweringScope&) = delete;
      KirCodeView& writer;
    };

    struct ClassInfo
    {
      struct MemberInfo
      {
        const kir::DIDerivedType* memberTypeNode;
        uint64_t baseOffset;
      };
      std::vector<const kir::DIDerivedType*> inheritance;
      std::vector<MemberInfo> members;
      llvm::MapVector<llvm::StringRef, llvm::SmallVector<const kir::DISubprogram*, 1>> methods;
      TypeIndex vShapeTI;
      std::vector<const kir::DIType*> nestedTypes;
    };

    using TypeKey = std::pair<const void*, const void*>;

    tpde::SecRef createSection(llvm::StringRef name)
    {
      tpde::SecRef section = this->assembler->create_section(tpde::Assembler::TargetInfo::SectionFlags{
        .type = 0,
        .flags = llvm::COFF::IMAGE_SCN_CNT_INITIALIZED_DATA | llvm::COFF::IMAGE_SCN_MEM_READ | llvm::COFF::IMAGE_SCN_MEM_DISCARDABLE,
        .name = 0,
        .align = 4,
        .has_relocs = true});
      this->assembler->rename_section(section, std::string_view(name.data(), name.size()));
      return section;
    }

    void fill(tpde::SecRef section, const Section& content)
    {
      tpde::DataSection& data = this->assembler->get_section(section);
      data.data.resize_uninitialized(content.bytes.size());
      std::memcpy(data.data.data(), content.bytes.data(), content.bytes.size());
      for (const Section::Relocation& relocation : content.relocations)
        this->assembler->reloc_sec(section, tpde::SymRef(relocation.symbol), relocation.type, relocation.offset, relocation.addend);
    }

    // The .debug$S the records of what a section holds go in: the module's, or for a section in a COMDAT one associative to
    // it, which the COMDAT's functions and variables share (switchToDebugSectionForSymbol).
    Section& sectionFor(tpde::SecRef section)
    {
      tpde::SymRef key = this->assembler->comdat_key(section);
      if (!key.valid())
        return this->sections[0].second;
      auto [entry, added] = this->comdatSections.try_emplace(key.id(), uint32_t(this->sections.size()));
      if (added)
      {
        this->sections.emplace_back(key.id(), Section());
        this->sections.back().second.u32(llvm::COFF::DEBUG_SECTION_MAGIC);
      }
      return this->sections[entry->second].second;
    }

    // Files: a file's full path (getFullFilepath), and its number in the checksums, from 1 in the order of first use
    // (maybeRecordFile).
    llvm::StringRef getFullFilepath(const kir::DIFile* file)
    {
      std::string& filepath = this->fileToFilepath[file];
      if (!filepath.empty())
        return filepath;
      llvm::StringRef directory = file->getDirectory(), filename = file->getFilename();
      if (directory.starts_with("/") || filename.starts_with("/"))
      {
        if (filename.starts_with("/"))
          return filename;
        filepath = directory.str();
        if (directory.back() != '/')
          filepath += '/';
        filepath += filename.str();
        return filepath;
      }
      if (filename.find(':') == 1)
        filepath = filename.str();
      else
        filepath = (directory + "\\" + filename).str();
      std::replace(filepath.begin(), filepath.end(), '/', '\\');
      size_t cursor = 0;
      while ((cursor = filepath.find("\\.\\", cursor)) != std::string::npos)
        filepath.erase(cursor, 2);
      cursor = 0;
      while ((cursor = filepath.find("\\..\\", cursor)) != std::string::npos)
      {
        if (cursor == 0)
          break;
        size_t previousSlash = filepath.rfind('\\', cursor - 1);
        if (previousSlash == std::string::npos)
          break;
        filepath.erase(previousSlash, cursor + 3 - previousSlash);
        cursor = previousSlash;
      }
      cursor = 0;
      while ((cursor = filepath.find("\\\\", cursor)) != std::string::npos)
        filepath.erase(cursor, 1);
      return filepath;
    }

    uint32_t maybeRecordFile(const kir::DIFile* file)
    {
      llvm::StringRef fullPath = file ? this->getFullFilepath(file) : llvm::StringRef();
      auto [entry, added] = this->fileIds.try_emplace(fullPath, uint32_t(this->files.size() + 1));
      if (added)
        this->files.push_back(entry->first());
      return entry->second;
    }

    // The type records (CodeViewDebug's lowering, in its order: the table numbers records as they are written).

    TypeIndex recordTypeIndexForDINode(const void* node, TypeIndex index, const void* classType = nullptr)
    {
      [[maybe_unused]] bool inserted = this->typeIndices.try_emplace(TypeKey(node, classType), index).second;
      assert(inserted && "a node's type index is recorded twice");
      return index;
    }

    const kir::DISubprogram* collectParentScopeNames(const kir::DIScope* scope, llvm::SmallVectorImpl<llvm::StringRef>& components)
    {
      const kir::DISubprogram* closestSubprogram = nullptr;
      for (; scope; scope = scope->getScope())
      {
        if (!closestSubprogram)
          closestSubprogram = llvm::dyn_cast<kir::DISubprogram>(scope);
        if (const auto* type = llvm::dyn_cast<kir::DICompositeType>(scope))
          this->deferredCompleteTypes.push_back(type);
        llvm::StringRef name = prettyScopeName(scope);
        if (!name.empty())
          components.push_back(name);
      }
      return closestSubprogram;
    }

    std::string getFullyQualifiedName(const kir::DIScope* scope, llvm::StringRef name)
    {
      TypeLoweringScope lowering(*this);
      llvm::SmallVector<llvm::StringRef, 5> components;
      this->collectParentScopeNames(scope, components);
      return formatNestedName(components, name);
    }

    std::string getFullyQualifiedName(const kir::DIScope* type) { return this->getFullyQualifiedName(type->getScope(), prettyScopeName(type)); }

    TypeIndex getScopeIndex(const kir::DIScope* scope)
    {
      if (!scope || llvm::isa<kir::DIFile>(scope) || llvm::isa<kir::DISubprogram>(scope))
        return TypeIndex();
      if (auto found = this->typeIndices.find(TypeKey(scope, nullptr)); found != this->typeIndices.end())
        return found->second;
      std::string scopeName = this->getFullyQualifiedName(scope);
      cv::StringIdRecord record(TypeIndex(), scopeName);
      return this->recordTypeIndexForDINode(scope, this->typeTable.writeLeafType(record));
    }

    TypeIndex getFuncIdForSubprogram(const kir::DISubprogram* subprogram)
    {
      if (auto found = this->typeIndices.find(TypeKey(subprogram, nullptr)); found != this->typeIndices.end())
        return found->second;
      llvm::StringRef displayName = removeTemplateArgs(subprogram->getName());
      const kir::DIScope* scope = subprogram->getScope();
      TypeIndex index;
      if (const auto* classType = llvm::dyn_cast_or_null<kir::DICompositeType>(scope))
      {
        TypeIndex classIndex = this->getTypeIndex(classType);
        cv::MemberFuncIdRecord record(classIndex, this->getMemberFunctionType(subprogram, classType), displayName);
        index = this->typeTable.writeLeafType(record);
      }
      else
      {
        TypeIndex parentScope = this->getScopeIndex(scope);
        cv::FuncIdRecord record(parentScope, this->getTypeIndex(subprogram->getType()), displayName);
        index = this->typeTable.writeLeafType(record);
      }
      return this->recordTypeIndexForDINode(subprogram, index);
    }

    TypeIndex getMemberFunctionType(const kir::DISubprogram* subprogram, const kir::DICompositeType* classType)
    {
      if (subprogram->getDeclaration())
        subprogram = subprogram->getDeclaration();
      if (auto found = this->typeIndices.find(TypeKey(subprogram, classType)); found != this->typeIndices.end())
        return found->second;
      TypeLoweringScope lowering(*this);
      const bool isStaticMethod = (subprogram->getFlags() & kir::DINode::FlagStaticMember) != 0;
      cv::FunctionOptions options = getFunctionOptions(subprogram->getType(), classType, subprogram->getName());
      TypeIndex index =
        this->lowerTypeMemberFunction(subprogram->getType(), classType, subprogram->getThisAdjustment(), isStaticMethod, options);
      return this->recordTypeIndexForDINode(subprogram, index, classType);
    }

    void addToUDTs(const kir::DIType* type)
    {
      if (type->getName().empty() || !shouldEmitUdt(type))
        return;
      llvm::SmallVector<llvm::StringRef, 5> parentScopeNames;
      const kir::DISubprogram* closestSubprogram = this->collectParentScopeNames(type->getScope(), parentScopeNames);
      std::string fullyQualifiedName = formatNestedName(parentScopeNames, prettyScopeName(type));
      if (!closestSubprogram)
        this->globalUDTs.emplace_back(std::move(fullyQualifiedName), type);
      else if (closestSubprogram == this->currentSubprogram)
        this->localUDTs.emplace_back(std::move(fullyQualifiedName), type);
    }

    TypeIndex lowerType(const kir::DIType* type, const kir::DIType* classType)
    {
      switch (type->getTag())
      {
        case dw::DW_TAG_array_type:
          return this->lowerTypeArray(llvm::cast<kir::DICompositeType>(type));
        case dw::DW_TAG_typedef:
          return this->lowerTypeAlias(llvm::cast<kir::DIDerivedType>(type));
        case dw::DW_TAG_base_type:
          return this->lowerTypeBasic(llvm::cast<kir::DIBasicType>(type));
        case dw::DW_TAG_pointer_type:
          if (type->getName() == "__vtbl_ptr_type")
            return this->lowerTypeVFTableShape(llvm::cast<kir::DIDerivedType>(type));
          [[fallthrough]];
        case dw::DW_TAG_reference_type:
        case dw::DW_TAG_rvalue_reference_type:
          return this->lowerTypePointer(llvm::cast<kir::DIDerivedType>(type));
        case dw::DW_TAG_ptr_to_member_type:
          return this->lowerTypeMemberPointer(llvm::cast<kir::DIDerivedType>(type));
        case dw::DW_TAG_restrict_type:
        case dw::DW_TAG_const_type:
        case dw::DW_TAG_volatile_type:
          return this->lowerTypeModifier(llvm::cast<kir::DIDerivedType>(type));
        case dw::DW_TAG_subroutine_type:
          if (classType)
            return this->lowerTypeMemberFunction(llvm::cast<kir::DISubroutineType>(type), classType, 0, false);
          return this->lowerTypeFunction(llvm::cast<kir::DISubroutineType>(type));
        case dw::DW_TAG_enumeration_type:
          return this->lowerTypeEnum(llvm::cast<kir::DICompositeType>(type));
        case dw::DW_TAG_class_type:
        case dw::DW_TAG_structure_type:
          return this->lowerTypeClass(llvm::cast<kir::DICompositeType>(type));
        case dw::DW_TAG_union_type:
          return this->lowerTypeUnion(llvm::cast<kir::DICompositeType>(type));
        case dw::DW_TAG_unspecified_type:
          if (type->getName() == "decltype(nullptr)")
            return TypeIndex::NullptrT();
          return TypeIndex::None();
        default:
          return TypeIndex();
      }
    }

    TypeIndex lowerTypeAlias(const kir::DIDerivedType* type)
    {
      TypeIndex underlying = this->getTypeIndex(type->getBaseType());
      llvm::StringRef typeName = type->getName();
      this->addToUDTs(type);
      if (underlying == TypeIndex(cv::SimpleTypeKind::Int32Long) && typeName == "HRESULT")
        return TypeIndex(cv::SimpleTypeKind::HResult);
      if (underlying == TypeIndex(cv::SimpleTypeKind::UInt16Short) && typeName == "wchar_t")
        return TypeIndex(cv::SimpleTypeKind::WideCharacter);
      return underlying;
    }

    TypeIndex lowerTypeArray(const kir::DICompositeType* type)
    {
      const kir::DIType* elementType = type->getBaseType();
      TypeIndex elementTypeIndex = this->getTypeIndex(elementType);
      TypeIndex indexType = TypeIndex(cv::SimpleTypeKind::UInt64Quad);
      uint64_t elementSize = getBaseTypeSize(elementType) / 8;
      llvm::ArrayRef<kir::DINode*> elements = type->getElements();
      for (int i = int(elements.size()) - 1; i >= 0; --i)
      {
        const auto* subrange = llvm::dyn_cast_or_null<kir::DISubrange>(elements[i]);
        int64_t count = subrange ? subrange->getCountValue().value_or(-1) : -1;
        if (count == -1)
          count = 0;
        elementSize *= uint64_t(count);
        uint64_t arraySize = (i == 0 && elementSize == 0) ? type->getSizeInBits() / 8 : elementSize;
        llvm::StringRef name = i == 0 ? type->getName() : llvm::StringRef();
        cv::ArrayRecord record(elementTypeIndex, indexType, arraySize, name);
        elementTypeIndex = this->typeTable.writeLeafType(record);
      }
      return elementTypeIndex;
    }

    TypeIndex lowerTypeBasic(const kir::DIBasicType* type)
    {
      uint32_t byteSize = uint32_t(type->getSizeInBits() / 8);
      cv::SimpleTypeKind kind = cv::SimpleTypeKind::None;
      switch (type->getEncoding())
      {
        case dw::DW_ATE_boolean:
          switch (byteSize)
          {
            case 1: kind = cv::SimpleTypeKind::Boolean8; break;
            case 2: kind = cv::SimpleTypeKind::Boolean16; break;
            case 4: kind = cv::SimpleTypeKind::Boolean32; break;
            case 8: kind = cv::SimpleTypeKind::Boolean64; break;
            case 16: kind = cv::SimpleTypeKind::Boolean128; break;
          }
          break;
        case dw::DW_ATE_complex_float:
          switch (byteSize)
          {
            case 4: kind = cv::SimpleTypeKind::Complex16; break;
            case 8: kind = cv::SimpleTypeKind::Complex32; break;
            case 16: kind = cv::SimpleTypeKind::Complex64; break;
            case 20: kind = cv::SimpleTypeKind::Complex80; break;
            case 32: kind = cv::SimpleTypeKind::Complex128; break;
          }
          break;
        case dw::DW_ATE_float:
          switch (byteSize)
          {
            case 2: kind = cv::SimpleTypeKind::Float16; break;
            case 4: kind = cv::SimpleTypeKind::Float32; break;
            case 6: kind = cv::SimpleTypeKind::Float48; break;
            case 8: kind = cv::SimpleTypeKind::Float64; break;
            case 10: kind = cv::SimpleTypeKind::Float80; break;
            case 16: kind = cv::SimpleTypeKind::Float128; break;
          }
          break;
        case dw::DW_ATE_signed:
          switch (byteSize)
          {
            case 1: kind = cv::SimpleTypeKind::SignedCharacter; break;
            case 2: kind = cv::SimpleTypeKind::Int16Short; break;
            case 4: kind = cv::SimpleTypeKind::Int32; break;
            case 8: kind = cv::SimpleTypeKind::Int64Quad; break;
            case 16: kind = cv::SimpleTypeKind::Int128Oct; break;
          }
          break;
        case dw::DW_ATE_unsigned:
          switch (byteSize)
          {
            case 1: kind = cv::SimpleTypeKind::UnsignedCharacter; break;
            case 2: kind = cv::SimpleTypeKind::UInt16Short; break;
            case 4: kind = cv::SimpleTypeKind::UInt32; break;
            case 8: kind = cv::SimpleTypeKind::UInt64Quad; break;
            case 16: kind = cv::SimpleTypeKind::UInt128Oct; break;
          }
          break;
        case dw::DW_ATE_UTF:
          switch (byteSize)
          {
            case 1: kind = cv::SimpleTypeKind::Character8; break;
            case 2: kind = cv::SimpleTypeKind::Character16; break;
            case 4: kind = cv::SimpleTypeKind::Character32; break;
          }
          break;
        case dw::DW_ATE_signed_char:
          if (byteSize == 1)
            kind = cv::SimpleTypeKind::SignedCharacter;
          break;
        case dw::DW_ATE_unsigned_char:
          if (byteSize == 1)
            kind = cv::SimpleTypeKind::UnsignedCharacter;
          break;
        default:
          break;
      }
      llvm::StringRef name = type->getName();
      if (kind == cv::SimpleTypeKind::Int32 && (name == "long int" || name == "long"))
        kind = cv::SimpleTypeKind::Int32Long;
      if (kind == cv::SimpleTypeKind::UInt32 && (name == "long unsigned int" || name == "unsigned long"))
        kind = cv::SimpleTypeKind::UInt32Long;
      if (kind == cv::SimpleTypeKind::UInt16Short && (name == "wchar_t" || name == "__wchar_t"))
        kind = cv::SimpleTypeKind::WideCharacter;
      if ((kind == cv::SimpleTypeKind::SignedCharacter || kind == cv::SimpleTypeKind::UnsignedCharacter) && name == "char")
        kind = cv::SimpleTypeKind::NarrowCharacter;
      return TypeIndex(kind);
    }

    TypeIndex lowerTypePointer(const kir::DIDerivedType* type, cv::PointerOptions options = cv::PointerOptions::None)
    {
      TypeIndex pointee = this->getTypeIndex(type->getBaseType());
      if (pointee.isSimple() && options == cv::PointerOptions::None && pointee.getSimpleMode() == cv::SimpleTypeMode::Direct &&
          type->getTag() == dw::DW_TAG_pointer_type)
      {
        cv::SimpleTypeMode mode = type->getSizeInBits() == 64 ? cv::SimpleTypeMode::NearPointer64 : cv::SimpleTypeMode::NearPointer32;
        return TypeIndex(pointee.getSimpleKind(), mode);
      }
      cv::PointerKind kind = type->getSizeInBits() == 64 ? cv::PointerKind::Near64 : cv::PointerKind::Near32;
      cv::PointerMode mode = cv::PointerMode::Pointer;
      switch (type->getTag())
      {
        case dw::DW_TAG_reference_type:
          mode = cv::PointerMode::LValueReference;
          break;
        case dw::DW_TAG_rvalue_reference_type:
          mode = cv::PointerMode::RValueReference;
          break;
        default:
          break;
      }
      if (type->isObjectPointer())
        options |= cv::PointerOptions::Const;
      cv::PointerRecord record(pointee, kind, mode, options, uint8_t(type->getSizeInBits() / 8));
      return this->typeTable.writeLeafType(record);
    }

    static cv::PointerToMemberRepresentation translatePtrToMemberRep(unsigned sizeInBytes, bool isPMF, unsigned flags)
    {
      constexpr unsigned representation =
        kir::DINode::FlagSingleInheritance | kir::DINode::FlagMultipleInheritance | kir::DINode::FlagVirtualInheritance;
      switch (flags & representation)
      {
        case kir::DINode::FlagSingleInheritance:
          return isPMF ? cv::PointerToMemberRepresentation::SingleInheritanceFunction
                       : cv::PointerToMemberRepresentation::SingleInheritanceData;
        case kir::DINode::FlagMultipleInheritance:
          return isPMF ? cv::PointerToMemberRepresentation::MultipleInheritanceFunction
                       : cv::PointerToMemberRepresentation::MultipleInheritanceData;
        case kir::DINode::FlagVirtualInheritance:
          return isPMF ? cv::PointerToMemberRepresentation::VirtualInheritanceFunction
                       : cv::PointerToMemberRepresentation::VirtualInheritanceData;
        default:
          if (sizeInBytes == 0)
            return cv::PointerToMemberRepresentation::Unknown;
          return isPMF ? cv::PointerToMemberRepresentation::GeneralFunction : cv::PointerToMemberRepresentation::GeneralData;
      }
    }

    TypeIndex lowerTypeMemberPointer(const kir::DIDerivedType* type, cv::PointerOptions options = cv::PointerOptions::None)
    {
      bool isPMF = llvm::isa_and_present<kir::DISubroutineType>(type->getBaseType());
      TypeIndex classIndex = this->getTypeIndex(type->getClassType());
      TypeIndex pointee = this->getTypeIndex(type->getBaseType(), isPMF ? type->getClassType() : nullptr);
      cv::PointerMode mode = isPMF ? cv::PointerMode::PointerToMemberFunction : cv::PointerMode::PointerToDataMember;
      uint8_t sizeInBytes = uint8_t(type->getSizeInBits() / 8);
      cv::MemberPointerInfo info(classIndex, translatePtrToMemberRep(sizeInBytes, isPMF, type->getFlags()));
      cv::PointerRecord record(pointee, cv::PointerKind::Near64, mode, options, sizeInBytes, info);
      return this->typeTable.writeLeafType(record);
    }

    TypeIndex lowerTypeModifier(const kir::DIDerivedType* type)
    {
      cv::ModifierOptions modifiers = cv::ModifierOptions::None;
      cv::PointerOptions options = cv::PointerOptions::None;
      bool isModifier = true;
      const kir::DIType* base = type;
      while (isModifier && base)
      {
        switch (base->getTag())
        {
          case dw::DW_TAG_const_type:
            modifiers |= cv::ModifierOptions::Const;
            options |= cv::PointerOptions::Const;
            break;
          case dw::DW_TAG_volatile_type:
            modifiers |= cv::ModifierOptions::Volatile;
            options |= cv::PointerOptions::Volatile;
            break;
          case dw::DW_TAG_restrict_type:
            options |= cv::PointerOptions::Restrict;
            break;
          default:
            isModifier = false;
            break;
        }
        if (isModifier)
          base = llvm::cast<kir::DIDerivedType>(base)->getBaseType();
      }
      if (base)
        switch (base->getTag())
        {
          case dw::DW_TAG_pointer_type:
          case dw::DW_TAG_reference_type:
          case dw::DW_TAG_rvalue_reference_type:
            return this->lowerTypePointer(llvm::cast<kir::DIDerivedType>(base), options);
          case dw::DW_TAG_ptr_to_member_type:
            return this->lowerTypeMemberPointer(llvm::cast<kir::DIDerivedType>(base), options);
          default:
            break;
        }
      TypeIndex modified = this->getTypeIndex(base);
      if (modifiers == cv::ModifierOptions::None)
        return modified;
      cv::ModifierRecord record(modified, modifiers);
      return this->typeTable.writeLeafType(record);
    }

    TypeIndex lowerTypeFunction(const kir::DISubroutineType* type)
    {
      llvm::SmallVector<TypeIndex, 8> returnAndArguments;
      for (const kir::DIType* argument : type->getTypeArray())
        returnAndArguments.push_back(this->getTypeIndex(argument));
      if (returnAndArguments.size() > 1 && returnAndArguments.back() == TypeIndex::Void())
        returnAndArguments.back() = TypeIndex::None();
      TypeIndex returned = TypeIndex::Void();
      llvm::ArrayRef<TypeIndex> arguments;
      if (!returnAndArguments.empty())
      {
        returned = returnAndArguments.front();
        arguments = llvm::ArrayRef<TypeIndex>(returnAndArguments).drop_front();
      }
      cv::ArgListRecord argumentList(cv::TypeRecordKind::ArgList, arguments);
      TypeIndex argumentListIndex = this->typeTable.writeLeafType(argumentList);
      cv::ProcedureRecord record(returned, dwarfCCToCodeView(type->getCC()), getFunctionOptions(type), uint16_t(arguments.size()),
                                 argumentListIndex);
      return this->typeTable.writeLeafType(record);
    }

    TypeIndex lowerTypeMemberFunction(const kir::DISubroutineType* type, const kir::DIType* classType, int thisAdjustment,
                                      bool isStaticMethod, cv::FunctionOptions options = cv::FunctionOptions::None)
    {
      TypeIndex classIndex = this->getTypeIndex(classType);
      llvm::ArrayRef<kir::DIType*> returnAndArguments = type->getTypeArray();
      size_t index = 0;
      llvm::SmallVector<TypeIndex, 8> arguments;
      TypeIndex returned = TypeIndex::Void();
      if (returnAndArguments.size() > index)
        returned = this->getTypeIndex(returnAndArguments[index++]);
      TypeIndex thisIndex;
      if (!isStaticMethod && returnAndArguments.size() > index)
        if (const auto* pointer = llvm::dyn_cast_or_null<kir::DIDerivedType>(returnAndArguments[index]))
          if (pointer->getTag() == dw::DW_TAG_pointer_type)
          {
            thisIndex = this->getTypeIndexForThisPtr(pointer, type);
            ++index;
          }
      while (index < returnAndArguments.size())
        arguments.push_back(this->getTypeIndex(returnAndArguments[index++]));
      if (!arguments.empty() && arguments.back() == TypeIndex::Void())
        arguments.back() = TypeIndex::None();
      cv::ArgListRecord argumentList(cv::TypeRecordKind::ArgList, arguments);
      TypeIndex argumentListIndex = this->typeTable.writeLeafType(argumentList);
      cv::MemberFunctionRecord record(returned, classIndex, thisIndex, dwarfCCToCodeView(type->getCC()), options,
                                      uint16_t(arguments.size()), argumentListIndex, thisAdjustment);
      return this->typeTable.writeLeafType(record);
    }

    TypeIndex lowerTypeVFTableShape(const kir::DIDerivedType* type)
    {
      unsigned slotCount = unsigned(type->getSizeInBits() / (8 * 8));
      std::vector<cv::VFTableSlotKind> slots(slotCount, cv::VFTableSlotKind::Near);
      cv::VFTableShapeRecord record(slots);
      return this->typeTable.writeLeafType(record);
    }

    void addUDTSrcLine(const kir::DIType* type, TypeIndex index)
    {
      switch (type->getTag())
      {
        case dw::DW_TAG_class_type:
        case dw::DW_TAG_structure_type:
        case dw::DW_TAG_union_type:
        case dw::DW_TAG_enumeration_type:
          break;
        default:
          return;
      }
      if (const kir::DIFile* file = type->getFile())
      {
        cv::StringIdRecord fileName(TypeIndex(0x0), this->getFullFilepath(file));
        TypeIndex fileNameIndex = this->typeTable.writeLeafType(fileName);
        cv::UdtSourceLineRecord record(index, fileNameIndex, type->getLine());
        this->typeTable.writeLeafType(record);
      }
    }

    // An enumerator's value, as LLVM 19 writes it: unsigned, at the width LLVM's parser reads it with, a negative value's
    // fewest bits (`value: -1` is one bit, written as 1). kpp's IR for Windows writes a negative enumerator of a signed
    // enumeration as its bits at the enumeration's width, unsigned (Codegen/DebugInfo.cpp), which both write alike.
    static llvm::APSInt enumeratorValue(const kir::DIEnumerator* enumerator)
    {
      llvm::APInt value = enumerator->getValue();
      if (!enumerator->isUnsigned() && value.isNegative())
        value = value.trunc(value.getSignificantBits());
      return llvm::APSInt(value, true);
    }

    TypeIndex lowerTypeEnum(const kir::DICompositeType* type)
    {
      cv::ClassOptions options = getCommonClassOptions(type);
      TypeIndex fieldList;
      unsigned enumeratorCount = 0;
      if (type->isForwardDecl())
        options |= cv::ClassOptions::ForwardReference;
      else
      {
        cv::ContinuationRecordBuilder builder;
        builder.begin(cv::ContinuationRecordKind::FieldList);
        for (const kir::DINode* element : type->getElements())
          if (const auto* enumerator = llvm::dyn_cast_or_null<kir::DIEnumerator>(element))
          {
            cv::EnumeratorRecord record(cv::MemberAccess::Public, enumeratorValue(enumerator), enumerator->getName());
            builder.writeMemberType(record);
            ++enumeratorCount;
          }
        fieldList = this->typeTable.insertRecord(builder);
      }
      std::string fullName = this->getFullyQualifiedName(type);
      cv::EnumRecord record(uint16_t(enumeratorCount), options, fieldList, fullName, type->getIdentifier(),
                            this->getTypeIndex(type->getBaseType()));
      TypeIndex index = this->typeTable.writeLeafType(record);
      this->addUDTSrcLine(type, index);
      return index;
    }

    void collectMemberInfo(ClassInfo& info, const kir::DIDerivedType* member)
    {
      if (!member->getName().empty())
      {
        info.members.push_back({member, 0});
        // (a static member with a value: an S_CONSTANT beside the module's global variables)
        if (member->isStaticMember() && member->getConstantValue())
          this->staticConstMembers.push_back(member);
        return;
      }
      // (an unnamed member: a nested struct or union, whose fields are the record's, or none)
      uint64_t offset = member->getOffsetInBits();
      const kir::DIType* type = member->getBaseType();
      while (type && (type->getTag() == dw::DW_TAG_const_type || type->getTag() == dw::DW_TAG_volatile_type))
        type = llvm::cast<kir::DIDerivedType>(type)->getBaseType();
      const auto* composite = llvm::dyn_cast_or_null<kir::DICompositeType>(type);
      if (!composite)
        return;
      ClassInfo nested = this->collectClassInfo(composite);
      for (const ClassInfo::MemberInfo& field : nested.members)
        info.members.push_back({field.memberTypeNode, field.baseOffset + offset});
    }

    ClassInfo collectClassInfo(const kir::DICompositeType* type)
    {
      ClassInfo info;
      for (const kir::DINode* element : type->getElements())
      {
        if (!element)
          continue;
        if (const auto* subprogram = llvm::dyn_cast<kir::DISubprogram>(element))
          info.methods[subprogram->getName()].push_back(subprogram);
        else if (const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(element))
        {
          if (derived->getTag() == dw::DW_TAG_member)
            this->collectMemberInfo(info, derived);
          else if (derived->getTag() == dw::DW_TAG_inheritance)
            info.inheritance.push_back(derived);
          else if (derived->getTag() == dw::DW_TAG_pointer_type && derived->getName() == "__vtbl_ptr_type")
            info.vShapeTI = this->getTypeIndex(derived);
          else if (derived->getTag() == dw::DW_TAG_typedef)
            info.nestedTypes.push_back(derived);
        }
        else if (const auto* composite = llvm::dyn_cast<kir::DICompositeType>(element))
          info.nestedTypes.push_back(composite);
      }
      return info;
    }

    TypeIndex lowerTypeClass(const kir::DICompositeType* type)
    {
      if (shouldAlwaysEmitCompleteClassType(type))
      {
        auto found = this->completeTypeIndices.find(type);
        if (found != this->completeTypeIndices.end() && found->second == TypeIndex())
          llvm::report_fatal_error("cannot debug circular reference to unnamed type");
        return this->getCompleteTypeIndex(type);
      }
      cv::ClassOptions options = cv::ClassOptions::ForwardReference | getCommonClassOptions(type);
      std::string fullName = this->getFullyQualifiedName(type);
      cv::ClassRecord record(getRecordKind(type), 0, options, TypeIndex(), TypeIndex(), TypeIndex(), 0, fullName, type->getIdentifier());
      TypeIndex forward = this->typeTable.writeLeafType(record);
      if (!type->isForwardDecl())
        this->deferredCompleteTypes.push_back(type);
      return forward;
    }

    TypeIndex lowerCompleteTypeClass(const kir::DICompositeType* type)
    {
      cv::ClassOptions options = getCommonClassOptions(type);
      auto [fieldList, vShape, fieldCount, containsNestedClass] = this->lowerRecordFieldList(type);
      if (containsNestedClass)
        options |= cv::ClassOptions::ContainsNestedClass;
      if (isNonTrivial(type))
        options |= cv::ClassOptions::HasConstructorOrDestructor;
      std::string fullName = this->getFullyQualifiedName(type);
      cv::ClassRecord record(getRecordKind(type), uint16_t(fieldCount), options, fieldList, TypeIndex(), vShape,
                             type->getSizeInBits() / 8, fullName, type->getIdentifier());
      TypeIndex index = this->typeTable.writeLeafType(record);
      this->addUDTSrcLine(type, index);
      this->addToUDTs(type);
      return index;
    }

    TypeIndex lowerTypeUnion(const kir::DICompositeType* type)
    {
      if (shouldAlwaysEmitCompleteClassType(type))
        return this->getCompleteTypeIndex(type);
      cv::ClassOptions options = cv::ClassOptions::ForwardReference | getCommonClassOptions(type);
      std::string fullName = this->getFullyQualifiedName(type);
      cv::UnionRecord record(0, options, TypeIndex(), 0, fullName, type->getIdentifier());
      TypeIndex forward = this->typeTable.writeLeafType(record);
      if (!type->isForwardDecl())
        this->deferredCompleteTypes.push_back(type);
      return forward;
    }

    TypeIndex lowerCompleteTypeUnion(const kir::DICompositeType* type)
    {
      cv::ClassOptions options = cv::ClassOptions::Sealed | getCommonClassOptions(type);
      auto [fieldList, vShape, fieldCount, containsNestedClass] = this->lowerRecordFieldList(type);
      (void)vShape;
      if (containsNestedClass)
        options |= cv::ClassOptions::ContainsNestedClass;
      std::string fullName = this->getFullyQualifiedName(type);
      cv::UnionRecord record(uint16_t(fieldCount), options, fieldList, type->getSizeInBits() / 8, fullName, type->getIdentifier());
      TypeIndex index = this->typeTable.writeLeafType(record);
      this->addUDTSrcLine(type, index);
      this->addToUDTs(type);
      return index;
    }

    std::tuple<TypeIndex, TypeIndex, unsigned, bool> lowerRecordFieldList(const kir::DICompositeType* type)
    {
      unsigned memberCount = 0;
      ClassInfo info = this->collectClassInfo(type);
      cv::ContinuationRecordBuilder builder;
      builder.begin(cv::ContinuationRecordKind::FieldList);

      for (const kir::DIDerivedType* base : info.inheritance)
      {
        if (base->getFlags() & kir::DINode::FlagVirtual)
        {
          unsigned vbPtrOffset = base->getVBPtrOffset();
          unsigned vbTableIndex = unsigned(base->getOffsetInBits() / 4);
          auto recordKind = (base->getFlags() & kir::DINode::FlagIndirectVirtualBase) == kir::DINode::FlagIndirectVirtualBase
                              ? cv::TypeRecordKind::IndirectVirtualBaseClass
                              : cv::TypeRecordKind::VirtualBaseClass;
          TypeIndex baseIndex = this->getTypeIndex(base->getBaseType());
          TypeIndex vbpIndex = this->getVBPTypeIndex();
          cv::VirtualBaseClassRecord record(recordKind, translateAccessFlags(type->getTag(), base->getFlags()), baseIndex, vbpIndex,
                                            vbPtrOffset, vbTableIndex);
          builder.writeMemberType(record);
        }
        else
        {
          cv::BaseClassRecord record(translateAccessFlags(type->getTag(), base->getFlags()), this->getTypeIndex(base->getBaseType()),
                                     base->getOffsetInBits() / 8);
          builder.writeMemberType(record);
        }
        ++memberCount;
      }

      for (const ClassInfo::MemberInfo& memberInfo : info.members)
      {
        const kir::DIDerivedType* member = memberInfo.memberTypeNode;
        TypeIndex memberBaseType = this->getTypeIndex(member->getBaseType());
        llvm::StringRef memberName = member->getName();
        cv::MemberAccess access = translateAccessFlags(type->getTag(), member->getFlags());
        if (member->isStaticMember())
        {
          cv::StaticDataMemberRecord record(access, memberBaseType, memberName);
          builder.writeMemberType(record);
          ++memberCount;
          continue;
        }
        if ((member->getFlags() & kir::DINode::FlagArtificial) && memberName.starts_with("_vptr$"))
        {
          cv::VFPtrRecord record(this->getTypeIndex(member->getBaseType()));
          builder.writeMemberType(record);
          ++memberCount;
          continue;
        }
        uint64_t memberOffsetInBits = member->getOffsetInBits() + memberInfo.baseOffset;
        if (member->isBitField())
        {
          uint64_t startBitOffset = memberOffsetInBits;
          if (std::optional<uint64_t> storage = member->getStorageOffsetInBits())
            memberOffsetInBits = *storage + memberInfo.baseOffset;
          startBitOffset -= memberOffsetInBits;
          cv::BitFieldRecord record(memberBaseType, uint8_t(member->getSizeInBits()), uint8_t(startBitOffset));
          memberBaseType = this->typeTable.writeLeafType(record);
        }
        cv::DataMemberRecord record(access, memberBaseType, memberOffsetInBits / 8, memberName);
        builder.writeMemberType(record);
        ++memberCount;
      }

      for (auto& [name, subprograms] : info.methods)
      {
        std::vector<cv::OneMethodRecord> methods;
        for (const kir::DISubprogram* subprogram : subprograms)
        {
          TypeIndex methodType = this->getMemberFunctionType(subprogram, type);
          bool introduced = subprogram->getFlags() & kir::DINode::FlagIntroducedVirtual;
          int32_t vfTableOffset = -1;
          if (introduced)
            vfTableOffset = int32_t(subprogram->getVirtualIndex() * 8);
          methods.push_back(cv::OneMethodRecord(methodType, translateAccessFlags(type->getTag(), subprogram->getFlags()),
                                                translateMethodKindFlags(subprogram, introduced), translateMethodOptionFlags(subprogram),
                                                vfTableOffset, name));
          ++memberCount;
        }
        if (methods.size() == 1)
          builder.writeMemberType(methods[0]);
        else
        {
          cv::MethodOverloadListRecord overloads(methods);
          TypeIndex methodList = this->typeTable.writeLeafType(overloads);
          cv::OverloadedMethodRecord record(uint16_t(methods.size()), methodList, name);
          builder.writeMemberType(record);
        }
      }

      for (const kir::DIType* nested : info.nestedTypes)
      {
        cv::NestedTypeRecord record(this->getTypeIndex(nested), nested->getName());
        builder.writeMemberType(record);
        ++memberCount;
      }

      TypeIndex fieldList = this->typeTable.insertRecord(builder);
      return std::make_tuple(fieldList, info.vShapeTI, memberCount, !info.nestedTypes.empty());
    }

    TypeIndex getVBPTypeIndex()
    {
      if (!this->vbpType.getIndex())
      {
        cv::ModifierRecord modifier(TypeIndex::Int32(), cv::ModifierOptions::Const);
        TypeIndex modified = this->typeTable.writeLeafType(modifier);
        cv::PointerRecord pointer(modified, cv::PointerKind::Near64, cv::PointerMode::Pointer, cv::PointerOptions::None, 8);
        this->vbpType = this->typeTable.writeLeafType(pointer);
      }
      return this->vbpType;
    }

    TypeIndex getTypeIndex(const kir::DIType* type, const kir::DIType* classType = nullptr)
    {
      if (!type)
        return TypeIndex::Void();
      if (auto found = this->typeIndices.find(TypeKey(type, classType)); found != this->typeIndices.end())
        return found->second;
      TypeLoweringScope lowering(*this);
      TypeIndex index = this->lowerType(type, classType);
      return this->recordTypeIndexForDINode(type, index, classType);
    }

    TypeIndex getTypeIndexForThisPtr(const kir::DIDerivedType* pointer, const kir::DISubroutineType* subroutine)
    {
      cv::PointerOptions options = cv::PointerOptions::None;
      if (subroutine->getFlags() & kir::DINode::FlagLValueReference)
        options = cv::PointerOptions::LValueRefThisPointer;
      else if (subroutine->getFlags() & kir::DINode::FlagRValueReference)
        options = cv::PointerOptions::RValueRefThisPointer;
      if (auto found = this->typeIndices.find(TypeKey(pointer, subroutine)); found != this->typeIndices.end())
        return found->second;
      TypeLoweringScope lowering(*this);
      TypeIndex index = this->lowerTypePointer(pointer, options);
      return this->recordTypeIndexForDINode(pointer, index, subroutine);
    }

    TypeIndex getTypeIndexForReferenceTo(const kir::DIType* type)
    {
      cv::PointerRecord record(this->getTypeIndex(type), cv::PointerKind::Near64, cv::PointerMode::LValueReference, cv::PointerOptions::None,
                               uint8_t(type->getSizeInBits() / 8));
      return this->typeTable.writeLeafType(record);
    }

    TypeIndex getCompleteTypeIndex(const kir::DIType* type)
    {
      if (!type)
        return TypeIndex::Void();
      if (type->getTag() == dw::DW_TAG_typedef)
        (void)this->getTypeIndex(type);
      while (type && type->getTag() == dw::DW_TAG_typedef)
        type = llvm::cast<kir::DIDerivedType>(type)->getBaseType();
      if (!type)
        return TypeIndex::Void();
      switch (type->getTag())
      {
        case dw::DW_TAG_class_type:
        case dw::DW_TAG_structure_type:
        case dw::DW_TAG_union_type:
          break;
        default:
          return this->getTypeIndex(type);
      }
      const auto* composite = llvm::cast<kir::DICompositeType>(type);
      TypeLoweringScope lowering(*this);
      if (!composite->getName().empty() || !composite->getIdentifier().empty())
      {
        TypeIndex forward = this->getTypeIndex(composite);
        if (composite->isForwardDecl())
          return forward;
      }
      auto [entry, inserted] = this->completeTypeIndices.try_emplace(composite, TypeIndex());
      if (!inserted)
        return entry->second;
      TypeIndex index = composite->getTag() == dw::DW_TAG_union_type ? this->lowerCompleteTypeUnion(composite)
                                                                       : this->lowerCompleteTypeClass(composite);
      this->completeTypeIndices[composite] = index;
      return index;
    }

    void emitDeferredCompleteTypes()
    {
      llvm::SmallVector<const kir::DICompositeType*, 4> typesToEmit;
      while (!this->deferredCompleteTypes.empty())
      {
        std::swap(this->deferredCompleteTypes, typesToEmit);
        for (const kir::DICompositeType* type : typesToEmit)
          this->getCompleteTypeIndex(type);
        typesToEmit.clear();
      }
    }

    void setCurrentSubprogram(const kir::DISubprogram* subprogram)
    {
      this->currentSubprogram = subprogram;
      this->localUDTs.clear();
    }

    // The module's symbols.

    void emitObjName(Section& out)
    {
      uint32_t record = out.beginRecord(cv::SymbolKind::S_OBJNAME);
      out.u32(0);
      out.name(llvm::StringRef());
      out.endRecord(record);
    }

    void emitCompilerInformation(Section& out)
    {
      uint32_t record = out.beginRecord(cv::SymbolKind::S_COMPILE3);
      out.u32(uint32_t(mapDWLangToCVLang(this->unit.getSourceLanguage())));
      out.u16(uint16_t(cv::CPUType::X64));
      llvm::StringRef producer = this->unit.getProducer();
      for (int part : parseVersion(producer))
        out.u16(uint16_t(part));
      int major = std::min<int>(1000 * LLVM_VERSION_MAJOR + 10 * LLVM_VERSION_MINOR + LLVM_VERSION_PATCH,
                                std::numeric_limits<uint16_t>::max());
      for (int part : {major, 0, 0, 0})
        out.u16(uint16_t(part));
      out.name(producer);
      out.endRecord(record);
    }

    void emitFileChecksums(Section& out)
    {
      if (this->files.empty())
        return;
      uint32_t subsection = out.beginSubsection(cv::DebugSubsectionKind::FileChecksums);
      for (llvm::StringRef file : this->files)
      {
        out.u32(this->stringOffset(file));
        out.u32(0); // (no checksum: its size and kind 0, then 2 bytes to 4)
      }
      out.endSubsection(subsection);
    }

    // A string's offset in the string table, which has the empty string first and each file's path once.
    uint32_t stringOffset(llvm::StringRef text)
    {
      auto [entry, added] = this->stringOffsets.try_emplace(text, uint32_t(this->strings.size()));
      if (added)
      {
        this->strings.append(text.data(), text.size());
        this->strings.push_back('\0');
      }
      return entry->second;
    }

    void emitStringTable(Section& out)
    {
      out.u32(uint32_t(cv::DebugSubsectionKind::StringTable));
      uint32_t at = out.size();
      out.u32(0);
      out.append(this->strings.data(), this->strings.size());
      out.align4();
      out.patch32(at, out.size() - at - 4);
    }

    void emitBuildInfo(Section& out)
    {
      TypeIndex arguments[cv::BuildInfoRecord::MaxArgs] = {};
      const kir::DIFile* mainSourceFile = this->unit.getFile();
      auto stringId = [&](llvm::StringRef text)
      {
        cv::StringIdRecord record(TypeIndex(0x0), text);
        return this->typeTable.writeLeafType(record);
      };
      arguments[cv::BuildInfoRecord::CurrentDirectory] = stringId(mainSourceFile ? mainSourceFile->getDirectory() : llvm::StringRef());
      arguments[cv::BuildInfoRecord::SourceFile] = stringId(mainSourceFile ? mainSourceFile->getFilename() : llvm::StringRef());
      arguments[cv::BuildInfoRecord::TypeServerPDB] = stringId("");
      cv::BuildInfoRecord buildInfo(arguments);
      TypeIndex buildInfoIndex = this->typeTable.writeLeafType(buildInfo);
      uint32_t subsection = out.beginSubsection(cv::DebugSubsectionKind::Symbols);
      uint32_t record = out.beginRecord(cv::SymbolKind::S_BUILDINFO);
      out.u32(buildInfoIndex.getIndex());
      out.endRecord(record);
      out.endSubsection(subsection);
    }

    void emitDebugInfoForUDTs(Section& out, const std::vector<std::pair<std::string, const kir::DIType*>>& udts)
    {
      for (size_t i = 0; i < udts.size(); ++i)
      {
        uint32_t record = out.beginRecord(cv::SymbolKind::S_UDT);
        out.u32(this->getCompleteTypeIndex(udts[i].second).getIndex());
        out.name(udts[i].first);
        out.endRecord(record);
      }
    }

    // Global variables (collectGlobalVariableInfo, emitDebugInfoForGlobals): the unit's list, in its order. A variable
    // this object defines is an S_GDATA32 (S_GTHREAD32 of a thread local) in the module's .debug$S, or where it is in a
    // COMDAT in the .debug$S associative to it; one the unit describes by a constant expression alone is an S_CONSTANT.

    // An expression's elements, as LLVM's DIExpression holds them: each operation followed by its operands.
    static llvm::SmallVector<uint64_t, 6> elementsOf(const kir::DIExpression* expression)
    {
      llvm::SmallVector<uint64_t, 6> elements;
      if (expression)
        for (const kir::DIExpression::ExprOperand& operation : expression->expr_ops())
        {
          elements.push_back(operation.getOp());
          for (unsigned i = 0; i < operation.getNumArgs(); ++i)
            elements.push_back(operation.getArg(i));
        }
      return elements;
    }

    // An expression that is a constant (DIExpression::isConstant): `DW_OP_consts C` or `DW_OP_constu C`, then
    // DW_OP_stack_value and a fragment.
    static bool isConstant(llvm::ArrayRef<uint64_t> elements)
    {
      if ((elements.size() != 2 && elements.size() != 3 && elements.size() != 6) ||
          (elements[0] != dw::DW_OP_consts && elements[0] != dw::DW_OP_constu))
        return false;
      if (elements.size() == 2)
        return true;
      return elements[2] == dw::DW_OP_stack_value && (elements.size() == 3 || elements[3] == dw::DW_OP_LLVM_fragment);
    }

    // Whether a constant of the type is written unsigned (DebugHandlerBase::isUnsignedDIType).
    static bool isUnsignedDIType(const kir::DIType* type)
    {
      if (const auto* composite = llvm::dyn_cast<kir::DICompositeType>(type))
      {
        if (composite->getTag() != dw::DW_TAG_enumeration_type)
          return true;
        type = composite->getBaseType();
        if (!type)
          return false;
      }
      if (const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(type))
      {
        unsigned tag = derived->getTag();
        if (tag == dw::DW_TAG_pointer_type || tag == dw::DW_TAG_ptr_to_member_type || tag == dw::DW_TAG_reference_type ||
            tag == dw::DW_TAG_rvalue_reference_type)
          return true;
        return derived->getBaseType() && isUnsignedDIType(derived->getBaseType());
      }
      const auto* basic = llvm::dyn_cast<kir::DIBasicType>(type);
      if (!basic)
        return false;
      unsigned encoding = basic->getEncoding();
      return encoding == dw::DW_ATE_unsigned || encoding == dw::DW_ATE_unsigned_char || encoding == dw::DW_ATE_UTF ||
             encoding == dw::DW_ATE_boolean || encoding == dw::DW_ATE_unsigned_fixed ||
             basic->getTag() == dw::DW_TAG_unspecified_type;
    }

    static bool isFloatDIType(const kir::DIType* type)
    {
      if (llvm::isa<kir::DICompositeType>(type))
        return false;
      if (const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(type))
      {
        unsigned tag = derived->getTag();
        if (tag == dw::DW_TAG_pointer_type || tag == dw::DW_TAG_ptr_to_member_type || tag == dw::DW_TAG_reference_type ||
            tag == dw::DW_TAG_rvalue_reference_type)
          return false;
        return derived->getBaseType() && isFloatDIType(derived->getBaseType());
      }
      const auto* basic = llvm::dyn_cast<kir::DIBasicType>(type);
      return basic && basic->getEncoding() == dw::DW_ATE_float;
    }

    void collectGlobalVariableInfo(const std::function<uint32_t(const kir::GlobalValue*)>& symbolOf)
    {
      llvm::DenseMap<const kir::Metadata*, const kir::GlobalVariable*> globalOf;
      for (const kir::GlobalVariable* global : this->module.globals())
        for (unsigned i = 0; i < global->debugExpressionCount; ++i)
          if (const kir::Metadata* expression = this->module.debugNode(global->debugExpressions[i]))
            globalOf[expression] = global;
      for (const kir::DIGlobalVariableExpression* expression : this->unit.getGlobalVariables())
      {
        const kir::DIGlobalVariable* variable = expression->getVariable();
        if (!variable || variable->getName().empty())
          continue; // (a string literal's: nothing CodeView can say of it)
        llvm::SmallVector<uint64_t, 6> elements = elementsOf(expression->getExpression());
        if (elements.size() == 2 && elements[0] == dw::DW_OP_plus_uconst)
          this->globalVariableOffsets.try_emplace(variable, elements[1]);
        const kir::GlobalVariable* global = globalOf.lookup(expression);
        if (!global && isConstant(elements))
          this->globalVariables.push_back({variable, nullptr, 0, expression->getExpression()});
        if (!global || global->isDeclarationForLinker())
          continue;
        // (LLVM writes a variable of a function's scope among its locals: kpp's IR has none, a static local being the unit's)
        if (llvm::isa_and_nonnull<kir::DILocalScope>(variable->getScope()))
          llvm::report_fatal_error(llvm::Twine("KirCodeView: global variable ") + variable->getName() + " in a function's scope");
        uint32_t symbol = symbolOf(global);
        if (!symbol)
          llvm::report_fatal_error(llvm::Twine("KirCodeView: no symbol for ") + global->getName());
        (global->hasComdat() ? this->comdatVariables : this->globalVariables).push_back({variable, global, symbol, nullptr});
      }
    }

    // The variables' types and names, before the unit's retained types (collectDebugInfoForGlobals).
    void collectDebugInfoForGlobals()
    {
      for (const std::vector<GlobalVariable>* list : {&this->globalVariables, &this->comdatVariables})
        for (const GlobalVariable& global : *list)
        {
          this->getCompleteTypeIndex(global.variable->getType());
          this->getFullyQualifiedName(global.variable->getScope(), global.variable->getName());
        }
    }

    void emitDebugInfoForGlobals()
    {
      if (!this->globalVariables.empty() || !this->staticConstMembers.empty())
      {
        Section& main = this->sections[0].second;
        uint32_t symbols = main.beginSubsection(cv::DebugSubsectionKind::Symbols);
        for (const GlobalVariable& global : this->globalVariables)
          this->emitDebugInfoForGlobal(main, global);
        this->emitStaticConstMemberList(main);
        main.endSubsection(symbols);
      }
      for (const GlobalVariable& global : this->comdatVariables)
      {
        Section& out = this->sectionFor(this->assembler->sym_section(tpde::SymRef(global.symbol)));
        uint32_t symbols = out.beginSubsection(cv::DebugSubsectionKind::Symbols);
        this->emitDebugInfoForGlobal(out, global);
        out.endSubsection(symbols);
      }
    }

    void emitDebugInfoForGlobal(Section& out, const GlobalVariable& global)
    {
      const kir::DIGlobalVariable* variable = global.variable;
      const kir::DIScope* scope = variable->getScope();
      if (const kir::DIDerivedType* member = variable->getStaticDataMemberDeclaration()) // (a static data member's: its class)
        scope = member->getScope();
      std::string name = llvm::isa_and_nonnull<kir::DILocalScope>(scope) ? variable->getName().str()
                                                                        : this->getFullyQualifiedName(scope, variable->getName());
      if (global.global)
      {
        bool local = variable->isLocalToUnit();
        cv::SymbolKind kind = global.global->isThreadLocal() ? (local ? cv::SymbolKind::S_LTHREAD32 : cv::SymbolKind::S_GTHREAD32)
                                                             : (local ? cv::SymbolKind::S_LDATA32 : cv::SymbolKind::S_GDATA32);
        uint32_t record = out.beginRecord(kind);
        out.u32(this->getCompleteTypeIndex(variable->getType()).getIndex());
        auto offset = this->globalVariableOffsets.find(variable);
        out.secrel(global.symbol, offset == this->globalVariableOffsets.end() ? 0 : int32_t(offset->second));
        out.sectionIndex(global.symbol);
        out.name(name, 12);
        out.endRecord(record);
        return;
      }
      const kir::DIType* type = variable->getType();
      llvm::APSInt value(llvm::APInt(64, elementsOf(global.constant)[1]), isFloatDIType(type) || isUnsignedDIType(type));
      this->emitConstantSymbolRecord(out, type, value, name);
    }

    void emitConstantSymbolRecord(Section& out, const kir::DIType* type, llvm::APSInt& value, const std::string& name)
    {
      uint32_t record = out.beginRecord(cv::SymbolKind::S_CONSTANT);
      out.u32(this->getTypeIndex(type).getIndex());
      uint8_t data[10]; // (an encoded integer's most)
      llvm::BinaryStreamWriter writer(data, llvm::endianness::little);
      cv::CodeViewRecordIO io(writer);
      llvm::cantFail(io.mapEncodedInteger(value));
      out.append(data, writer.getOffset());
      out.name(name);
      out.endRecord(record);
    }

    // The values of the static members of the classes lowered (emitStaticConstMemberList; by index: a type lowered here may
    // add more).
    void emitStaticConstMemberList(Section& out)
    {
      for (size_t i = 0; i < this->staticConstMembers.size(); ++i)
      {
        const kir::DIDerivedType* member = this->staticConstMembers[i];
        unsigned bits = member->constantBits ? member->constantBits : 64;
        llvm::APInt bitsOfValue(bits, uint64_t(*member->getConstantValue()), true);
        llvm::APSInt value(bitsOfValue, isUnsignedDIType(member->getBaseType()));
        std::string name = this->getFullyQualifiedName(member->getScope(), member->getName());
        this->emitConstantSymbolRecord(out, member->getBaseType(), value, name);
      }
    }

    // A function's symbols and lines (emitDebugInfoForFunction), its lines first: LLVM writes nothing of a function
    // without a line (endFunctionImpl).

    std::vector<LineEntry> lineEntries(const Function& function)
    {
      std::vector<LineEntry> lines;
      const kir::DISubprogram* subprogram = function.subprogram;
      bool previousIsStart = false;
      auto record = [&](uint32_t offset, const kir::DIFile* file, unsigned line, unsigned column)
      {
        if (line > 0xFFFFFF || line == 0xFEEFEE || line == 0xF00F00 || column > 0xFFFF)
          return false;
        lines.push_back({offset - function.start, this->maybeRecordFile(file), line, column});
        return true;
      };
      // (a row at the function's start, at its scope's line, where code comes before the first row's: LLVM's prologue)
      if (!function.rows.empty() && function.rows[0].offset > function.start)
        previousIsStart = record(function.start, subprogram->getFile(), subprogram->getScopeLine(), 0);
      for (const Row& row : function.rows)
      {
        const kir::DILocation* location = row.location;
        if (previousIsStart && location->getLine() == subprogram->getScopeLine() && location->getColumn() == 0 &&
            location->getScope() == subprogram && !location->getInlinedAt() && !location->implicit)
          continue; // (the start's location: one node in LLVM)
        if (!record(row.offset, location->getFile(), location->getLine(), location->getColumn()))
          continue;
        previousIsStart = false;
      }
      return lines;
    }

    void emitLines(Section& out, const Function& function, uint32_t symbol, const std::vector<LineEntry>& lines)
    {
      uint32_t subsection = out.beginSubsection(cv::DebugSubsectionKind::Lines);
      out.secrel(symbol, 0);
      out.sectionIndex(symbol);
      bool haveColumns = std::any_of(lines.begin(), lines.end(), [](const LineEntry& entry) { return entry.column != 0; });
      out.u16(haveColumns ? uint16_t(cv::LF_HaveColumns) : 0);
      out.u32(function.end - function.start);
      for (size_t i = 0; i < lines.size();)
      {
        size_t end = i;
        while (end < lines.size() && lines[end].file == lines[i].file)
          ++end;
        uint32_t count = uint32_t(end - i);
        out.u32(8 * (lines[i].file - 1)); // (its checksum entry's offset: 8 bytes each)
        out.u32(count);
        out.u32(12 + 8 * count + (haveColumns ? 4 * count : 0));
        for (size_t j = i; j < end; ++j)
        {
          out.u32(lines[j].offset);
          out.u32(lines[j].line);
        }
        if (haveColumns)
          for (size_t j = i; j < end; ++j)
          {
            out.u16(uint16_t(lines[j].column));
            out.u16(0);
          }
        i = end;
      }
      out.patch32(subsection, out.size() - subsection - 4);
    }

    static bool isAsynchronousPersonality(const kir::Function& function)
    {
      const auto* personality = llvm::dyn_cast_or_null<kir::GlobalValue>(function.getPersonalityFn());
      if (!personality)
        return false;
      llvm::StringRef name = personality->getName();
      return name == "__C_specific_handler" || name == "_except_handler3" || name == "_except_handler4";
    }

    void emitDebugInfoForFunction(const Function& function, const std::function<uint32_t(const kir::GlobalValue*)>& symbolOf)
    {
      const kir::DISubprogram* subprogram = function.subprogram;
      const kir::Function& code = *function.function;
      std::vector<LineEntry> lines = this->lineEntries(function);
      if (lines.empty() && !subprogram->isThunk())
        return;
      uint32_t symbol = symbolOf(&code);
      if (!symbol)
        llvm::report_fatal_error(llvm::Twine("KirCodeView: no symbol for ") + code.getName());
      Section& out = this->sectionFor(tpde::SecRef(function.section));
      this->setCurrentSubprogram(subprogram);
      llvm::StringRef linkageName = code.getName();
      if (linkageName.starts_with("\1"))
        linkageName = linkageName.drop_front();

      if (subprogram->isThunk())
      {
        uint32_t symbols = out.beginSubsection(cv::DebugSubsectionKind::Symbols);
        uint32_t record = out.beginRecord(cv::SymbolKind::S_THUNK32);
        out.u32(0);
        out.u32(0);
        out.u32(0);
        out.secrel(symbol, 0);
        out.sectionIndex(symbol);
        out.u16(uint16_t(function.end - function.start));
        out.u8(uint8_t(cv::ThunkOrdinal::Standard));
        out.name(linkageName);
        out.endRecord(record);
        out.endScope(cv::SymbolKind::S_PROC_ID_END);
        out.endSubsection(symbols);
        return;
      }

      std::string name;
      if (!subprogram->getName().empty())
        name = this->getFullyQualifiedName(subprogram->getScope(), subprogram->getName());
      if (name.empty())
        name = linkageName.str();

      uint32_t symbols = out.beginSubsection(cv::DebugSubsectionKind::Symbols);
      uint32_t procedure = out.beginRecord(code.hasLocalLinkage() ? cv::SymbolKind::S_LPROC32_ID : cv::SymbolKind::S_GPROC32_ID);
      out.u32(0); // (parent, end, next: the linker's)
      out.u32(0);
      out.u32(0);
      out.u32(function.end - function.start);
      out.u32(0);
      out.u32(0);
      out.u32(this->getFuncIdForSubprogram(subprogram).getIndex());
      out.secrel(symbol, 0);
      out.sectionIndex(symbol);
      cv::ProcSymFlags procedureFlags = cv::ProcSymFlags::HasOptimizedDebugInfo;
      if (function.hasFrame)
        procedureFlags |= cv::ProcSymFlags::HasFP;
      if (code.hasFnAttribute(kir::Attribute::NoReturn))
        procedureFlags |= cv::ProcSymFlags::IsNoReturn;
      if (code.hasFnAttribute(kir::Attribute::NoInline))
        procedureFlags |= cv::ProcSymFlags::IsNoInline;
      out.u8(uint8_t(procedureFlags));
      out.name(name);
      out.endRecord(procedure);

      // The frame: TPDE's sets rbp in every function with one, and its slots are at offsets from it.
      cv::EncodedFramePtrReg framePointer = function.hasFrame ? cv::EncodedFramePtrReg::FramePtr : cv::EncodedFramePtrReg::None;
      cv::FrameProcedureOptions frameOptions = cv::FrameProcedureOptions::None;
      if (function.dynamicAlloca)
        frameOptions |= cv::FrameProcedureOptions::HasAlloca;
      if (code.callsReturnsTwice)
        frameOptions |= cv::FrameProcedureOptions::HasSetJmp;
      if (code.hasInlineAsm)
        frameOptions |= cv::FrameProcedureOptions::HasInlineAssembly;
      if (code.hasPersonalityFn())
        frameOptions |= isAsynchronousPersonality(code) ? cv::FrameProcedureOptions::HasStructuredExceptionHandling
                                                        : cv::FrameProcedureOptions::HasExceptionHandling;
      if (code.hasFnAttribute(kir::Attribute::Naked))
        frameOptions |= cv::FrameProcedureOptions::Naked;
      if (!code.hasFnAttribute(kir::Attribute::StackProtect) && !code.hasFnAttribute(kir::Attribute::StackProtectStrong) &&
          !code.hasFnAttribute(kir::Attribute::StackProtectReq))
        frameOptions |= cv::FrameProcedureOptions::SafeBuffers;
      frameOptions |= cv::FrameProcedureOptions(uint32_t(framePointer) << 14U);
      frameOptions |= cv::FrameProcedureOptions(uint32_t(framePointer) << 16U);
      uint32_t frame = out.beginRecord(cv::SymbolKind::S_FRAMEPROC);
      out.u32(function.frameSize - function.savedSize);
      out.u32(0);
      out.u32(0);
      out.u32(function.savedSize);
      out.u32(0);
      out.u16(0);
      out.u32(uint32_t(frameOptions));
      out.endRecord(frame);

      this->emitVariables(out, function);

      this->emitDebugInfoForUDTs(out, this->localUDTs);
      out.endScope(cv::SymbolKind::S_PROC_ID_END);
      out.endSubsection(symbols);
      this->emitLines(out, function, symbol, lines);
    }

    // Its variables (collectVariableInfo, collectLexicalBlockInfo): each declared one in the innermost block that has
    // code (one that has none LLVM's back end leaves out too); one in code kpp inlined in the block of the call's.
    void emitVariables(Section& out, const Function& function)
    {
      std::vector<Declared> declared;
      for (unsigned i = 0; i < function.function->debugRecordCount; ++i)
      {
        const kir::DebugRecord& record = function.function->debugRecords[i];
        if (record.kind == kir::DebugRecord::Declare)
          declared.push_back({llvm::cast<kir::DILocalVariable>(this->module.debugNode(record.variable)),
                              this->module.debugExpression(record.expression), record.location,
                              llvm::dyn_cast_or_null<kir::DILocation>(this->module.debugNode(record.debugLocation))});
      }
      llvm::SmallDenseMap<const kir::DILocalScope*, Scope, 16> scopes;
      for (size_t i = 0; i < function.rows.size(); ++i)
      {
        const kir::DILocation* location = function.rows[i].location;
        while (const kir::DILocation* inlinedAt = location->getInlinedAt())
          location = inlinedAt;
        uint32_t from = function.rows[i].offset, to = i + 1 < function.rows.size() ? function.rows[i + 1].offset : function.end;
        for (const kir::DILocalScope* scope = location->getScope()->getNonLexicalBlockFileScope();
             scope && !llvm::isa<kir::DISubprogram>(scope);
             scope = llvm::cast<kir::DILexicalBlockBase>(scope)->getScope()->getNonLexicalBlockFileScope())
        {
          auto& ranges = scopes[scope].ranges;
          if (!ranges.empty() && ranges.back().second == from)
            ranges.back().second = to;
          else
            ranges.emplace_back(from, to);
        }
      }
      auto placed = [&](const kir::DILocalScope* scope) -> const kir::DILocalScope*
      {
        while (scope && !llvm::isa<kir::DISubprogram>(scope) && !scopes.count(scope))
          scope = llvm::cast<kir::DILexicalBlockBase>(scope)->getScope()->getNonLexicalBlockFileScope();
        return llvm::isa_and_present<kir::DISubprogram>(scope) ? nullptr : scope;
      };
      std::vector<const Declared*> parameters, locals;
      std::vector<const kir::DILocalVariable*> seen; // (kir's are alike where LLVM's are one: Module::sameVariable)
      for (const Declared& variable : declared)
      {
        if (std::any_of(seen.begin(), seen.end(), [&](const kir::DILocalVariable* other) { return this->module.sameVariable(other, variable.variable); }))
          continue;
        seen.push_back(variable.variable);
        const kir::DILocation* callSite = variable.location ? variable.location->getInlinedAt() : nullptr;
        if (!callSite && variable.variable->isParameter())
        {
          parameters.push_back(&variable);
          continue;
        }
        while (callSite && callSite->getInlinedAt())
          callSite = callSite->getInlinedAt();
        const kir::DILocalScope* scope =
          placed((callSite ? callSite->getScope() : variable.variable->getScope())->getNonLexicalBlockFileScope());
        if (!scope)
          locals.push_back(&variable);
        else
          scopes.find(scope)->second.variables.push_back(&variable);
      }
      std::stable_sort(parameters.begin(), parameters.end(),
                       [](const Declared* a, const Declared* b) { return a->variable->getArg() < b->variable->getArg(); });
      std::vector<const kir::DILocalScope*> outermost;
      for (auto& [scope, content] : scopes)
        if (const kir::DILocalScope* parent = placed(llvm::cast<kir::DILexicalBlockBase>(scope)->getScope()->getNonLexicalBlockFileScope()))
          scopes.find(parent)->second.children.push_back(scope);
        else
          outermost.push_back(scope);

      for (const Declared* parameter : parameters)
        this->emitLocalVariable(out, function, *parameter, true, function.bodyStart, function.end);
      for (const Declared* local : locals)
        this->emitLocalVariable(out, function, *local, false, function.bodyStart, function.end);
      this->emitLexicalBlocks(out, function, scopes, outermost, function.bodyStart, function.end);
    }

    // The blocks with variables of their own, one S_BLOCK32 for each piece of their code in from..to; a block without
    // any is left out, its blocks in its parent's (as LLVM's collectLexicalBlockInfo).
    void emitLexicalBlocks(Section& out, const Function& function, llvm::SmallDenseMap<const kir::DILocalScope*, Scope, 16>& scopes,
                           const std::vector<const kir::DILocalScope*>& blocks, uint32_t from, uint32_t to)
    {
      std::vector<std::pair<std::pair<uint32_t, uint32_t>, const kir::DILocalScope*>> pieces;
      std::vector<const kir::DILocalScope*> pending(blocks.begin(), blocks.end());
      while (!pending.empty())
      {
        const kir::DILocalScope* block = pending.back();
        pending.pop_back();
        const Scope& scope = scopes.find(block)->second;
        if (scope.variables.empty() || !llvm::isa<kir::DILexicalBlock>(block))
        {
          pending.insert(pending.end(), scope.children.begin(), scope.children.end());
          continue;
        }
        for (auto range : scope.ranges)
          if (range.first >= from && range.second <= to)
            pieces.emplace_back(range, block);
      }
      std::sort(pieces.begin(), pieces.end(), [](const auto& a, const auto& b) { return a.first.first < b.first.first; });
      uint32_t sectionSymbol = this->assembler->section_symbol(tpde::SecRef(function.section)).id();
      for (auto [range, block] : pieces)
      {
        uint32_t record = out.beginRecord(cv::SymbolKind::S_BLOCK32);
        out.u32(0);
        out.u32(0);
        out.u32(range.second - range.first);
        out.secrel(sectionSymbol, int32_t(range.first));
        out.sectionIndex(sectionSymbol);
        out.name(llvm::StringRef());
        out.endRecord(record);
        const Scope& scope = scopes.find(block)->second;
        for (const Declared* variable : scope.variables)
          this->emitLocalVariable(out, function, *variable, false, range.first, range.second);
        this->emitLexicalBlocks(out, function, scopes, scope.children, range.first, range.second);
        out.endScope(cv::SymbolKind::S_END);
      }
    }

    // A variable: its S_LOCAL, and where it is from..to, at an offset from rbp (S_DEFRANGE_FRAMEPOINTER_REL): its alloca's
    // slot, or for storage that is no alloca with a slot (an argument's memory, a capture's field, the returned value's, an
    // over-aligned alloca's) the slot TPDE keeps its address in, read through a reference type, as LLVM's debug build
    // describes an address it keeps on the stack; a reference variable whose place is in an object the caller made (a
    // lambda's capture by reference) is the slot TPDE keeps the reference itself in, of its declared type, as LLVM's
    // (whose type would otherwise be a reference to a reference). A reference reads through one address at its start
    // alone: a variable at an offset from a kept address, or behind a second one, is written without a place, as LLVM
    // writes it.
    void emitLocalVariable(Section& out, const Function& function, const Declared& declared, bool parameter, uint32_t from, uint32_t to)
    {
      int64_t expressionOffset = 0;
      Shape shape = shapeOf(declared.expression, expressionOffset);
      if (shape == Shape::Unwritable)
        return;
      std::optional<int32_t> slot;
      bool ownSlot = false;
      if (const auto* alloca = llvm::dyn_cast_if_present<kir::AllocaInst>(declared.address))
        for (const auto& [allocated, offset] : function.slots)
          if (allocated == alloca && offset != 0)
          {
            slot = offset;
            ownSlot = true;
            break;
          }
      if (!ownSlot && declared.address && shape == Shape::Offset && expressionOffset == 0)
        for (const auto& [address, offset] : function.references)
          if (address == declared.address && offset != 0)
          {
            slot = offset;
            ownSlot = true;
            break;
          }
      if (!ownSlot && declared.address)
        for (const auto& [address, offset] : function.addresses)
          if (address == declared.address && offset != 0)
          {
            slot = offset;
            break;
          }
      if (!ownSlot)
      {
        if (shape == Shape::Offset && expressionOffset == 0)
          shape = Shape::Dereference;
        else
          slot.reset();
      }
      if (slot && !function.hasFrame)
        llvm::report_fatal_error("KirCodeView: a slot in a function without a frame");
      bool located = slot && from < to;
      cv::LocalSymFlags flags = cv::LocalSymFlags::None;
      if (parameter)
        flags |= cv::LocalSymFlags::IsParameter;
      if (!located)
        flags |= cv::LocalSymFlags::IsOptimizedOut;
      const kir::DILocalVariable& variable = *declared.variable;
      uint32_t record = out.beginRecord(cv::SymbolKind::S_LOCAL);
      TypeIndex type = shape == Shape::Dereference ? this->getTypeIndexForReferenceTo(variable.getType())
                                                   : this->getCompleteTypeIndex(variable.getType());
      out.u32(type.getIndex());
      out.u16(uint16_t(flags));
      out.name(variable.getName());
      out.endRecord(record);
      if (!slot && this->unplaced)
        this->unplaced->push_back("`" + variable.getName().str() + "` of `" + function.subprogram->getName().str() + "`");
      if (!located)
        return;

      // (MCCodeView's encodeDefRange: a range of at most 0xF000 bytes in each record)
      uint32_t sectionSymbol = this->assembler->section_symbol(tpde::SecRef(function.section)).id();
      uint32_t bias = 0, rangeSize = to - from;
      do
      {
        uint16_t chunk = uint16_t(std::min<uint32_t>(MAX_DEF_RANGE, rangeSize));
        out.u16(2 + 4 + 8);
        out.u16(uint16_t(cv::SymbolKind::S_DEFRANGE_FRAMEPOINTER_REL));
        out.u32(uint32_t(int32_t(*slot + expressionOffset)));
        out.secrel(sectionSymbol, int32_t(from + bias));
        out.sectionIndex(sectionSymbol);
        out.u16(chunk);
        bias += chunk;
        rangeSize -= chunk;
      } while (rangeSize > 0);
    }

    kir::Module& module;
    const kir::DICompileUnit& unit;
    std::vector<std::string>* unplaced;
    tpde::coff::AssemblerCoff* assembler = nullptr;
    std::vector<Function> functions;

    // The .debug$S sections: the module's, then one per COMDAT key (its symbol's id), in the order of their first use (a
    // deque: a section's place stays while others are added).
    std::deque<std::pair<uint32_t, Section>> sections;
    llvm::DenseMap<uint32_t, uint32_t> comdatSections;

    std::unordered_map<const kir::DIFile*, std::string> fileToFilepath; // (its strings stay where they are)
    llvm::StringMap<uint32_t> fileIds;
    std::vector<llvm::StringRef> files;
    llvm::StringMap<uint32_t> stringOffsets{{"", 0}};
    std::string strings = std::string(1, '\0');

    llvm::BumpPtrAllocator allocator;
    cv::GlobalTypeTableBuilder typeTable;
    llvm::DenseMap<TypeKey, TypeIndex> typeIndices;
    llvm::DenseMap<const kir::DICompositeType*, TypeIndex> completeTypeIndices;
    llvm::SmallVector<const kir::DICompositeType*, 4> deferredCompleteTypes;
    int typeEmissionLevel = 0;
    TypeIndex vbpType;
    const kir::DISubprogram* currentSubprogram = nullptr;
    std::vector<std::pair<std::string, const kir::DIType*>> localUDTs, globalUDTs;
    std::vector<GlobalVariable> globalVariables, comdatVariables;
    llvm::DenseMap<const kir::DIGlobalVariable*, uint64_t> globalVariableOffsets;
    std::vector<const kir::DIDerivedType*> staticConstMembers;
  };
}

std::unique_ptr<tpde_kir::DebugWriter> kirCodeViewWriter(kir::Module& module, std::vector<std::string>* unplaced)
{
  const std::vector<uint32_t>* units = module.getNamedMetadata("llvm.dbg.cu");
  if (!units || units->empty())
    return nullptr;
  const auto* unit = llvm::dyn_cast_or_null<kir::DICompileUnit>(module.debugNode((*units)[0]));
  if (!unit || unit->getEmissionKind() == kir::DICompileUnit::NoDebug)
    return nullptr;
  return std::make_unique<KirCodeView>(module, *unit, unplaced);
}
