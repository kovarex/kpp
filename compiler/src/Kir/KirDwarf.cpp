// The debug information of a kir module TPDE compiles (KirDwarf.hpp): tpdedwarf.cpp's writer, reading kir's debug nodes
// (KirDebug.hpp) where it reads LLVM's, so that both write the same bytes.
#include "Kir/KirDwarf.hpp"

#include "Kir/Kir.hpp"
#include "Kir/KirDebug.hpp"

#include <tpde-kir/KirCompiler.hpp>
#include <tpde/AssemblerElf.hpp>

#include <llvm/ADT/DenseMap.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/BinaryFormat/ELF.h>
#include <llvm/Support/ErrorHandling.h>

#include <algorithm>
#include <cstring>
#include <numeric>
#include <vector>

namespace
{
  namespace dw = llvm::dwarf;

  // A debug section as it is written, and its relocations (the linker's to apply: addresses of code and data, offsets
  // into the other debug sections, which the linker puts after the other objects' sections of their names).
  struct Section
  {
    struct Relocation
    {
      uint32_t offset;
      uint32_t symbol; // (a tpde::SymRef's id)
      uint32_t type;
      int32_t addend;
    };

    uint32_t size() const { return uint32_t(this->bytes.size()); }
    void u8(uint8_t value) { this->bytes.push_back(value); }
    void u16(uint16_t value) { this->append(&value, sizeof value); }
    void u32(uint32_t value) { this->append(&value, sizeof value); }
    void u64(uint64_t value) { this->append(&value, sizeof value); }
    void patch32(uint32_t at, uint32_t value) { std::memcpy(this->bytes.data() + at, &value, sizeof value); }

    void append(const void* data, size_t size)
    {
      const uint8_t* start = static_cast<const uint8_t*>(data);
      this->bytes.insert(this->bytes.end(), start, start + size);
    }

    void uleb(uint64_t value)
    {
      do
      {
        uint8_t byte = value & 0x7f;
        value >>= 7;
        this->bytes.push_back(value ? byte | 0x80 : byte);
      } while (value);
    }

    void sleb(int64_t value)
    {
      for (;;)
      {
        uint8_t byte = value & 0x7f;
        value >>= 7;
        if ((value == 0 && !(byte & 0x40)) || (value == -1 && (byte & 0x40)))
        {
          this->bytes.push_back(byte);
          return;
        }
        this->bytes.push_back(byte | 0x80);
      }
    }

    void string(llvm::StringRef text)
    {
      this->bytes.insert(this->bytes.end(), text.begin(), text.end());
      this->bytes.push_back(0);
    }

    // An address, 8 bytes: symbol's plus addend, once linked.
    void address(uint32_t symbol, int32_t addend, uint32_t type = llvm::ELF::R_X86_64_64)
    {
      this->relocations.push_back({this->size(), symbol, type, addend});
      this->u64(0);
    }

    // An offset into a debug section, 4 bytes: where offset of symbol's section is, once linked.
    void sectionOffset(uint32_t symbol, uint32_t offset)
    {
      this->relocations.push_back({this->size(), symbol, llvm::ELF::R_X86_64_32, int32_t(offset)});
      this->u32(0);
    }

    // Another section's bytes after these (its relocations moved with them).
    void append(const Section& other)
    {
      uint32_t at = this->size();
      this->append(other.bytes.data(), other.bytes.size());
      for (Relocation relocation : other.relocations)
      {
        relocation.offset += at;
        this->relocations.push_back(relocation);
      }
    }

    std::vector<uint8_t> bytes;
    std::vector<Relocation> relocations;
  };

  // The abbreviations: a DIE's code is its tag, whether it has children, and its attributes' forms, in order. A name is
  // inline (DW_FORM_string: no string section to relocate into), a type a reference within the unit.
  enum class Abbrev : uint8_t
  {
    CompileUnit = 1,
    Subprogram,
    SubprogramReturning,
    Parameter,
    ParameterWithoutLocation,
    Variable,
    VariableWithoutLocation,
    Block,
    BlockInRanges,
    GlobalVariable,
    BaseType,
    UnspecifiedType,
    PointerType,
    PointerToVoid,
    ReferenceType,
    RValueReferenceType,
    ConstType,
    ConstVoid,
    VolatileType,
    VolatileVoid,
    RestrictType,
    AtomicType,
    Typedef,
    TypedefOfVoid,
    PointerToMember,
    StructureType,
    StructureAnonymous,
    StructureDeclaration,
    ClassType,
    ClassAnonymous,
    ClassDeclaration,
    UnionType,
    UnionAnonymous,
    UnionDeclaration,
    Member,
    MemberAnonymous,
    MemberBitField,
    StaticMember,
    StaticMemberConstant,
    Inheritance,
    EnumerationType,
    EnumerationAnonymous,
    EnumerationUntyped,
    EnumerationDeclaration,
    EnumeratorSigned,
    EnumeratorUnsigned,
    ArrayType,
    Subrange,
    SubrangeUnbounded,
    SubroutineType,
    SubroutineReturningVoid,
    ParameterType,
    UnspecifiedParameters,
    // DW_AT_artificial, only where it holds: gdb takes a member that has the attribute for artificial whatever its value,
    // and leaves it out of ptype.
    SubprogramArtificial,
    SubprogramReturningArtificial,
    ParameterArtificial,
    ParameterArtificialWithoutLocation,
    VariableArtificial,
    VariableArtificialWithoutLocation,
    MemberArtificial,
    // A subprogram with a linkage name: a kept instance's, whose code folded ones share (Codegen's foldedDebugText).
    SubprogramLinked,
  };

  // An abbreviation with children has a twin without them, this many codes on: a DIE that got none takes it (a
  // DW_CHILDREN_yes DIE with only the null after it is a warning to llvm-dwarfdump --verify).
  constexpr uint8_t CHILDLESS = 64;
  static_assert(uint8_t(Abbrev::SubprogramLinked) + CHILDLESS < 128); // (each code one byte of ULEB)

  const Section& abbreviations()
  {
    static const Section table = []
    {
      Section out;
      auto one = [&](uint8_t code, uint16_t tag, bool children, std::initializer_list<std::pair<uint16_t, uint16_t>> attributes)
      {
        out.uleb(code);
        out.uleb(tag);
        out.u8(children ? dw::DW_CHILDREN_yes : dw::DW_CHILDREN_no);
        for (auto [attribute, form] : attributes)
        {
          out.uleb(attribute);
          out.uleb(form);
        }
        out.u8(0);
        out.u8(0);
      };
      auto abbrev = [&](Abbrev code, uint16_t tag, bool children, std::initializer_list<std::pair<uint16_t, uint16_t>> attributes)
      {
        one(uint8_t(code), tag, children, attributes);
        if (children)
          one(uint8_t(code) + CHILDLESS, tag, false, attributes);
      };
      using namespace llvm::dwarf;
      const std::pair<uint16_t, uint16_t> name{DW_AT_name, DW_FORM_string}, type{DW_AT_type, DW_FORM_ref4},
        file{DW_AT_decl_file, DW_FORM_udata}, line{DW_AT_decl_line, DW_FORM_udata}, artificial{DW_AT_artificial, DW_FORM_flag_present},
        location{DW_AT_location, DW_FORM_exprloc}, lowPc{DW_AT_low_pc, DW_FORM_addr}, highPc{DW_AT_high_pc, DW_FORM_data4},
        byteSize{DW_AT_byte_size, DW_FORM_udata}, declaration{DW_AT_declaration, DW_FORM_flag_present},
        accessibility{DW_AT_accessibility, DW_FORM_data1}, memberLocation{DW_AT_data_member_location, DW_FORM_udata};
      abbrev(Abbrev::CompileUnit, DW_TAG_compile_unit, true,
             {{DW_AT_producer, DW_FORM_string}, {DW_AT_language, DW_FORM_data2}, name, {DW_AT_stmt_list, DW_FORM_sec_offset},
              lowPc, {DW_AT_ranges, DW_FORM_sec_offset}, {DW_AT_addr_base, DW_FORM_sec_offset}});
      abbrev(Abbrev::Subprogram, DW_TAG_subprogram, true,
             {lowPc, highPc, {DW_AT_frame_base, DW_FORM_exprloc}, name, file, line, {DW_AT_external, DW_FORM_flag}});
      abbrev(Abbrev::SubprogramReturning, DW_TAG_subprogram, true,
             {lowPc, highPc, {DW_AT_frame_base, DW_FORM_exprloc}, name, file, line, {DW_AT_external, DW_FORM_flag}, type});
      abbrev(Abbrev::Parameter, DW_TAG_formal_parameter, false, {name, file, line, type, location});
      abbrev(Abbrev::ParameterWithoutLocation, DW_TAG_formal_parameter, false, {name, file, line, type});
      abbrev(Abbrev::Variable, DW_TAG_variable, false, {name, file, line, type, location});
      abbrev(Abbrev::VariableWithoutLocation, DW_TAG_variable, false, {name, file, line, type});
      abbrev(Abbrev::Block, DW_TAG_lexical_block, true, {lowPc, highPc});
      abbrev(Abbrev::BlockInRanges, DW_TAG_lexical_block, true, {{DW_AT_ranges, DW_FORM_sec_offset}});
      abbrev(Abbrev::GlobalVariable, DW_TAG_variable, false, {name, type, {DW_AT_external, DW_FORM_flag}, file, line, location});
      abbrev(Abbrev::BaseType, DW_TAG_base_type, false, {name, {DW_AT_encoding, DW_FORM_data1}, byteSize});
      abbrev(Abbrev::UnspecifiedType, DW_TAG_unspecified_type, false, {name});
      abbrev(Abbrev::PointerType, DW_TAG_pointer_type, false, {type});
      abbrev(Abbrev::PointerToVoid, DW_TAG_pointer_type, false, {});
      abbrev(Abbrev::ReferenceType, DW_TAG_reference_type, false, {type});
      abbrev(Abbrev::RValueReferenceType, DW_TAG_rvalue_reference_type, false, {type});
      abbrev(Abbrev::ConstType, DW_TAG_const_type, false, {type});
      abbrev(Abbrev::ConstVoid, DW_TAG_const_type, false, {});
      abbrev(Abbrev::VolatileType, DW_TAG_volatile_type, false, {type});
      abbrev(Abbrev::VolatileVoid, DW_TAG_volatile_type, false, {});
      abbrev(Abbrev::RestrictType, DW_TAG_restrict_type, false, {type});
      abbrev(Abbrev::AtomicType, DW_TAG_atomic_type, false, {type});
      abbrev(Abbrev::Typedef, DW_TAG_typedef, false, {name, type});
      abbrev(Abbrev::TypedefOfVoid, DW_TAG_typedef, false, {name});
      abbrev(Abbrev::PointerToMember, DW_TAG_ptr_to_member_type, false, {type, {DW_AT_containing_type, DW_FORM_ref4}});
      abbrev(Abbrev::StructureType, DW_TAG_structure_type, true, {name, byteSize});
      abbrev(Abbrev::StructureAnonymous, DW_TAG_structure_type, true, {byteSize});
      abbrev(Abbrev::StructureDeclaration, DW_TAG_structure_type, false, {name, declaration});
      abbrev(Abbrev::ClassType, DW_TAG_class_type, true, {name, byteSize});
      abbrev(Abbrev::ClassAnonymous, DW_TAG_class_type, true, {byteSize});
      abbrev(Abbrev::ClassDeclaration, DW_TAG_class_type, false, {name, declaration});
      abbrev(Abbrev::UnionType, DW_TAG_union_type, true, {name, byteSize});
      abbrev(Abbrev::UnionAnonymous, DW_TAG_union_type, true, {byteSize});
      abbrev(Abbrev::UnionDeclaration, DW_TAG_union_type, false, {name, declaration});
      abbrev(Abbrev::Member, DW_TAG_member, false, {name, type, memberLocation, accessibility});
      abbrev(Abbrev::MemberAnonymous, DW_TAG_member, false, {type, memberLocation, accessibility});
      abbrev(Abbrev::MemberBitField, DW_TAG_member, false,
             {name, type, {DW_AT_data_bit_offset, DW_FORM_udata}, {DW_AT_bit_size, DW_FORM_udata}, accessibility});
      abbrev(Abbrev::StaticMember, DW_TAG_member, false, {name, type, {DW_AT_external, DW_FORM_flag_present}, declaration, accessibility});
      abbrev(Abbrev::StaticMemberConstant, DW_TAG_member, false,
             {name, type, {DW_AT_external, DW_FORM_flag_present}, declaration, accessibility, {DW_AT_const_value, DW_FORM_sdata}});
      abbrev(Abbrev::Inheritance, DW_TAG_inheritance, false, {type, memberLocation, accessibility});
      abbrev(Abbrev::EnumerationType, DW_TAG_enumeration_type, true, {name, type, byteSize, {DW_AT_enum_class, DW_FORM_flag}});
      abbrev(Abbrev::EnumerationAnonymous, DW_TAG_enumeration_type, true, {type, byteSize});
      abbrev(Abbrev::EnumerationUntyped, DW_TAG_enumeration_type, true, {name, byteSize, {DW_AT_enum_class, DW_FORM_flag}});
      abbrev(Abbrev::EnumerationDeclaration, DW_TAG_enumeration_type, false, {name, declaration});
      abbrev(Abbrev::EnumeratorSigned, DW_TAG_enumerator, false, {name, {DW_AT_const_value, DW_FORM_sdata}});
      abbrev(Abbrev::EnumeratorUnsigned, DW_TAG_enumerator, false, {name, {DW_AT_const_value, DW_FORM_udata}});
      abbrev(Abbrev::ArrayType, DW_TAG_array_type, true, {type});
      abbrev(Abbrev::Subrange, DW_TAG_subrange_type, false, {{DW_AT_count, DW_FORM_udata}});
      abbrev(Abbrev::SubrangeUnbounded, DW_TAG_subrange_type, false, {});
      abbrev(Abbrev::SubroutineType, DW_TAG_subroutine_type, true, {type});
      abbrev(Abbrev::SubroutineReturningVoid, DW_TAG_subroutine_type, true, {});
      abbrev(Abbrev::ParameterType, DW_TAG_formal_parameter, false, {type});
      abbrev(Abbrev::UnspecifiedParameters, DW_TAG_unspecified_parameters, false, {});
      abbrev(Abbrev::SubprogramArtificial, DW_TAG_subprogram, true,
             {lowPc, highPc, {DW_AT_frame_base, DW_FORM_exprloc}, name, file, line, {DW_AT_external, DW_FORM_flag}, artificial});
      abbrev(Abbrev::SubprogramReturningArtificial, DW_TAG_subprogram, true,
             {lowPc, highPc, {DW_AT_frame_base, DW_FORM_exprloc}, name, file, line, {DW_AT_external, DW_FORM_flag}, artificial, type});
      abbrev(Abbrev::ParameterArtificial, DW_TAG_formal_parameter, false, {name, file, line, type, artificial, location});
      abbrev(Abbrev::ParameterArtificialWithoutLocation, DW_TAG_formal_parameter, false, {name, file, line, type, artificial});
      abbrev(Abbrev::VariableArtificial, DW_TAG_variable, false, {name, file, line, type, artificial, location});
      abbrev(Abbrev::VariableArtificialWithoutLocation, DW_TAG_variable, false, {name, file, line, type, artificial});
      abbrev(Abbrev::MemberArtificial, DW_TAG_member, false, {name, type, memberLocation, accessibility, artificial});
      abbrev(Abbrev::SubprogramLinked, DW_TAG_subprogram, true,
             {lowPc, highPc, {DW_AT_frame_base, DW_FORM_exprloc}, name, {DW_AT_linkage_name, DW_FORM_string}, file, line,
              {DW_AT_external, DW_FORM_flag}});
      out.u8(0);
      return out;
    }();
    return table;
  }

  // The line program's constants (LLVM's): a special opcode advances the line by -5 to 8 and the address by up to 17.
  constexpr int LINE_BASE = -5;
  constexpr int LINE_RANGE = 14;
  constexpr int OPCODE_BASE = 13;

  // A variable's declaration: its storage (an alloca, for most of a debug build's variables; an argument or a capture's
  // field, whose address TPDE keeps in a slot), and the expression from there.
  struct Declared
  {
    const kir::DILocalVariable* variable;
    const kir::DIExpression* expression;
    const kir::Value* address;
  };

  class KirDwarf final : public tpde_kir::DebugWriter
  {
  public:
    KirDwarf(kir::Module& module, const kir::DICompileUnit& unit, std::vector<std::string>* unplaced)
      : module(module), unit(unit), unplaced(unplaced)
    {
      this->directories.push_back(llvm::StringRef());
      this->directoryIndices[llvm::StringRef()] = 0;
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
      written.firstRow = uint32_t(this->rows.size());
      this->rows.push_back({function.start, nullptr}); // (the prologue: at the function's line)
      for (auto [offset, number] : function.rows)
      {
        if (offset < written.start || offset >= written.end)
          continue;
        const auto* location = llvm::cast<kir::DILocation>(this->module.debugNode(number));
        if (this->rows.back().offset == offset)
          this->rows.back().location = location;
        else
          this->rows.push_back({offset, location});
      }
      written.rowEnd = uint32_t(this->rows.size());
      written.firstSlot = uint32_t(this->slots.size());
      for (auto [alloca, offset] : function.slots)
        this->slots.push_back({alloca, offset, false});
      for (auto [address, offset] : function.addresses)
        this->slots.push_back({address, offset, true});
      written.slotEnd = uint32_t(this->slots.size());
    }

    // (COFF's objects get CodeView: KirCodeView.cpp)
    void finish(tpde::coff::AssemblerCoff&, const std::function<uint32_t(const kir::GlobalValue*)>&) override
    {
      llvm::report_fatal_error("KirDwarf: DWARF is written into ELF objects only");
    }

    void finish(tpde::elf::AssemblerElf& assembler, const std::function<uint32_t(const kir::GlobalValue*)>& symbolOf) override
    {
      if (this->functions.empty() && !this->hasGlobals())
        return;
      this->assembler = &assembler;
      tpde::SecRef abbrevSection = createSection(assembler, ".debug_abbrev");
      tpde::SecRef infoSection = createSection(assembler, ".debug_info");
      tpde::SecRef lineSection = createSection(assembler, ".debug_line");
      tpde::SecRef rangesSection = createSection(assembler, ".debug_rnglists");
      tpde::SecRef addressSection = createSection(assembler, ".debug_addr");
      this->abbrevSymbol = assembler.section_symbol(abbrevSection).id();
      uint32_t addressSymbol = assembler.section_symbol(addressSection).id();
      this->lineSymbol = assembler.section_symbol(lineSection).id();
      this->rangesSymbol = assembler.section_symbol(rangesSection).id();
      std::sort(this->functions.begin(), this->functions.end(),
                [](const Function& a, const Function& b) { return a.section != b.section ? a.section < b.section : a.start < b.start; });
      this->fileIndex(this->unit.getFile()); // (file 0: the unit's own)

      // .debug_rnglists: its header, then each list as the DIEs name it.
      this->ranges.u32(0);
      this->ranges.u16(5);
      this->ranges.u8(8);
      this->ranges.u8(0);
      this->ranges.u32(0);

      // .debug_addr: its header, then the addresses a global variable's location names by index (DW_OP_addrx, as LLVM's: gdb
      // takes a variable whose code the linker dropped for one at 0 then, and leaves it out; at a DW_OP_addr of 0 it read the
      // executable's first bytes).
      this->addresses.u32(0);
      this->addresses.u16(5);
      this->addresses.u8(8);
      this->addresses.u8(0);

      // .debug_info: the unit's header and DIE, then its children: the functions, the global variables, the types.
      this->info.u32(0);
      this->info.u16(5);
      this->info.u8(dw::DW_UT_compile);
      this->info.u8(8);
      this->info.sectionOffset(this->abbrevSymbol, 0);
      this->info.uleb(uint8_t(Abbrev::CompileUnit));
      this->info.string(this->unit.getProducer());
      this->info.u16(uint16_t(this->unit.getSourceLanguage()));
      this->info.string(this->unit.getFilename());
      this->info.sectionOffset(this->lineSymbol, 0);
      this->info.u64(0); // (the base of the unit's ranges: theirs are addresses)
      size_t unitRanges = this->info.relocations.size();
      this->info.sectionOffset(this->rangesSymbol, 0);
      this->info.sectionOffset(addressSymbol, this->addresses.size());
      this->voidType = this->info.size(); // (what a declaration without a type names)
      this->info.uleb(uint8_t(Abbrev::UnspecifiedType));
      this->info.string("void");
      for (const Function& function : this->functions)
        this->writeFunction(function);
      for (const kir::GlobalVariable* global : this->module.globals())
        for (const kir::DIGlobalVariableExpression* expression : this->describedOf(*global))
          this->typeNeeded(expression->getVariable()->getType());
      for (const kir::Metadata* retained : this->unit.getRetainedTypes())
        if (const auto* type = llvm::dyn_cast<kir::DIType>(retained))
          this->typeNeeded(type);
      for (const kir::DICompositeType* type : this->unit.getEnumTypes())
        this->typeNeeded(type);
      this->writeQueuedTypes();
      // The global variables after the types, as LLVM writes them: gdb looks a static member's constant up by the name
      // its variable has too, and takes the one it read first. A variable the linker dropped is at address 0, which
      // gdb reads as the executable's first bytes once the program runs.
      this->writeGlobals(symbolOf);
      this->info.u8(0);
      for (auto [at, type] : this->typeFixups)
        this->info.patch32(at, this->typeOffsets.lookup(type));
      this->info.patch32(0, this->info.size() - 4);

      // The unit's ranges: each section's run of functions.
      this->info.relocations[unitRanges].addend = int32_t(this->ranges.size());
      for (size_t i = 0; i < this->functions.size();)
      {
        size_t last = i;
        while (last + 1 < this->functions.size() && this->functions[last + 1].section == this->functions[i].section)
          ++last;
        this->ranges.u8(dw::DW_RLE_start_length);
        this->ranges.address(this->textSymbol(this->functions[i].section), int32_t(this->functions[i].start));
        this->ranges.uleb(this->functions[last].end - this->functions[i].start);
        i = last + 1;
      }
      this->ranges.u8(dw::DW_RLE_end_of_list);
      this->ranges.patch32(0, this->ranges.size() - 4);
      this->addresses.patch32(0, this->addresses.size() - 4);

      Section line = this->lineTable();
      fill(assembler, abbrevSection, abbreviations());
      fill(assembler, infoSection, this->info);
      fill(assembler, lineSection, line);
      fill(assembler, rangesSection, this->ranges);
      fill(assembler, addressSection, this->addresses);
    }

  private:
    struct Row
    {
      uint32_t offset;
      const kir::DILocation* location; // (none: the function's prologue)
    };

    // A place in a function's frame, rbp plus offset: a static alloca's, or one TPDE keeps an address in (holdsAddress).
    struct Slot
    {
      const kir::Value* address;
      int32_t offset;
      bool holdsAddress;
    };

    struct Function
    {
      const kir::Function* function;
      const kir::DISubprogram* subprogram;
      uint32_t section, start, end;
      uint32_t firstRow, rowEnd;
      uint32_t firstSlot, slotEnd;
    };

    // A lexical block of a function: the code its instructions are (and its blocks'), its variables and blocks.
    struct Scope
    {
      std::vector<std::pair<uint32_t, uint32_t>> ranges;
      std::vector<const Declared*> variables;
      std::vector<const kir::DILocalScope*> blocks;
      bool named = false; // (a variable is in it or in a block of its)
    };

    static tpde::SecRef createSection(tpde::elf::AssemblerElf& assembler, const char* name)
    {
      tpde::SecRef section = assembler.create_section(
        tpde::Assembler::TargetInfo::SectionFlags{.type = llvm::ELF::SHT_PROGBITS, .flags = 0, .name = 0, .align = 1, .has_relocs = true});
      assembler.rename_section(section, name);
      return section;
    }

    static void fill(tpde::elf::AssemblerElf& assembler, tpde::SecRef section, const Section& content)
    {
      tpde::DataSection& data = assembler.get_section(section);
      data.data.resize_uninitialized(content.bytes.size());
      std::memcpy(data.data.data(), content.bytes.data(), content.bytes.size());
      for (const Section::Relocation& relocation : content.relocations)
        assembler.reloc_sec(section, tpde::SymRef(relocation.symbol), relocation.type, relocation.offset, relocation.addend);
    }

    bool hasGlobals() const
    {
      for (const kir::GlobalVariable* global : this->module.globals())
        if (!global->isDeclaration() && global->debugExpressionCount)
          return true;
      return false;
    }

    uint32_t textSymbol(uint32_t section)
    {
      auto [entry, added] = this->textSymbols.try_emplace(section, 0);
      if (added)
        entry->second = this->assembler->section_symbol(tpde::SecRef(section)).id();
      return entry->second;
    }

    // The line table's index of a file (DWARF 5: file 0 is the unit's), its directory one of the table's too (directory 0:
    // the unit's, which it names none of).
    uint32_t fileIndex(const kir::DIFile* file)
    {
      if (!file)
        return 0;
      auto [entry, added] = this->fileIndices.try_emplace(file, uint32_t(this->files.size()));
      if (!added)
        return entry->second;
      llvm::StringRef directory = file->getDirectory(), name = file->getFilename();
      if (size_t slash = name.rfind('/'); directory.empty() && slash != llvm::StringRef::npos && slash != 0)
      {
        directory = name.substr(0, slash);
        name = name.substr(slash + 1);
      }
      auto [directoryEntry, directoryAdded] = this->directoryIndices.try_emplace(directory, uint32_t(this->directories.size()));
      if (directoryAdded)
        this->directories.push_back(directory);
      this->files.emplace_back(name, directoryEntry->second);
      return entry->second;
    }

    void typeRef(const kir::DIType* type)
    {
      if (!type)
      {
        this->info.u32(this->voidType);
        return;
      }
      this->typeNeeded(type);
      uint32_t offset = this->typeOffsets.lookup(type);
      if (offset == 0)
        this->typeFixups.emplace_back(this->info.size(), type);
      this->info.u32(offset);
    }

    void typeNeeded(const kir::DIType* type)
    {
      if (this->typeOffsets.try_emplace(type, 0).second)
        this->typeQueue.push_back(type);
    }

    // A DIE that may have children: its code's place, then after its attributes, where they start.
    uint32_t open(Abbrev code)
    {
      uint32_t at = this->info.size();
      this->info.uleb(uint8_t(code));
      return at;
    }

    void close(uint32_t die, uint32_t children)
    {
      if (this->info.size() == children)
        this->info.bytes[die] += CHILDLESS;
      else
        this->info.u8(0);
    }

    void writeFunction(const Function& function)
    {
      const kir::DISubprogram& subprogram = *function.subprogram;
      llvm::ArrayRef<kir::DIType*> signature = subprogram.getType() ? subprogram.getType()->getTypeArray() : llvm::ArrayRef<kir::DIType*>();
      const kir::DIType* returned = signature.size() > 0 ? signature[0] : nullptr;
      bool artificial = subprogram.isArtificial();
      // (a linkage name: a kept instance's subprogram has one, the name it shows, which gdb then takes as it is, where it
      // appended the kept instance's parameter types to the name; such a subprogram has no type and is not artificial)
      bool linked = !subprogram.getLinkageName().empty() && !returned && !artificial;
      uint32_t die = this->open(linked     ? Abbrev::SubprogramLinked
                                : returned ? (artificial ? Abbrev::SubprogramReturningArtificial : Abbrev::SubprogramReturning)
                                           : (artificial ? Abbrev::SubprogramArtificial : Abbrev::Subprogram));
      this->info.address(this->textSymbol(function.section), int32_t(function.start));
      this->info.u32(function.end - function.start);
      this->info.uleb(1);
      this->info.u8(dw::DW_OP_reg6); // (rbp: TPDE's frames have it, and its allocas are at offsets from it)
      this->info.string(subprogram.getName());
      if (linked)
        this->info.string(subprogram.getLinkageName());
      this->info.uleb(this->fileIndex(subprogram.getFile()));
      this->info.uleb(subprogram.getLine());
      this->info.u8(!subprogram.isLocalToUnit());
      if (returned)
        this->typeRef(returned);
      uint32_t children = this->info.size();

      // Its variables, each in the innermost block that has code (LLVM's back end leaves a block without code out too).
      std::vector<Declared> declared;
      for (unsigned i = 0; i < function.function->debugRecordCount; ++i)
      {
        const kir::DebugRecord& record = function.function->debugRecords[i];
        if (record.kind == kir::DebugRecord::Declare)
          declared.push_back({llvm::cast<kir::DILocalVariable>(this->module.debugNode(record.variable)),
                              this->module.debugExpression(record.expression), record.location});
      }
      llvm::SmallDenseMap<const kir::DILocalScope*, Scope, 16> scopes;
      for (uint32_t i = function.firstRow; i < function.rowEnd; ++i)
      {
        const kir::DILocation* location = this->rows[i].location;
        if (!location)
          continue;
        while (const kir::DILocation* inlinedAt = location->getInlinedAt())
          location = inlinedAt;
        uint32_t from = this->rows[i].offset, to = i + 1 < function.rowEnd ? this->rows[i + 1].offset : function.end;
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
        if (variable.variable->getArg())
        {
          parameters.push_back(&variable);
          continue;
        }
        const kir::DILocalScope* scope = placed(variable.variable->getScope()->getNonLexicalBlockFileScope());
        if (!scope)
          locals.push_back(&variable);
        else
          scopes.find(scope)->second.variables.push_back(&variable);
      }
      std::stable_sort(parameters.begin(), parameters.end(),
                       [](const Declared* a, const Declared* b) { return a->variable->getArg() < b->variable->getArg(); });
      auto parentOf = [&](const kir::DILocalScope* scope)
      {
        return placed(llvm::cast<kir::DILexicalBlockBase>(scope)->getScope()->getNonLexicalBlockFileScope());
      };
      std::vector<const kir::DILocalScope*> outermost;
      for (auto& [scope, content] : scopes)
        if (const kir::DILocalScope* parent = parentOf(scope))
          scopes.find(parent)->second.blocks.push_back(scope);
        else
          outermost.push_back(scope);
      for (auto& [scope, content] : scopes)
        if (!content.variables.empty())
          for (const kir::DILocalScope* named = scope; named; named = parentOf(named))
          {
            Scope& marked = scopes.find(named)->second;
            if (marked.named)
              break;
            marked.named = true;
          }

      for (const Declared* parameter : parameters)
        this->writeVariable(*parameter, function, true);
      for (const Declared* local : locals)
        this->writeVariable(*local, function, false);
      this->writeBlocks(outermost, scopes, function);
      this->close(die, children);
    }

    void writeBlocks(std::vector<const kir::DILocalScope*>& blocks, llvm::SmallDenseMap<const kir::DILocalScope*, Scope, 16>& scopes,
                     const Function& function)
    {
      auto first = [&](const kir::DILocalScope* block) { return scopes.find(block)->second.ranges[0].first; };
      std::sort(blocks.begin(), blocks.end(), [&](const kir::DILocalScope* a, const kir::DILocalScope* b) { return first(a) < first(b); });
      for (const kir::DILocalScope* block : blocks)
      {
        Scope& scope = scopes.find(block)->second;
        if (!scope.named)
          continue;
        uint32_t die = this->info.size();
        if (scope.ranges.size() == 1)
        {
          this->info.uleb(uint8_t(Abbrev::Block));
          this->info.address(this->textSymbol(function.section), int32_t(scope.ranges[0].first));
          this->info.u32(scope.ranges[0].second - scope.ranges[0].first);
        }
        else
        {
          this->info.uleb(uint8_t(Abbrev::BlockInRanges));
          this->info.sectionOffset(this->rangesSymbol, this->ranges.size());
          for (auto [from, to] : scope.ranges)
          {
            this->ranges.u8(dw::DW_RLE_start_length);
            this->ranges.address(this->textSymbol(function.section), int32_t(from));
            this->ranges.uleb(to - from);
          }
          this->ranges.u8(dw::DW_RLE_end_of_list);
        }
        uint32_t children = this->info.size();
        for (const Declared* variable : scope.variables)
          this->writeVariable(*variable, function, false);
        this->writeBlocks(scope.blocks, scopes, function);
        this->close(die, children);
      }
    }

    // A variable's location: where its alloca is in the frame (rbp's offset), or the slot its address is kept in (an
    // argument's, a capture's field's: read through it), and the operations of its expression.
    bool locationOf(const Declared& variable, const Function& function, Section& expression)
    {
      if (!variable.address)
        return false;
      const Slot* slot = nullptr;
      for (uint32_t i = function.firstSlot; i < function.slotEnd; ++i)
        if (this->slots[i].address == variable.address)
        {
          slot = &this->slots[i];
          break;
        }
      if (!slot || slot->offset == 0)
        return false;
      expression.u8(dw::DW_OP_fbreg);
      expression.sleb(slot->offset);
      if (slot->holdsAddress)
        expression.u8(dw::DW_OP_deref);
      return appendExpression(variable.expression, expression);
    }

    static bool appendExpression(const kir::DIExpression* source, Section& expression)
    {
      if (!source)
        return true;
      for (const kir::DIExpression::ExprOperand& operation : source->expr_ops())
        switch (operation.getOp())
        {
          case dw::DW_OP_deref:
          case dw::DW_OP_plus:
          case dw::DW_OP_minus:
            expression.u8(uint8_t(operation.getOp()));
            break;
          case dw::DW_OP_plus_uconst:
          case dw::DW_OP_constu:
            expression.u8(uint8_t(operation.getOp()));
            expression.uleb(operation.getArg(0));
            break;
          default:
            return false;
        }
      return true;
    }

    void writeVariable(const Declared& declared, const Function& function, bool parameter)
    {
      const kir::DILocalVariable& variable = *declared.variable;
      Section expression;
      bool located = this->locationOf(declared, function, expression);
      static constexpr Abbrev codes[2][2][2] = { // [parameter][artificial][located]
        {{Abbrev::VariableWithoutLocation, Abbrev::Variable}, {Abbrev::VariableArtificialWithoutLocation, Abbrev::VariableArtificial}},
        {{Abbrev::ParameterWithoutLocation, Abbrev::Parameter}, {Abbrev::ParameterArtificialWithoutLocation, Abbrev::ParameterArtificial}}};
      this->info.uleb(uint8_t(codes[parameter][variable.isArtificial()][located]));
      this->info.string(variable.getName());
      this->info.uleb(this->fileIndex(variable.getFile()));
      this->info.uleb(variable.getLine());
      this->typeRef(variable.getType());
      if (!located)
      {
        if (this->unplaced)
          this->unplaced->push_back("`" + variable.getName().str() + "` of `" + function.subprogram->getName().str() + "`");
        return;
      }
      this->info.uleb(expression.size());
      this->info.append(expression);
    }

    void writeQueuedTypes()
    {
      while (!this->typeQueue.empty())
      {
        const kir::DIType* type = this->typeQueue.back();
        this->typeQueue.pop_back();
        this->writeType(type);
      }
    }

    llvm::SmallVector<kir::DIGlobalVariableExpression*, 1> describedOf(const kir::GlobalVariable& global)
    {
      llvm::SmallVector<kir::DIGlobalVariableExpression*, 1> described;
      if (!global.isDeclaration())
        for (unsigned i = 0; i < global.debugExpressionCount; ++i)
          if (auto* expression = llvm::dyn_cast_or_null<kir::DIGlobalVariableExpression>(this->module.debugNode(global.debugExpressions[i])))
            described.push_back(expression);
      return described;
    }

    void writeGlobals(const std::function<uint32_t(const kir::GlobalValue*)>& symbolOf)
    {
      for (const kir::GlobalVariable* globalOf : this->module.globals())
      {
        const kir::GlobalVariable& global = *globalOf;
        llvm::SmallVector<kir::DIGlobalVariableExpression*, 1> described = this->describedOf(global);
        uint32_t symbol = described.empty() ? 0 : symbolOf(&global);
        if (!symbol)
          continue;
        for (const kir::DIGlobalVariableExpression* expression : described)
        {
          const kir::DIGlobalVariable& variable = *expression->getVariable();
          Section location;
          if (global.isThreadLocal())
          {
            location.u8(dw::DW_OP_const8u);
            location.address(symbol, 0, llvm::ELF::R_X86_64_DTPOFF64);
            location.u8(dw::DW_OP_GNU_push_tls_address);
          }
          else
          {
            location.u8(dw::DW_OP_addrx);
            location.uleb((this->addresses.size() - 8) / 8);
            this->addresses.address(symbol, 0);
          }
          if (!appendExpression(expression->getExpression(), location))
            continue;
          this->info.uleb(uint8_t(Abbrev::GlobalVariable));
          this->info.string(variable.getName());
          this->typeRef(variable.getType());
          this->info.u8(!variable.isLocalToUnit());
          this->info.uleb(this->fileIndex(variable.getFile()));
          this->info.uleb(variable.getLine());
          this->info.uleb(location.size());
          this->info.append(location);
        }
      }
    }

    static uint8_t accessOf(kir::DINode::DIFlags flags, uint16_t parentTag)
    {
      switch (flags & kir::DINode::FlagAccessibility)
      {
        case kir::DINode::FlagPrivate:
          return dw::DW_ACCESS_private;
        case kir::DINode::FlagProtected:
          return dw::DW_ACCESS_protected;
        case kir::DINode::FlagPublic:
          return dw::DW_ACCESS_public;
        default:
          return parentTag == dw::DW_TAG_class_type ? dw::DW_ACCESS_private : dw::DW_ACCESS_public;
      }
    }

    void writeType(const kir::DIType* type)
    {
      this->typeOffsets[type] = this->info.size();
      if (const auto* basic = llvm::dyn_cast<kir::DIBasicType>(type))
      {
        if (basic->getTag() == dw::DW_TAG_unspecified_type)
        {
          this->info.uleb(uint8_t(Abbrev::UnspecifiedType));
          this->info.string(basic->getName());
          return;
        }
        this->info.uleb(uint8_t(Abbrev::BaseType));
        this->info.string(basic->getName());
        this->info.u8(uint8_t(basic->getEncoding()));
        this->info.uleb(basic->getSizeInBits() / 8);
        return;
      }
      if (const auto* derived = llvm::dyn_cast<kir::DIDerivedType>(type))
        return this->writeDerived(*derived);
      if (const auto* composite = llvm::dyn_cast<kir::DICompositeType>(type))
        return this->writeComposite(*composite);
      if (const auto* subroutine = llvm::dyn_cast<kir::DISubroutineType>(type))
        return this->writeSubroutine(*subroutine);
      this->info.uleb(uint8_t(Abbrev::UnspecifiedType)); // (a kind kpp writes none of: its name alone)
      this->info.string(type->getName());
    }

    void writeDerived(const kir::DIDerivedType& type)
    {
      const kir::DIType* base = type.getBaseType();
      auto typed = [&](Abbrev withBase, Abbrev withoutBase)
      {
        this->info.uleb(uint8_t(base ? withBase : withoutBase));
        if (base)
          this->typeRef(base);
      };
      switch (type.getTag())
      {
        case dw::DW_TAG_pointer_type:
          return typed(Abbrev::PointerType, Abbrev::PointerToVoid);
        case dw::DW_TAG_reference_type:
          this->info.uleb(uint8_t(Abbrev::ReferenceType));
          return this->typeRef(base);
        case dw::DW_TAG_rvalue_reference_type:
          this->info.uleb(uint8_t(Abbrev::RValueReferenceType));
          return this->typeRef(base);
        case dw::DW_TAG_const_type:
          return typed(Abbrev::ConstType, Abbrev::ConstVoid);
        case dw::DW_TAG_volatile_type:
          return typed(Abbrev::VolatileType, Abbrev::VolatileVoid);
        case dw::DW_TAG_restrict_type:
          this->info.uleb(uint8_t(Abbrev::RestrictType));
          return this->typeRef(base);
        case dw::DW_TAG_atomic_type:
          this->info.uleb(uint8_t(Abbrev::AtomicType));
          return this->typeRef(base);
        case dw::DW_TAG_typedef:
          this->info.uleb(uint8_t(base ? Abbrev::Typedef : Abbrev::TypedefOfVoid));
          this->info.string(type.getName());
          if (base)
            this->typeRef(base);
          return;
        case dw::DW_TAG_ptr_to_member_type:
          this->info.uleb(uint8_t(Abbrev::PointerToMember));
          this->typeRef(base);
          return this->typeRef(type.getClassType());
        default:
          this->info.uleb(uint8_t(Abbrev::UnspecifiedType));
          this->info.string(type.getName());
      }
    }

    void writeComposite(const kir::DICompositeType& type)
    {
      uint16_t tag = type.getTag();
      llvm::StringRef name = type.getName();
      switch (tag)
      {
        case dw::DW_TAG_array_type:
        {
          uint32_t die = this->open(Abbrev::ArrayType);
          this->typeRef(type.getBaseType());
          uint32_t children = this->info.size();
          for (const kir::DINode* element : type.getElements())
            if (const auto* subrange = llvm::dyn_cast<kir::DISubrange>(element))
            {
              std::optional<int64_t> count = subrange->getCountValue();
              if (count && *count >= 0)
              {
                this->info.uleb(uint8_t(Abbrev::Subrange));
                this->info.uleb(uint64_t(*count));
              }
              else
                this->info.uleb(uint8_t(Abbrev::SubrangeUnbounded));
            }
          this->close(die, children);
          return;
        }
        case dw::DW_TAG_enumeration_type:
        {
          if (type.isForwardDecl())
          {
            this->info.uleb(uint8_t(Abbrev::EnumerationDeclaration));
            this->info.string(name);
            return;
          }
          uint32_t die = this->info.size();
          if (!type.getBaseType())
          {
            this->info.uleb(uint8_t(Abbrev::EnumerationUntyped));
            this->info.string(name);
            this->info.uleb(type.getSizeInBits() / 8);
            this->info.u8((type.getFlags() & kir::DINode::FlagEnumClass) != 0);
          }
          else if (name.empty())
          {
            this->info.uleb(uint8_t(Abbrev::EnumerationAnonymous));
            this->typeRef(type.getBaseType());
            this->info.uleb(type.getSizeInBits() / 8);
          }
          else
          {
            this->info.uleb(uint8_t(Abbrev::EnumerationType));
            this->info.string(name);
            this->typeRef(type.getBaseType());
            this->info.uleb(type.getSizeInBits() / 8);
            this->info.u8((type.getFlags() & kir::DINode::FlagEnumClass) != 0);
          }
          uint32_t children = this->info.size();
          for (const kir::DINode* element : type.getElements())
            if (const auto* enumerator = llvm::dyn_cast<kir::DIEnumerator>(element))
            {
              const llvm::APInt& value = enumerator->getValue();
              this->info.uleb(uint8_t(enumerator->isUnsigned() ? Abbrev::EnumeratorUnsigned : Abbrev::EnumeratorSigned));
              this->info.string(enumerator->getName());
              if (enumerator->isUnsigned())
                this->info.uleb(value.getLimitedValue());
              else
                this->info.sleb(value.sextOrTrunc(64).getSExtValue());
            }
          this->close(die, children);
          return;
        }
        case dw::DW_TAG_structure_type:
        case dw::DW_TAG_class_type:
        case dw::DW_TAG_union_type:
          break;
        default:
          this->info.uleb(uint8_t(Abbrev::UnspecifiedType));
          this->info.string(name);
          return;
      }
      Abbrev named = tag == dw::DW_TAG_class_type ? Abbrev::ClassType : tag == dw::DW_TAG_union_type ? Abbrev::UnionType : Abbrev::StructureType;
      if (type.isForwardDecl())
      {
        this->info.uleb(uint8_t(named) + 2); // (its declaration: the abbreviation two after)
        this->info.string(name);
        return;
      }
      uint32_t die = this->info.size();
      if (name.empty())
        this->info.uleb(uint8_t(named) + 1); // (anonymous: the one after)
      else
      {
        this->info.uleb(uint8_t(named));
        this->info.string(name);
      }
      this->info.uleb(type.getSizeInBits() / 8);
      uint32_t children = this->info.size();
      for (const kir::DINode* element : type.getElements())
      {
        const auto* member = llvm::dyn_cast<kir::DIDerivedType>(element);
        if (!member) // (a method's declaration: kpp writes none)
          continue;
        uint8_t access = accessOf(member->getFlags(), tag);
        if (member->getTag() == dw::DW_TAG_inheritance)
        {
          this->info.uleb(uint8_t(Abbrev::Inheritance));
          this->typeRef(member->getBaseType());
          this->info.uleb(member->getOffsetInBits() / 8);
          this->info.u8(access);
          continue;
        }
        if (member->getTag() != dw::DW_TAG_member && member->getTag() != dw::DW_TAG_variable)
          continue;
        if (member->isStaticMember())
        {
          std::optional<int64_t> constant = member->getConstantValue();
          this->info.uleb(uint8_t(constant ? Abbrev::StaticMemberConstant : Abbrev::StaticMember));
          this->info.string(member->getName());
          this->typeRef(member->getBaseType());
          this->info.u8(access);
          if (constant)
            this->info.sleb(*constant);
        }
        else if (member->isBitField())
        {
          this->info.uleb(uint8_t(Abbrev::MemberBitField));
          this->info.string(member->getName());
          this->typeRef(member->getBaseType());
          this->info.uleb(member->getOffsetInBits());
          this->info.uleb(member->getSizeInBits());
          this->info.u8(access);
        }
        else if (member->getName().empty())
        {
          this->info.uleb(uint8_t(Abbrev::MemberAnonymous));
          this->typeRef(member->getBaseType());
          this->info.uleb(member->getOffsetInBits() / 8);
          this->info.u8(access);
        }
        else
        {
          this->info.uleb(uint8_t(member->isArtificial() ? Abbrev::MemberArtificial : Abbrev::Member));
          this->info.string(member->getName());
          this->typeRef(member->getBaseType());
          this->info.uleb(member->getOffsetInBits() / 8);
          this->info.u8(access);
        }
      }
      this->close(die, children);
    }

    void writeSubroutine(const kir::DISubroutineType& type)
    {
      llvm::ArrayRef<kir::DIType*> types = type.getTypeArray();
      const kir::DIType* returned = types.size() > 0 ? types[0] : nullptr;
      uint32_t die = this->open(returned ? Abbrev::SubroutineType : Abbrev::SubroutineReturningVoid);
      if (returned)
        this->typeRef(returned);
      uint32_t children = this->info.size();
      for (size_t i = 1; i < types.size(); ++i)
        if (const kir::DIType* parameter = types[i])
        {
          this->info.uleb(uint8_t(Abbrev::ParameterType));
          this->typeRef(parameter);
        }
        else
          this->info.uleb(uint8_t(Abbrev::UnspecifiedParameters)); // (a null last: `...`)
      this->close(die, children);
    }

    // .debug_line: its header (the directories and files .debug_info named too), then a sequence for each section's
    // functions, a row where the line or file changes.
    Section lineTable()
    {
      Section program;
      for (size_t i = 0; i < this->functions.size();)
      {
        size_t last = i;
        while (last + 1 < this->functions.size() && this->functions[last + 1].section == this->functions[i].section)
          ++last;
        uint32_t address = this->functions[i].start, file = 1, line = 1;
        program.u8(0);
        program.uleb(9);
        program.u8(dw::DW_LNE_set_address);
        program.address(this->textSymbol(this->functions[i].section), int32_t(address));
        bool any = false;
        for (size_t f = i; f <= last; ++f)
        {
          const Function& function = this->functions[f];
          for (uint32_t r = function.firstRow; r < function.rowEnd; ++r)
          {
            const kir::DILocation* location = this->rows[r].location;
            uint32_t rowFile = this->fileIndex(location ? location->getFile() : function.subprogram->getFile());
            uint32_t rowLine = location ? location->getLine() : function.subprogram->getLine();
            if (any && rowFile == file && rowLine == line)
              continue;
            any = true;
            if (rowFile != file)
            {
              program.u8(dw::DW_LNS_set_file);
              program.uleb(rowFile);
              file = rowFile;
            }
            int64_t lineDelta = int64_t(rowLine) - int64_t(line);
            uint64_t addressDelta = this->rows[r].offset - address;
            if (lineDelta < LINE_BASE || lineDelta >= LINE_BASE + LINE_RANGE)
            {
              program.u8(dw::DW_LNS_advance_line);
              program.sleb(lineDelta);
              lineDelta = 0;
            }
            uint64_t opcode = uint64_t(lineDelta - LINE_BASE) + LINE_RANGE * addressDelta + OPCODE_BASE;
            if (opcode > 255)
            {
              constexpr uint64_t constAddPc = (255 - OPCODE_BASE) / LINE_RANGE;
              if (addressDelta >= constAddPc && uint64_t(lineDelta - LINE_BASE) + LINE_RANGE * (addressDelta - constAddPc) + OPCODE_BASE <= 255)
              {
                program.u8(dw::DW_LNS_const_add_pc);
                addressDelta -= constAddPc;
              }
              else
              {
                program.u8(dw::DW_LNS_advance_pc);
                program.uleb(addressDelta);
                addressDelta = 0;
              }
              opcode = uint64_t(lineDelta - LINE_BASE) + LINE_RANGE * addressDelta + OPCODE_BASE;
            }
            program.u8(uint8_t(opcode));
            line = rowLine;
            address = this->rows[r].offset;
          }
        }
        uint32_t end = this->functions[last].end;
        if (end > address)
        {
          program.u8(dw::DW_LNS_advance_pc);
          program.uleb(end - address);
        }
        program.u8(0);
        program.uleb(1);
        program.u8(dw::DW_LNE_end_sequence);
        i = last + 1;
      }

      Section line;
      line.u32(0);
      line.u16(5);
      line.u8(8);
      line.u8(0);
      uint32_t headerLength = line.size();
      line.u32(0);
      line.u8(1); // (minimum instruction length)
      line.u8(1); // (operations per instruction)
      line.u8(1); // (a row is a statement)
      line.u8(uint8_t(int8_t(LINE_BASE)));
      line.u8(LINE_RANGE);
      line.u8(OPCODE_BASE);
      for (uint8_t operands : {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1})
        line.u8(operands);
      line.u8(1);
      line.uleb(dw::DW_LNCT_path);
      line.uleb(dw::DW_FORM_string);
      line.uleb(this->directories.size());
      for (llvm::StringRef directory : this->directories)
        line.string(directory);
      line.u8(2);
      line.uleb(dw::DW_LNCT_path);
      line.uleb(dw::DW_FORM_string);
      line.uleb(dw::DW_LNCT_directory_index);
      line.uleb(dw::DW_FORM_udata);
      line.uleb(this->files.size());
      for (auto [name, directory] : this->files)
      {
        line.string(name);
        line.uleb(directory);
      }
      line.patch32(headerLength, line.size() - headerLength - 4);
      line.append(program);
      line.patch32(0, line.size() - 4);
      return line;
    }

    kir::Module& module;
    const kir::DICompileUnit& unit;
    std::vector<std::string>* unplaced;
    tpde::elf::AssemblerElf* assembler = nullptr;
    std::vector<Function> functions;
    std::vector<Row> rows;
    std::vector<Slot> slots;
    Section info, ranges, addresses;
    uint32_t abbrevSymbol = 0, lineSymbol = 0, rangesSymbol = 0, voidType = 0;
    llvm::DenseMap<uint32_t, uint32_t> textSymbols;
    llvm::DenseMap<const kir::DIType*, uint32_t> typeOffsets; // (0: wanted, not written yet)
    std::vector<const kir::DIType*> typeQueue;
    std::vector<std::pair<uint32_t, const kir::DIType*>> typeFixups;
    llvm::DenseMap<const kir::DIFile*, uint32_t> fileIndices;
    llvm::StringMap<uint32_t> directoryIndices;
    std::vector<llvm::StringRef> directories;
    std::vector<std::pair<llvm::StringRef, uint32_t>> files;
  };
}

std::unique_ptr<tpde_kir::DebugWriter> kirDebugWriter(kir::Module& module, std::vector<std::string>* unplaced)
{
  const std::vector<uint32_t>* units = module.getNamedMetadata("llvm.dbg.cu");
  if (!units || units->empty())
    return nullptr;
  const auto* unit = llvm::dyn_cast_or_null<kir::DICompileUnit>(module.debugNode((*units)[0]));
  if (!unit || unit->getEmissionKind() == kir::DICompileUnit::NoDebug)
    return nullptr;
  return std::make_unique<KirDwarf>(module, *unit, unplaced);
}
