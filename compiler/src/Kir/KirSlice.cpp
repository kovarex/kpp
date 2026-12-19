// The part of a module's text that LLVM's back end reads to compile the few functions TPDE leaves to it (backend.cpp,
// compileFromKir), so that LLVM's object of them is the one it makes of the whole text: the module as keepOnly leaves
// the whole of it, as far as that object sees. What the object of a function's code sees of the module:
// - the function, as written;
// - each global value it names (through constant expressions, never through a variable's initializer, which keepOnly
//   removes), and each one LLVM's object names without being asked: those of hidden or protected visibility (a
//   `.hidden` of each declaration) and extern_weak ones (a `.weak`); in the order of the text, each list's, so that the
//   object's symbols come in the same order. A variable is its line with its initializer zero (prepareForTpde's
//   alignment asks whether it has one), a function defined elsewhere in the text its header over a body of one
//   `unreachable`, without its comdat, personality and attachments (keepOnly drops them with the body);
// - the aliases of the function (LLVM's object defines them) and those it names;
// - the debug nodes its text names, through the nodes they name, and the named lists' (the compile unit's without its
//   global variables, retained types and enumerations: keepOnly's, so not their nodes);
// - the named types all of that names, through the types they name;
// - the attribute groups, target and module asm, all of them.
// Of a module read from its pieces (ModulePieces), what it takes of each is as the module's text has it: a definition's own
// metadata ids numbered from its base, its placeholders written as their ids, the driver's attributes after each defined
// function's parameters (appendText), so that the slice is the one the text gives.
#include "Kir.hpp"
#include <cstring>
#include <unordered_map>

namespace kir
{
  namespace
  {
    // LLVM's escapes of a quoted name or string (printEscapedString).
    void appendEscaped(std::string& out, std::string_view text)
    {
      static const char hex[] = "0123456789ABCDEF";
      for (unsigned char c : text)
        if (c >= 0x20 && c < 0x7f && c != '\\' && c != '"')
          out += char(c);
        else
        {
          out += '\\';
          out += hex[c >> 4];
          out += hex[c & 15];
        }
    }

    // A name as LLVM writes it after its sigil (printLLVMNameWithoutPrefix): bare, or quoted where it has to be.
    void appendName(std::string& out, char sigil, std::string_view name)
    {
      out += sigil;
      bool quoted = name.empty() || (name[0] >= '0' && name[0] <= '9');
      for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_'))
          quoted = true;
      if (!quoted)
      {
        out += name;
        return;
      }
      out += '"';
      appendEscaped(out, name);
      out += '"';
    }

    // The end of the quoted string that starts at `p` (LLVM's strings write a `"` as \22: the next one ends it).
    const char* afterString(const char* p, const char* end)
    {
      const char* close = static_cast<const char*>(memchr(p + 1, '"', size_t(end - p - 1)));
      return close ? close + 1 : end;
    }

    // The end of the word that starts at `p`: the next space outside strings and parentheses.
    const char* afterWord(const char* p, const char* end)
    {
      int depth = 0;
      while (p < end)
      {
        char c = *p;
        if (c == '"')
        {
          p = afterString(p, end);
          continue;
        }
        if (c == '(')
          depth++;
        else if (c == ')')
          depth--;
        else if ((c == ' ' || c == '\t') && depth <= 0)
          break;
        p++;
      }
      return p;
    }

    struct Slicer
    {
      explicit Slicer(const Module& module)
        : module(module), functions(module.functions.size()), variables(module.globalVariables.size()),
          aliases(module.aliases.size()), nodes(module.metadata.size()), types(module.typeLines.size())
      {
        typeLines.reserve(module.typeLines.size());
        for (uint32_t i = 0; i < module.typeLines.size(); ++i)
        {
          std::string_view line = module.typeLines[i];
          const char* nameEnd = line.size() > 1 && line[1] == '"' ? afterString(line.data() + 1, line.data() + line.size())
                                                                  : afterName(line.data() + 1, line.data() + line.size());
          typeLines.emplace(line.substr(1, size_t(nameEnd - line.data() - 1)), i);
        }
      }

      // The end of a bare name (`%closure.12ab`, `!llvm.dbg.cu`) that starts at p.
      static const char* afterName(const char* p, const char* end)
      {
        while (p < end && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' ||
                           *p == '$' || *p == '.' || *p == '_'))
          p++;
        return p;
      }

      // A global value in the slice (with the plain-named value an asm label's names: prepareForTpde makes the two one).
      void global(const GlobalValue* value)
      {
        uint8_t* mark = nullptr;
        if (value->getValueID() == Value::FunctionVal)
          mark = &functions[value->index];
        else if (value->getValueID() == Value::GlobalVariableVal)
          mark = &variables[value->index];
        else if (value->getValueID() == Value::GlobalAliasVal)
          mark = &aliases[value->index];
        if (!mark)
        {
          why = "a global value other than a function, a variable or an alias";
          return;
        }
        if (*mark)
          return;
        *mark = 1;
        if (const auto* alias = llvm::dyn_cast<GlobalAlias>(value))
          constant(alias->aliasee);
        if (value->getName().starts_with("\1"))
          if (const GlobalValue* plain = module.getNamedValue(value->name.substr(1)))
            global(plain);
      }

      // The global values a constant names.
      void constant(const Value* value)
      {
        if (!value)
          return;
        if (const auto* named = llvm::dyn_cast<GlobalValue>(value))
          global(named);
        else if (const auto* withOperands = llvm::dyn_cast<ConstantWithOperands>(value))
          for (const Constant* operand : withOperands->operands())
            constant(operand);
      }

      // A function LLVM compiles: its text and all it names.
      void define(const Function& function)
      {
        global(&function);
        functions[function.index] = 2;
        constant(function.personality);
        for (const BasicBlock& block : function)
          for (const Instruction& instruction : block)
          {
            for (const Value* operand : instruction.operands())
              constant(operand);
            if (const auto* call = llvm::dyn_cast<CallBase>(&instruction))
              constant(call->callee);
          }
        for (unsigned i = 0; i < function.debugRecordCount; ++i)
          constant(function.debugRecords[i].location);
        references(function.line, function.textBase, false);
        references(function.body, function.textBase, false);
      }

      // The nodes (`!12`) and named types (`%closure.12ab`; a local value named like one only adds the type) text names, in
      // the slice; where a node's text names a global value (`ptr @x`), no slice.
      void references(std::string_view text, uint32_t base, bool node)
      {
        const char* p = text.data();
        const char* end = p + text.size();
        while (p < end)
        {
          char c = *p;
          Module::Reference reference = c == '!' && module.pieces ? module.referenceAt(p, end, base) : Module::Reference();
          if (c == '"')
            p = afterString(p, end);
          else if (c == '%')
          {
            const char* nameEnd = p + 1 < end && p[1] == '"' ? afterString(p + 1, end) : afterName(p + 1, end);
            auto type = typeLines.find(std::string_view(p + 1, size_t(nameEnd - p - 1)));
            if (type != typeLines.end() && !types[type->second])
            {
              types[type->second] = 1;
              typeWork.push_back(type->second);
            }
            p = nameEnd;
          }
          else if (reference.kind == Module::Reference::Null)
            p += reference.length;
          else if (c == '!' && p + 1 < end && ((p[1] >= '0' && p[1] <= '9') || reference.kind == Module::Reference::Number))
          {
            uint64_t number = 0;
            if (reference.kind == Module::Reference::Number)
            {
              number = reference.number;
              p += reference.length;
            }
            else
              for (++p; p < end && *p >= '0' && *p <= '9'; ++p)
                number = number * 10 + uint64_t(*p - '0');
            if (number == empty)
              continue;
            if (number >= nodes.size() || !module.metadata[number].at)
              why = "a reference to metadata node !" + std::to_string(number) + ", which the module does not define";
            else if (!nodes[number])
            {
              nodes[number] = 1;
              work.push_back(uint32_t(number));
            }
          }
          else
          {
            if (node && c == '@')
              why = "a metadata node naming a global value";
            p++;
          }
        }
      }

      // The text of node `number` in the slice: a compile unit's without its lists (keepOnly's), else as written.
      std::string_view nodeText(uint32_t number)
      {
        auto unit = units.find(number);
        if (unit == units.end())
          return module.node(number);
        if (unit->second.empty())
          unit->second = unitText(module.node(number));
        return unit->second;
      }

      // `distinct !DICompileUnit(field: value, ...)` with its globals, retainedTypes and enums the empty tuple, which
      // keepOnly gives it.
      std::string unitText(std::string_view text)
      {
        size_t open = text.find('(');
        if (open == std::string_view::npos || text.empty() || text.back() != ')')
        {
          why = "a compile unit of another form than `!DICompileUnit(...)`";
          return std::string(text);
        }
        std::string out(text.substr(0, open + 1));
        const char* p = text.data() + open + 1;
        const char* end = text.data() + text.size() - 1;
        bool first = true;
        auto field = [&](std::string_view name, std::string_view value)
        {
          if (!first)
            out += ", ";
          first = false;
          out += name;
          out += ": ";
          out += value;
        };
        while (p < end)
        {
          while (p < end && (*p == ' ' || *p == ','))
            p++;
          if (p == end)
            break;
          const char* colon = static_cast<const char*>(memchr(p, ':', size_t(end - p)));
          if (!colon)
          {
            why = "a compile unit's field without a value";
            return std::string(text);
          }
          std::string_view name(p, size_t(colon - p));
          const char* value = colon + 1;
          while (value < end && *value == ' ')
            value++;
          // (a value ends at the next ',' outside strings and parentheses)
          const char* valueEnd = value;
          int depth = 0;
          while (valueEnd < end && (depth > 0 || *valueEnd != ','))
          {
            if (*valueEnd == '"')
            {
              valueEnd = afterString(valueEnd, end);
              continue;
            }
            if (*valueEnd == '(')
              depth++;
            else if (*valueEnd == ')')
              depth--;
            valueEnd++;
          }
          if (name != "globals" && name != "retainedTypes" && name != "enums")
            field(name, std::string_view(value, size_t(valueEnd - value)));
          p = valueEnd;
        }
        std::string none = "!" + std::to_string(empty);
        field("enums", none);
        field("retainedTypes", none);
        field("globals", none);
        out += ')';
        return out;
      }

      // text as the module's text has it, appended to out: of a module read from its pieces, its own metadata ids numbered
      // from base and its placeholders written as their ids, as ModulePieces::text writes them.
      void appendText(std::string& out, std::string_view text, uint32_t base)
      {
        const ModulePieces* pieces = module.pieces;
        size_t at = out.size();
        out += text;
        if (!pieces || !pieces->numbered || (base == 0 && !pieces->placeholders))
          return;
        std::vector<uint32_t> places;
        pieces::renumber(out.data() + at, text.size(), base, pieces->placeholders ? &places : nullptr);
        if (pieces->placeholders)
          pieces::resolve(out.data() + at, text.size(), places, pieces->types, pieces->globals);
      }

      // A defined function's line as the module's text has it: the driver's attributes after its parameters.
      void appendDefinitionLine(std::string& out, const Function& function)
      {
        std::string_view line = function.line;
        appendText(out, line.substr(0, function.afterParameters), function.textBase);
        out += module.definedAttributes;
        appendText(out, line.substr(function.afterParameters), function.textBase);
      }

      // Function definition `function`'s stub: its header without its comdat, personality and attachments, over a body of
      // one `unreachable`.
      void appendStub(std::string& out, const Function& function)
      {
        std::string_view line = function.line;
        appendText(out, line.substr(0, function.afterParameters), function.textBase);
        out += module.definedAttributes;
        const char* p = line.data() + function.afterParameters;
        const char* end = line.data() + line.size();
        unsigned skipWords = 0;
        while (p < end)
        {
          while (p < end && (*p == ' ' || *p == '\t'))
            p++;
          if (p == end)
            break;
          const char* wordEnd = afterWord(p, end);
          std::string_view word(p, size_t(wordEnd - p));
          p = wordEnd;
          if (skipWords)
          {
            skipWords--;
            continue;
          }
          if (word == "comdat" || word.starts_with("comdat("))
            continue;
          if (word == "personality")
          {
            skipWords = 2; // (its type and value)
            continue;
          }
          if (word.starts_with("!"))
          {
            skipWords = 1; // (the attachment's node)
            continue;
          }
          out += ' ';
          out += word;
        }
        out += " {\n  unreachable\n}\n";
      }

      // Variable `variable`'s line, its initializer zero (and its section and alignment, without its comdat and
      // attachments, which keepOnly drops), or as written where it has none.
      void appendVariable(std::string& out, const GlobalVariable& variable)
      {
        if (variable.initializerText.empty())
        {
          appendText(out, variable.line, variable.textBase);
          out += '\n';
          return;
        }
        appendText(out, variable.line.substr(0, size_t(variable.initializerText.data() - variable.line.data())), variable.textBase);
        out += "zeroinitializer";
        if (!variable.section.empty())
        {
          out += ", section \"";
          appendEscaped(out, variable.section);
          out += '"';
        }
        if (variable.alignment)
        {
          out += ", align ";
          out += std::to_string(variable.alignment->value());
        }
        out += '\n';
      }

      const Module& module;
      std::vector<uint8_t> functions, variables, aliases; // 1: declared (or a stub), 2: defined
      std::vector<uint8_t> nodes, types;
      std::vector<uint32_t> work, typeWork;
      std::unordered_map<std::string_view, uint32_t> typeLines; // a named type's line by its name
      std::unordered_map<uint32_t, std::string> units;
      uint32_t empty = 0;
      std::string why;
    };

    const char* selectionText(Comdat::SelectionKind selection)
    {
      switch (selection)
      {
        case Comdat::Any: return "any";
        case Comdat::ExactMatch: return "exactmatch";
        case Comdat::Largest: return "largest";
        case Comdat::NoDeduplicate: return "nodeduplicate";
        case Comdat::SameSize: return "samesize";
      }
      return "any";
    }
  }

  bool sliceFor(const Module& module, const std::vector<const Function*>& functions, std::string& slice, std::string& why)
  {
    Slicer slicer(module);
    // (the empty tuple's number: the first after the module's nodes)
    slicer.empty = uint32_t(module.metadata.size());
    while (slicer.empty > 0 && !module.metadata[slicer.empty - 1].at)
      slicer.empty--;
    if (const std::vector<uint32_t>* units = module.getNamedMetadata("llvm.dbg.cu"))
      for (uint32_t unit : *units)
        slicer.units[unit];
    for (const Function* function : functions)
      slicer.define(*function);
    // (what LLVM's object names of a module without being asked)
    auto unasked = [](const GlobalValue& value)
    {
      return value.visibility != GlobalValue::DefaultVisibility || value.linkage == GlobalValue::ExternalWeakLinkage;
    };
    for (const Function* function : module.functions)
      if (unasked(*function))
        slicer.global(function);
    for (const GlobalVariable* variable : module.globalVariables)
      if (unasked(*variable))
        slicer.global(variable);
    // (LLVM's object defines the aliases of its functions)
    for (const GlobalAlias* alias : module.aliases)
      if (const GlobalObject* object = alias->getAliaseeObject(); object && object->getValueID() == Value::FunctionVal &&
                                                                    slicer.functions[object->index] == 2)
        slicer.global(alias);
    for (const auto& [name, numbers] : module.namedMetadata)
      for (uint32_t number : numbers)
        if (number < slicer.nodes.size() && !slicer.nodes[number])
        {
          slicer.nodes[number] = 1;
          slicer.work.push_back(number);
        }
    // (what the slice writes of the rest: a stub's header up to its parameters' end, a variable's line up to its
    // initializer)
    for (size_t i = 0; i < module.functions.size(); ++i)
      if (const Function& function = *module.functions[i]; slicer.functions[i] == 1)
        slicer.references(function.defined ? function.line.substr(0, function.afterParameters) : function.line, function.textBase, false);
    for (size_t i = 0; i < module.globalVariables.size(); ++i)
      if (const GlobalVariable& variable = *module.globalVariables[i]; slicer.variables[i])
        slicer.references(variable.initializerText.empty()
                            ? variable.line
                            : variable.line.substr(0, size_t(variable.initializerText.data() - variable.line.data())),
                          variable.textBase, false);
    for (size_t i = 0; i < module.aliases.size(); ++i)
      if (slicer.aliases[i])
        slicer.references(module.aliases[i]->line, module.aliases[i]->textBase, false);
    while (!slicer.work.empty())
    {
      uint32_t number = slicer.work.back();
      slicer.work.pop_back();
      slicer.references(slicer.nodeText(number), module.metadata[number].base, true);
    }
    while (!slicer.typeWork.empty())
    {
      uint32_t line = slicer.typeWork.back();
      slicer.typeWork.pop_back();
      slicer.references(module.typeLines[line], 0, false);
    }
    if (!slicer.why.empty())
    {
      why = slicer.why;
      return false;
    }

    slice.clear();
    slice.reserve(module.text.size() / 8);
    if (module.text.starts_with(";")) // (kpp's first line, which says what wrote the text)
      slice += module.text.substr(0, module.text.find('\n') + 1);
    if (!module.sourceFileName.empty())
    {
      slice += "source_filename = \"";
      appendEscaped(slice, module.sourceFileName);
      slice += "\"\n";
    }
    slice += "target datalayout = \"";
    slice += module.layout.text();
    slice += "\"\ntarget triple = \"";
    appendEscaped(slice, module.triple);
    slice += "\"\n";
    for (std::string_view rest = module.moduleAsm; !rest.empty();)
    {
      size_t newline = rest.find('\n');
      slice += "module asm \"";
      appendEscaped(slice, rest.substr(0, newline));
      slice += "\"\n";
      rest = newline == std::string_view::npos ? std::string_view() : rest.substr(newline + 1);
    }
    for (std::string_view line : module.attributeLines)
    {
      slice += line;
      slice += '\n';
    }
    for (size_t i = 0; i < module.typeLines.size(); ++i)
      if (slicer.types[i])
      {
        slice += module.typeLines[i];
        slice += '\n';
      }
    for (const Function* function : functions)
      if (const Comdat* comdat = function->comdat)
      {
        appendName(slice, '$', comdat->name);
        slice += " = comdat ";
        slice += selectionText(comdat->selection);
        slice += '\n';
      }
    for (size_t i = 0; i < module.globalVariables.size(); ++i)
      if (slicer.variables[i])
        slicer.appendVariable(slice, *module.globalVariables[i]);
    for (size_t i = 0; i < module.aliases.size(); ++i)
      if (slicer.aliases[i])
      {
        slicer.appendText(slice, module.aliases[i]->line, module.aliases[i]->textBase);
        slice += '\n';
      }
    for (size_t i = 0; i < module.functions.size(); ++i)
    {
      const Function& function = *module.functions[i];
      if (slicer.functions[i] == 2)
      {
        slicer.appendDefinitionLine(slice, function);
        slicer.appendText(slice, function.body, function.textBase);
        slice += '\n';
      }
      else if (slicer.functions[i] == 1 && function.defined)
        slicer.appendStub(slice, function);
      else if (slicer.functions[i] == 1)
      {
        slice += function.line;
        slice += '\n';
      }
    }
    for (const auto& [name, numbers] : module.namedMetadata)
    {
      slice += '!';
      slice += name; // (as written)
      slice += " = !{";
      for (size_t i = 0; i < numbers.size(); ++i)
      {
        slice += i ? ", !" : "!";
        slice += std::to_string(numbers[i]);
      }
      slice += "}\n";
    }
    for (uint32_t number = 0; number < slicer.nodes.size(); ++number)
      if (slicer.nodes[number])
      {
        slice += '!';
        slice += std::to_string(number);
        slice += " = ";
        slicer.appendText(slice, slicer.nodeText(number), module.metadata[number].base);
        slice += '\n';
      }
    slice += '!';
    slice += std::to_string(slicer.empty);
    slice += " = !{}\n";
    return true;
  }
}
