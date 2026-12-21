// kir's debug information (KirDebug.hpp): a module's metadata nodes made from their texts when first asked.
#include "Kir/KirDebug.hpp"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/BinaryFormat/Dwarf.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace kir
{
  namespace
  {
    constexpr uint32_t UNKNOWN = ~0u, MAKING = ~0u - 1, NONE = ~0u;
  }

  struct Module::DebugNodes
  {
    // By number: the node's canonical number, UNKNOWN before it is asked, MAKING while the nodes it names are.
    std::vector<uint32_t> canonical;
    // The nodes alike, by their key (a node's text, the numbers of the nodes it names canonical): the first numbered one,
    // and the node made where one was written in place first (`file: !DIFile(...)`), before any numbered one was asked.
    struct Alike
    {
      uint32_t first = NONE;
      Metadata* node = nullptr;
    };
    llvm::DenseMap<llvm::StringRef, Alike> alike; // (the keys in the module's arena)
    std::vector<Metadata*> nodes;                 // by canonical number
    std::unordered_map<std::string_view, DIExpression*> expressions; // inline expressions, by their text

    // The key's entry: valid until the next one is added.
    Alike& alikeOf(Module& module, llvm::StringRef key)
    {
      auto found = alike.find(key);
      if (found != alike.end())
        return found->second;
      char* stored = static_cast<char*>(module.arena.allocate(key.size(), 1));
      std::memcpy(stored, key.data(), key.size());
      return alike[llvm::StringRef(stored, key.size())];
    }
  };

  void Module::release(DebugNodes* nodes) { delete nodes; }

  namespace
  {

    using Names = std::unordered_map<std::string_view, unsigned>;

    const Names& tags()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DW_TAG(ID, NAME, VERSION, VENDOR, KIND) table.emplace("DW_TAG_" #NAME, ID);
#include "llvm/BinaryFormat/Dwarf.def"
        return table;
      }();
      return names;
    }

    const Names& encodings()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DW_ATE(ID, NAME, VERSION, VENDOR) table.emplace("DW_ATE_" #NAME, ID);
#include "llvm/BinaryFormat/Dwarf.def"
        return table;
      }();
      return names;
    }

    const Names& languages()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DW_LANG(ID, NAME, LOWER_BOUND, VERSION, VENDOR) table.emplace("DW_LANG_" #NAME, ID);
#include "llvm/BinaryFormat/Dwarf.def"
        return table;
      }();
      return names;
    }

    const Names& callingConventions()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DW_CC(ID, NAME) table.emplace("DW_CC_" #NAME, ID);
#include "llvm/BinaryFormat/Dwarf.def"
        return table;
      }();
      return names;
    }

    const Names& operations()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DW_OP(ID, NAME, OPERANDS, ARITY, VERSION, VENDOR) table.emplace("DW_OP_" #NAME, ID);
#include "llvm/BinaryFormat/Dwarf.def"
        table.emplace("DW_OP_LLVM_fragment", llvm::dwarf::DW_OP_LLVM_fragment);
        table.emplace("DW_OP_LLVM_convert", llvm::dwarf::DW_OP_LLVM_convert);
        table.emplace("DW_OP_LLVM_tag_offset", llvm::dwarf::DW_OP_LLVM_tag_offset);
        table.emplace("DW_OP_LLVM_entry_value", llvm::dwarf::DW_OP_LLVM_entry_value);
        table.emplace("DW_OP_LLVM_implicit_pointer", llvm::dwarf::DW_OP_LLVM_implicit_pointer);
        table.emplace("DW_OP_LLVM_arg", llvm::dwarf::DW_OP_LLVM_arg);
        return table;
      }();
      return names;
    }

    const Names& flags()
    {
      static const Names names = []
      {
        Names table;
#define HANDLE_DI_FLAG(ID, NAME) table.emplace("DIFlag" #NAME, ID);
#include "llvm/IR/DebugInfoFlags.def"
#define HANDLE_DISP_FLAG(ID, NAME) table.emplace("DISPFlag" #NAME, ID);
#include "llvm/IR/DebugInfoFlags.def"
        return table;
      }();
      return names;
    }

    std::string_view trimmed(std::string_view text)
    {
      while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
        text.remove_suffix(1);
      return text;
    }

    // Where the value starting at `at` ends: the next comma or closing bracket outside a string and brackets.
    size_t valueEnd(std::string_view text, size_t at)
    {
      int depth = 0;
      for (; at < text.size(); ++at)
        switch (char c = text[at])
        {
          case '"':
            at = text.find('"', at + 1);
            if (at == std::string_view::npos)
              return text.size();
            continue;
          case '(':
          case '{':
            ++depth;
            continue;
          case ')':
          case '}':
            if (depth == 0)
              return at;
            --depth;
            continue;
          case ',':
            if (depth == 0)
              return at;
            continue;
          default:
            (void)c;
        }
      return at;
    }

    // A node's text: `distinct`, its kind (`DIDerivedType`; empty for a tuple) and what its brackets hold.
    struct Text
    {
      bool distinct = false;
      std::string_view kind;
      std::string_view body;
    };

    Text split(std::string_view text)
    {
      Text split;
      if (text.starts_with("distinct "))
      {
        split.distinct = true;
        text.remove_prefix(9);
      }
      if (!text.starts_with("!"))
        return split;
      size_t open = text.find_first_of("({");
      if (open == std::string_view::npos)
        return split;
      split.kind = text.substr(1, open - 1);
      size_t close = text.find_last_of(")}");
      split.body = close != std::string_view::npos && close > open ? text.substr(open + 1, close - open - 1) : std::string_view();
      return split;
    }

    // Each `key: value` of a node's body, in order.
    template<typename Each>
    void forEachField(std::string_view body, Each each)
    {
      size_t at = 0;
      while (at < body.size())
      {
        while (at < body.size() && (body[at] == ' ' || body[at] == ','))
          ++at;
        size_t colon = body.find(':', at);
        if (colon == std::string_view::npos)
          return;
        std::string_view key = trimmed(body.substr(at, colon - at));
        size_t end = valueEnd(body, colon + 1);
        each(key, trimmed(body.substr(colon + 1, end - colon - 1)));
        at = end + 1;
      }
    }

    // Each element of a tuple's body or an expression's.
    template<typename Each>
    void forEachElement(std::string_view body, Each each)
    {
      size_t at = 0;
      while (at < body.size())
      {
        size_t end = valueEnd(body, at);
        std::string_view element = trimmed(body.substr(at, end - at));
        if (!element.empty())
          each(element);
        at = end + 1;
      }
    }

    uint64_t number(std::string_view value)
    {
      bool negative = value.starts_with("-");
      if (negative)
        value.remove_prefix(1);
      uint64_t result = 0;
      for (char c : value)
      {
        if (c < '0' || c > '9')
          break;
        result = result * 10 + uint64_t(c - '0');
      }
      return negative ? uint64_t(-int64_t(result)) : result;
    }

    // A reference's number (`!12`, or with pieces a placeholder: Module::referenceAt), NONE for `null` or anything else.
    uint32_t reference(const Module& module, std::string_view value, uint32_t base)
    {
      Module::Reference found = module.referenceAt(value.data(), value.data() + value.size(), base);
      return found.kind == Module::Reference::Number ? found.number : NONE;
    }

    unsigned named(std::string_view value, const Names& names)
    {
      if (!value.empty() && value[0] >= '0' && value[0] <= '9')
        return unsigned(number(value));
      auto found = names.find(value);
      return found == names.end() ? ~0u : found->second;
    }

    uint32_t flagsOf(std::string_view value)
    {
      uint32_t result = 0;
      size_t at = 0;
      while (at <= value.size())
      {
        size_t bar = value.find('|', at);
        if (bar == std::string_view::npos)
          bar = value.size();
        std::string_view flag = trimmed(value.substr(at, bar - at));
        if (!flag.empty())
          result |= uint32_t(named(flag, flags()));
        at = bar + 1;
      }
      return result;
    }
  }

  namespace
  {
    using Key = llvm::SmallString<128>;

    void appendNumber(Key& key, uint32_t value)
    {
      char digits[10];
      int count = 0;
      do
        digits[count++] = char('0' + value % 10);
      while ((value /= 10) != 0);
      while (count > 0)
        key.push_back(digits[--count]);
    }

    // A node's key: its text, the numbers of the nodes it names canonical (and their padding left out), base the one its
    // own ids are numbered from (Module::referenceAt): a placeholder of a node none was made of is `null` and its padding,
    // as the module's text has it.
    void keyOf(Module& module, std::string_view text, uint32_t base, Key& key)
    {
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (c == '"')
        {
          size_t close = text.find('"', i + 1);
          close = close == std::string_view::npos ? text.size() : close + 1;
          key.append(text.data() + i, text.data() + close);
          i = close;
          continue;
        }
        if (c == '!')
          if (Module::Reference found = module.referenceAt(text.data() + i, text.data() + text.size(), base); found.kind != Module::Reference::None)
          {
            i += found.length;
            if (found.kind == Module::Reference::Null)
            {
              key.append("null              ");
              continue;
            }
            while (i < text.size() && text[i] == ' ') // (a reference's padding)
              ++i;
            key.push_back('!');
            appendNumber(key, module.canonical(found.number));
            continue;
          }
        key.push_back(c);
        ++i;
      }
    }
  }

  uint32_t Module::canonical(uint32_t number)
  {
    if (number >= metadata.size() || !metadata[number].at)
      return number;
    if (!debugNodes)
      debugNodes = new DebugNodes;
    DebugNodes& d = *debugNodes;
    if (d.canonical.size() < metadata.size())
      d.canonical.resize(metadata.size(), UNKNOWN);
    uint32_t known = d.canonical[number];
    if (known == MAKING)
      return number; // (a cycle of nodes that are not distinct: each is its own, as LLVM's uniquing leaves such cycles)
    if (known != UNKNOWN)
      return known;
    std::string_view text = node(number);
    // (a location and a local variable are their own: the most numerous nodes, compared by their fields where it
    // matters, sameLocation and sameVariable)
    if (text.starts_with("distinct ") || text.starts_with("!DILocation(") || text.starts_with("!DILocalVariable("))
      return d.canonical[number] = number;
    d.canonical[number] = MAKING;
    Key key;
    keyOf(*this, text, metadata[number].base, key);
    DebugNodes::Alike& alike = d.alikeOf(*this, key.str());
    if (alike.first == NONE)
    {
      alike.first = number;
      if (alike.node)
      {
        if (d.nodes.size() < metadata.size())
          d.nodes.resize(metadata.size(), nullptr);
        d.nodes[number] = alike.node;
      }
    }
    return d.canonical[number] = alike.first;
  }

  namespace
  {
    // Makes a module's nodes from their texts.
    struct Maker
    {
      Module& module;
      uint32_t base = 0; // (the one the text's own ids are numbered from: Module::referenceAt)

      // A string's value: its escapes (`\22`, `\\`) undone, as LLVM's parser undoes them.
      llvm::StringRef string(std::string_view value)
      {
        if (value.size() < 2 || value.front() != '"')
          return {};
        value = value.substr(1, value.size() - 2);
        if (value.find('\\') == std::string_view::npos)
          return llvm::StringRef(value.data(), value.size());
        char* out = static_cast<char*>(module.arena.allocate(value.size(), 1));
        size_t length = 0;
        auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        for (size_t i = 0; i < value.size();)
        {
          if (value[i] == '\\' && i + 1 < value.size() && value[i + 1] == '\\')
          {
            out[length++] = '\\';
            i += 2;
          }
          else if (value[i] == '\\' && i + 2 < value.size() && hex(value[i + 1]) >= 0 && hex(value[i + 2]) >= 0)
          {
            out[length++] = char(hex(value[i + 1]) * 16 + hex(value[i + 2]));
            i += 3;
          }
          else
            out[length++] = value[i++];
        }
        return llvm::StringRef(out, length);
      }

      Metadata* node(std::string_view value)
      {
        if (uint32_t number = reference(module, value, base); number != NONE)
          return module.debugNode(number);
        if (value.starts_with("!DI") || value.starts_with("!{") || value.starts_with("distinct !"))
          return module.debugInline(value, base);
        return nullptr;
      }

      template<typename T>
      T* as(std::string_view value)
      {
        return llvm::dyn_cast_or_null<T>(node(value));
      }

      template<typename T>
      llvm::ArrayRef<T*> elements(std::string_view value, bool keepNull)
      {
        auto* tuple = llvm::dyn_cast_or_null<MDTuple>(node(value));
        if (!tuple)
          return {};
        T** items = module.arena.array<T*>(tuple->elements.size());
        size_t count = 0;
        for (Metadata* element : tuple->elements)
        {
          T* item = llvm::dyn_cast_or_null<T>(element);
          if (item || keepNull)
            items[count++] = item;
        }
        return llvm::ArrayRef<T*>(items, count);
      }

      DIExpression* expression(std::string_view body)
      {
        std::vector<DIExpression::ExprOperand> operations;
        forEachElement(body, [&](std::string_view element)
        {
          if (element.starts_with("DW_OP_"))
          {
            DIExpression::ExprOperand& operation = operations.emplace_back();
            operation.op = named(element, kir::operations());
            return;
          }
          if (!operations.empty() && operations.back().argCount < 2)
          {
            DIExpression::ExprOperand& operation = operations.back();
            operation.args[operation.argCount++] = number(element);
          }
        });
        auto* made = module.arena.make<DIExpression>(Metadata::DIExpressionKind, NONE);
        DIExpression::ExprOperand* stored = module.arena.array<DIExpression::ExprOperand>(operations.size());
        std::copy(operations.begin(), operations.end(), stored);
        made->operations = llvm::ArrayRef<DIExpression::ExprOperand>(stored, operations.size());
        return made;
      }

      // The node of a text (numbered: its canonical number), kept in slot before the nodes it names are made, so that a
      // cycle (a class's members naming it as their scope) ends at it.
      Metadata* make(std::string_view written, uint32_t number, Metadata*& slot)
      {
        Text text = split(written);
        std::string_view kind = text.kind;
        auto made = [&](auto* node) -> decltype(node)
        {
          slot = node;
          return node;
        };
        if (kind.empty())
        {
          auto* tuple = made(module.arena.make<MDTuple>(Metadata::MDTupleKind, number));
          std::vector<Metadata*> items;
          forEachElement(text.body, [&](std::string_view element) { items.push_back(node(element)); });
          Metadata** stored = module.arena.array<Metadata*>(items.size());
          std::copy(items.begin(), items.end(), stored);
          tuple->elements = llvm::ArrayRef<Metadata*>(stored, items.size());
          return tuple;
        }
        if (kind == "DILocation")
        {
          auto* location = made(module.arena.make<DILocation>(Metadata::DILocationKind, number));
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "line")
              location->line = unsigned(kir::number(value));
            else if (key == "column")
              location->column = unsigned(kir::number(value));
            else if (key == "scope")
              location->scope = as<DILocalScope>(value);
            else if (key == "inlinedAt")
              location->inlinedAt = as<DILocation>(value);
            else if (key == "isImplicitCode")
              location->implicit = value == "true";
          });
          return location;
        }
        if (kind == "DIExpression")
        {
          DIExpression* expression = this->expression(text.body);
          expression->number = number;
          return made(expression);
        }
        if (kind == "DIGlobalVariableExpression")
        {
          auto* expression = made(module.arena.make<DIGlobalVariableExpression>(Metadata::DIGlobalVariableExpressionKind, number));
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "var")
              expression->variable = as<DIGlobalVariable>(value);
            else if (key == "expr")
              expression->expression = module.debugExpression(value, base);
          });
          return expression;
        }
        if (kind == "DIEnumerator")
        {
          auto* enumerator = made(module.arena.make<DIEnumerator>(Metadata::DIEnumeratorKind, number));
          enumerator->tag = llvm::dwarf::DW_TAG_enumerator;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "name")
              enumerator->name = string(value);
            else if (key == "value")
              enumerator->value = kir::number(value);
            else if (key == "isUnsigned")
              enumerator->unsignedValue = value == "true";
          });
          return enumerator;
        }
        if (kind == "DISubrange")
        {
          auto* subrange = made(module.arena.make<DISubrange>(Metadata::DISubrangeKind, number));
          subrange->tag = llvm::dwarf::DW_TAG_subrange_type;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "count" && !value.starts_with("!"))
            {
              subrange->constantCount = true;
              subrange->count = int64_t(kir::number(value));
            }
          });
          return subrange;
        }
        if (kind == "DIFile")
        {
          auto* file = made(module.arena.make<DIFile>(Metadata::DIFileKind, number));
          file->tag = llvm::dwarf::DW_TAG_file_type;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "filename")
              file->filename = string(value);
            else if (key == "directory")
              file->directory = string(value);
          });
          return file;
        }
        if (kind == "DICompileUnit")
        {
          auto* unit = made(module.arena.make<DICompileUnit>(Metadata::DICompileUnitKind, number));
          unit->tag = llvm::dwarf::DW_TAG_compile_unit;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "file")
              unit->file = as<DIFile>(value);
            else if (key == "producer")
              unit->producer = string(value);
            else if (key == "language")
              unit->language = named(value, languages());
            else if (key == "emissionKind")
              unit->emissionKind = value == "FullDebug"         ? DICompileUnit::FullDebug
                                   : value == "LineTablesOnly"      ? DICompileUnit::LineTablesOnly
                                   : value == "DebugDirectivesOnly" ? DICompileUnit::DebugDirectivesOnly
                                                                    : DICompileUnit::NoDebug;
            else if (key == "retainedTypes")
              unit->retainedTypes = elements<Metadata>(value, true);
            else if (key == "enums")
              unit->enumTypes = elements<DICompositeType>(value, false);
            else if (key == "globals")
              unit->globals = elements<DIGlobalVariableExpression>(value, false);
          });
          return unit;
        }
        if (kind == "DIBasicType" || kind == "DIDerivedType" || kind == "DICompositeType" || kind == "DISubroutineType")
        {
          DIType* type;
          if (kind == "DIBasicType")
            type = made(module.arena.make<DIBasicType>(Metadata::DIBasicTypeKind, number));
          else if (kind == "DIDerivedType")
            type = made(module.arena.make<DIDerivedType>(Metadata::DIDerivedTypeKind, number));
          else if (kind == "DICompositeType")
            type = made(module.arena.make<DICompositeType>(Metadata::DICompositeTypeKind, number));
          else
            type = made(module.arena.make<DISubroutineType>(Metadata::DISubroutineTypeKind, number));
          type->tag = kind == "DIBasicType" ? llvm::dwarf::DW_TAG_base_type : kind == "DISubroutineType" ? llvm::dwarf::DW_TAG_subroutine_type : 0;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "tag")
              type->tag = uint16_t(named(value, tags()));
            else if (key == "name")
              type->name = string(value);
            else if (key == "file")
              type->file = as<DIFile>(value);
            else if (key == "scope")
              type->scope = as<DIScope>(value);
            else if (key == "line")
              type->line = unsigned(kir::number(value));
            else if (key == "size")
              type->size = kir::number(value);
            else if (key == "offset")
              type->offset = kir::number(value);
            else if (key == "flags")
              type->flags = flagsOf(value);
            else if (key == "encoding")
              llvm::cast<DIBasicType>(type)->encoding = named(value, encodings());
            else if (key == "baseType")
            {
              if (auto* derived = llvm::dyn_cast<DIDerivedType>(type))
                derived->baseType = as<DIType>(value);
              else if (auto* composite = llvm::dyn_cast<DICompositeType>(type))
                composite->baseType = as<DIType>(value);
            }
            else if (key == "extraData")
            {
              auto* derived = llvm::cast<DIDerivedType>(type);
              if (value.starts_with("!"))
                derived->extraData = node(value);
              else if (size_t space = value.find(' '); space != std::string_view::npos && value.starts_with("i"))
              {
                derived->hasConstant = true; // (`i32 5`)
                derived->constant = int64_t(kir::number(trimmed(value.substr(space + 1))));
                derived->constantBits = unsigned(kir::number(value.substr(1, space - 1)));
              }
            }
            else if (key == "elements")
              llvm::cast<DICompositeType>(type)->elements = elements<DINode>(value, false);
            else if (key == "identifier")
              llvm::cast<DICompositeType>(type)->identifier = string(value);
            else if (key == "types")
              llvm::cast<DISubroutineType>(type)->types = elements<DIType>(value, true);
            else if (key == "cc" && llvm::isa<DISubroutineType>(type))
              llvm::cast<DISubroutineType>(type)->cc = named(value, callingConventions());
          });
          return type;
        }
        if (kind == "DISubprogram")
        {
          auto* subprogram = made(module.arena.make<DISubprogram>(Metadata::DISubprogramKind, number));
          subprogram->tag = llvm::dwarf::DW_TAG_subprogram;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "name")
              subprogram->name = string(value);
            else if (key == "linkageName")
              subprogram->linkageName = string(value);
            else if (key == "file")
              subprogram->file = as<DIFile>(value);
            else if (key == "line")
              subprogram->line = unsigned(kir::number(value));
            else if (key == "scopeLine")
              subprogram->scopeLine = unsigned(kir::number(value));
            else if (key == "scope")
              subprogram->scope = as<DIScope>(value);
            else if (key == "declaration")
              subprogram->declaration = as<DISubprogram>(value);
            else if (key == "virtualIndex")
              subprogram->virtualIndex = unsigned(kir::number(value));
            else if (key == "thisAdjustment")
              subprogram->thisAdjustment = int(int64_t(kir::number(value)));
            else if (key == "type")
              subprogram->type = as<DISubroutineType>(value);
            else if (key == "flags")
              subprogram->flags = flagsOf(value);
            else if (key == "spFlags")
              subprogram->spFlags = flagsOf(value);
          });
          return subprogram;
        }
        if (kind == "DILexicalBlock" || kind == "DILexicalBlockFile")
        {
          DILexicalBlockBase* block = kind == "DILexicalBlock"
                                        ? made(module.arena.make<DILexicalBlock>(Metadata::DILexicalBlockKind, number))
                                        : made(module.arena.make<DILexicalBlockBase>(Metadata::DILexicalBlockFileKind, number));
          block->tag = llvm::dwarf::DW_TAG_lexical_block;
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "scope")
              block->scope = as<DILocalScope>(value);
            else if (key == "file")
              block->file = as<DIFile>(value);
            else if (auto* lexical = llvm::dyn_cast<DILexicalBlock>(block); lexical && key == "line")
              lexical->line = unsigned(kir::number(value));
            else if (lexical && key == "column")
              lexical->column = unsigned(kir::number(value));
          });
          return block;
        }
        if (kind == "DILocalVariable" || kind == "DIGlobalVariable")
        {
          DIVariable* variable;
          if (kind == "DILocalVariable")
            variable = made(module.arena.make<DILocalVariable>(Metadata::DILocalVariableKind, number));
          else
            variable = made(module.arena.make<DIGlobalVariable>(Metadata::DIGlobalVariableKind, number));
          variable->tag = llvm::dwarf::DW_TAG_variable;
          auto* local = llvm::dyn_cast<DILocalVariable>(variable);
          auto* global = llvm::dyn_cast<DIGlobalVariable>(variable);
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "name")
              variable->name = string(value);
            else if (key == "scope")
              variable->scope = as<DIScope>(value);
            else if (key == "file")
              variable->file = as<DIFile>(value);
            else if (key == "line")
              variable->line = unsigned(kir::number(value));
            else if (key == "type")
              variable->type = as<DIType>(value);
            else if (local && key == "arg")
              local->arg = unsigned(kir::number(value));
            else if (local && key == "flags")
              local->flags = flagsOf(value);
            else if (global && key == "linkageName")
              global->linkageName = string(value);
            else if (global && key == "isLocal")
              global->local = value == "true";
            else if (global && key == "isDefinition")
              global->definition = value == "true";
            else if (global && key == "declaration")
              global->declaration = as<DIDerivedType>(value);
          });
          return variable;
        }
        if (kind == "DINamespace" || kind == "DIModule" || kind == "DICommonBlock")
        {
          auto* scope = made(module.arena.make<DIScope>(Metadata::DIOtherScopeKind, number));
          forEachField(text.body, [&](std::string_view key, std::string_view value)
          {
            if (key == "name")
              scope->name = string(value);
            else if (key == "file")
              scope->file = as<DIFile>(value);
          });
          return scope;
        }
        auto* other = made(module.arena.make<DINode>(Metadata::DIOtherKind, number));
        forEachField(text.body, [&](std::string_view key, std::string_view value)
        {
          if (key == "tag")
            other->tag = uint16_t(named(value, tags()));
        });
        return other;
      }
    };
  }

  Metadata* Module::debugNode(uint32_t number)
  {
    uint32_t first = canonical(number);
    if (first >= metadata.size() || !metadata[first].at)
      return nullptr;
    DebugNodes& d = *debugNodes; // (canonical made it)
    if (d.nodes.size() < metadata.size())
      d.nodes.resize(metadata.size(), nullptr);
    if (Metadata* known = d.nodes[first])
      return known;
    return Maker{*this, metadata[first].base}.make(node(first), first, d.nodes[first]);
  }

  Metadata* Module::debugInline(std::string_view text, uint32_t base)
  {
    if (!debugNodes)
      debugNodes = new DebugNodes;
    if (text.starts_with("distinct "))
    {
      Metadata* made = nullptr; // (each its own node)
      return Maker{*this, base}.make(text, NONE, made);
    }
    Key key;
    keyOf(*this, text, base, key);
    {
      DebugNodes::Alike& alike = debugNodes->alikeOf(*this, key.str());
      if (alike.first != NONE)
        return debugNode(alike.first);
      if (alike.node)
        return alike.node;
    }
    Metadata* made = nullptr; // (a node written in place is in no cycle: kept once the nodes it names are made)
    Maker{*this, base}.make(text, NONE, made);
    debugNodes->alikeOf(*this, key.str()).node = made;
    return made;
  }

  bool Module::sameLocation(uint32_t a, uint32_t b)
  {
    if (a == b)
      return true;
    if (a == 0 || b == 0)
      return false;
    auto* first = llvm::dyn_cast_or_null<DILocation>(debugNode(a));
    auto* second = llvm::dyn_cast_or_null<DILocation>(debugNode(b));
    if (!first || !second || first->line != second->line || first->column != second->column || first->scope != second->scope ||
        first->implicit != second->implicit)
      return false;
    if (first->inlinedAt == second->inlinedAt)
      return true;
    return first->inlinedAt && second->inlinedAt && sameLocation(first->inlinedAt->number, second->inlinedAt->number);
  }

  bool Module::sameVariable(const DILocalVariable* a, const DILocalVariable* b)
  {
    if (a == b)
      return true;
    if (!a || !b || a->line != b->line || a->arg != b->arg || a->scope != b->scope || a->name != b->name)
      return false;
    Key first, second; // (alike so far, which kpp writes none of: alike when their keys are)
    keyOf(*this, node(a->number), a->number < metadata.size() ? metadata[a->number].base : 0, first);
    keyOf(*this, node(b->number), b->number < metadata.size() ? metadata[b->number].base : 0, second);
    return first.str() == second.str();
  }

  uint32_t Module::locationLine(uint32_t number)
  {
    auto* location = number == 0 ? nullptr : llvm::dyn_cast_or_null<DILocation>(debugNode(number));
    return location ? location->line : 0;
  }

  DIExpression* Module::debugExpression(std::string_view text, uint32_t base)
  {
    if (uint32_t number = reference(*this, text, base); number != NONE)
      return llvm::dyn_cast_or_null<DIExpression>(debugNode(number));
    if (!text.starts_with("!DIExpression("))
      return nullptr;
    if (!debugNodes)
      debugNodes = new DebugNodes;
    DIExpression*& known = debugNodes->expressions[text];
    if (!known)
      known = Maker{*this, base}.expression(split(text).body);
    return known;
  }
}
