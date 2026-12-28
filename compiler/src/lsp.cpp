#include "lsp.hpp"
#include "Ast/Ast.hpp"
#include "Ast/AstWalk.hpp"
#include "resolver.hpp"
#include "TypeTable.hpp"
#include "project.hpp"
#include "source.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "LineStarts.hpp"
#include "Parallel.hpp"
#include "Restore.hpp"
#include "fix.hpp"
#include <chrono>
#include <algorithm>
#include <set>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <regex>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <functional>
#include <iterator>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>
#include "host.hpp"
#include "tests.hpp"

// The Language Server Protocol 3.17 (https://microsoft.github.io/language-server-protocol/): a
// message is a `Content-Length: N` header, an empty line and N bytes of JSON-RPC 2.0. Positions are
// lines and UTF-16 code units, from 0.

namespace
{
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;

  // ---------------- JSON ----------------

#include "Lsp/Json.hpp"

#include "Lsp/JsonParser.hpp"

  // Text as JSON wants it: valid UTF-8 (a byte that is not is written as U+FFFD: a diagnostic may
  // quote a file's Latin-1 comment).
  void writeString(const std::string& text, std::string& out)
  {
    out += '"';
    for (size_t i = 0; i < text.size();)
    {
      unsigned char c = text[i];
      if (c < 0x80)
      {
        switch (c)
        {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (c < 0x20)
          {
            char buffer[8];
            snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
          }
          else
            out += char(c);
        }
        ++i;
        continue;
      }
      size_t length = c >= 0xF0 && c < 0xF8 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
      bool valid = length && i + length <= text.size();
      for (size_t k = 1; valid && k < length; ++k)
        valid = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
      if (valid)
        out.append(text, i, length), i += length;
      else
        out += "\xEF\xBF\xBD", ++i;
    }
    out += '"';
  }

  void write(const Json& j, std::string& out)
  {
    switch (j.kind)
    {
    case Json::Null: out += "null"; break;
    case Json::Bool: out += j.boolean ? "true" : "false"; break;
    case Json::Number:
    {
      char buffer[32];
      if (j.number == double(int64_t(j.number)))
        snprintf(buffer, sizeof buffer, "%lld", (long long)j.number);
      else
        snprintf(buffer, sizeof buffer, "%.17g", j.number);
      out += buffer;
      break;
    }
    case Json::String: writeString(j.text, out); break;
    case Json::Array:
      out += '[';
      for (size_t k = 0; k < j.items.size(); ++k)
      {
        if (k)
          out += ',';
        write(j.items[k], out);
      }
      out += ']';
      break;
    case Json::Object:
      out += '{';
      for (size_t k = 0; k < j.members.size(); ++k)
      {
        if (k)
          out += ',';
        writeString(j.members[k].first, out);
        out += ':';
        write(j.members[k].second, out);
      }
      out += '}';
      break;
    }
  }

  // ---------------- transport ----------------

  host::Stream input = host::noStream, output = host::noStream, logHandle = host::noStream;
  host::Stream logFile = host::noStream; // --lsp-log FILE
  std::mutex outputMutex;
  bool transportOff = false; // code queries (answerQuery): a server that answers no editor, whose messages go nowhere
  const char* logPrefix = "kpp --lsp: "; // (kpp --mcp's log lines say so)

  void writeHandle(host::Stream h, const std::string& bytes) { host::writeStream(h, bytes.data(), bytes.size()); }


  // A line for the editor's log of this server (stderr, which editors show).
  void log(const char* format, ...)
  {
    char text[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    std::lock_guard lock(outputMutex);
    if (logHandle == host::noStream)
      logServerLine(text); // (a compile server's queries: its log)
    else
      writeHandle(logHandle, std::string(logPrefix) + text + "\n");
    if (logFile != host::noStream)
      writeHandle(logFile, std::string(text) + "\n");
  }

  void send(const Json& message)
  {
    if (transportOff)
      return;
    std::string body;
    write(message, body);
    std::lock_guard lock(outputMutex);
    writeHandle(output, "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
  }

#include "Lsp/Reader.hpp"

#include "Lsp/Inbox.hpp"
  Inbox inbox;

  // ---------------- documents and positions ----------------

  std::string percentDecode(std::string_view s)
  {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
      if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2]))
      {
        out += char(strtol(std::string(s.substr(i + 1, 2)).c_str(), nullptr, 16));
        i += 2;
      }
      else
        out += s[i];
    return out;
  }

  // How the client writes a drive in a file URI, taken from the first one it sends: VS Code escapes the colon
  // (file:///c%3A/x, the server's own form), Visual Studio does not (file:///C:/x). The server's URIs follow it,
  // since .NET Framework reads file:///c%3A/x as the path /c:/x: in Visual Studio the diagnostics of a file
  // published before it was opened were another document's than the file opened, and never cleared (kovarex,
  // 2026-11-19: errors fixed half an hour before were still listed).
  enum class DriveStyle : uint8_t { Unknown, Escaped, Plain };
  DriveStyle driveStyle = DriveStyle::Unknown;

  fs::path uriToPath(const std::string& uri)
  {
    std::string_view s = uri;
    if (s.substr(0, 7) != "file://")
      return {};
    s.remove_prefix(7);
    if (driveStyle == DriveStyle::Unknown && s.size() >= 4 && s[0] == '/' && isalpha((unsigned char)s[1]))
    {
      if (s[2] == ':')
        driveStyle = DriveStyle::Plain;
      else if (s.substr(2, 3) == "%3A" || s.substr(2, 3) == "%3a")
        driveStyle = DriveStyle::Escaped;
    }
    std::string path = percentDecode(s);
    if (path.size() >= 3 && path[0] == '/' && path[2] == ':')
      path.erase(0, 1); // /c:/x -> c:/x
    else if (!path.empty() && path[0] != '/')
      path = "//" + path; // file://server/share
    return host::pathOfUtf8(path).make_preferred();
  }

  std::string pathToUri(const fs::path& path)
  {
    std::error_code ec;
    std::string text;
    std::u8string u8 = fs::absolute(path, ec).lexically_normal().generic_u8string();
    text.assign(u8.begin(), u8.end());
    // (/home/x has the third slash itself, //server/share its host's two; C:/x has none)
    std::string out = text.starts_with("//") ? "file:" : text.starts_with('/') ? "file://" : "file:///";
    if (text.size() >= 2 && text[1] == ':' && driveStyle == DriveStyle::Plain)
    {
      out += char(toupper((unsigned char)text[0]));
      out += ':';
      text.erase(0, 2);
    }
    else if (text.size() >= 2 && text[1] == ':')
      text[0] = char(tolower((unsigned char)text[0]));
    for (unsigned char c : text)
      if (isalnum(c) || strchr("/-._~", c))
        out += char(c);
      else
      {
        char buffer[4];
        snprintf(buffer, sizeof buffer, "%%%02X", c);
        out += buffer;
      }
    return out;
  }

  // UTF-16 code units from `from` to `to` in UTF-8 text.
  size_t utf16Units(std::string_view text, size_t from, size_t to)
  {
    size_t units = 0;
    for (size_t i = from; i < to && i < text.size();)
    {
      unsigned char c = text[i];
      size_t length = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
      units += length == 4 ? 2 : 1;
      i += length;
    }
    return units;
  }

  Json position(std::string_view text, const LineStarts& starts, size_t offset)
  {
    size_t line = starts.index(offset);
    return Json::object().set("line", line).set("character", utf16Units(text, starts[line], offset));
  }

  Json range(std::string_view text, const LineStarts& starts, size_t from, size_t to)
  {
    return Json::object().set("start", position(text, starts, from)).set("end", position(text, starts, to));
  }

  // The byte offset of an LSP position (clamped to its line).
  size_t offsetOf(std::string_view text, const LineStarts& starts, const Json& position)
  {
    size_t line = size_t(std::max<int64_t>(0, position["line"].integer()));
    if (line >= starts.size())
      return text.size();
    size_t units = size_t(std::max<int64_t>(0, position["character"].integer()));
    size_t i = starts[line];
    size_t end = line + 1 < starts.size() ? starts[line + 1] - 1 : text.size();
    while (i < end && units > 0)
    {
      unsigned char c = text[i];
      size_t length = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
      size_t u = length == 4 ? 2 : 1;
      if (u > units)
        break;
      units -= u;
      i += length;
    }
    return std::min(i, end);
  }

  struct Document
  {
    std::string uri;
    fs::path path;
    std::string text;
    int64_t version = 0;
  };

  // ---------------- what the kept program answers ----------------

  // A name in a file's text and the declaration it is: a use (resolved by the compiler) or the
  // declaration's own name.
  struct Occurrence
  {
    uint32_t token;
    Decl* decl;
    Node* node;          // the name's node (NameExpr, MemberExpr, NamedType) or the declaration
    bool declaration;    // the declaration's own name
    bool overloaded = false; // decl is the first of several overloads it names (overloadsAt): in a template's own body, where
                             //   its instances call different ones, and in an audience's list
    bool write = false;  // a variable's, data member's or parameter's use that can change it (WriteFinder)
    bool listed = false; // in an audience's list of functions and classes (design.md 15, `private(Inserter::update, Belt)`): no
                         //   code runs what it names there
  };

  bool sameIdentifier(const Token& t, uint32_t symbol) { return t.getKind() == TokenKind::Identifier && t.id == symbol; }

  // The token of a qualified name's last part, found from `from` on: each part's identifier in turn
  // (`Shape::Shape` is the class, then the constructor). UINT32_MAX when it is not there (an
  // operator, a name the parser made up).
  uint32_t nameToken(const std::vector<Token>& tokens, const QualifiedName& name, uint32_t from, uint32_t end)
  {
    uint32_t at = UINT32_MAX;
    end = std::min<uint32_t>(end, uint32_t(tokens.size()));
    for (const NamePart& part : name.parts)
    {
      if (part.symbol == UINT32_MAX || part.special >= 2)
      {
        at = UINT32_MAX;
        continue;
      }
      uint32_t k = from;
      while (k < end && !sameIdentifier(tokens[k], part.symbol))
        ++k;
      if (k == end)
        return UINT32_MAX;
      at = k;
      from = k + 1;
    }
    return at;
  }

  uint32_t symbolToken(const std::vector<Token>& tokens, uint32_t symbol, uint32_t from, uint32_t end)
  {
    end = std::min<uint32_t>(end, uint32_t(tokens.size()));
    for (uint32_t k = from; symbol != UINT32_MAX && k < end; ++k)
      if (sameIdentifier(tokens[k], symbol))
        return k;
    return UINT32_MAX;
  }

  // The token of the last part of a name in an audience's list, whose first token is `from`: an operator function's is its
  // `operator` keyword, as in its declaration (declarationNameToken).
  uint32_t listedNameToken(const std::vector<Token>& tokens, const QualifiedName& name, uint32_t from)
  {
    const uint32_t end = std::min<uint32_t>(from + 64, uint32_t(tokens.size()));
    if (name.empty() || name.last().special < 2)
      return nameToken(tokens, name, from, end);
    while (from < end && !tokens[from].is(Kw::operator_))
      ++from;
    return from < end ? from : UINT32_MAX;
  }

  const QualifiedName* qualifiedNameOf(const Decl* d)
  {
    switch (d->kind)
    {
    case NodeKind::ClassDecl: return &static_cast<const ClassDecl*>(d)->name;
    case NodeKind::EnumDecl: return &static_cast<const EnumDecl*>(d)->name;
    case NodeKind::FunctionDecl: return &static_cast<const FunctionDecl*>(d)->name;
    case NodeKind::VariableDecl: return &static_cast<const VariableDecl*>(d)->name;
    default: return nullptr;
    }
  }

  uint32_t symbolOf(const Decl* d)
  {
    switch (d->kind)
    {
    case NodeKind::NamespaceDecl: return static_cast<const NamespaceDecl*>(d)->name;
    case NodeKind::ParamDecl: return static_cast<const ParamDecl*>(d)->name;
    case NodeKind::EnumeratorDecl: return static_cast<const EnumeratorDecl*>(d)->name;
    case NodeKind::UsingAliasDecl: return static_cast<const UsingAliasDecl*>(d)->name;
    case NodeKind::TemplateParamDecl: return static_cast<const TemplateParamDecl*>(d)->name;
    default:
      if (const QualifiedName* q = qualifiedNameOf(d); q && !q->empty())
        return q->last().special == 0 || q->last().special == 1 ? q->last().symbol : UINT32_MAX;
      return UINT32_MAX;
    }
  }

  // The token of a declaration's own name in its file; UINT32_MAX when it has none there.
  uint32_t declarationNameToken(const Decl* d)
  {
    if (!d->file || !d->file->tokens)
      return UINT32_MAX;
    const std::vector<Token>& tokens = *d->file->tokens;
    uint32_t end = d->endToken > d->token ? d->endToken : uint32_t(tokens.size());
    if (d->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(d)->body)
      end = std::min(end, static_cast<const FunctionDecl*>(d)->body->token);
    if (d->kind == NodeKind::FunctionDecl && d->file->programMainOffset != UINT32_MAX)
      for (uint32_t k = d->token; k < end; ++k)
        if (tokens[k].offset == d->file->programMainOffset)
          return k; // (main, which a --tests build renames: ParsedFile::programMainOffset)
    if (const QualifiedName* q = qualifiedNameOf(d))
    {
      // an operator function's: its `operator` keyword (references: the operators that call it)
      if (!q->empty() && q->last().special >= 2 && d->kind == NodeKind::FunctionDecl)
      {
        for (uint32_t k = d->token; k < end; ++k)
          if (tokens[k].is(Kw::operator_))
            return k;
        return UINT32_MAX;
      }
      return q->empty() ? UINT32_MAX : nameToken(tokens, *q, d->token, end);
    }
    return symbolToken(tokens, symbolOf(d), d->token, end);
  }

  std::string declarationName(const Decl* d, const SymbolTable& symbols)
  {
    if (const QualifiedName* q = qualifiedNameOf(d))
    {
      std::string out;
      for (const NamePart& part : q->parts)
      {
        if (!out.empty() || q->global)
          out += "::";
        if (part.special == 1)
          out += "~" + std::string(symbols.name(part.symbol));
        else if (part.special == 2 && part.opToken < uint32_t(P::Count))
          out += part.opToken == uint32_t(P::LParen) ? "operator()" : part.opToken == uint32_t(P::LBracket) ? "operator[]"
                 : "operator" + std::string(punctuatorSpelling(P(part.opToken)));
        else if (part.special == 2 || part.special == 3)
          out += "operator";
        else if (part.symbol != UINT32_MAX)
        {
          std::string_view shown = alternativeStructShown(d, symbols.name(part.symbol)); // (an anonymous struct alternative's)
          out += shown.empty() ? symbols.name(part.symbol) : shown;
        }
      }
      return out.empty() ? "(anonymous)" : out;
    }
    uint32_t s = symbolOf(d);
    return s == UINT32_MAX ? std::string() : std::string(symbols.name(s));
  }

  Decl* resolvedOf(Node* n)
  {
    switch (n->kind)
    {
    case NodeKind::NameExpr: return static_cast<NameExpr*>(n)->resolved;
    case NodeKind::MemberExpr: return static_cast<MemberExpr*>(n)->resolved;
    case NodeKind::NamedType: return static_cast<NamedType*>(n)->resolved;
    default: return nullptr;
    }
  }

  bool isDeclarationNode(const Node* n) { return n->kind >= NodeKind::NamespaceDecl && n->kind <= NodeKind::ImportDecl; }

  // The token of each part of a qualified name, found in turn from `from` (UINT32_MAX for a part
  // without one: `::`, an operator).
  std::vector<uint32_t> partTokens(const std::vector<Token>& tokens, const QualifiedName& name, uint32_t from, uint32_t end)
  {
    std::vector<uint32_t> out;
    end = std::min<uint32_t>(end, uint32_t(tokens.size()));
    for (const NamePart& part : name.parts)
    {
      uint32_t k = from;
      if (part.symbol != UINT32_MAX && part.special < 2)
        while (k < end && !sameIdentifier(tokens[k], part.symbol))
          ++k;
      else
        k = end;
      out.push_back(k < end ? k : UINT32_MAX);
      if (k < end)
        from = k + 1;
    }
    return out;
  }

  // The declarations a file's outline shows: namespaces, types, functions, variables, members.
  Span<Decl*> childrenOf(Decl* d)
  {
    switch (d->kind)
    {
    case NodeKind::NamespaceDecl: return static_cast<NamespaceDecl*>(d)->decls;
    case NodeKind::ClassDecl: return static_cast<ClassDecl*>(d)->members;
    case NodeKind::EnumDecl: return static_cast<EnumDecl*>(d)->enumerators;
    default: return {};
    }
  }

  // The function whose tokens hold `token`, searched through namespaces and classes.
  FunctionDecl* enclosingFunction(Span<Decl*> decls, uint32_t token)
  {
    for (Decl* d : decls)
    {
      if (token < d->token || (d->endToken && token >= d->endToken))
        continue;
      if (d->kind == NodeKind::FunctionDecl)
        return static_cast<FunctionDecl*>(d);
      if (d->kind == NodeKind::NamespaceDecl || d->kind == NodeKind::ClassDecl)
        if (FunctionDecl* f = enclosingFunction(childrenOf(d), token))
          return f;
      if (d->kind == NodeKind::EnumDecl)
        if (FunctionDecl* f = enclosingFunction(static_cast<EnumDecl*>(d)->members, token))
          return f;
    }
    return nullptr;
  }

  // The class or enum `This` names at `token`: a member function's (one defined outside its class
  // too), else the innermost one whose braces hold the token.
  Decl* enclosingType(GlobalScope* global, Span<Decl*> decls, uint32_t token, FunctionDecl* function)
  {
    if (function && global)
      if (Decl* c = global->owningClass(function))
        return c;
    for (Decl* d : decls)
    {
      if (token < d->token || (d->endToken && token >= d->endToken))
        continue;
      if (d->kind == NodeKind::NamespaceDecl)
        if (Decl* inner = enclosingType(global, childrenOf(d), token, nullptr))
          return inner;
      if (d->kind == NodeKind::ClassDecl)
      {
        Decl* inner = enclosingType(global, childrenOf(d), token, nullptr);
        return inner ? inner : d;
      }
      if (d->kind == NodeKind::EnumDecl)
        return d;
    }
    return nullptr;
  }

  // The namespace, class or enum a qualifier names: the nearest enclosing one of start so named.
  Decl* scopeNamed(Decl* start, uint32_t symbol)
  {
    for (Decl* d = start; d; d = d->parent)
      if ((d->kind == NodeKind::NamespaceDecl || d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl) && symbolOf(d) == symbol)
        return d;
    return nullptr;
  }

  // The built-in `super` of the class around a token (the parser's implicit `using super = FirstBase;`, design.md 23f), or
  // null: go to definition and hover take it to the base (superBase).
  Decl* implicitSuperAt(GlobalScope* global, const ParsedFile& file, uint32_t token, uint32_t symbol)
  {
    Decl* cls = enclosingType(global, file.decls, token, enclosingFunction(file.decls, token));
    if (global && cls)
      if (Decl* defined = global->definitionOf(cls))
        cls = defined;
    if (!cls || cls->kind != NodeKind::ClassDecl)
      return nullptr;
    for (Decl* m : static_cast<ClassDecl*>(cls)->members)
      if (m->kind == NodeKind::UsingAliasDecl && (m->flags & DF_Implicit) && static_cast<UsingAliasDecl*>(m)->name == symbol)
        return m;
    return nullptr;
  }

  // The namespaces, classes, enums and type aliases of a program by name: for a qualifier that names an
  // alias, whose target's parents do not lead back to it.
  using ScopesByName = std::unordered_map<uint32_t, std::vector<Decl*>>;

  // A qualified name's qualifiers as occurrences of the scopes they name (`Shape` in `Shape::area`),
  // the scopes found from the declaration the whole name is (and its class, for an out-of-line member).
  // A qualifier `This` (design.md 23c) is the class or enum around the code, wherever the rest is declared.
  void addQualifiers(std::vector<Occurrence>& out, const ParsedFile& file, const QualifiedName& name, Node* node, Decl* named,
                     GlobalScope* global, uint32_t from, uint32_t end, const std::unordered_map<const Decl*, Decl*>* statics, const ScopesByName* scopes)
  {
    const std::vector<Token>& tokens = *file.tokens;
    if (name.parts.size() < 2 || !named)
      return;
    std::vector<uint32_t> at = partTokens(tokens, name, from, end);
    Decl* start = named->parent;
    if (global && (named->kind == NodeKind::FunctionDecl || named->kind == NodeKind::VariableDecl))
      if (Decl* cls = global->owningClass(named))
        start = cls;
    // A static data member's out-of-line definition: its declaration's class.
    if (statics)
      if (auto found = statics->find(named); found != statics->end() && found->second->parent)
        start = found->second->parent;
    for (size_t i = name.parts.size() - 1; i-- > 0;)
    {
      if (at[i] == UINT32_MAX)
        continue;
      const Token& t = tokens[at[i]];
      std::string_view spelled = file.text.substr(t.offset, t.length);
      // (a qualifier `super` is the class's own alias of its first base: each one an occurrence of it, which until 2026-12-14
      // only the class's first one was, as the alias's name, found in a range that the parser ended at the class's `}`)
      if (spelled == "super" && i == 0)
      {
        if (Decl* alias = implicitSuperAt(global, file, at[i], name.parts[i].symbol))
          out.push_back({at[i], alias, node, false});
        break;
      }
      Decl* scope = spelled == "This" ? enclosingType(global, file.decls, at[i], enclosingFunction(file.decls, at[i]))
                                      : scopeNamed(start, name.parts[i].symbol);
      // Through an alias (`Shape::Confirm::yes`, Confirm naming a template's instance) the target's parents
      // do not lead to the qualifier: the one scope of that name, in the scope the next qualifier names.
      if (!scope && scopes)
        if (auto found = scopes->find(name.parts[i].symbol); found != scopes->end())
        {
          Decl* only = nullptr;
          size_t matching = 0;
          for (Decl* candidate : found->second)
            if (i == 0 ? !candidate->parent || candidate->parent->kind == NodeKind::NamespaceDecl : candidate->parent && symbolOf(candidate->parent) == name.parts[i - 1].symbol)
              only = candidate, ++matching;
          if (matching == 1)
            scope = only;
        }
      if (!scope)
        break; // (a using, an ambiguous name: left to the rename's check, which refuses what it cannot account for)
      out.push_back({at[i], scope, node, false});
      start = scope->parent;
    }
  }

  // A constructor's member initializers: each names a data member of its class, or a base class.
  void memberInitializers(std::vector<Occurrence>& out, const std::vector<Token>& tokens, FunctionDecl* f, GlobalScope& global)
  {
    if (f->ctorInits.empty())
      return;
    Decl* cls = global.owningClass(f);
    if (cls)
      if (Decl* defined = global.definitionOf(cls))
        cls = defined;
    if (!cls || cls->kind != NodeKind::ClassDecl)
      return;
    auto* c = static_cast<ClassDecl*>(cls);
    uint32_t from = f->token, end = f->body ? f->body->token : f->endToken;
    for (const FunctionDecl::CtorInit& init : f->ctorInits)
    {
      if (init.member.empty())
        continue;
      uint32_t symbol = init.member.last().symbol;
      Decl* named = nullptr;
      for (Decl* m : c->members)
        if (!named && m->kind == NodeKind::VariableDecl && symbolOf(m) == symbol)
          named = m;
      // (a base's name, its bases' too: `Wakeable(&this)` in a class whose base is StaticWakeable<3>)
      std::function<Decl*(ClassDecl*, int)> baseNamed = [&](ClassDecl* of, int depth) -> Decl*
      {
        for (const ClassDecl::Base& b : of->bases)
          if (b.type && b.type->kind == NodeKind::NamedType)
            if (Decl* base = static_cast<NamedType*>(b.type)->resolved; base && symbolOf(base) == symbol)
              return base;
        if (depth < 32)
          for (const ClassDecl::Base& b : of->bases)
            if (b.type && b.type->kind == NodeKind::NamedType)
              if (Decl* base = static_cast<NamedType*>(b.type)->resolved)
              {
                Decl* defined = global.definitionOf(base);
                defined = defined ? defined : base;
                if (defined->kind == NodeKind::ClassDecl)
                  if (Decl* found = baseNamed(static_cast<ClassDecl*>(defined), depth + 1))
                    return found;
              }
        return nullptr;
      };
      if (!named)
        named = baseNamed(c, 0);
      // Searched from the `:` on: the parameters come first and may be named as the members.
      uint32_t colon = from;
      while (colon < end && !(tokens[colon].is(P::Colon) && colon + 1 < tokens.size() && tokens[colon + 1].getKind() == TokenKind::Identifier))
        ++colon;
      for (uint32_t k = colon; named && k < end; ++k)
        if (sameIdentifier(tokens[k], symbol) && k + 1 < end && (tokens[k + 1].is(P::LParen) || tokens[k + 1].is(P::LBrace) || tokens[k + 1].is(P::Less)))
        {
          out.push_back({k, named, f, false});
          out.back().write = named->kind == NodeKind::VariableDecl; // (a member initialized; a base's name is a type)
          break;
        }
    }
  }

  // A resolved name's occurrence, and its qualifiers'.
  void addUse(const ParsedFile& file, GlobalScope* global, const ScopesByName* scopes, Node* n, std::vector<Occurrence>& into)
  {
    Decl* d = resolvedOf(n);
    if (!d)
      return;
    const std::vector<Token>& tokens = *file.tokens;
    uint32_t t = UINT32_MAX;
    if (n->kind == NodeKind::MemberExpr)
    {
      auto* m = static_cast<MemberExpr*>(n);
      uint32_t after = m->token;
      if (m->base)
        forEachNode(m->base, [&](Node* b) { after = std::max(after, b->token); });
      t = nameToken(tokens, m->member, after + 1, after + 64);
      if (t != UINT32_MAX)
        addQualifiers(into, file, m->member, n, d, global, after + 1, t + 1, nullptr, scopes); // (`this.Base::f()`)
    }
    else
    {
      const QualifiedName& q = n->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(n)->name : static_cast<NamedType*>(n)->name;
      t = nameToken(tokens, q, n->token, n->token + 64);
      if (t != UINT32_MAX)
        addQualifiers(into, file, q, n, d, global, n->token, t + 1, nullptr, scopes);
    }
    if (t != UINT32_MAX)
      into.push_back({t, d, n, false});
  }

  // The names the instances' copies of a file's nodes resolve (GlobalScope::forEachInstanceCopy), by token, each
  // token's in the copies' order.
  std::vector<Occurrence> copiedUses(const ParsedFile& file, GlobalScope* global, const ScopesByName* scopes, const std::vector<Node*>& copies)
  {
    std::vector<Occurrence> out;
    for (Node* copy : copies)
      forEachNode(copy, [&](Node* n) { if (!isDeclarationNode(n)) addUse(file, global, scopes, n, out); });
    std::stable_sort(out.begin(), out.end(), [](const Occurrence& a, const Occurrence& b) { return a.token < b.token; });
    return out;
  }

  // The distinct declarations among the copies' uses of one token: two instances' copies of one declaration (a local
  // variable, a class template's member) are one, the first in the source's order kept.
  std::vector<Decl*> distinctMeanings(const Occurrence* from, const Occurrence* to)
  {
    std::vector<Decl*> out;
    for (const Occurrence* o = from; o != to; ++o)
    {
      bool known = false;
      for (const Decl* d : out)
        if (d == o->decl || (d->kind == o->decl->kind && d->file == o->decl->file && d->token == o->decl->token))
          known = true;
      if (!known)
        out.push_back(o->decl);
    }
    std::sort(out.begin(), out.end(), [](const Decl* a, const Decl* b)
    {
      std::string_view pa = a->file ? std::string_view(a->file->path) : std::string_view(), pb = b->file ? std::string_view(b->file->path) : std::string_view();
      return pa != pb ? pa < pb : a->token < b->token;
    });
    return out;
  }

  // Overloads of one function: functions of one name in one scope (a class template's instances' copies of its
  // members are in the template).
  bool oneOverloadSet(const std::vector<Decl*>& decls)
  {
    for (Decl* d : decls)
      if (d->kind != NodeKind::FunctionDecl || symbolOf(d) != symbolOf(decls[0]) || symbolOf(d) == UINT32_MAX || !d->parent != !decls[0]->parent ||
          (d->parent && (d->parent->kind != decls[0]->parent->kind || d->parent->file != decls[0]->parent->file || d->parent->token != decls[0]->parent->token)))
        return false;
    return true;
  }

  // ---------------- reads and writes ----------------
  //
  // A use of a variable, a data member or a parameter is a write when it can change the value (references' and callers' access,
  // documentHighlight's kinds): the left side of an assignment (`=`, `+=` ...), the operand of `++` or `--`, the object of a
  // non-const member function or operator with no const one of its name and parameter count beside it (push_back, a String's
  // `<<`; not operator[], begin or find, which a non-const object calls to read too), an argument bound to a non-const lvalue
  // reference (a const argument of a template's `T&` is no write), the operand of `&` unless it is const, compared or bound to a
  // pointer to const (a parameter, a local), and std::move's argument. A write to a member of a value writes the value too
  // (`a.b.c = 1` writes c, b and a; `p->c = 1` reads p), as does one to an element (`a[i] = 1`, not through a pointer's `p[i]`)
  // or through a member function's non-const reference (`a.back() = 1`); a write through a local non-const reference
  // (`auto& r = this.x; r = 1;`, a range for's `auto& e`) writes what it refers to. Every other use is a read, a constructor's
  // argument too, and so is a use whose iterator or pointer is written through later (sort).

  bool isConstType(const Type* t) { return t && t->kind == NodeKind::ConstType && static_cast<const ConstType*>(t)->isConst; }

  // A non-const lvalue reference as written (`T&`, `auto&`; not `const T&`).
  bool isMutableReference(const Type* t)
  {
    return t && t->kind == NodeKind::LRefType && !isConstType(static_cast<const LRefType*>(t)->referenced);
  }

  Expr* unparenthesized(Expr* e)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<ParenExpr*>(e)->inner;
    return e;
  }

  // Whether an expression's type is const (an argument a template's `T&` takes as `const X&`).
  bool isConstValue(const Expr* e)
  {
    const Ty* t = e ? e->ty : nullptr;
    if (t && t->isReference())
      t = t->inner;
    return t && t->isConst;
  }

  struct WriteFinder
  {
    const SymbolTable* symbols;
    std::unordered_set<const Node*> written;
    std::vector<UnaryExpr*> addresses;                   // `&x`
    std::unordered_set<const Node*> readAddresses;       // `&x` bound to a pointer to const
    std::vector<std::pair<const Decl*, Expr*>> aliases;  // a local non-const reference and what it refers to
    std::unordered_map<const Decl*, std::vector<const Node*>> aliasUses;
    std::unordered_set<const CallExpr*> throughCalls;    // written through the reference it returns: `a.back() = 1`

    // Whether f's class has a const member function of f's name and parameter count beside it: a non-const object calls
    // the non-const one to read too (operator[], begin, find).
    bool hasConstTwin(const FunctionDecl* f)
    {
      const Decl* owner = f->parent;
      if (!owner || owner->kind != NodeKind::ClassDecl)
        return false;
      for (const Decl* m : static_cast<const ClassDecl*>(owner)->members)
        if (m != f && m->kind == NodeKind::FunctionDecl && (m->flags & DF_Const) && symbolOf(m) == symbolOf(f) &&
            static_cast<const FunctionDecl*>(m)->params.size() == f->params.size())
          return true;
      return false;
    }

    // A member function a non-const object's call writes it by.
    bool writesObject(const FunctionDecl* f)
    {
      return f->parent && f->parent->kind == NodeKind::ClassDecl && !(f->flags & (DF_Const | DF_Static)) && !hasConstTwin(f);
    }

    bool isStd(const FunctionDecl* f, const char* name)
    {
      const Decl* scope = f->parent;
      if (!symbols || !scope || scope->kind != NodeKind::NamespaceDecl)
        return false;
      if (symbolOf(f) == UINT32_MAX || symbolOf(scope) == UINT32_MAX)
        return false;
      return symbols->name(symbolOf(f)) == name && symbols->name(symbolOf(scope)) == "std";
    }

    // What a write to e writes: the name it is, and the value that holds it.
    void markWritten(Expr* e)
    {
      for (int depth = 0; e && depth < 64; ++depth)
        switch (e->kind)
        {
          case NodeKind::NameExpr:
            this->written.insert(e);
            return;
          case NodeKind::MemberExpr:
          {
            auto* m = static_cast<MemberExpr*>(e);
            this->written.insert(m);
            if (m->op != P::Dot)
              return; // (`p->c`, `p?->c`: the pointer is read)
            e = m->base;
            break;
          }
          case NodeKind::IndexExpr:
          {
            auto* x = static_cast<IndexExpr*>(e);
            const Ty* t = x->base ? x->base->ty : nullptr;
            if (t && t->isReference())
              t = t->inner;
            if (t && t->kind == TyKind::Pointer)
              return; // (`p[i]`: the pointer is read)
            e = x->base;
            break;
          }
          case NodeKind::ParenExpr:
            e = static_cast<ParenExpr*>(e)->inner;
            break;
          case NodeKind::CastExpr:
            e = static_cast<CastExpr*>(e)->operand;
            break;
          case NodeKind::NamedCastExpr:
            e = static_cast<NamedCastExpr*>(e)->operand;
            break;
          case NodeKind::ConditionalExpr:
          {
            auto* c = static_cast<ConditionalExpr*>(e);
            if (c->then)
              this->markWritten(c->then);
            e = c->else_;
            break;
          }
          case NodeKind::CallExpr:
          {
            // (a member function's non-const reference: `a.back() = 1` writes a)
            auto* c = static_cast<CallExpr*>(e);
            Expr* callee = unparenthesized(c->callee);
            if (Decl* called = callee ? resolvedOf(callee) : nullptr;
                called && called->kind == NodeKind::FunctionDecl && isMutableReference(static_cast<FunctionDecl*>(called)->returnType))
              this->throughCalls.insert(c);
            auto* m = callee && callee->kind == NodeKind::MemberExpr ? static_cast<MemberExpr*>(callee) : nullptr;
            auto* f = m && m->resolved && m->resolved->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(m->resolved)
                                                                                      : nullptr;
            if (!f || !isMutableReference(f->returnType) || m->op != P::Dot)
              return;
            e = m->base;
            break;
          }
          default:
            return;
        }
    }

    // An argument bound to parameter p: written when p is a non-const lvalue reference.
    void argument(const Decl* p, Expr* arg)
    {
      if (!p || p->kind != NodeKind::ParamDecl || !arg)
        return;
      const Type* t = static_cast<const ParamDecl*>(p)->type;
      if (isMutableReference(t) && !isConstValue(arg))
        this->markWritten(arg);
      else
        this->boundAddress(t, arg);
    }

    // e, when it is `&x`, a read.
    void readAddress(Expr* e)
    {
      if (Expr* a = unparenthesized(e); a && a->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(a)->isKeyword &&
                                        P(static_cast<UnaryExpr*>(a)->op) == P::Amp)
        this->readAddresses.insert(a);
    }

    // `&x` bound to a pointer to const (a parameter, a local) is a read.
    void boundAddress(const Type* t, Expr* e)
    {
      if (t && t->kind == NodeKind::PointerType && isConstType(static_cast<const PointerType*>(t)->pointee))
        this->readAddress(e);
    }

    // An operator function's call: a member's object (first) and parameter, or a free one's two parameters.
    void operatorCall(const FunctionDecl* f, bool member, Expr* first, Expr* second)
    {
      if (member)
      {
        if (this->writesObject(f))
          this->markWritten(first);
        if (second && !f->params.empty())
          this->argument(f->params[0], second);
        return;
      }
      if (!f->params.empty())
        this->argument(f->params[0], first);
      if (second && f->params.size() > 1)
        this->argument(f->params[1], second);
    }

    void call(CallExpr* c)
    {
      Expr* callee = unparenthesized(c->callee);
      Decl* d = callee ? resolvedOf(callee) : nullptr;
      if (!d || d->kind != NodeKind::FunctionDecl)
        return;
      auto* f = static_cast<FunctionDecl*>(d);
      if (callee->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(callee)->op == P::Dot && this->writesObject(f))
        this->markWritten(static_cast<MemberExpr*>(callee)->base);
      if (this->isStd(f, "move"))
      {
        if (c->args.size() == 1)
          this->markWritten(c->args[0]); // (moved from)
        return;
      }
      if (this->isStd(f, "forward"))
        return;
      for (size_t i = 0; i < c->args.size(); ++i)
      {
        const Decl* p = i < f->params.size() ? f->params[i] : nullptr;
        if (!p && !f->params.empty() && static_cast<const ParamDecl*>(f->params[f->params.size() - 1])->isPack)
          p = f->params[f->params.size() - 1];
        this->argument(p, c->args[i]);
      }
    }

    void visit(Node* n)
    {
      switch (n->kind)
      {
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(n);
          if (b->isKeyword)
            break;
          P op = P(b->op);
          if (op == P::Assign || op == P::PlusAssign || op == P::MinusAssign || op == P::StarAssign || op == P::SlashAssign ||
              op == P::PercentAssign || op == P::AmpAssign || op == P::PipeAssign || op == P::CaretAssign || op == P::ShlAssign ||
              op == P::ShrAssign)
            this->markWritten(b->lhs);
          else if (b->call == OperatorCall::Function && b->callee)
            this->operatorCall(b->callee, b->calleeMember, b->lhs, b->rhs);
          else if (op == P::EqEq || op == P::NotEq || op == P::Less || op == P::Greater || op == P::LessEq ||
                   op == P::GreaterEq || op == P::Spaceship)
          {
            this->readAddress(b->lhs); // (`&stack == &this.held`)
            this->readAddress(b->rhs);
          }
          break;
        }
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(n);
          if (u->isKeyword || u->implicitThis)
            break;
          P op = P(u->op);
          if (op == P::PlusPlus || op == P::MinusMinus)
            this->markWritten(u->operand);
          else if (u->call == OperatorCall::Function && u->callee)
            this->operatorCall(u->callee, u->calleeMember, u->operand, nullptr);
          else if (op == P::Amp)
            this->addresses.push_back(u);
          break;
        }
        case NodeKind::CallExpr:
          this->call(static_cast<CallExpr*>(n));
          break;
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(n);
          if (v->init && isMutableReference(v->type))
            this->aliases.push_back({v, v->init});
          else if (v->init)
            this->boundAddress(v->type, v->init);
          break;
        }
        case NodeKind::RangeForStmt:
        {
          auto* r = static_cast<RangeForStmt*>(n);
          if (r->var && r->var->kind == NodeKind::VariableDecl && isMutableReference(static_cast<VariableDecl*>(r->var)->type))
            this->aliases.push_back({r->var, r->range});
          break;
        }
        case NodeKind::NameExpr:
        {
          Decl* d = static_cast<NameExpr*>(n)->resolved;
          if (d && d->kind == NodeKind::VariableDecl && isMutableReference(static_cast<VariableDecl*>(d)->type))
            this->aliasUses[d].push_back(n);
          break;
        }
        default:
          break;
      }
    }

    // What the walk left for the end: the addresses taken (of what is not const, unless bound to a pointer to const),
    // the writes through local references (a reference's reference in turn).
    void finish()
    {
      for (UnaryExpr* u : this->addresses)
        if (!this->readAddresses.count(u) && !isConstValue(u->operand))
          this->markWritten(u->operand);
      std::unordered_set<const Decl*> done;
      for (bool more = true; more;)
      {
        more = false;
        for (const auto& [alias, target] : this->aliases)
        {
          auto uses = this->aliasUses.find(alias);
          if (done.count(alias) || uses == this->aliasUses.end())
            continue;
          if (std::any_of(uses->second.begin(), uses->second.end(), [&](const Node* u) { return this->written.count(u) != 0; }))
          {
            done.insert(alias);
            this->markWritten(target);
            more = true;
          }
        }
      }
    }
  };

  // One declaration for all of a function's, a class's or an enumeration's: a member's in-class declaration for its
  // out-of-line definition, a class's definition for its forward declarations.
  Decl* canonicalOf(GlobalScope& global, Decl* d)
  {
    if (d->kind == NodeKind::FunctionDecl)
      if (FunctionDecl* declared = global.declarationOf(static_cast<FunctionDecl*>(d)))
        return declared;
    if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
      if (Decl* defined = global.definitionOf(d))
        return defined;
    return d;
  }

  // The names in a file's lists of functions and classes as audiences (design.md 15, `private(Inserter::update, Belt)`): each
  // with its first token, that of its last part, and what it names, each function (every overload of the name) and class once
  // (canonicalOf), in the source's order.
  void forEachListed(const ParsedFile& file, GlobalScope& global,
                     const std::function<void(const QualifiedName& name, uint32_t from, uint32_t token, const std::vector<Decl*>& named)>& visit)
  {
    if (!file.tokens)
      return;
    global.forEachListedName(file, [&](const QualifiedName& name, uint32_t from, const std::vector<Decl*>& found)
    {
      std::vector<Decl*> named;
      for (Decl* d : found)
        if (Decl* one = canonicalOf(global, d); std::find(named.begin(), named.end(), one) == named.end())
          named.push_back(one);
      std::sort(named.begin(), named.end(), [](const Decl* a, const Decl* b)
                { return a->file != b->file ? a->file->path < b->file->path : a->token < b->token; });
      if (uint32_t token = listedNameToken(*file.tokens, name, from); !named.empty() && token != UINT32_MAX)
        visit(name, from, token, named);
    });
  }

  // Those names as occurrences, `Belt` and `drop` of `private(Belt::drop)`: a function's is the first of its overloads'.
  void listedUses(std::vector<Occurrence>& out, const ParsedFile& file, GlobalScope& global, const std::unordered_map<const Decl*, Decl*>* statics,
                  const ScopesByName* scopes)
  {
    const size_t before = out.size();
    forEachListed(file, global, [&](const QualifiedName& name, uint32_t from, uint32_t token, const std::vector<Decl*>& named)
    {
      addQualifiers(out, file, name, named[0], named[0], &global, from, token, statics, scopes);
      out.push_back({token, named[0], named[0], false, named.size() > 1});
    });
    for (size_t i = before; i < out.size(); ++i)
      out[i].listed = true;
  }

  // Every name in a file the compiler resolved, and every declaration's own name, by token.
  // copies: the instances' copies of the file's nodes (GlobalScope::forEachInstanceCopy), for the names a
  // template's own body leaves unresolved.
  std::vector<Occurrence> occurrencesIn(const ParsedFile& file, GlobalScope* global, const std::unordered_map<const Decl*, Decl*>* statics,
                                        const SymbolTable* symbols, const ScopesByName* scopes, const std::vector<Node*>* copies)
  {
    std::vector<Occurrence> out;
    if (!file.tokens)
      return out;
    const std::vector<Token>& tokens = *file.tokens;
    WriteFinder writes{symbols};
    forEachNode(file.decls, [&](Node* n)
    {
      writes.visit(n);
      if (isDeclarationNode(n))
      {
        Decl* d = static_cast<Decl*>(n);
        if (d->file == &file)
          if (uint32_t t = declarationNameToken(d); t != UINT32_MAX)
          {
            out.push_back({t, d, n, true});
            if (const QualifiedName* q = qualifiedNameOf(d))
              addQualifiers(out, file, *q, n, d, global, d->token, t + 1, statics, scopes);
          }
        if (d->kind == NodeKind::FunctionDecl && global && d->file == &file)
          memberInitializers(out, tokens, static_cast<FunctionDecl*>(d), *global);
        return;
      }
      addUse(file, global, scopes, n, out);
    });
    // The conditions that no declaration in the tree holds: an `if constexpr`'s at namespace or class scope, a false `when`'s, a
    // file's `requires`.
    if (!file.declarationConditions.empty())
    {
      std::vector<bool> known(tokens.size());
      for (const Occurrence& o : out)
        known[o.token] = true;
      std::vector<Occurrence> named;
      for (const ParsedFile::DeclarationCondition& c : file.declarationConditions)
        forEachNode(c.condition, [&](Node* n) { addUse(file, global, scopes, n, named); });
      for (const Occurrence& o : named)
        if (!known[o.token])
          out.push_back(o);
    }
    // A template's own body leaves unresolved the names that wait for its arguments (`Helper<S>::save(...)` in
    // a member template), which its instances' copies resolve: such a name means what every instance's copy
    // resolves it to, where they agree; where they call different overloads of one function, the first of them,
    // marked overloaded (go to definition lists them all); a name meaning one thing in one instance and another
    // in another means none.
    if (copies)
      for (Node* copy : *copies)
        forEachNode(copy, [&](Node* n) { writes.visit(n); });
    writes.finish();
    for (Occurrence& o : out)
      o.write = o.write || (!o.declaration && (o.decl->kind == NodeKind::VariableDecl || o.decl->kind == NodeKind::ParamDecl) &&
                            writes.written.count(o.node));
    if (global)
      listedUses(out, file, *global, statics, scopes);
    if (copies && !copies->empty())
    {
      std::vector<Occurrence> copied = copiedUses(file, global, scopes, *copies);
      for (Occurrence& o : copied)
        o.write = (o.decl->kind == NodeKind::VariableDecl || o.decl->kind == NodeKind::ParamDecl) && writes.written.count(o.node);
      std::vector<bool> known(tokens.size());
      for (const Occurrence& o : out)
        known[o.token] = true;
      for (size_t i = 0; i < copied.size();)
      {
        size_t j = i + 1;
        while (j < copied.size() && copied[j].token == copied[i].token)
          ++j;
        if (!known[copied[i].token])
        {
          std::vector<Decl*> meanings = distinctMeanings(&copied[i], copied.data() + j);
          Occurrence o = copied[i];
          o.decl = meanings[0];
          o.overloaded = meanings.size() > 1;
          for (size_t k = i; k < j; ++k)
            o.write = o.write || copied[k].write; // (written in some instance)
          if (meanings.size() == 1 || oneOverloadSet(meanings))
            out.push_back(o);
        }
        i = j;
      }
    }
    // A name the parser made (a suite's registration, a test's function) is at the place of the token
    // it was made like: its text there is not its name, so it is no occurrence (the suite's name was
    // a variable's, the registration's).
    if (symbols)
      out.erase(std::remove_if(out.begin(), out.end(), [&](const Occurrence& o)
      {
        const Token& token = tokens[o.token];
        return token.getKind() == TokenKind::Identifier && file.text.substr(token.offset, token.length) != symbols->name(token.id);
      }), out.end());
    std::sort(out.begin(), out.end(), [](const Occurrence& a, const Occurrence& b) { return a.token != b.token ? a.token < b.token : a.declaration > b.declaration; });
    for (size_t first = 0, i = 1; i < out.size(); ++i)
      if (out[i].token != out[first].token)
        first = i;
      else if (out[i].write && out[i].decl == out[first].decl)
        out[first].write = true; // (the one kept of a token's: written if any is)
    out.erase(std::unique(out.begin(), out.end(), [](const Occurrence& a, const Occurrence& b) { return a.token == b.token; }), out.end());
    return out;
  }

  // The token at a byte offset: the one it is in, or the one it ends (a cursor after a name).
  uint32_t tokenAt(const std::vector<Token>& tokens, size_t offset)
  {
    auto it = std::upper_bound(tokens.begin(), tokens.end(), offset, [](size_t o, const Token& t) { return o < t.offset; });
    if (it == tokens.begin())
      return UINT32_MAX;
    uint32_t k = uint32_t(it - tokens.begin()) - 1;
    // Right after a name and before what follows it (`total|(`): the name.
    if (offset == tokens[k].offset && k > 0 && tokens[k].getKind() != TokenKind::Identifier && tokens[k - 1].getKind() == TokenKind::Identifier &&
        size_t(tokens[k - 1].offset) + tokens[k - 1].length == offset)
      return k - 1;
    if (offset < size_t(tokens[k].offset) + tokens[k].length || (offset == size_t(tokens[k].offset) + tokens[k].length && tokens[k].getKind() == TokenKind::Identifier))
      return k;
    return UINT32_MAX;
  }

  // ---------------- the server ----------------

  struct Diagnostic
  {
    size_t line = 0, column = 0, length = 0; // line and column from 1 (column 0: unknown); length 0: the token there
    int severity = 1;                       // LSP: 1 error, 2 warning, 3 information
    std::string message;
  };

  // Which of a virtual function's family (overrideFamily) a question takes: the whole of it (references'), the function
  // and what it overrides (whose calls can run it), or the function alone.
  enum class Family : uint8_t { Whole, Upward, Alone };

  struct Server
  {
    // The cells checked before (a target and a configuration of build.kpp's), each with the build it
    // kept, so that switching back to one is incremental; the active cell's build is the process's
    // (main.cpp). At most keptCells in all, the least recently used ones dropped.
    struct Cell
    {
      std::shared_ptr<KeptState> kept;
      std::vector<std::string> arguments; // what it was built with: kept for those only
      size_t used = 0;
    };

    // What the queries keep about the kept program, made when first asked and forgotten at every
    // check (the program changes in place).
    struct Cache
    {
      struct Symbol
      {
        std::string name, lower, container;
        int kind;
        Decl* decl;
      };

      bool filesKnown = false;
      std::map<std::string, ParsedFile*> files;                          // by overlayKey
      std::unordered_map<const ParsedFile*, std::vector<Occurrence>> occurrences;
      std::unordered_map<const ParsedFile*, LineStarts> starts;
      bool referencesKnown = false;
      std::unordered_map<const Decl*, std::vector<std::pair<const ParsedFile*, uint32_t>>> references; // by canonical declaration
      // A construction of a class object (knowConstructions): where it is shown (for one in an
      // instance's body, where the program's code asked for the instance in the end), the class and the
      // arguments, as overload resolution sees them; copyInit: a copy-initialization (`T x = v;`, an
      // argument, a return), which no explicit constructor makes.
      struct Construction
      {
        const ParsedFile* file;
        uint32_t token;
        const Ty* cls;
        std::vector<const Ty*> args;
        bool copyInit;
      };
      bool constructionsKnown = false;
      std::vector<Construction> constructions;
      // An operator function a written operator calls (`a + b`, `-a`: the checker's callee), at the operator.
      struct OperatorUse
      {
        const ParsedFile* file;
        uint32_t token;
        const Decl* callee;
      };
      std::vector<OperatorUse> operatorUses;
      // A class object converted to another type (an initialization, an argument, a return, a
      // condition), for its conversion operators' references; contextualBool: a condition's.
      struct Conversion
      {
        const ParsedFile* file;
        uint32_t token;
        const Ty* from;
        const Ty* to;
        bool contextualBool;
      };
      std::vector<Conversion> conversions;
      std::vector<Symbol> symbols;
      bool symbolsKnown = false;
      bool derivedKnown = false;
      // A static data member's out-of-line definition (`int Shape::count = 2;`) to its in-class declaration.
      bool staticsKnown = false;
      bool scopesKnown = false;
      ScopesByName scopes;
      std::unordered_map<const Decl*, Decl*> staticDeclarations;
      std::unordered_map<const Decl*, std::vector<ClassDecl*>> derived; // direct derived classes, by the base's canonical declaration
      std::vector<ClassDecl*> dependentBases; // the class templates with a base that is a template parameter (`class Wrapped : public B`)
      // The classes written in functions, and by function the member functions of its own.
      bool localsKnown = false;
      std::vector<ClassDecl*> localClasses;
      std::unordered_map<const Decl*, std::vector<FunctionDecl*>> localFunctions;
      // What the queries that walk calls ask of the whole program (CallGraph::Shared), kept from one to the next.
      std::shared_ptr<void> callGraph;
      std::shared_ptr<void> callsTo; // the calls of the whole program by what they run (CallQueries::CallsTo)
      // The call graph's copies of functions it types again for each element of a `for constexpr` or an expansion, by the
      // instantiation's code.
      struct ElementCopy
      {
        std::mutex reading;
        bool made = false;
        FunctionDecl* code = nullptr; // null where there is none
        std::unordered_map<Decl*, Decl*> originals; // its local classes' functions, and those they are copies of
      };
      std::unordered_map<const FunctionDecl*, std::unique_ptr<ElementCopy>> elementCopies;
    };
    std::mutex elementCopiesMutex, startsMutex; // of cache.elementCopies and cache.starts


    // An open document's URI as the client sent it, another file's in the client's style (driveStyle).
    std::string uriOf(const std::string& key, const fs::path& path)
    {
      if (auto d = documents.find(key); d != documents.end())
        return d->second.uri;
      return pathToUri(path);
    }

    void respond(const Json& id, Json result)
    {
      send(Json::object().set("jsonrpc", "2.0").set("id", id).set("result", std::move(result)));
    }

    void respondError(const Json& id, int code, const std::string& message)
    {
      send(Json::object().set("jsonrpc", "2.0").set("id", id).set("error", Json::object().set("code", code).set("message", message)));
    }

    void notify(const char* method, Json params)
    {
      send(Json::object().set("jsonrpc", "2.0").set("method", method).set("params", std::move(params)));
    }

    void showMessage(int type, const std::string& message)
    {
      notify("window/showMessage", Json::object().set("type", type).set("message", message));
    }

    // What a check builds: the sources and options given after --lsp, else the workspace's build.kpp
    // project, else the workspace folder; always the front end alone, with columns in diagnostics.
    // The keys of initializationOptions, or of didChangeConfiguration's `kpp` (docs/editors.md), into
    // the cell wanted. `executable` is the old name of `target` (a target named in both: target's);
    // null in both is every target.
    void readOptions(const Json& options, ProjectCheck& wanted)
    {
      if (options.kind != Json::Object)
        return;
      if (options["configuration"].kind == Json::String)
        wanted.configuration = options["configuration"].text;
      bool targetSent = false;
      std::string target;
      for (const auto& [name, value] : options.members)
        if (name == "executable" || name == "target")
        {
          targetSent = true;
          if (value.kind == Json::String && (target.empty() || name == "target"))
            target = value.text;
        }
      if (targetSent)
        wanted.target = target;
      if (options["keptCells"].kind == Json::Number && options["keptCells"].number >= 1)
        keptCells = size_t(options["keptCells"].number);
      if (options["settings"].kind == Json::Object)
      {
        wanted.settings.clear();
        for (const auto& [name, value] : options["settings"].members)
        {
          std::string text;
          if (value.kind == Json::String)
            text = value.text;
          else
            write(value, text);
          wanted.settings.push_back({name, text});
        }
      }
      if (options["buildFile"].kind == Json::String)
      {
        fs::path fromUri = uriToPath(options["buildFile"].text);
        wanted.buildFile = fromUri.empty() ? options["buildFile"].text : fromUri.string();
      }
    }

    static std::string cellKey(const ProjectCheck& c) { return c.target + "\n" + c.configuration; }

    std::string cellName(const ProjectCheck& c) const
    {
      return (c.target.empty() ? std::string("every target") : c.target) + ", " + c.configuration;
    }

    // The cell wanted as build.kpp names it: its configuration by name, or by its Visual Studio name
    // (Visual Studio sends its solution configuration, `Debug|x64`), any case; a target and a
    // configuration build.kpp does not have are an error.
    bool resolveCell(ProjectCheck& wanted, const std::vector<ProjectCell>& cells, std::string& error)
    {
      std::string configuration = wanted.configuration.substr(0, wanted.configuration.find('|'));
      std::string found, configurations, targets;
      for (const ProjectCell& c : cells)
        if (c.configuration == configuration)
          found = c.configuration;
      auto sameIgnoringCase = [](const std::string& a, const std::string& b)
      { return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); }); };
      for (const ProjectCell& c : cells)
        if (found.empty() && (sameIgnoringCase(c.visualStudio, configuration) || sameIgnoringCase(c.configuration, configuration)))
          found = c.configuration;
      bool targetFound = wanted.target.empty(), pairFound = wanted.target.empty() && !found.empty();
      for (const ProjectCell& c : cells)
      {
        if (configurations.find(" " + c.configuration + ",") == std::string::npos)
          configurations += " " + c.configuration + ",";
        if (targets.find(" " + c.target + ",") == std::string::npos)
          targets += " " + c.target + ",";
        targetFound = targetFound || c.target == wanted.target;
        pairFound = pairFound || (c.target == wanted.target && c.configuration == found);
      }
      if (!configurations.empty())
        configurations.pop_back();
      if (!targets.empty())
        targets.pop_back();
      if (found.empty())
        error = "build.kpp has no configuration " + wanted.configuration + " (its configurations:" + configurations + ")";
      else if (!targetFound)
        error = "build.kpp has no target " + wanted.target + " (its targets:" + targets + ")";
      else if (!pairFound)
        error = "build.kpp has no configuration " + found + " of " + wanted.target;
      if (!error.empty())
        return false;
      wanted.configuration = found;
      return true;
    }

    // The active cell becomes key, checked with checkArguments: the active one's kept build is parked,
    // the new one's put back when it was made with these arguments (a change of settings or of
    // build.kpp's description builds it from scratch).
    void enterCell(const std::string& key)
    {
      if (key == activeCell && checkArguments == activeArguments)
        return;
      std::shared_ptr<KeptState> current = takeKeptState();
      if (key != activeCell && current && !activeArguments.empty())
        parkedCells[activeCell] = Cell{std::move(current), activeArguments, ++cellClock};
      else if (key == activeCell)
        log("the arguments of the cell changed: it is checked from scratch");
      current.reset(); // (freed here, if not parked)
      if (auto c = parkedCells.find(key); c != parkedCells.end())
      {
        if (c->second.arguments == checkArguments)
          putKeptState(std::move(c->second.kept));
        else
          log("the arguments of the cell changed since it was checked: it is checked from scratch");
        parkedCells.erase(c);
      }
      while (!parkedCells.empty() && parkedCells.size() + 1 > keptCells)
      {
        auto oldest = parkedCells.begin();
        for (auto c = parkedCells.begin(); c != parkedCells.end(); ++c)
          if (c->second.used < oldest->second.used)
            oldest = c;
        log("the kept build of %s is dropped (keptCells %zu)", oldest->first.substr(0, oldest->first.find('\n')).c_str(), keptCells);
        parkedCells.erase(oldest);
      }
      if (key != activeCell)
        cache = Cache();
      activeCell = key;
      activeArguments = checkArguments;
      dirty = true;
    }

    // What a check builds becomes wanted's cell (or the given sources, or the folder). False, with
    // error set, when build.kpp does not have that cell or does not describe the build: nothing
    // changes then.
    bool chooseArguments(const char* self, ProjectCheck wanted, std::string& error)
    {
      std::vector<std::string> args;
      std::string key;
      if (!explicitArguments.empty())
      {
        args.push_back(self);
        args.insert(args.end(), explicitArguments.begin(), explicitArguments.end());
      }
      else if (!workspace.empty() || !wanted.buildFile.empty())
      {
        std::vector<ProjectCell> cells;
        if (projectCells(workspace, wanted, cells, error))
        {
          if (!error.empty() || !resolveCell(wanted, cells, error) || (projectCheckArguments(workspace, wanted, args, error), !error.empty()))
          {
            log("%s", error.c_str());
            return false;
          }
          project = wanted;
          key = cellKey(project);
          projectCellsKnown = cells;
          // build.kpp's folder, found as kpp finds it (Visual Studio's root is a generated solution's
          // folder below it): hover gives the paths in it from there.
          projectFolder.clear();
          if (!wanted.buildFile.empty())
            projectFolder = fs::path(wanted.buildFile).parent_path();
          else
            for (fs::path at = workspace; !at.empty(); at = at.parent_path())
            {
              std::error_code ec;
              if (fs::exists(at / "build.kpp", ec))
              {
                projectFolder = at;
                break;
              }
              if (at == at.parent_path())
                break;
            }
          activeOptions.clear();
          for (const ProjectCell& c : cells)
            if (c.configuration == project.configuration && (project.target.empty() || c.target == project.target))
              for (const ProjectOption& o : c.options)
              {
                bool known = false;
                for (const ProjectOption& k : activeOptions)
                  known = known || (k.library == o.library && k.name == o.name);
                if (!known)
                  activeOptions.push_back(o);
              }
          log("the project of %s (build.kpp), %s", (projectFolder.empty() ? workspace : projectFolder).string().c_str(), cellName(project).c_str());
        }
        else
        {
          project = wanted;
          activeOptions.clear();
          args = {self, workspace.string()};
          log("no build.kpp at or above %s: its files are the program", workspace.string().c_str());
        }
      }
      else
      {
        log("no workspace folder and no sources given: nothing is checked");
        checkArguments.clear();
        enterCell("");
        return true;
      }
      // A check is the front end: what only code generation reads is left out.
      std::vector<std::string> kept;
      bool hasStd = false;
      for (size_t i = 0; i < args.size(); ++i)
      {
        if ((args[i] == "--exe" || args[i] == "--emit-llvm") && i + 1 < args.size())
        {
          log("%s %s left out: a check is the front end", args[i].c_str(), args[i + 1].c_str());
          ++i;
          continue;
        }
        if (args[i] == "--server" || args[i] == "--verify-incremental")
          continue;
        hasStd = hasStd || args[i] == "--std" || args[i] == "--no-std";
        kept.push_back(args[i]);
      }
      // Without --exe the standard library joins only when --std names it (main.cpp).
      if (!hasStd)
        kept.insert(kept.begin() + 1, {"--std", defaultStdlib(compilerPath()).string()});
      // --check: codegen's errors too (the checker's type errors are reported by codegen), nothing written.
      kept.insert(kept.begin() + 1, {"--quiet", "--diagnostic-columns", "--check"});
      // A program whose own files have test code is checked with --tests (testsChanged).
      if (testCells.count(key) && std::find(kept.begin(), kept.end(), "--tests") == kept.end())
        kept.push_back("--tests");
      checkArguments = kept;
      std::string line;
      for (const std::string& a : checkArguments)
        line += (line.empty() ? "" : " ") + a;
      log("checks build: %s", line.c_str());
      enterCell(key);
      return true;
    }

    Json cellJson(const ProjectCheck& c)
    {
      return Json::object().set("target", c.target.empty() ? Json(nullptr) : Json(c.target)).set("configuration", c.configuration);
    }

    // kpp/cells: build.kpp's cells and the active one (none without a build.kpp).
    Json cellList()
    {
      Json list = Json::array();
      std::vector<ProjectCell> cells;
      std::string error;
      bool isProject = explicitArguments.empty() && projectCells(workspace, project, cells, error) && error.empty();
      if (!error.empty())
        log("kpp/cells: %s", error.c_str());
      for (const ProjectCell& c : cells)
      {
        Json libraries = Json::array(); // its kpp libraries, each scoped (NAME::x) or unscoped (design.md 16)
        for (const ProjectLibrary& l : c.libraries)
          libraries.push(Json::object().set("name", l.name).set("unscoped", l.unscoped));
        list.push(Json::object().set("target", c.target).set("configuration", c.configuration).set("visualStudio", c.visualStudio)
                    .set("libraries", std::move(libraries)));
      }
      return Json::object().set("cells", std::move(list)).set("active", isProject && !activeCell.empty() ? cellJson(project) : Json(nullptr));
    }

    // The diagnostics in what a build printed, by file (overlayKey); lines without a place are logged.
    std::map<std::string, std::pair<fs::path, std::vector<Diagnostic>>> diagnosticsOf(const std::string& printed)
    {
      static const std::regex located("^(.*?):([0-9]+)(?::([0-9]+))?: (error|warning|note): (.*)$");
      static const std::regex quoted("\\(at '(.*)'\\)$");
      std::map<std::string, std::pair<fs::path, std::vector<Diagnostic>>> out;
      size_t start = 0;
      while (start < printed.size())
      {
        size_t end = printed.find('\n', start);
        std::string line = printed.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? printed.size() : end + 1;
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        std::smatch m;
        if (!std::regex_match(line, m, located))
        {
          if (line.find("error") != std::string::npos)
            log("%s", line.c_str());
          continue;
        }
        Diagnostic d;
        d.line = size_t(std::stoull(m[2].str()));
        d.column = m[3].matched ? size_t(std::stoull(m[3].str())) : 0;
        d.severity = m[4] == "error" ? 1 : m[4] == "warning" ? 2 : 3;
        d.message = m[5].str();
        std::smatch q;
        if (std::regex_search(d.message, q, quoted))
          d.length = q[1].length();
        fs::path path = m[1].str();
        auto& entry = out[overlayKey(path)];
        entry.first = path;
        entry.second.push_back(std::move(d));
      }
      return out;
    }

    Json diagnosticJson(const std::string& text, const LineStarts& starts, const Diagnostic& d)
    {
      size_t line = std::min(d.line == 0 ? 0 : d.line - 1, starts.size() - 1);
      size_t lineStart = starts[line];
      size_t lineEnd = line + 1 < starts.size() ? starts[line + 1] - 1 : text.size();
      if (lineEnd > lineStart && text[lineEnd - 1] == '\r')
        --lineEnd;
      size_t from = lineStart, to = lineEnd;
      if (d.column == 0)
        while (from < to && (text[from] == ' ' || text[from] == '\t'))
          ++from;
      else
      {
        from = std::min(lineStart + d.column - 1, lineEnd);
        to = from;
        if (d.length)
          to = std::min(from + d.length, lineEnd);
        else
          while (to < lineEnd && (isalnum((unsigned char)text[to]) || text[to] == '_'))
            ++to;
        if (to == from)
          to = std::min(from + 1, lineEnd);
      }
      return Json::object()
        .set("range", range(text, starts, from, to))
        .set("severity", d.severity)
        .set("source", "kpp")
        .set("message", d.message);
    }

    // Whether file is among cell's sources: under one of its roots (a folder, or the file itself) and
    // under none of what it leaves out.
    static bool cellHolds(const ProjectCell& cell, const fs::path& file)
    {
      std::string key = overlayKey(file);
      auto under = [&](const std::string& at)
      {
        std::string root = overlayKey(fs::path(at));
        while (!root.empty() && (root.back() == '/' || root.back() == '\\'))
          root.pop_back();
        return key == root || (key.size() > root.size() && key.compare(0, root.size(), root) == 0 && (key[root.size()] == '/' || key[root.size()] == '\\'));
      };
      return std::any_of(cell.roots.begin(), cell.roots.end(), under) && std::none_of(cell.excluded.begin(), cell.excluded.end(), under);
    }

    // A file opened that the cell checked does not compile, but another target's cell of the same
    // configuration does (a test runner's main beside the game's, a second executable's own files): that
    // cell is checked instead, so that the file has its colors, hover and navigation (kovarex,
    // 2026-11-10: tests\Main.kpp had none while the game was Visual Studio's startup project). Only when
    // a file is opened, never on a request, so that two files of two cells shown side by side do not
    // switch the cell back and forth; the client's next kpp/selectCell (another startup project or
    // configuration) chooses again. A file every cell has (most of a program's) keeps the cell.
    void checkOpenedInItsCell(const char* self, const fs::path& file)
    {
      if (activeCell.empty() || !explicitArguments.empty() || projectCellsKnown.empty())
        return;
      bool held = false;
      const ProjectCell* other = nullptr;
      for (const ProjectCell& c : projectCellsKnown)
      {
        if (c.configuration != project.configuration || !cellHolds(c, file))
          continue;
        if (project.target.empty() || c.target == project.target)
          held = true;
        else if (!other)
          other = &c;
      }
      if (held || !other)
        return;
      ProjectCheck wanted = project;
      wanted.target = other->target;
      std::string error, from = cellName(project);
      if (chooseArguments(self, wanted, error))
        log("%s is not among the sources of %s: %s is checked", file.string().c_str(), from.c_str(), cellName(project).c_str());
      else
        log("%s is not among the sources of %s, and %s: %s", file.string().c_str(), from.c_str(), other->target.c_str(), error.c_str());
    }

    // Builds the program as the documents are now and publishes what changed in its diagnostics.
    void check()
    {
      dirty = false;
      if (!activeCell.empty() && announcedCell != activeCell)
      {
        notify("kpp/activeCell", cellJson(project));
        announcedCell = activeCell;
      }
      if (checkArguments.empty())
      {
        cache = Cache();
        checkedDiagnostics.clear();
        return;
      }
      auto start = Clock::now();
      std::string out, err;
      std::vector<std::string> notes;
      bool programKept = false;
      int code = buildInThisProcess(compile, checkArguments, out, err, &notes, &programKept);
      // What the cache points into changes with the program, which a build changes in place. One that left it as it was
      // keeps it: a replay (no input changed: replayBuild), or an incremental check that found no file changed, as a
      // query from another environment gets (a replay's fingerprint counts each variable: `kpp query` in a shell beside
      // `kpp --mcp`, two sessions in one folder). Until 2026-12-03 each such check dropped the uses of every file, which
      // the next references or callers indexed again: 2 to 3 s on the game with 4 cores, each time the client changed.
      if (!programKept)
        cache = Cache();
      double seconds = std::chrono::duration<double>(Clock::now() - start).count();
      ++checks;
      if (!checkingAgain && testsChanged())
      {
        // (this check's results, of the program without its tests or with them, are not published)
        log("check %zu: %.3f s, exit %d, checked again %s --tests", checks, seconds, code, testCells.count(activeCell) ? "with" : "without");
        checkingAgain = true;
        check();
        checkingAgain = false;
        return;
      }
      auto found = diagnosticsOf(renderDiagnostics(err + out, false)); // (a compile server's are marked: source.hpp)
      size_t count = 0;
      std::map<std::string, Published> now;
      for (auto& [key, entry] : found)
      {
        std::string text;
        if (auto d = documents.find(key); d != documents.end())
          text = d->second.text;
        else
          readFile(entry.first, text);
        LineStarts starts(text);
        Json list = Json::array();
        for (const Diagnostic& d : entry.second)
          list.push(diagnosticJson(text, starts, d));
        count += entry.second.size();
        std::string uri = uriOf(key, entry.first);
        Json params = Json::object().set("uri", uri).set("diagnostics", std::move(list));
        std::string body;
        write(params, body);
        now[key] = {uri, body};
      }
      // Cleared under the URI they were published under: a file's that has none now, and a file's whose
      // diagnostics go by another URI now (opened since, by the client's URI), which to the client may be
      // another document's.
      for (const auto& [key, last] : published)
        if (auto n = now.find(key); n == now.end() || n->second.uri != last.uri)
        {
          Json params = Json::object().set("uri", last.uri).set("diagnostics", Json::array());
          notify("textDocument/publishDiagnostics", std::move(params));
        }
      for (const auto& [key, next] : now)
        if (auto last = published.find(key); last == published.end() || last->second.body != next.body)
        {
          JsonParser p{next.body};
          notify("textDocument/publishDiagnostics", p.value());
        }
      published = std::move(now);
      checkedDiagnostics = std::move(found);
      // A check that fails without a diagnostic (an argument it does not take, a library it cannot
      // find) would leave the editor showing a clean program: it is told, once per failure.
      std::string failure;
      if (code != 0 && count == 0)
      {
        std::string text = err + out;
        size_t from = text.find_first_not_of(" \r\n");
        failure = from == std::string::npos ? "exit " + std::to_string(code)
                                            : text.substr(from, text.find_first_of("\r\n", from) - from);
      }
      if (failure != shownFailure)
      {
        if (!failure.empty())
          showMessage(1, "kpp: the check failed with no diagnostic: " + failure);
        shownFailure = failure;
      }
      log("check %zu: %.3f s, exit %d, %zu diagnostics in %zu files; since the last: %zu changes, %zu requests answered from it, %zu cancelled",
          checks, seconds, code, count, published.size(), changesSinceCheck, answeredFromLast, cancelledRequests);
      changesSinceCheck = answeredFromLast = cancelledRequests = 0;
      for (const std::string& note : notes)
        log("  %s", note.c_str());
      sendInactiveRegions();
      // Semantic tokens are of the checked program: a client asks for them again after each check
      // (it may have asked before the first one, when there was nothing to answer).
      if (semanticTokensRefresh)
        send(Json::object().set("jsonrpc", "2.0").set("id", "kpp-refresh-" + std::to_string(++refreshes)).set("method", "workspace/semanticTokens/refresh"));
      if (semanticColors)
        notify("kpp/semanticTokensChanged", Json::object());
    }

    // Test code is checked too (docs/editors.md, "How it checks"): when the program's own files have a test or a suite
    // (ParsedFile::hasTestCode, set whether --tests parsed it or skipped it) and the cell was checked
    // without --tests, it is checked with it from now on; once none is left, without it again. A cell
    // given --tests itself (a library's) stays as it is. True when the cell's arguments changed, to be
    // checked again.
    bool testsChanged()
    {
      bool added = testCells.count(activeCell) != 0;
      if (!added && std::find(checkArguments.begin(), checkArguments.end(), "--tests") != checkArguments.end())
        return false;
      bool want = false;
      if (!withKeptProgram([&](const KeptProgram& program)
          {
            for (const ParsedFile* f : program.files)
              want = want || (f->hasTestCode && !f->isLibrary && !f->isImported && f->library.empty());
          }))
        return false;
      if (want == added)
        return false;
      if (want)
      {
        testCells.insert(activeCell);
        checkArguments.push_back("--tests");
      }
      else
      {
        testCells.erase(activeCell);
        checkArguments.erase(std::find(checkArguments.begin(), checkArguments.end(), "--tests"));
      }
      enterCell(activeCell);
      return true;
    }

    // ---- inactive code (docs/editors.md, "Inactive code") ----

    // One past a statement's last token: a block's closing brace, else the `;` that ends it.
    uint32_t statementEnd(const ParsedFile& f, Stmt* s)
    {
      const std::vector<Token>& tokens = *f.tokens;
      uint32_t n = uint32_t(tokens.size());
      // An implicit else: the statements after the if, to the block's `}` or the next case label.
      if (s->kind == NodeKind::BlockStmt && static_cast<BlockStmt*>(s)->implicitElse)
        return std::min(static_cast<BlockStmt*>(s)->endToken, n);
      if (s->token < n && tokens[s->token].is(P::LBrace))
      {
        int depth = 0;
        for (uint32_t t = s->token; t < n; ++t)
          if (tokens[t].is(P::LBrace))
            ++depth;
          else if (tokens[t].is(P::RBrace) && --depth == 0)
            return t + 1;
        return n;
      }
      uint32_t last = s->token;
      forEachNode(s, [&](Node* node) { last = std::max(last, node->token); });
      int depth = 0;
      for (uint32_t t = last; t < n; ++t)
      {
        if (tokens[t].is(P::LParen) || tokens[t].is(P::LBrace) || tokens[t].is(P::LBracket))
          ++depth;
        else if (tokens[t].is(P::RParen) || tokens[t].is(P::RBrace) || tokens[t].is(P::RBracket))
          --depth;
        else if (tokens[t].is(P::Semi) && depth <= 0)
          return t + 1;
      }
      return last + 1;
    }

    // The tokens [from, to) of a file its cell does not build: what the parser dropped (a false
    // `when` at namespace or class scope, a declaration-scope `if constexpr` branch not taken), and
    // what the walk decided in function bodies: an `if constexpr`'s discarded branch and a local's
    // false `when`. A template's own body is decided per instance and none of it is shown. In a `for
    // constexpr`, code is inactive only when no element takes it (kovarex, 2026-11-17): the walk's answers
    // over every element (IfStmt::constexprSeen, Decl::whenSeen), with those of each element's own copy of
    // the body (copyElementBodies), which has the original's tokens.
    std::vector<std::pair<uint32_t, uint32_t>> inactiveTokens(const ParsedFile& f)
    {
      std::vector<std::pair<uint32_t, uint32_t>> out = f.droppedTokens;
      const std::vector<Token>& tokens = *f.tokens;
      auto isWhenDecl = [](Node* n)
      { return n->kind == NodeKind::VariableDecl || n->kind == NodeKind::UsingAliasDecl || n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl; };
      std::unordered_map<uint32_t, uint8_t> copiedIfs, copiedWhens; // by token: what the copies decided
      std::function<void(Node*)> gatherCopies = [&](Node* n)
      {
        if (n->kind != NodeKind::ForConstexprStmt)
          return;
        for (Stmt* copy : static_cast<ForConstexprStmt*>(n)->elementBodies)
          forEachNode(copy, [&](Node* c)
          {
            if (c->kind == NodeKind::IfStmt)
              copiedIfs[c->token] |= static_cast<IfStmt*>(c)->constexprSeen;
            else if (isWhenDecl(c))
              copiedWhens[c->token] |= static_cast<Decl*>(c)->whenSeen;
            else
              gatherCopies(c);
          });
      };
      forEachNode(f.decls, gatherCopies);
      auto seen = [](std::unordered_map<uint32_t, uint8_t>& copied, Node* n, uint8_t own)
      {
        auto it = copied.find(n->token);
        return uint8_t(own | (it == copied.end() ? 0 : it->second));
      };
      forEachNode(f.decls, [&](Node* n)
      {
        if (n->kind == NodeKind::IfStmt)
        {
          auto* s = static_cast<IfStmt*>(n);
          uint8_t taken = s->isConstexpr ? seen(copiedIfs, s, s->constexprSeen) : 0;
          for (auto [branch, bit] : {std::pair<Stmt*, uint8_t>{s->then, 1}, {s->else_, 2}})
            if (taken && branch && !(taken & bit))
              out.push_back({branch->token, statementEnd(f, branch)});
        }
        else if (isWhenDecl(n))
        {
          // A local's false `when` (what a block may declare with one), from `when`: the declaration's
          // tokens begin after its parenthesized condition.
          auto* d = static_cast<Decl*>(n);
          if (!d->when || seen(copiedWhens, d, d->whenSeen) != 2)
            return;
          uint32_t from = d->token;
          if (from > 0 && tokens[from - 1].is(P::RParen))
          {
            int depth = 0;
            for (uint32_t t = from; t-- > 0;)
              if (tokens[t].is(P::RParen))
                ++depth;
              else if (tokens[t].is(P::LParen) && --depth == 0)
              {
                if (t > 0 && tokens[t - 1].is(Kw::when_))
                  from = t - 1;
                break;
              }
          }
          out.push_back({from, std::max(d->endToken, d->token + 1)});
        }
      });
      std::sort(out.begin(), out.end());
      std::vector<std::pair<uint32_t, uint32_t>> merged;
      for (const auto& r : out)
        if (!merged.empty() && r.first <= merged.back().second)
          merged.back().second = std::max(merged.back().second, r.second);
        else
          merged.push_back(r);
      return merged;
    }

    // textDocument/inactiveRegions for each open document whose regions changed (an empty list when
    // they went), to a client that takes them.
    void sendInactiveRegions()
    {
      if (!inactiveRegions)
        return;
      auto start = Clock::now();
      std::vector<std::pair<std::string, Json>> changed;
      onProgram([&](const KeptProgram& program)
      {
        for (const auto& [key, document] : documents)
        {
          Json regions = Json::array();
          if (ParsedFile* f = fileOf(program, document.uri); f && f->tokens && !f->tokens->empty())
          {
            const std::vector<Token>& tokens = *f->tokens;
            for (const auto& [from, to] : inactiveTokens(*f))
            {
              if (from >= to || to > tokens.size())
                continue;
              const Token& last = tokens[to - 1];
              regions.push(range(f->text, startsOf(f), tokens[from].offset, size_t(last.offset) + last.length));
            }
          }
          std::string body;
          write(regions, body);
          if (inactiveSent[key] != body)
          {
            inactiveSent[key] = body;
            changed.push_back({document.uri, std::move(regions)});
          }
        }
      });
      log("inactive regions: %zu open document(s), %zu changed, %.3f ms", documents.size(), changed.size(),
          std::chrono::duration<double, std::milli>(Clock::now() - start).count());
      for (auto& [uri, regions] : changed)
        notify("textDocument/inactiveRegions",
               Json::object().set("textDocument", Json::object().set("uri", uri)).set("regions", std::move(regions)));
    }

    // ---- queries (under withKeptProgram) ----

    template<typename F>
    void onProgram(F&& f)
    {
      withKeptProgram([&](const KeptProgram& program)
      {
        currentGlobal = program.global;
        currentProgram = &program;
        f(program);
        currentGlobal = nullptr;
        currentProgram = nullptr;
      });
    }

    const LineStarts& startsOf(const ParsedFile* f)
    {
      std::lock_guard lock(startsMutex); // (a query's threads ask it)
      auto found = cache.starts.find(f);
      if (found == cache.starts.end())
        found = cache.starts.emplace(f, LineStarts(f->text)).first;
      return found->second;
    }

    const std::vector<Occurrence>& occurrencesOf(const ParsedFile* f)
    {
      auto found = cache.occurrences.find(f);
      if (found == cache.occurrences.end())
      {
        std::vector<Node*> copies;
        if (currentGlobal)
          currentGlobal->forEachInstanceCopy(*f, [&](Node* copy, const Decl*) { copies.push_back(copy); });
        found = cache.occurrences.emplace(f, occurrencesIn(*f, currentGlobal, &knowStatics(), currentProgram ? currentProgram->symbols : nullptr, &knowScopes(), &copies)).first;
      }
      return found->second;
    }

    ParsedFile* fileOf(const KeptProgram& program, const std::string& uri)
    {
      if (!cache.filesKnown)
      {
        for (ParsedFile* f : program.files)
          if (!f->path.empty() && f->path[0] != '<')
            cache.files[overlayKey(f->path)] = f;
        cache.filesKnown = true;
      }
      auto found = cache.files.find(overlayKey(uriToPath(uri)));
      return found == cache.files.end() ? nullptr : found->second;
    }

    // The name at a request's position: its occurrence, or null.
    const Occurrence* occurrenceAt(const KeptProgram& program, const Json& params, const ParsedFile** fileOut = nullptr)
    {
      ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
      if (!f || !f->tokens)
        return nullptr;
      if (fileOut)
        *fileOut = f;
      size_t offset = offsetOf(f->text, startsOf(f), params["position"]);
      const std::vector<Occurrence>& list = occurrencesOf(f);
      if (uint32_t t = tokenAt(*f->tokens, offset); t != UINT32_MAX)
      {
        auto it = std::lower_bound(list.begin(), list.end(), t, [](const Occurrence& o, uint32_t token) { return o.token < token; });
        if (it != list.end() && it->token == t)
          return &*it;
      }
      // The tokens the parser wrote in place of a declaration (a flags declaration's class, design.md 27)
      // stand at the places of the tokens they were made like, out of the source's order, where the
      // search by offset misses the names among them: the name there, found among the file's names.
      const std::vector<Token>& tokens = *f->tokens;
      const Occurrence* after = nullptr;
      for (const Occurrence& o : list)
      {
        const Token& t = tokens[o.token];
        if (offset >= t.offset && offset < size_t(t.offset) + t.length)
          return &o;
        if (!after && offset == size_t(t.offset) + t.length) // (a cursor right after the name)
          after = &o;
      }
      return after;
    }

    Json tokenRange(const ParsedFile* f, uint32_t token)
    {
      const Token& t = (*f->tokens)[token];
      return range(f->text, startsOf(f), t.offset, size_t(t.offset) + t.length);
    }

    Json locationOf(const Decl* d)
    {
      if (!d->file || !d->file->tokens || d->file->path.empty() || d->file->path[0] == '<')
        return nullptr;
      uint32_t t = declarationNameToken(d);
      if (t == UINT32_MAX)
        t = std::min<uint32_t>(d->token, uint32_t(d->file->tokens->size() - 1));
      return Json::object().set("uri", uriOf(overlayKey(d->file->path), d->file->path)).set("range", tokenRange(d->file, t));
    }

    // Each class's static data members by their out-of-line definitions (the resolver links them the
    // other way only: definitionOf).
    const std::unordered_map<const Decl*, Decl*>& knowStatics()
    {
      if (cache.staticsKnown || !currentProgram)
        return cache.staticDeclarations;
      GlobalScope& global = *currentProgram->global;
      std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
      {
        for (Decl* d : decls)
          if (d->kind == NodeKind::NamespaceDecl)
            walk(static_cast<NamespaceDecl*>(d)->decls);
          else if (d->kind == NodeKind::ClassDecl)
          {
            for (Decl* m : static_cast<ClassDecl*>(d)->members)
              if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Static))
                if (Decl* defined = global.definitionOf(m); defined && defined != m)
                  cache.staticDeclarations.emplace(defined, m);
            walk(static_cast<ClassDecl*>(d)->members);
          }
      };
      for (ParsedFile* f : currentProgram->files)
        walk(f->decls);
      cache.staticsKnown = true;
      return cache.staticDeclarations;
    }

    // The program's namespaces, classes, enums and type aliases by name (ScopesByName).
    const ScopesByName& knowScopes()
    {
      if (cache.scopesKnown || !currentProgram)
        return cache.scopes;
      std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
      {
        for (Decl* d : decls)
        {
          if (d->kind != NodeKind::NamespaceDecl && d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl && d->kind != NodeKind::UsingAliasDecl)
            continue;
          if (uint32_t symbol = symbolOf(d); symbol != UINT32_MAX)
          {
            Decl* one = canonical(*currentProgram->global, d);
            std::vector<Decl*>& list = cache.scopes[symbol];
            if (std::find(list.begin(), list.end(), one) == list.end())
              list.push_back(one);
          }
          if (d->kind != NodeKind::UsingAliasDecl)
            walk(childrenOf(d));
        }
      };
      for (ParsedFile* f : currentProgram->files)
        walk(f->decls);
      cache.scopesKnown = true;
      return cache.scopes;
    }

    // One declaration for all of its declarations (canonicalOf), a static data member's in-class one for its out-of-line
    // definition too.
    Decl* canonical(GlobalScope& global, Decl* d)
    {
      if (d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->name.parts.size() > 1)
        if (auto found = knowStatics().find(d); found != knowStatics().end())
          return found->second;
      return canonicalOf(global, d);
    }

    const char* kindWord(const Decl* d)
    {
      bool member = d->parent && (d->parent->kind == NodeKind::ClassDecl);
      switch (d->kind)
      {
      case NodeKind::NamespaceDecl: return "namespace";
      case NodeKind::ClassDecl: return static_cast<const ClassDecl*>(d)->keyword == Kw::class_ ? "class" : static_cast<const ClassDecl*>(d)->keyword == Kw::union_ ? "union" : "struct";
      case NodeKind::EnumDecl: return static_cast<const EnumDecl*>(d)->isExplicitType ? "explicit type" : "enum";
      case NodeKind::EnumeratorDecl: return "enumerator";
      case NodeKind::FunctionDecl:
      {
        auto* f = static_cast<const FunctionDecl*>(d);
        if (!f->returnType && !f->name.empty() && f->name.last().special == 0)
          return "constructor";
        return member || f->name.parts.size() > 1 ? "member function" : "function";
      }
      case NodeKind::ParamDecl: return "parameter";
      case NodeKind::VariableDecl: return member ? "data member" : "variable";
      case NodeKind::UsingAliasDecl: return "type alias";
      case NodeKind::TemplateParamDecl: return "template parameter";
      default: return "declaration";
      }
    }

    // A kpp enum's built-in member (parser.cpp, addEnumBuiltins) or a typed union's Tag and tag(), as
    // it would be written: the parser makes them at the enum's (the union's) first token, with no text
    // of their own. Empty for any other declaration.
    std::string builtinText(const KeptProgram& program, const Decl* d)
    {
      if (std::string creator = creatorText(program, d); !creator.empty())
        return creator;
      // An explicit type's str() (parser.cpp: its tokens written at the declaration's `;` or `}`, all at that one place).
      if (d->kind == NodeKind::FunctionDecl && d->parent && d->parent->kind == NodeKind::EnumDecl &&
          static_cast<const EnumDecl*>(d->parent)->isExplicitType && d->file && d->file->tokens && d->endToken > d->token &&
          d->endToken <= d->file->tokens->size() && !static_cast<const FunctionDecl*>(d)->name.empty() &&
          (*d->file->tokens)[d->token].offset == (*d->file->tokens)[d->endToken - 1].offset &&
          program.symbols->name(static_cast<const FunctionDecl*>(d)->name.last().symbol) == "str")
        return "std::String str() const";
      // An enum's generated checkValid (its tokens the parser wrote, located at the enum's own).
      if (d->kind == NodeKind::FunctionDecl && d->parent && d->parent->kind == NodeKind::EnumDecl && d->file && d->file->tokens &&
          d->token < d->file->tokens->size() && d->parent->token < d->file->tokens->size() &&
          (*d->file->tokens)[d->token].offset == (*d->file->tokens)[d->parent->token].offset &&
          program.symbols->name(static_cast<const FunctionDecl*>(d)->name.last().symbol) == "checkValid")
        return "template<class Exception> " + declarationName(d->parent, *program.symbols) + " checkValid() const";
      if (!d->parent || d->token != d->parent->token)
        return {};
      if (d->parent->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(d->parent)->tagEnum)
      {
        auto* tag = static_cast<const EnumDecl*>(static_cast<const ClassDecl*>(d->parent)->tagEnum);
        if (d == tag)
          return std::string(tag->isClass ? "enum class Tag" : "enum Tag") + (tag->underlying ? " : " + underlyingText(d) : std::string());
        if (d->kind == NodeKind::FunctionDecl && program.symbols->name(static_cast<const FunctionDecl*>(d)->name.last().symbol) == "tag")
          return "Tag tag() const";
        return {};
      }
      if (d->parent->kind != NodeKind::EnumDecl)
        return {};
      std::string self = declarationName(d->parent, *program.symbols);
      switch (d->builtin)
      {
      case BUILTIN_EnumCount: return "static const int count";
      case BUILTIN_EnumValues: return "static const " + self + " values[]";
      case BUILTIN_EnumStr: return "const char* str() const";
      case BUILTIN_EnumEnumeratorName: return "const char* enumeratorName() const";
      case BUILTIN_EnumIsValid: return "bool isValid() const";
      case BUILTIN_EnumFromStr: return "static std::Optional<" + self + "> fromStr(const char* text)";
      default: break;
      }
      if (d->kind != NodeKind::UsingAliasDecl)
        return {};
      std::string type = underlyingText(d->parent);
      return "using UnderlyingType = " + (type.empty() ? std::string("int") : type);
    }

    // The alternative a union enum class's creator was written for (parser.cpp: at the alternative's name, design.md 8.5):
    // its index in the union's tag, -1 for any other declaration (a function of that name the union declares itself too).
    static int creatorIndex(const Decl* d)
    {
      if (d->kind != NodeKind::FunctionDecl || !d->parent || d->parent->kind != NodeKind::ClassDecl || !(d->flags & DF_Static))
        return -1;
      auto* u = static_cast<const ClassDecl*>(d->parent);
      auto* tag = u->tagEnum && u->tagEnum->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(u->tagEnum) : nullptr;
      if (!tag || !tag->isClass || static_cast<const FunctionDecl*>(d)->name.empty())
        return -1;
      uint32_t name = static_cast<const FunctionDecl*>(d)->name.last().symbol;
      const std::vector<Token>* tokens = u->file ? u->file->tokens : nullptr;
      for (size_t k = 0; k < tag->enumerators.size() && k < u->alternatives.size(); ++k)
      {
        auto* en = static_cast<const EnumeratorDecl*>(tag->enumerators[k]);
        // (written at the alternative's name: the same place in the text, at another token)
        if (en->name == name && tokens && d->token < tokens->size() && en->token < tokens->size() &&
            (*tokens)[d->token].offset == (*tokens)[en->token].offset)
          return int(k);
      }
      return -1;
    }

    // The tag's enumerator a union enum class's creator builds (`Action::Move(...)` is Action::Tag::Move's): the name
    // the two share, which a rename and references treat as one. Null for any other declaration.
    static Decl* creatorTag(const Decl* d)
    {
      int k = creatorIndex(d);
      return k < 0 ? nullptr : static_cast<const EnumDecl*>(static_cast<const ClassDecl*>(d->parent)->tagEnum)->enumerators[k];
    }

    // A union enum class's creator of an alternative (parser.cpp: written at the alternative's name, design.md
    // 8.5) as it would be written: `static Action Move(int)`, `static Action Stop()` for a void one. Empty for any
    // other declaration.
    std::string creatorText(const KeptProgram& program, const Decl* d)
    {
      int k = creatorIndex(d);
      if (k < 0)
        return {};
      auto* u = static_cast<const ClassDecl*>(d->parent);
      uint32_t name = static_cast<const FunctionDecl*>(d)->name.last().symbol;
      std::string self = declarationName(u, *program.symbols), alternative(program.symbols->name(name));
      auto* field = static_cast<const VariableDecl*>(u->alternatives[k]);
      if (field->voidAlternative)
        return "static " + self + " " + alternative + "()";
      std::string type;
      if (field->type && u->file && u->file->tokens && field->type->token < u->file->tokens->size())
      {
        const std::vector<Token>& tokens = *u->file->tokens;
        int depth = 0;
        for (uint32_t i = field->type->token; i < tokens.size() && i < field->type->token + 32; ++i)
        {
          if (tokens[i].is(P::Less))
            ++depth;
          else if (tokens[i].is(P::Greater))
            --depth;
          else if (depth == 0 && (tokens[i].is(P::Comma) || tokens[i].is(P::RBrace)))
            break;
          std::string_view text = u->file->text.substr(tokens[i].offset, tokens[i].length);
          if (!type.empty() && (std::isalnum((unsigned char)type.back()) || type.back() == '_') && (std::isalnum((unsigned char)text[0]) || text[0] == '_'))
            type += ' ';
          type += text;
        }
      }
      return "static " + self + " " + alternative + "(" + type + ")";
    }

    // The underlying type written after an enum's `:` (up to its `{` or inline(N)), empty when none is.
    std::string underlyingText(const Decl* e)
    {
      const Type* underlying = static_cast<const EnumDecl*>(e)->underlying;
      std::string type;
      if (underlying && e->file && e->file->tokens && underlying->token < e->file->tokens->size())
      {
        const std::vector<Token>& tokens = *e->file->tokens;
        for (uint32_t k = underlying->token; k < tokens.size() && k < underlying->token + 16; ++k)
        {
          std::string_view text = e->file->text.substr(tokens[k].offset, tokens[k].length);
          if (tokens[k].is(P::LBrace) || tokens[k].is(P::Semi) || text == "inline")
            break;
          type += text;
        }
      }
      return type;
    }

    // A later declarator of its declaration (`height` in `i32 width = 1, height = 2;`, `second` in `i32* first, * second;`):
    // the first token of its own declarator, after its `,`, and in baseEnd the end of the base type the declarators share,
    // the declaration's text before the first declarator's name and the pointers and references written there (parser.cpp,
    // stripSuffixes). UINT32_MAX for a first declarator and any other declaration.
    uint32_t laterDeclarator(const std::vector<Token>& tokens, const Decl* d, uint32_t& baseEnd)
    {
      uint32_t name = d->kind == NodeKind::VariableDecl ? declarationNameToken(d) : UINT32_MAX;
      if (name == UINT32_MAX || name <= d->token || name >= tokens.size())
        return UINT32_MAX;
      auto suffix = [](const Token& t) { return t.is(P::Star) || t.is(P::Amp) || t.is(P::AndAnd); };
      auto cv = [](const Token& t) { return t.is(Kw::const_) || t.is(Kw::volatile_); };
      uint32_t own = name;
      while (own > d->token && (suffix(tokens[own - 1]) || cv(tokens[own - 1])))
        --own;
      if (own <= d->token || !tokens[own - 1].is(P::Comma))
        return UINT32_MAX;
      // The first declarator's name: the first name outside brackets that a declarator's end follows.
      int depth = 0;
      uint32_t first = UINT32_MAX;
      for (uint32_t k = d->token; k + 1 < own && first == UINT32_MAX; ++k)
      {
        const Token& t = tokens[k];
        if (t.getKind() == TokenKind::Punctuator)
        {
          P p = P(t.id);
          if (p == P::LParen || p == P::LBracket || p == P::LBrace || p == P::Less)
            ++depth;
          else if (p == P::RParen || p == P::RBracket || p == P::RBrace || p == P::Greater)
            --depth;
          continue;
        }
        const Token& next = tokens[k + 1];
        if (depth == 0 && t.getKind() == TokenKind::Identifier &&
            (next.is(P::Assign) || next.is(P::Comma) || next.is(P::LBrace) || next.is(P::LBracket) || next.is(P::LParen) || next.is(P::Colon)))
          first = k;
      }
      if (first == UINT32_MAX)
        return UINT32_MAX;
      baseEnd = first;
      while (baseEnd > d->token + 1)
      {
        if (suffix(tokens[baseEnd - 1]))
        {
          --baseEnd;
          continue;
        }
        // (a pointer's own `* const`; `i32 const*`'s const is the base type's)
        uint32_t k = baseEnd;
        while (k > d->token + 1 && cv(tokens[k - 1]))
          --k;
        if (k == baseEnd || !tokens[k - 1].is(P::Star))
          break;
        baseEnd = k;
      }
      return own;
    }

    // A declaration as written, from its first token to its body or initializer, on one line: a type alias's type
    // is its declaration's, and a later declarator's text its declaration's base type and its own declarator.
    std::string declarationText(const KeptProgram& program, const Decl* d)
    {
      if (std::string builtin = builtinText(program, d); !builtin.empty())
        return builtin;
      if (!d->file || !d->file->tokens || d->file->tokens->empty())
        return declarationName(d, *program.symbols);
      const std::vector<Token>& tokens = *d->file->tokens;
      std::string_view text = d->file->text;
      std::string out;
      // The text from a to b, its spaces and line breaks one space, none before , ; ) ] or after ( [ (a class head's
      // bases on lines of their own, `final\n  : public A\n  , public B`, read `final : public A, public B`).
      auto spell = [&](size_t a, size_t b)
      {
        bool space = false;
        for (size_t i = a; i < b && i < text.size() && out.size() < 400; ++i)
        {
          char c = text[i];
          if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            space = !out.empty();
          else
          {
            if (space && c != ',' && c != ';' && c != ')' && c != ']' && out.back() != '(' && out.back() != '[')
              out += ' ';
            space = false;
            out += c;
          }
        }
      };
      uint32_t from = std::min<uint32_t>(d->token, uint32_t(tokens.size() - 1));
      uint32_t end = d->endToken > from ? std::min<uint32_t>(d->endToken, uint32_t(tokens.size())) : from + 1;
      if (d->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(d)->body)
        end = std::min(end, static_cast<const FunctionDecl*>(d)->body->token);
      // (a parameter or template parameter, which has no end of its own: to its name)
      if (d->endToken <= from && (d->kind == NodeKind::ParamDecl || d->kind == NodeKind::TemplateParamDecl))
        if (uint32_t name = declarationNameToken(d); name != UINT32_MAX && name > from && name < tokens.size())
          end = name + 1;
      uint32_t baseEnd = 0;
      if (uint32_t own = laterDeclarator(tokens, d, baseEnd); own != UINT32_MAX && own < end)
      {
        spell(tokens[from].offset, size_t(tokens[baseEnd - 1].offset) + tokens[baseEnd - 1].length);
        if (!tokens[own].is(P::Star) && !tokens[own].is(P::Amp) && !tokens[own].is(P::AndAnd))
          out += ' ';
        from = own;
      }
      int depth = 0;
      // (a constructor's member initializers are its definition's, not its declaration: it ends at its parameters' `)`)
      bool initializers = d->kind == NodeKind::FunctionDecl && !static_cast<const FunctionDecl*>(d)->ctorInits.empty();
      bool parameters = false; // (its parameter list closed)
      for (uint32_t k = from; k < end; ++k)
      {
        const Token& t = tokens[k];
        if (t.getKind() != TokenKind::Punctuator)
          continue;
        P p = P(t.id);
        if (p == P::LParen || p == P::LBracket || p == P::Less)
          ++depth;
        else if (p == P::RParen || p == P::RBracket || p == P::Greater)
        {
          --depth;
          parameters = parameters || (p == P::RParen && depth == 0);
        }
        if (initializers && parameters && depth == 0 && p == P::Colon)
        {
          end = k;
          break;
        }
        // A class's or enum's body, an initializer, the next declarator, the end.
        // (an explicit type's whole `using X = explicit u16`, design.md 33, and an alias's `using Count = u32`, not the
        // built-in `super`'s, written at its class's first base)
        bool whole = (d->kind == NodeKind::EnumDecl && static_cast<const EnumDecl*>(d)->isExplicitType) ||
                     (d->kind == NodeKind::UsingAliasDecl && tokens[d->token].is(Kw::using_));
        if (depth <= 0 && (p == P::LBrace || p == P::Semi || ((p == P::Assign || p == P::Comma) && d->kind != NodeKind::FunctionDecl && d->kind != NodeKind::ClassDecl && !whole)))
        {
          end = k;
          break;
        }
      }
      if (end <= from)
        end = from + 1;
      spell(tokens[from].offset, size_t(tokens[end - 1].offset) + tokens[end - 1].length);
      // A variable's or parameter's declared type when it was deduced.
      if ((d->kind == NodeKind::VariableDecl || d->kind == NodeKind::ParamDecl) && out.find("auto") != std::string::npos)
        if (const Ty* ty = d->cachedType.load())
          out += "  // " + program.global->types().toString(ty, program.symbols);
      return out;
    }

    // The first token of a declaration with what is written before its own first token (Decl::token): its template
    // headers (`template<class T>`, `template<class T> requires Small<T>`, a member template's two), its attributes
    // (`[[nodiscard]]`, `alignas(16)`, `__attribute__((...))`), `extern "C"`, `private`, `private(package)` and `when (...)`.
    uint32_t prefixedStart(const KeptProgram& program, const std::vector<Token>& tokens, const Decl* d)
    {
      // (the bracket that opens the one closing at close, UINT32_MAX for none)
      auto opening = [&](uint32_t close, P open, P shut)
      {
        int depth = 0;
        for (uint32_t k = close + 1; k-- > 0;)
          if (tokens[k].is(shut))
            ++depth;
          else if (tokens[k].is(open) && --depth == 0)
            return k;
        return UINT32_MAX;
      };
      uint32_t start = std::min<uint32_t>(d->token, uint32_t(tokens.size()));
      while (start > 0)
      {
        const Token& before = tokens[start - 1];
        if (before.is(Kw::private_))
        {
          --start;
          continue;
        }
        if (before.getKind() == TokenKind::String && start >= 2 && tokens[start - 2].is(Kw::extern_))
        {
          start -= 2;
          continue;
        }
        if (before.is(P::RBracket) && start >= 2 && tokens[start - 2].is(P::RBracket))
          if (uint32_t k = opening(start - 1, P::LBracket, P::RBracket); k != UINT32_MAX)
          {
            start = k;
            continue;
          }
        if (before.is(P::RParen))
          if (uint32_t k = opening(start - 1, P::LParen, P::RParen); k != UINT32_MAX && k > 0 &&
              (tokens[k - 1].is(Kw::when_) || tokens[k - 1].is(Kw::alignas_) || tokens[k - 1].is(Kw::private_) ||
               (tokens[k - 1].getKind() == TokenKind::Identifier && program.symbols->name(tokens[k - 1].id).substr(0, 2) == "__")))
          {
            start = k - 1;
            continue;
          }
        if (!d->isTemplate)
          break;
        // (a requires clause after the header: back to its `requires`, through no `;` and no brace)
        uint32_t k = start;
        while (k > 0 && start - k < 256 && !tokens[k - 1].is(Kw::requires_) && !tokens[k - 1].is(P::Semi) &&
               !tokens[k - 1].is(P::LBrace) && !tokens[k - 1].is(P::RBrace))
          --k;
        uint32_t header = k > 0 && tokens[k - 1].is(Kw::requires_) ? k - 1 : start;
        if (header == 0 || !tokens[header - 1].is(P::Greater))
          break;
        uint32_t open = opening(header - 1, P::Less, P::Greater);
        if (open == UINT32_MAX || open == 0 || !tokens[open - 1].is(Kw::template_))
          break;
        start = open - 1;
      }
      return start;
    }

    // A comment's text without its marks (`//`, `///`, `//!`, `/* */`, `/** */`, `/*!`, and the `<` after them that marks a
    // comment after its declaration), a block's later lines without their leading `*` and the indentation they share;
    // empty first and last lines dropped.
    static std::string commentText(std::string_view comment)
    {
      bool block = comment.substr(0, 2) == "/*";
      comment.remove_prefix(std::min<size_t>(2, comment.size()));
      if (block && comment.size() >= 2 && comment.substr(comment.size() - 2) == "*/")
        comment.remove_suffix(2);
      while (!comment.empty() && (comment[0] == (block ? '*' : '/') || comment[0] == '!'))
        comment.remove_prefix(1);
      if (!comment.empty() && comment[0] == '<')
        comment.remove_prefix(1);
      while (block && !comment.empty() && comment.back() == '*')
        comment.remove_suffix(1);
      std::vector<std::string_view> lines;
      size_t shared = std::string_view::npos;
      for (size_t from = 0;;)
      {
        size_t eol = comment.find('\n', from);
        std::string_view line = comment.substr(from, eol == std::string_view::npos ? std::string_view::npos : eol - from);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
          line.remove_suffix(1);
        if (from == 0 && !line.empty() && line[0] == ' ')
          line.remove_prefix(1);
        if (from > 0)
        {
          if (size_t star = line.find_first_not_of(" \t"); star != std::string_view::npos && line[star] == '*')
            line.remove_prefix(star + 1);
          if (size_t indent = line.find_first_not_of(" \t"); indent != std::string_view::npos)
            shared = std::min(shared, indent);
        }
        lines.push_back(line);
        if (eol == std::string_view::npos)
          break;
        from = eol + 1;
      }
      for (size_t i = 1; i < lines.size(); ++i)
        lines[i].remove_prefix(std::min(shared, lines[i].size()));
      while (!lines.empty() && lines.back().empty())
        lines.pop_back();
      size_t first = 0;
      while (first < lines.size() && lines[first].empty())
        ++first;
      std::string out;
      for (size_t i = first; i < lines.size(); ++i)
        (out += i > first ? "\n" : "") += lines[i];
      return out;
    }

    // A declaration's comment: the comments right above it (`//` lines, `/* */` and `/** */` blocks), with no empty line
    // between them or before it and none on the line of the code before them, then the comment after it on the line where
    // it ends (after its `,` or `;`; a variable's after its declaration's `;`, its later declarators on that line too), when
    // the declaration is written on that one line or the comment says it is the one before's (`/**<`, `///<`). Empty
    // for a declaration the compiler writes.
    std::string docComment(const KeptProgram& program, const Decl* d)
    {
      if (!d->file || !d->file->tokens || d->token >= d->file->tokens->size() || !builtinText(program, d).empty())
        return {};
      const std::vector<Token>& tokens = *d->file->tokens;
      std::string_view text = d->file->text;
      uint32_t first = prefixedStart(program, tokens, d);
      size_t at = tokens[first].offset;
      if (at > text.size())
        return {};
      auto lineBreaks = [&](size_t a, size_t b) { return b > a ? std::count(text.begin() + a, text.begin() + b, '\n') : 0; };
      auto ofTheOneBefore = [](std::string_view c) { return c.size() > 3 && (c[2] == '<' || ((c[2] == '*' || c[2] == '/' || c[2] == '!') && c[3] == '<')); };
      // The end of the code before it (the parser's own tokens carry a place before theirs: the last end before it).
      size_t codeEnd = 0;
      bool code = false;
      for (uint32_t k = first, n = 0; k-- > 0 && n < 512; ++n)
        if (size_t end = size_t(tokens[k].offset) + tokens[k].length; end <= at && end >= codeEnd)
        {
          codeEnd = end;
          code = true;
        }
      std::vector<std::pair<size_t, size_t>> comments;
      for (size_t i = codeEnd; i < at;)
      {
        if (text[i] == '/' && i + 1 < at && (text[i + 1] == '/' || text[i + 1] == '*'))
        {
          size_t close = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
          size_t end = std::min(close == std::string_view::npos ? text.size() : text[i + 1] == '/' ? close : close + 2, at);
          comments.emplace_back(i, end);
          i = end;
          continue;
        }
        if (!std::isspace((unsigned char)text[i]))
          comments.clear(); // (text no token shows)
        ++i;
      }
      size_t attached = comments.size(), limit = at;
      while (attached > 0)
      {
        auto [a, b] = comments[attached - 1];
        if (lineBreaks(b, limit) > 1 || (code && lineBreaks(codeEnd, a) == 0) || ofTheOneBefore(text.substr(a, b - a)))
          break;
        limit = a;
        --attached;
      }
      std::string out;
      for (size_t i = attached; i < comments.size(); ++i)
        (out += i > attached ? "\n" : "") += commentText(text.substr(comments[i].first, comments[i].second - comments[i].first));
      uint32_t name = declarationNameToken(d), last = d->token;
      if (d->endToken > d->token)
        last = std::min<uint32_t>(d->endToken, uint32_t(tokens.size())) - 1;
      else if (name != UINT32_MAX && name > d->token && name < tokens.size())
        last = name; // (a parameter's, which has no end of its own)
      if (d->kind == NodeKind::VariableDecl)
      {
        int depth = 0;
        for (uint32_t k = last + 1; k < tokens.size() && tokens[k].offset >= tokens[last].offset && lineBreaks(tokens[last].offset, tokens[k].offset) == 0; ++k)
        {
          const Token& t = tokens[k];
          if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
            ++depth;
          else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
            --depth;
          else if (depth == 0 && t.is(P::Semi))
          {
            last = k;
            break;
          }
          if (depth < 0)
            break;
        }
      }
      size_t p = size_t(tokens[last].offset) + tokens[last].length;
      while (p < text.size() && (text[p] == ' ' || text[p] == '\t' || text[p] == ',' || text[p] == ';'))
        ++p;
      if (p + 1 < text.size() && text[p] == '/' && (text[p + 1] == '/' || text[p + 1] == '*'))
      {
        size_t close = text[p + 1] == '/' ? text.find('\n', p) : text.find("*/", p + 2);
        size_t end = close == std::string_view::npos ? text.size() : text[p + 1] == '/' ? close : close + 2;
        std::string_view comment = text.substr(p, end - p);
        size_t start = tokens[name < tokens.size() ? name : d->token].offset;
        if (ofTheOneBefore(comment) || lineBreaks(start, p) == 0)
          (out += "\n") += commentText(comment);
      }
      // (an empty `//` line between paragraphs stays, none before or after them)
      out.erase(0, std::min(out.find_first_not_of('\n'), out.size()));
      while (!out.empty() && out.back() == '\n')
        out.pop_back();
      return out;
    }

    // Hover's code and emphasis: markdown's, or the text alone for a client of plain text.
    std::string code(const std::string& text) { return markdownHover ? "`" + text + "`" : text; }
    std::string emphasis(const std::string& text) { return markdownHover ? "*" + text + "*" : text; }

    // A config:: constant in the checked cell: a library option's value, who set it, its default
    // and description (build.kpp's description, ProjectCell::options); another constant's cell.
    std::string configNote(const std::string& name)
    {
      std::string cell = "the cell " + emphasis(cellName(project));
      for (const ProjectOption& o : activeOptions)
      {
        if (o.library + "::" + o.name != name)
          continue;
        std::string setBy = o.setBy; // (build.kpp's path in it from the project's folder)
        std::string folder = (projectFolder.empty() ? workspace : projectFolder).string() + "\\";
        if (auto at = std::search(setBy.begin(), setBy.end(), folder.begin(), folder.end(), [](char x, char y) { return tolower((unsigned char)x) == tolower((unsigned char)y); });
            !folder.empty() && at != setBy.end())
          setBy.erase(at, at + folder.size());
        std::string note = code(o.value) + " in " + cell + ", set by " + setBy + "; ";
        note += o.required ? "required" : "default " + code(o.defaultValue);
        note += ", " + o.type;
        if (!o.allowed.empty())
        {
          note += ", one of";
          for (size_t i = 0; i < o.allowed.size(); ++i)
            note += (i ? ", " : " ") + code(o.allowed[i]);
        }
        note += ". An option of the library " + o.library + ".";
        if (!o.description.empty())
          note += "\n\n" + o.description;
        return note;
      }
      return "As in " + cell + ".";
    }

    // A class's built-in `super` (the parser's implicit `using super = FirstBase;`, design.md 23f): the
    // class its first base names, as the base clause's name resolves (that name's occurrence), or null.
    Decl* superBase(const KeptProgram& program, const Decl* d)
    {
      if (d->kind != NodeKind::UsingAliasDecl || !(d->flags & DF_Implicit) || !d->file ||
          program.symbols->name(static_cast<const UsingAliasDecl*>(d)->name) != "super")
        return nullptr;
      const std::vector<Occurrence>& list = occurrencesOf(d->file);
      auto it = std::lower_bound(list.begin(), list.end(), d->token, [](const Occurrence& x, uint32_t t) { return x.token < t; });
      return it != list.end() && it->token == d->token ? it->decl : nullptr;
    }

    // The text of the tokens from `first` to its balanced `)` (sizeof's parentheses), or `first` alone.
    static std::string parenthesizedText(const ParsedFile* f, uint32_t first)
    {
      const std::vector<Token>& tokens = *f->tokens;
      size_t last = first;
      if (first + 1 < tokens.size() && tokens[first + 1].is(P::LParen))
        for (size_t i = first + 1, depth = 0; i < tokens.size(); ++i)
        {
          if (tokens[i].is(P::LParen))
            ++depth;
          else if (tokens[i].is(P::RParen) && --depth == 0)
          {
            last = i;
            break;
          }
        }
      return std::string(f->text.substr(tokens[first].offset, tokens[last].offset + tokens[last].length - tokens[first].offset));
    }

    // Hover of `sizeof(T)` or `alignof(T)`'s keyword: its value, from the code generator's layouts of the last check
    // (GlobalScope::classLayout; none while the program has errors that stop code generation, or in a template, whose
    // T has no value); of `static_assert`'s keyword: whether its condition holds, with a comparison's operand values.
    // Null when the token is none of them or no value is known.
    Json constantHover(const KeptProgram& program, const Json& params)
    {
      ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
      if (!f || !f->tokens)
        return Json();
      uint32_t t = tokenAt(*f->tokens, offsetOf(f->text, startsOf(f), params["position"]));
      if (t == UINT32_MAX)
        return Json();
      const Token& token = (*f->tokens)[t];
      if (!token.is(Kw::sizeof_) && !token.is(Kw::alignof_) && !token.is(Kw::static_assert_))
        return Json();
      Node* found = nullptr;
      forEachNode(f->decls, [&](Node* n)
      {
        if (!found && n->token == t && (n->kind == NodeKind::SizeofExpr || n->kind == NodeKind::StaticAssertDecl))
          found = n;
      });
      if (!found)
        return Json();
      GlobalScope* global = program.global;
      // The declaration it is written in, as the code generator evaluates it there (the static_assert's own, a
      // function, a variable's initializer): the last one starting before it, inside namespaces and classes.
      Decl* context = nullptr;
      for (Span<Decl*> decls = f->decls;;)
      {
        Decl* last = nullptr;
        for (Decl* d : decls)
          if (d->token <= t && d->file == f)
            last = d;
        if (!last)
          break;
        context = last;
        if (last->kind != NodeKind::NamespaceDecl && last->kind != NodeKind::ClassDecl)
          break;
        decls = childrenOf(last);
      }
      if (FunctionDecl* function = enclosingFunction(f->decls, t))
        context = function;
      if (!context)
        return Json();
      ConstHooks hooks;
      std::function<std::optional<int64_t>(const Ty*, bool)> layout = [&](const Ty* ty, bool alignment) -> std::optional<int64_t>
      {
        // As the code generator lays them out (Emitter::sizeOf, alignOf): its class layouts, the rest from the type.
        ty = global->types().unqualified(global->types().stripRef(ty));
        switch (ty->kind)
        {
          case TyKind::Bool: return 1;
          case TyKind::Char: case TyKind::Int: case TyKind::Float: return ty->bits / 8;
          case TyKind::Nullptr: case TyKind::Pointer: case TyKind::Function: return 8;
          case TyKind::Array:
          {
            std::optional<int64_t> inner = layout(ty->inner, alignment);
            return inner && !alignment ? std::optional<int64_t>(int64_t(ty->count) * *inner) : inner;
          }
          case TyKind::Enum:
          {
            const Ty* u = global->underlyingOf(ty);
            return u ? layout(u, alignment) : std::optional<int64_t>(4);
          }
          case TyKind::Class:
          {
            std::optional<std::pair<uint64_t, uint64_t>> known = global->classLayout(ty);
            return known ? std::optional<int64_t>(int64_t(alignment ? known->second : known->first)) : std::nullopt;
          }
          default: return std::nullopt; // (a member pointer, a closure, a vector: not shown)
        }
      };
      hooks.layout = layout;
      std::string value;
      auto shown = [&](const std::string& text) { return markdownHover ? "```kpp\n" + text + "\n```\n" : text + "\n"; };
      if (found->kind == NodeKind::SizeofExpr)
      {
        std::optional<ConstValue> v = global->evaluate(static_cast<Expr*>(found), f, context, TemplateArgs(), hooks);
        std::optional<std::string> number = v ? GlobalScope::constantNumberText(*v) : std::nullopt;
        if (!number)
          return Json();
        value = shown(parenthesizedText(f, t) + " == " + *number);
      }
      else
      {
        auto* s = static_cast<StaticAssertDecl*>(found);
        std::optional<ConstValue> v = s->cond ? global->evaluate(s->cond, f, context, TemplateArgs(), hooks) : std::nullopt;
        if (!v || !(v->isScalar() || v->isPointer()))
          return Json();
        std::string detail = GlobalScope::staticAssertFailure(s, [&](Expr* e) { return global->evaluate(e, f, context, TemplateArgs(), hooks); });
        value = shown(parenthesizedText(f, t)) + (v->truthy() ? "holds" : "fails") + detail;
      }
      return Json::object()
        .set("contents", Json::object().set("kind", markdownHover ? "markdown" : "plaintext").set("value", value))
        .set("range", tokenRange(f, t));
    }

    // A declaration's qualified name as GlobalScope::writtenName gives it, with the own name of a type alias, which it
    // gives as `?`.
    std::string qualifiedNameShown(const KeptProgram& program, Decl* d)
    {
      std::string name = program.global->writtenName(d);
      if (!name.empty() && name.back() == '?' && (name.size() == 1 || name[name.size() - 2] == ':'))
        if (uint32_t symbol = symbolOf(d); symbol != UINT32_MAX)
          name.replace(name.size() - 1, 1, program.symbols->name(symbol));
      return name;
    }

    Json hover(const Json& params)
    {
      Json result;
      onProgram([&](const KeptProgram& program)
      {
        if (Json constant = constantHover(program, params); constant.kind != Json::Null)
        {
          result = std::move(constant);
          return;
        }
        const ParsedFile* file = nullptr;
        const Occurrence* o = occurrenceAt(program, params, &file);
        if (!o)
          return;
        Decl* d = o->decl;
        // `super`: the first base it names (its class's hover), and that it is the built-in alias.
        std::string super;
        if (Decl* base = superBase(program, d))
        {
          const Decl* owner = d->parent;
          super = "\n\n" + code("super") + ", built in: the first base of " +
                  code(owner ? program.global->writtenName(const_cast<Decl*>(owner)) : std::string("its class")) + " (design.md 23f).";
          d = base;
        }
        std::string value = markdownHover ? "```kpp\n" + declarationText(program, d) + "\n```\n" : declarationText(program, d) + "\n";
        std::string where = kindWord(d);
        std::string qualified = qualifiedNameShown(program, d);
        if (!qualified.empty() && d->kind != NodeKind::ParamDecl && d->kind != NodeKind::TemplateParamDecl &&
            !(d->kind == NodeKind::VariableDecl && d->parent && d->parent->kind == NodeKind::FunctionDecl))
          where += " " + code(qualified);
        // An expression's type where the name is one (a function's name typed as its call's result is not
        // shown, nor a qualifier's: `Entity` in `Entity::count` is the class, the type is count's).
        if (!o->declaration && (o->node->kind == NodeKind::NameExpr || o->node->kind == NodeKind::MemberExpr) && d->kind != NodeKind::FunctionDecl &&
            d->kind != NodeKind::NamespaceDecl && d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl)
          if (const Ty* ty = static_cast<Expr*>(o->node)->ty)
            where += ", here of type " + code(program.global->types().toString(ty, program.symbols));
        value += where;
        if (o->overloaded)
          value += "\n\none of " + std::to_string(overloadsAt(program, file, o->token).size()) +
                   (o->listed ? " overloads the list names" : " overloads the template's instances call") + " (go to definition lists them)";
        if (qualified.rfind("config::", 0) == 0 && !activeCell.empty())
          value += "\n\n" + configNote(qualified.substr(8));
        value += super;
        // (none on this declaration: its canonical one's, a member's in-class declaration or a class's definition)
        std::string comment = docComment(program, d);
        if (Decl* one = canonical(*program.global, d); comment.empty() && one != d)
          comment = docComment(program, one);
        if (!comment.empty())
          value += "\n\n" + comment;
        result = Json::object()
                   .set("contents", Json::object().set("kind", markdownHover ? "markdown" : "plaintext").set("value", value))
                   .set("range", tokenRange(file, o->token));
      });
      return result;
    }

    // The overloads an overloaded occurrence names (Occurrence::overloaded), those its instances call or its list names, in the
    // source's order.
    std::vector<Decl*> overloadsAt(const KeptProgram& program, const ParsedFile* f, uint32_t token)
    {
      std::vector<Decl*> listed;
      forEachListed(*f, *program.global, [&](const QualifiedName&, uint32_t, uint32_t at, const std::vector<Decl*>& named)
      {
        if (at == token)
          listed = named;
      });
      if (!listed.empty())
        return listed;
      std::vector<Node*> copies;
      program.global->forEachInstanceCopy(*f, [&](Node* copy, const Decl*) { copies.push_back(copy); });
      std::vector<Occurrence> copied = copiedUses(*f, program.global, &knowScopes(), copies);
      auto from = std::lower_bound(copied.begin(), copied.end(), token, [](const Occurrence& x, uint32_t t) { return x.token < t; });
      auto to = std::upper_bound(from, copied.end(), token, [](uint32_t t, const Occurrence& x) { return t < x.token; });
      return distinctMeanings(copied.data() + (from - copied.begin()), copied.data() + (to - copied.begin()));
    }

    // definition: a class's definition, a member function's out-of-line definition, else the
    // declaration itself; declaration: a definition's in-class declaration. In a template's own body, where
    // its instances call different overloads, each of them.
    // The constructor a construction written with the class's name at token calls (`RidingState(direction)`,
    // `T{a}`, `new T(a)`): the one overload resolution gives it, when the class declares it; else null.
    Decl* constructorAt(const KeptProgram& program, const ParsedFile* file, uint32_t token)
    {
      std::vector<Cache::Construction> constructions;
      knowConstructions(program, file, &constructions);
      for (const Cache::Construction& c : constructions)
        if (c.token == token && !c.copyInit)
          if (FunctionDecl* chosen = program.global->chooseConstructor(c.cls, c.args, nullptr, nullptr, false))
            if (locationOf(chosen).kind != Json::Null)
              return chosen;
      return nullptr;
    }

    // A name in code the parser could not read (a line being typed, `RidingState(RidingState::|));`, a `return agui::iconButton`
    // with no `;` above the body it replaces), which the compiler resolved nowhere: what the name means there, by its spelling,
    // as completion finds it; after `A::B::`, the members of a scope so named: each overload of a function (go to definition
    // lists them). Empty when nothing is so named, or when names of more than one scope are (`A::f` of two scopes named A).
    std::vector<Decl*> declarationsByName(const KeptProgram& program, const ParsedFile* f, uint32_t token)
    {
      const std::vector<Token>& tokens = *f->tokens;
      if (tokens[token].getKind() != TokenKind::Identifier)
        return {};
      std::string_view name = program.symbols->name(tokens[token].id);
      if (token < 2 || !tokens[token - 1].is(P::ColonColon) || tokens[token - 2].getKind() != TokenKind::Identifier)
      {
        if (Decl* d = lookupBefore(program, f, tokens[token].id, token, enclosingFunction(f->decls, token)))
          return {d};
        return {};
      }
      std::string scope(program.symbols->name(tokens[token - 2].id));
      for (uint32_t j = token - 2; j >= 2 && tokens[j - 1].is(P::ColonColon) && tokens[j - 2].getKind() == TokenKind::Identifier; j -= 2)
        scope = std::string(program.symbols->name(tokens[j - 2].id)) + "::" + scope;
      knowSymbols(program);
      std::vector<Decl*> found;
      const std::string* container = nullptr;
      for (const Cache::Symbol& s : cache.symbols)
        if (s.name == name && s.container.size() >= scope.size() && s.container.compare(s.container.size() - scope.size(), scope.size(), scope) == 0 &&
            (s.container.size() == scope.size() || s.container.compare(s.container.size() - scope.size() - 2, 2, "::") == 0))
        {
          Decl* d = canonical(*program.global, s.decl);
          if (std::find(found.begin(), found.end(), d) != found.end())
            continue;
          if (container && *container != s.container) // (overloads are one scope's: two scopes', each with an f, is a guess)
            return {};
          container = &s.container;
          found.push_back(d);
        }
      return found;
    }

    Json definition(const Json& params, bool declaration)
    {
      Json result;
      onProgram([&](const KeptProgram& program)
      {
        const ParsedFile* file = nullptr;
        const Occurrence* o = occurrenceAt(program, params, &file);
        auto targetOf = [&](Decl* d)
        {
          if (declaration)
            return canonical(*program.global, d);
          Decl* defined = program.global->definitionOf(d);
          return defined ? defined : d;
        };
        if (!o)
        {
          if (!file || file->diagnostics.empty()) // (only in a file with parse errors: elsewhere no name is unresolved so)
            return;
          uint32_t t = tokenAt(*file->tokens, offsetOf(file->text, startsOf(file), params["position"]));
          if (t == UINT32_MAX)
            return;
          std::vector<Decl*> found = declarationsByName(program, file, t);
          if (found.size() == 1)
            result = locationOf(targetOf(found[0]));
          else if (found.size() > 1)
          {
            result = Json::array();
            for (Decl* d : found)
              if (Json at = locationOf(targetOf(d)); at.kind != Json::Null)
                result.push(std::move(at));
          }
          return;
        }
        if (o->overloaded)
        {
          result = Json::array();
          for (Decl* d : overloadsAt(program, file, o->token))
            if (Json at = locationOf(targetOf(d)); at.kind != Json::Null)
              result.push(std::move(at));
          return;
        }
        Decl* d = o->decl;
        if (Decl* base = superBase(program, d)) // (`super` is its first base: go to that class)
          d = base;
        // A class's name in a construction: the constructor it calls (kovarex, 2026-11-21).
        if (!o->declaration && d->kind == NodeKind::ClassDecl)
          if (Decl* constructor = constructorAt(program, file, o->token))
            d = constructor;
        result = locationOf(targetOf(d));
      });
      return result;
    }

    // Every file's names, grouped by the canonical declaration they are (on all threads).
    void knowReferences(const KeptProgram& program)
    {
      if (cache.referencesKnown)
        return;
      std::vector<const ParsedFile*> files;
      for (const ParsedFile* f : program.files)
        if (!cache.occurrences.count(f))
          files.push_back(f);
      std::vector<std::vector<Occurrence>> found(files.size());
      std::atomic<size_t> next{0};
      std::vector<std::thread> threads;
      const std::unordered_map<const Decl*, Decl*>* statics = &knowStatics();
      const ScopesByName* scopes = &knowScopes();
      std::unordered_map<const ParsedFile*, std::vector<Node*>> copies;
      program.global->forEachInstanceCopy([&](Node* copy, const Decl*, const ParsedFile& f) { copies[&f].push_back(copy); });
      for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t)
        threads.emplace_back([&]
        {
          for (size_t i; (i = next++) < files.size();)
          {
            auto c = copies.find(files[i]);
            found[i] = occurrencesIn(*files[i], program.global, statics, program.symbols, scopes, c == copies.end() ? nullptr : &c->second);
          }
        });
      for (std::thread& t : threads)
        t.join();
      for (size_t i = 0; i < files.size(); ++i)
        cache.occurrences.emplace(files[i], std::move(found[i]));
      std::unordered_map<Decl*, Decl*> canonicals;
      for (const ParsedFile* f : program.files)
        for (const Occurrence& o : cache.occurrences[f])
        {
          // (a function's name in an audience's list is every overload's)
          if (o.listed && o.overloaded)
          {
            for (Decl* overload : overloadsAt(program, f, o.token))
              cache.references[overload].push_back({f, o.token});
            continue;
          }
          auto [it, fresh] = canonicals.emplace(o.decl, nullptr);
          if (fresh)
            it->second = canonical(*program.global, o.decl);
          cache.references[it->second].push_back({f, o.token});
          // A call of a union enum class's creator is a use of its alternative's tag too (its declaration is the tag's own).
          if (!o.declaration)
            if (Decl* tag = creatorTag(it->second))
              cache.references[tag].push_back({f, o.token});
        }
      cache.referencesKnown = true;
    }

    // The creators a union enum class makes for the alternatives whose type is `type` (design.md 8.5: `{Move, Pos}`
    // gives `U::Move(args...)`, which builds a Pos): the functions the parser wrote at the alternative's name, not a
    // function of that name the union declares itself.
    std::vector<Decl*> creatorsOf(const KeptProgram& program, Decl* type)
    {
      std::vector<Decl*> out;
      for (const auto& [symbol, scopes] : knowScopes())
        for (Decl* scope : scopes)
        {
          if (scope->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(scope)->isTypedUnion || !scope->file || !scope->file->tokens)
            continue;
          auto* u = static_cast<ClassDecl*>(scope);
          if (!u->tagEnum || u->tagEnum->kind != NodeKind::EnumDecl)
            continue;
          Span<Decl*> tags = static_cast<EnumDecl*>(u->tagEnum)->enumerators;
          const std::vector<Token>& tokens = *u->file->tokens;
          for (size_t k = 0; k < u->alternatives.size() && k < tags.size(); ++k)
          {
            auto* alternative = static_cast<VariableDecl*>(u->alternatives[k]);
            if (!alternative->type || alternative->type->kind != NodeKind::NamedType)
              continue;
            Decl* named = static_cast<NamedType*>(alternative->type)->resolved;
            if (!named || canonical(*program.global, named) != type)
              continue;
            uint32_t tagSymbol = symbolOf(tags[k]);
            for (Decl* m : u->members)
              if (m->kind == NodeKind::FunctionDecl && symbolOf(m) == tagSymbol && m->token < tokens.size() && tags[k]->token < tokens.size() &&
                  tokens[m->token].offset == tokens[tags[k]->token].offset)
                out.push_back(canonical(*program.global, m));
          }
        }
      return out;
    }

    // The name at a token of f, or null.
    const Occurrence* occurrenceOf(const ParsedFile* f, uint32_t token)
    {
      const std::vector<Occurrence>& list = occurrencesOf(f);
      auto it = std::lower_bound(list.begin(), list.end(), token, [](const Occurrence& x, uint32_t t) { return x.token < t; });
      return it != list.end() && it->token == token ? &*it : nullptr;
    }

    // Whether the use at a token of f can change what it names (Occurrence::write).
    bool isWrite(const ParsedFile* f, uint32_t token)
    {
      const Occurrence* o = occurrenceOf(f, token);
      return o && o->write;
    }

    // Whether the name at a token of f is in an audience's list (Occurrence::listed), where nothing runs it.
    bool isListed(const ParsedFile* f, uint32_t token)
    {
      const Occurrence* o = occurrenceOf(f, token);
      return o && o->listed;
    }

    // The places that name d (a canonical declaration), as references lists them: its own uses and, with
    // withDeclarations, its declarations; a virtual function's family's (overrideFamily: which); a class's creators'
    // calls; a constructor's constructions, an operator function's operators, a conversion operator's conversions.
    std::vector<std::pair<const ParsedFile*, uint32_t>> usesOf(const KeptProgram& program, Decl* d, bool withDeclarations, Family which = Family::Whole)
    {
      std::vector<std::pair<const ParsedFile*, uint32_t>> result;
      knowReferences(program);
      // (by place: the parser copies a written token into what it writes itself, an anonymous struct alternative's
      // member types into its creator's parameters, at the same place)
      std::set<std::pair<const ParsedFile*, uint32_t>> listed;
      // A virtual function's are also those of what it overrides and of what overrides it (overrideFamily).
      std::vector<Decl*> family = overrideFamily(program, d, which);
      std::vector<std::pair<const ParsedFile*, uint32_t>> named;
      auto add = [&](Decl* member, bool declarations)
      {
        if (auto found = cache.references.find(member); found != cache.references.end())
          for (const auto& [f, token] : found->second)
          {
            const std::vector<Occurrence>& list = cache.occurrences[f];
            auto it = std::lower_bound(list.begin(), list.end(), token, [](const Occurrence& x, uint32_t t) { return x.token < t; });
            if (!declarations && it != list.end() && it->token == token && it->declaration)
              continue;
            if (listed.insert({f, (*f->tokens)[token].offset}).second)
              named.push_back({f, token});
          }
      };
      for (Decl* member : family)
        add(member, withDeclarations);
      // A class or enum a union enum class's alternative holds is also used where that alternative's creator is
      // called (`Action::Move(1, 2)` builds a Pos, as `Pos(1, 2)` would): the creator's calls.
      bool creators = false;
      if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl)
        for (Decl* creator : creatorsOf(program, d))
        {
          add(creator, false);
          creators = true;
        }
      if (family.size() > 1 || creators)
        std::sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first->path != b.first->path ? a.first->path < b.first->path : a.second < b.second; });
      result.insert(result.end(), named.begin(), named.end());
      // A constructor's uses are the constructions overload resolution gives it (knowConstructions),
      // written with the class's name or none (a conversion, a library's `new T(...)` for an emplace).
      if (d->kind == NodeKind::FunctionDecl && (d->flags & DF_Constructor))
      {
        GlobalScope& global = *program.global;
        TypeTable& types = global.types();
        Decl* cls = global.owningClass(d);
        if (cls)
          cls = canonical(global, cls);
        knowConstructions(program);
        std::vector<std::pair<const ParsedFile*, uint32_t>> constructions;
        for (const Cache::Construction& c : cache.constructions)
        {
          if (!cls || !c.cls->decl || canonical(global, c.cls->decl) != cls)
            continue;
          FunctionDecl* chosen = global.chooseConstructor(c.cls, c.args, nullptr, nullptr, c.copyInit);
          if (!chosen || canonical(global, chosen) != d)
            continue;
          // A copy or move (an object of the class itself) is the class's copy or move, which the
          // compiler makes itself when the class declares none: never another constructor's use
          // through a conversion operator (`operator i32()` and `T(i32)`).
          auto classDecl = [&](const Ty* t) -> Decl*
          {
            t = t ? types.unqualified(types.stripRef(t)) : nullptr;
            return t && t->kind == TyKind::Class && t->decl ? canonical(global, t->decl) : nullptr;
          };
          if (c.args.size() == 1 && classDecl(c.args[0]) == cls)
          {
            const Ty* ft = global.typeOfDecl(chosen);
            if (!ft || ft->kind != TyKind::Function || ft->args.size() != 1 || classDecl(ft->args[0]) != cls)
              continue;
          }
          if (listed.insert({c.file, c.token}).second)
            constructions.push_back({c.file, c.token});
        }
        // (by file and place: the instances' come in their tables' order)
        std::sort(constructions.begin(), constructions.end(), [](const auto& a, const auto& b) { return a.first->path != b.first->path ? a.first->path < b.first->path : a.second < b.second; });
        result.insert(result.end(), constructions.begin(), constructions.end());
      }
      // An operator function's uses are the operators that call it (`a + b`), a conversion
      // operator's the conversions it makes (`T x = object`, `f(object)`, `if (object)`).
      const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name : nullptr;
      uint8_t special = name && !name->empty() ? name->last().special : 0;
      if (special == 2 || special == 3)
      {
        GlobalScope& global = *program.global;
        knowConstructions(program);
        std::vector<std::pair<const ParsedFile*, uint32_t>> uses;
        if (special == 2)
          for (const Cache::OperatorUse& u : cache.operatorUses)
            if (canonical(global, const_cast<Decl*>(u.callee)) == d && listed.insert({u.file, u.token}).second)
              uses.push_back({u.file, u.token});
        if (special == 3)
          for (const Cache::Conversion& c : cache.conversions)
          {
            FunctionDecl* chosen = global.chooseConversion(c.from, c.to, GlobalScope::ConversionKind::ToType, false, nullptr, nullptr, c.contextualBool);
            if (chosen && canonical(global, chosen) == d && listed.insert({c.file, c.token}).second)
              uses.push_back({c.file, c.token});
          }
        std::sort(uses.begin(), uses.end(), [](const auto& a, const auto& b) { return a.first->path != b.first->path ? a.first->path < b.first->path : a.second < b.second; });
        result.insert(result.end(), uses.begin(), uses.end());
      }
      return result;
    }

    Json references(const Json& params)
    {
      Json result = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        const Occurrence* o = occurrenceAt(program, params);
        if (!o)
          return;
        for (const auto& [f, token] : usesOf(program, canonical(*program.global, o->decl), params["context"]["includeDeclaration"].boolean))
          result.push(Json::object().set("uri", uriOf(overlayKey(f->path), f->path)).set("range", tokenRange(f, token)));
      });
      return result;
    }

    // What a scan of a body or a file's declarations finds: scanConstructions'.
    struct Scanned
    {
      std::vector<Cache::Construction> constructions;
      std::vector<Cache::OperatorUse> operators;
      std::vector<Cache::Conversion> conversions;
    };

    // The constructions written in a body or a file's declarations; `at`: the place they are shown
    // at instead (an instance's request), null for where they are.
    static void scanConstructions(GlobalScope& global, Scanned& out, const ParsedFile& file, Node* root, Span<Decl*> decls, const ParsedFile* atFile, uint32_t atToken)
    {
      TypeTable& types = global.types();
      auto classOf = [&](const Ty* t) -> const Ty*
      {
        t = t ? types.unqualified(types.stripRef(t)) : nullptr;
        if (!t || t->kind != TyKind::Class || !t->isKnown() || t->isBraceList() || types.isDependent(t))
          return nullptr;
        return t;
      };
      // The arguments' types (a pack's expansion gives its elements), false when one is not known.
      auto typesOf = [&](Span<Expr*> args, std::vector<const Ty*>& out)
      {
        for (Expr* a : args)
        {
          if (!a || !a->ty || !a->ty->isKnown() || types.isDependent(a->ty))
            return false;
          if (a->ty->kind == TyKind::Pack)
          {
            for (const Ty* t : a->ty->args)
            {
              if (!t || !t->isKnown())
                return false;
              out.push_back(t);
            }
            continue;
          }
          out.push_back(argumentType(a, a->ty, types));
        }
        return true;
      };
      // `T{a, b}` and `new T{a}` hold their arguments in a brace list.
      auto unbraced = [](Span<Expr*> args) { return args.size() == 1 && args[0] && args[0]->kind == NodeKind::BraceInitExpr ? static_cast<BraceInitExpr*>(args[0])->args : args; };
      // The token of a written type's name (its last part), else the node's own.
      auto typeToken = [](const ParsedFile& file, Type* type, uint32_t fallback)
      {
        if (type && type->kind == NodeKind::NamedType && file.tokens)
          if (uint32_t t = nameToken(*file.tokens, static_cast<NamedType*>(type)->name, type->token, type->token + 64); t != UINT32_MAX)
            return t;
        return fallback;
      };
      // A function's parameter types, for the conversions of its arguments (none for a template's).
      auto parameterTypes = [&](FunctionDecl* f, std::vector<const Ty*>& out)
      {
        if (!f || !f->templateParams.empty())
          return false;
        const Ty* ft = global.typeOfDecl(f);
        if (!ft || ft->kind != TyKind::Function)
          return false;
        out.assign(ft->args.begin(), ft->args.end());
        return true;
      };
      // A value of type `from` (expression e) initializing an object of type `to`: a construction when
      // `to` is a class `from` is not.
      auto conversion = [&](Scanned& out, const ParsedFile& file, Expr* e, const Ty* to, uint32_t token)
      {
        if (!e || !e->ty || !e->ty->isKnown() || e->ty->kind == TyKind::Pack || types.isDependent(e->ty) || !to || types.isDependent(to))
          return;
        const Ty* cls = classOf(to);
        const Ty* from = classOf(e->ty);
        if (from && from != cls && types.unqualified(types.stripRef(to))->kind != TyKind::Class)
          out.conversions.push_back({&file, token, from, types.unqualified(types.stripRef(to)), false}); // by a conversion operator
        if (!cls || from == cls)
          return;
        if (to->isReference() && !to->inner->isConst)
          return; // (a non-const reference binds no temporary)
        out.constructions.push_back({&file, token, cls, {argumentType(e, e->ty, types)}, true});
      };
      std::unordered_set<const Node*> done; // (a variable's direct initialization, counted as the variable's)
      auto add = [&](uint32_t token, const Ty* cls, std::vector<const Ty*> args, bool copyInit)
      {
        if (cls)
          out.constructions.push_back({atFile ? atFile : &file, atFile ? atToken : token, cls, std::move(args), copyInit});
      };
      // A condition: a class object converted to bool by its (explicit too) operator bool.
      auto condition = [&](Node* c)
      {
        if (!atFile && c && c->kind >= NodeKind::NameExpr && static_cast<Expr*>(c)->ty) // (an expression: a condition may declare)
          if (const Ty* from = classOf(static_cast<Expr*>(c)->ty))
            out.conversions.push_back({&file, c->token, from, types.boolType(), true});
      };
      auto each = [&](Node* n)
      {
        switch (n->kind)
        {
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(n);
          if (!v->init)
            return;
          uint32_t name = declarationNameToken(v);
          if (name == UINT32_MAX)
            name = v->token;
          std::vector<const Ty*> args;
          if (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
          {
            done.insert(v->init); // `T x(a)`
            if (typesOf(static_cast<FunctionalCastExpr*>(v->init)->args, args))
              add(name, classOf(v->init->ty), args, false);
          }
          else if (v->init->kind == NodeKind::BraceInitExpr)
          {
            done.insert(v->init); // `T x{a}`, `T x = {a}`
            if (!atFile && v->templateParams.empty() && typesOf(static_cast<BraceInitExpr*>(v->init)->args, args))
              add(name, classOf(global.typeOfDecl(v)), args, !v->bracedInit);
          }
          else if (!atFile && v->templateParams.empty() && v->kind == NodeKind::VariableDecl)
            conversion(out, file, v->init, global.typeOfDecl(v), v->init->token); // `T x = a`
          return;
        }
        case NodeKind::FunctionalCastExpr:
        {
          auto* c = static_cast<FunctionalCastExpr*>(n);
          std::vector<const Ty*> args;
          if (!done.count(c) && typesOf(c->braced ? unbraced(c->args) : c->args, args))
            add(typeToken(file, c->type, c->token), classOf(c->ty), args, false);
          return;
        }
        case NodeKind::NewExpr:
        {
          auto* e = static_cast<NewExpr*>(n);
          std::vector<const Ty*> args;
          if (e->ty && e->ty->kind == TyKind::Pointer && typesOf(e->braced ? unbraced(e->args) : e->args, args))
            add(typeToken(file, e->type, e->token), classOf(e->ty->inner), args, false);
          return;
        }
        case NodeKind::IndexExpr:
        {
          // `box[1]` of a class's operator[]
          auto* i = static_cast<IndexExpr*>(n);
          if (i->callee)
            out.operators.push_back({atFile ? atFile : &file, atFile ? atToken : i->token, i->callee});
          return;
        }
        case NodeKind::CallExpr:
        {
          auto* c = static_cast<CallExpr*>(n);
          // `box(2)` of a class's operator()
          if (c->callOperator)
            out.operators.push_back({atFile ? atFile : &file, atFile ? atToken : c->token, c->callOperator});
          if (atFile)
            return;
          Decl* callee = c->callee ? resolvedOf(c->callee) : nullptr;
          if (callee && callee->kind == NodeKind::ClassDecl)
          {
            // `T(a)` read as a call of the class
            std::vector<const Ty*> args;
            uint32_t token = c->callee->kind == NodeKind::NameExpr && file.tokens
                               ? nameToken(*file.tokens, static_cast<NameExpr*>(c->callee)->name, c->callee->token, c->callee->token + 64)
                               : UINT32_MAX;
            if (typesOf(c->args, args))
              add(token != UINT32_MAX ? token : c->callee->token, classOf(c->ty), args, false);
            return;
          }
          std::vector<const Ty*> params;
          if (!callee || callee->kind != NodeKind::FunctionDecl || !parameterTypes(static_cast<FunctionDecl*>(callee), params))
            return;
          for (size_t i = 0; i < c->args.size() && i < params.size(); ++i)
            conversion(out, file, c->args[i], params[i], c->args[i] ? c->args[i]->token : c->token);
          return;
        }
        case NodeKind::IfStmt:
          condition(static_cast<IfStmt*>(n)->cond);
          return;
        case NodeKind::WhileStmt:
          condition(static_cast<WhileStmt*>(n)->cond);
          return;
        case NodeKind::ForStmt:
          condition(static_cast<ForStmt*>(n)->cond);
          return;
        case NodeKind::ConditionalExpr:
          condition(static_cast<ConditionalExpr*>(n)->cond);
          return;
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(n);
          if (u->call == OperatorCall::Function && u->callee)
            out.operators.push_back({atFile ? atFile : &file, atFile ? atToken : u->token, u->callee});
          else if (!u->isKeyword && P(u->op) == P::Bang)
            condition(u->operand);
          return;
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(n);
          if (b->call == OperatorCall::Function && b->callee)
            out.operators.push_back({atFile ? atFile : &file, atFile ? atToken : b->token, b->callee});
          else if (!b->isKeyword && (P(b->op) == P::AndAnd || P(b->op) == P::OrOr))
          {
            condition(b->lhs);
            condition(b->rhs);
          }
          std::vector<const Ty*> params;
          if (atFile || b->call != OperatorCall::Function || !b->callee || !parameterTypes(b->callee, params) || params.empty())
            return;
          conversion(out, file, b->rhs, params.back(), b->rhs ? b->rhs->token : b->token); // (a member's one parameter, a free one's second)
          return;
        }
        case NodeKind::FunctionDecl:
        {
          auto* f = static_cast<FunctionDecl*>(n);
          if (atFile || !f->templateParams.empty() || f->file != &file)
            return;
          // its returns' conversions
          const Ty* ft = f->body ? global.typeOfDecl(f) : nullptr;
          if (ft && ft->kind == TyKind::Function && classOf(ft->inner))
            forEachNode(f->body, [&](Node* r)
            {
              if (r->kind == NodeKind::ReturnStmt && static_cast<ReturnStmt*>(r)->value)
                conversion(out, file, static_cast<ReturnStmt*>(r)->value, ft->inner, static_cast<ReturnStmt*>(r)->value->token);
            });
          // its member and base initializers
          if (f->ctorInits.empty())
            return;
          Decl* cls = global.owningClass(f);
          if (cls)
            if (Decl* defined = global.definitionOf(cls))
              cls = defined;
          if (!cls || cls->kind != NodeKind::ClassDecl || !cls->templateParams.empty())
            return;
          auto* c = static_cast<ClassDecl*>(cls);
          for (const FunctionDecl::CtorInit& init : f->ctorInits)
          {
            if (init.member.empty())
              continue;
            uint32_t symbol = init.member.last().symbol;
            const Ty* type = nullptr;
            for (Decl* m : c->members)
              if (!type && m->kind == NodeKind::VariableDecl && symbolOf(m) == symbol)
                type = global.typeOfDecl(m);
            for (const ClassDecl::Base& b : c->bases)
              if (!type && b.type && b.type->kind == NodeKind::NamedType)
                if (Decl* base = static_cast<NamedType*>(b.type)->resolved; base && symbolOf(base) == symbol)
                  type = global.typeOfAst(b.type, c);
            std::vector<const Ty*> args;
            uint32_t token = nameToken(*file.tokens, init.member, f->token, f->body ? f->body->token : f->endToken);
            if (type && typesOf(init.braced ? unbraced(init.args) : init.args, args) && token != UINT32_MAX)
              add(token, classOf(type), args, false);
          }
          return;
        }
        default:
          return;
        }
      };
      if (root)
        forEachNode(root, each);
      else
        forEachNode(decls, each);
    }

    // Every construction of a class object the program makes, written or not (knowConstructions'
    // Construction): `T x(a)`, `T x{a}`, `T x = a`, `T(a)`, `T{a}`, `new T(a)`, a constructor's member
    // and base initializers, and the conversions by a converting constructor of an argument, a return
    // value or an assignment's right side. An instance's body (a library's `new T(forward<Ts>(values)...)`
    // in UniquePointer<T>::construct) gives its constructions at the place the program's own code asked
    // for the instance in the end (`this->context.emplace(this)`: Walker::rootFile).
    // With only: that file's written constructions, into *onlyOut, the cache left as it is (definition's).
    void knowConstructions(const KeptProgram& program, const ParsedFile* only = nullptr, std::vector<Cache::Construction>* onlyOut = nullptr)
    {
      if (!only && cache.constructionsKnown)
        return;
      if (!only)
        cache.constructionsKnown = true;
      auto started = std::chrono::steady_clock::now();
      GlobalScope& global = *program.global;
      // What is scanned, files and instance bodies, scanned on every thread, joined in this order.
      struct Part
      {
        const ParsedFile* file;
        Node* root;
        const ParsedFile* atFile;
        uint32_t atToken;
      };
      std::vector<Part> parts;
      for (const ParsedFile* file : program.files)
        if (file && file->tokens && (!only || file == only))
          parts.push_back({file, nullptr, nullptr, UINT32_MAX});
      if (only)
      {
        Scanned found;
        for (const Part& part : parts)
          scanConstructions(global, found, *part.file, nullptr, part.file->decls, nullptr, UINT32_MAX);
        *onlyOut = std::move(found.constructions);
        return;
      }
      // The instances' bodies, at the call that asked for them: the name it calls (`emplace` in
      // `this->context.emplace(this)`), the first name before a `(` or `<` from the request's token.
      global.forEachInstanceRoot([&](Node* copy, const ParsedFile& file, const ParsedFile* rootFile, uint32_t rootToken)
      {
        if (!rootFile || !rootFile->tokens || rootToken >= rootFile->tokens->size() || !file.tokens)
          return;
        const std::vector<Token>& tokens = *rootFile->tokens;
        uint32_t at = rootToken;
        for (uint32_t k = rootToken; k < tokens.size() && k < rootToken + 64; ++k)
        {
          if (tokens[k].is(P::LParen) || tokens[k].is(P::Less) || tokens[k].is(P::Semi) || tokens[k].is(P::LBrace))
            break;
          if (tokens[k].getKind() == TokenKind::Identifier)
            at = k;
        }
        // (a call's own token is its `(`: the name before it, past a template's arguments)
        for (uint32_t k = at, depth = 0; k > 0 && k + 8 > rootToken && tokens[at].getKind() != TokenKind::Identifier; --k)
        {
          if (tokens[k].is(P::Greater))
            ++depth;
          else if (tokens[k].is(P::Less) && depth > 0)
            --depth;
          else if (depth == 0 && tokens[k].getKind() == TokenKind::Identifier)
            at = k;
        }
        parts.push_back({&file, copy, rootFile, at});
      });
      std::vector<Scanned> found(parts.size());
      std::atomic<size_t> next{0};
      std::vector<std::thread> threads;
      for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t)
        threads.emplace_back([&]
        {
          for (size_t i; (i = next++) < parts.size();)
            scanConstructions(global, found[i], *parts[i].file, parts[i].root, parts[i].root ? Span<Decl*>() : parts[i].file->decls, parts[i].atFile, parts[i].atToken);
        });
      for (std::thread& t : threads)
        t.join();
      for (Scanned& part : found)
      {
        cache.constructions.insert(cache.constructions.end(), part.constructions.begin(), part.constructions.end());
        cache.operatorUses.insert(cache.operatorUses.end(), part.operators.begin(), part.operators.end());
        cache.conversions.insert(cache.conversions.end(), part.conversions.begin(), part.conversions.end());
      }
      log("constructions: %zu, %.3f s", cache.constructions.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    }

    // The member functions of the classes and enums written in a function's code, in their order; classes: those classes.
    static std::vector<FunctionDecl*> localFunctionsOf(FunctionDecl* f, std::vector<ClassDecl*>* classes = nullptr)
    {
      std::vector<FunctionDecl*> out;
      auto add = [&](Span<Decl*> members)
      {
        for (Decl* m : members)
          if (m->kind == NodeKind::FunctionDecl)
            out.push_back(static_cast<FunctionDecl*>(m));
      };
      forEachNode(f->body, [&](Node* n)
      {
        if (n->kind == NodeKind::EnumDecl)
          add(static_cast<EnumDecl*>(n)->members);
        else if (auto* c = n->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(n) : nullptr; c && !c->lambda)
        {
          add(c->members);
          if (classes)
            classes->push_back(c);
        }
      });
      return out;
    }

    void knowLocals(const KeptProgram& program)
    {
      if (cache.localsKnown)
        return;
      cache.localsKnown = true;
      struct Part
      {
        std::vector<ClassDecl*> classes;
        std::vector<std::pair<const Decl*, std::vector<FunctionDecl*>>> functions;
      };
      std::vector<Part> parts(program.files.size());
      parallelFor(program.files.size(), std::max(1u, std::thread::hardware_concurrency()), [&](size_t i)
      {
        std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
        {
          for (Decl* d : decls)
          {
            if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
            {
              std::vector<FunctionDecl*> own = localFunctionsOf(static_cast<FunctionDecl*>(d), &parts[i].classes);
              for (FunctionDecl* inner : own) // (one of a local class can have a class of its own)
                if (inner->body)
                  if (std::vector<FunctionDecl*> of = localFunctionsOf(inner); !of.empty())
                    parts[i].functions.push_back({inner, std::move(of)});
              if (!own.empty())
                parts[i].functions.push_back({d, std::move(own)});
            }
            else if (d->kind == NodeKind::EnumDecl)
              walk(static_cast<EnumDecl*>(d)->members);
            else
              walk(childrenOf(d));
          }
        };
        walk(program.files[i]->decls);
      });
      for (Part& p : parts)
      {
        cache.localClasses.insert(cache.localClasses.end(), p.classes.begin(), p.classes.end());
        for (auto& [f, own] : p.functions)
          cache.localFunctions[f] = std::move(own);
      }
    }

    // Every class definition's direct bases, as derived classes by the base's canonical declaration
    // (a base's NamedType as the resolver resolved it; an alias or a dependent base is left out).
    void knowDerived(const KeptProgram& program)
    {
      if (cache.derivedKnown)
        return;
      auto add = [&](ClassDecl* c)
      {
        for (const ClassDecl::Base& b : c->bases)
        {
          Type* t = b.type;
          if (t && t->kind == NodeKind::NamedType)
          {
            Decl* base = static_cast<NamedType*>(t)->resolved;
            if (base && base->kind == NodeKind::TemplateParamDecl && std::find(cache.dependentBases.begin(), cache.dependentBases.end(), c) == cache.dependentBases.end())
              cache.dependentBases.push_back(c);
            // (a base written by an alias, `using Base = Machine;`, is the class the alias names)
            for (int depth = 0; base && base->kind == NodeKind::UsingAliasDecl && depth < 8; ++depth)
            {
              const Ty* named = program.global->typeOfDecl(base);
              base = named && named->kind == TyKind::Class ? named->decl : nullptr;
            }
            if (base && base->kind == NodeKind::ClassDecl)
              cache.derived[canonical(*program.global, base)].push_back(c);
          }
        }
      };
      std::function<void(Span<Decl*>)> walk = [&](Span<Decl*> decls)
      {
        for (Decl* d : decls)
          if (d->kind == NodeKind::NamespaceDecl)
            walk(static_cast<NamespaceDecl*>(d)->decls);
          else if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition)
          {
            add(static_cast<ClassDecl*>(d));
            walk(static_cast<ClassDecl*>(d)->members);
          }
      };
      for (ParsedFile* f : program.files)
        walk(f->decls);
      knowLocals(program);
      for (ClassDecl* c : cache.localClasses)
        add(c);
      cache.derivedKnown = true;
    }

    // A class's derived classes, through every level, by file and place.
    std::vector<ClassDecl*> derivedOf(const KeptProgram& program, Decl* cls)
    {
      knowDerived(program);
      std::vector<ClassDecl*> derived;
      std::unordered_set<const Decl*> seen{canonical(*program.global, cls)};
      std::vector<const Decl*> pending{canonical(*program.global, cls)};
      while (!pending.empty())
      {
        const Decl* c = pending.back();
        pending.pop_back();
        if (auto found = cache.derived.find(c); found != cache.derived.end())
          for (ClassDecl* x : found->second)
            if (seen.insert(x).second)
            {
              derived.push_back(x);
              pending.push_back(x);
            }
      }
      std::sort(derived.begin(), derived.end(), [](const ClassDecl* x, const ClassDecl* y)
                { return std::make_pair(x->file ? x->file->index : 0, x->token) < std::make_pair(y->file ? y->file->index : 0, y->token); });
      return derived;
    }

    // Whether two member functions of related classes are one virtual function: the name, the qualifiers, and the
    // parameters' types (a template's dependent parameter type takes any: `f(T)` and `f(i32)` of B<i32>).
    bool sameVirtualFunction(GlobalScope& global, FunctionDecl* a, FunctionDecl* b)
    {
      if (a->name.parts.empty() || b->name.parts.empty())
        return false;
      const NamePart& x = a->name.last();
      const NamePart& y = b->name.last();
      if (x.symbol != y.symbol || x.special != y.special || x.opToken != y.opToken || a->params.size() != b->params.size() ||
          (a->flags & (DF_Const | DF_Volatile)) != (b->flags & (DF_Const | DF_Volatile)) || a->refQualifier != b->refQualifier)
        return false;
      TypeTable& types = global.types();
      const Ty* first = global.typeOfDecl(a);
      const Ty* second = global.typeOfDecl(b);
      if (!first || !second || first->kind != TyKind::Function || second->kind != TyKind::Function || first->args.size() != second->args.size())
        return true;
      for (size_t i = 0; i < first->args.size(); ++i)
      {
        const Ty* l = types.unqualified(first->args[i]);
        const Ty* r = types.unqualified(second->args[i]);
        if (l != r && !types.isDependent(l) && !types.isDependent(r))
          return false;
      }
      return true;
    }

    // What references list for a virtual function, kovarex's rule (2026-11-09): the function, what it
    // overrides (a call through those can run it) and what overrides it. A sibling's override and an
    // overload are not. Anything else: itself alone. Family::Upward: the function and what it overrides (whose calls can
    // run it), Family::Alone: the function alone.
    std::vector<Decl*> overrideFamily(const KeptProgram& program, Decl* d, Family which = Family::Whole)
    {
      std::vector<Decl*> family{d};
      if (which == Family::Alone || d->kind != NodeKind::FunctionDecl || (d->flags & (DF_Constructor | DF_Static)))
        return family;
      auto* f = static_cast<FunctionDecl*>(d);
      if (f->name.parts.empty() || f->name.last().special == 1 || f->name.last().special == 3)
        return family;
      GlobalScope& global = *program.global;
      Decl* cls = global.owningClass(f);
      if (!cls)
        return family;
      cls = canonical(global, cls);
      auto add = [&](Decl* m)
      {
        Decl* one = canonical(global, m);
        if (std::find(family.begin(), family.end(), one) == family.end())
          family.push_back(one);
      };
      bool overrides = false;
      std::unordered_set<const Decl*> seen{cls};
      std::vector<Decl*> pending{cls};
      while (!pending.empty())
      {
        Decl* c = pending.back();
        pending.pop_back();
        if (c->kind != NodeKind::ClassDecl)
          continue;
        for (const ClassDecl::Base& b : static_cast<ClassDecl*>(c)->bases)
        {
          Decl* base = b.type && b.type->kind == NodeKind::NamedType ? static_cast<NamedType*>(b.type)->resolved : nullptr;
          if (!base || base->kind != NodeKind::ClassDecl)
            continue;
          base = canonical(global, base);
          if (!seen.insert(base).second)
            continue;
          pending.push_back(base);
          for (Decl* m : static_cast<ClassDecl*>(base)->members)
            if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override)) && sameVirtualFunction(global, f, static_cast<FunctionDecl*>(m)))
            {
              add(m);
              overrides = true;
            }
        }
      }
      if (which == Family::Upward || (!overrides && !(d->flags & (DF_Virtual | DF_Override))))
        return family; // (a function of a base's name that is not virtual hides it)
      for (ClassDecl* x : derivedOf(program, cls))
        for (Decl* m : x->members)
          if (m->kind == NodeKind::FunctionDecl && sameVirtualFunction(global, f, static_cast<FunctionDecl*>(m)))
            add(m);
      return family;
    }

    // implementation: a class's derived classes (all of them, through every level); a member
    // function's overrides in them (a function of its name and number of parameters), at their
    // definitions; anything else's definition.
    Json implementation(const Json& params)
    {
      Json result = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        const Occurrence* o = occurrenceAt(program, params);
        if (!o)
          return;
        Decl* d = canonical(*program.global, o->decl);
        Decl* cls = d->kind == NodeKind::ClassDecl ? d : d->kind == NodeKind::FunctionDecl && d->parent && d->parent->kind == NodeKind::ClassDecl ? d->parent : nullptr;
        if (!cls)
        {
          Decl* defined = program.global->definitionOf(d);
          if (Json at = locationOf(defined ? defined : d); at.kind != Json::Null)
            result.push(std::move(at));
          return;
        }
        std::vector<ClassDecl*> derived = derivedOf(program, cls);
        if (d->kind == NodeKind::ClassDecl)
        {
          for (ClassDecl* x : derived)
            if (Json at = locationOf(x); at.kind != Json::Null)
              result.push(std::move(at));
          return;
        }
        auto* f = static_cast<FunctionDecl*>(d);
        if (f->name.parts.empty())
          return;
        uint32_t symbol = f->name.last().symbol;
        for (ClassDecl* x : derived)
          for (Decl* m : x->members)
            if (m->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(m)->name.parts.empty() &&
                static_cast<FunctionDecl*>(m)->name.last().symbol == symbol && static_cast<FunctionDecl*>(m)->params.size() == f->params.size())
            {
              Decl* defined = program.global->definitionOf(m);
              if (Json at = locationOf(defined ? defined : m); at.kind != Json::Null)
                result.push(std::move(at));
            }
      });
      return result;
    }

    // typeDefinition: the class or enum of the name's type (pointers, references, const and a T^'s
    // UniquePtr taken off): an expression's type, a variable's or parameter's declared one, a
    // function's result.
    Json typeDefinition(const Json& params)
    {
      Json result;
      onProgram([&](const KeptProgram& program)
      {
        const Occurrence* o = occurrenceAt(program, params);
        if (!o)
          return;
        Decl* target = nullptr;
        if (!o->declaration && (o->node->kind == NodeKind::NameExpr || o->node->kind == NodeKind::MemberExpr))
          for (const Ty* t = static_cast<Expr*>(o->node)->ty; t && !target;)
          {
            if (t->kind == TyKind::Pointer || t->kind == TyKind::LRef || t->kind == TyKind::RRef)
              t = t->inner;
            else if ((t->kind == TyKind::Class || t->kind == TyKind::Enum) && t->decl)
            {
              std::string shown = program.global->types().toString(t, program.symbols);
              if (!shown.empty() && shown.back() == '^' && !t->args.empty())
                t = t->args[0]; // a T^: T
              else
                target = t->decl;
            }
            else
              break;
          }
        if (!target)
        {
          Decl* d = o->decl;
          Type* written = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d)->type
                        : d->kind == NodeKind::ParamDecl ? static_cast<ParamDecl*>(d)->type
                        : d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d)->returnType : nullptr;
          for (int depth = 0; written && !target && depth < 8; ++depth)
            if (written->kind == NodeKind::PointerType)
              written = static_cast<PointerType*>(written)->pointee;
            else if (written->kind == NodeKind::LRefType)
              written = static_cast<LRefType*>(written)->referenced;
            else if (written->kind == NodeKind::RRefType)
              written = static_cast<RRefType*>(written)->referenced;
            else if (written->kind == NodeKind::ConstType)
              written = static_cast<ConstType*>(written)->inner;
            else if (written->kind == NodeKind::NamedType)
            {
              Decl* named = static_cast<NamedType*>(written)->resolved;
              if (named && (named->kind == NodeKind::ClassDecl || named->kind == NodeKind::EnumDecl || named->kind == NodeKind::UsingAliasDecl))
                target = named;
              break;
            }
            else
              break;
        }
        if (target)
          result = locationOf(canonical(*program.global, target));
      });
      return result;
    }

    // documentHighlight: the name's occurrences in its file, its declarations and the uses that can change it (a
    // variable's, a data member's, a parameter's: WriteFinder) as writes, the others as reads.
    Json documentHighlight(const Json& params)
    {
      Json result = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        const ParsedFile* f = nullptr;
        const Occurrence* o = occurrenceAt(program, params, &f);
        if (!o)
          return;
        Decl* d = canonical(*program.global, o->decl);
        for (const Occurrence& x : occurrencesOf(f))
          if (x.decl == o->decl || canonical(*program.global, x.decl) == d)
            result.push(Json::object().set("range", tokenRange(f, x.token)).set("kind", x.declaration || x.write ? 3 : 2));
      });
      return result;
    }

    // foldingRange: each pair of braces over more than one line, from the line of `{` to the line
    // before `}`, and each run of two or more lines of // comments.
    Json foldingRanges(const Json& params)
    {
      Json result = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
        if (!f || !f->tokens)
          return;
        const LineStarts& starts = startsOf(f);
        std::vector<size_t> open;
        for (const Token& t : *f->tokens)
          if (t.is(P::LBrace))
            open.push_back(starts.index(t.offset));
          else if (t.is(P::RBrace) && !open.empty())
          {
            size_t from = open.back(), to = starts.index(t.offset);
            open.pop_back();
            if (to > from + 1)
              result.push(Json::object().set("startLine", from).set("endLine", to - 1));
          }
        std::string_view text = f->text;
        size_t runStart = 0, runLength = 0;
        for (size_t line = 0; line <= starts.size(); ++line)
        {
          bool comment = false;
          if (line < starts.size())
          {
            size_t at = starts[line], end = line + 1 < starts.size() ? starts[line + 1] : text.size();
            while (at < end && (text[at] == ' ' || text[at] == '\t'))
              ++at;
            comment = text.substr(at, 2) == "//";
          }
          if (comment)
          {
            if (!runLength++)
              runStart = line;
            continue;
          }
          if (runLength >= 2)
            result.push(Json::object().set("startLine", runStart).set("endLine", runStart + runLength - 1).set("kind", "comment"));
          runLength = 0;
        }
      });
      return result;
    }

    int symbolKind(const Decl* d)
    {
      switch (d->kind)
      {
      case NodeKind::NamespaceDecl: return 3;
      case NodeKind::ClassDecl:
        if (d->flags & DF_Friend)
          return 0; // (`friend class Train;` names a class declared elsewhere: no member, symbol or type of its own)
        return static_cast<const ClassDecl*>(d)->keyword == Kw::class_ ? 5 : 23;
      case NodeKind::EnumDecl: return 10;
      case NodeKind::EnumeratorDecl: return 22;
      case NodeKind::FunctionDecl:
      {
        const char* word = kindWord(d);
        return strcmp(word, "constructor") == 0 ? 9 : strcmp(word, "member function") == 0 ? 6 : 12;
      }
      case NodeKind::VariableDecl: return d->parent && d->parent->kind == NodeKind::ClassDecl ? 8 : 13;
      case NodeKind::UsingAliasDecl: return 5;
      default: return 0;
      }
    }

    Json outline(const KeptProgram& program, const ParsedFile* f, Span<Decl*> decls)
    {
      Json list = Json::array();
      const std::vector<Token>& tokens = *f->tokens;
      for (Decl* d : decls)
      {
        int kind = symbolKind(d);
        if (!kind || d->file != f || d->token >= tokens.size())
          continue;
        std::string name = declarationName(d, *program.symbols);
        if (name.empty())
          continue;
        uint32_t last = std::min<uint32_t>(std::max(d->endToken, d->token + 1), uint32_t(tokens.size())) - 1;
        uint32_t nameAt = declarationNameToken(d);
        Json item = Json::object()
                      .set("name", name)
                      .set("detail", declarationText(program, d))
                      .set("kind", kind)
                      .set("range", range(f->text, startsOf(f), tokens[d->token].offset, size_t(tokens[last].offset) + tokens[last].length))
                      .set("selectionRange", tokenRange(f, nameAt == UINT32_MAX ? d->token : nameAt));
        Span<Decl*> children = childrenOf(d);
        Span<Decl*> enumMembers = d->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(d)->members : Span<Decl*>{};
        if (!children.empty() || !enumMembers.empty())
        {
          Json inner = outline(program, f, children);
          for (Json& j : outline(program, f, enumMembers).items)
            inner.push(std::move(j));
          item.set("children", std::move(inner));
        }
        list.push(std::move(item));
      }
      return list;
    }

    Json documentSymbols(const Json& params)
    {
      Json result = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        if (ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text); f && f->tokens)
          result = outline(program, f, f->decls);
      });
      return result;
    }

    // A namespace's name with the namespaces around it (`a::b` for `namespace a { namespace b {} }` and for `namespace a::b {}`).
    std::string namespaceName(const Decl* ns, const SymbolTable& symbols)
    {
      std::string out;
      for (const Decl* p = ns; p && p->kind == NodeKind::NamespaceDecl; p = p->parent)
      {
        auto* n = static_cast<const NamespaceDecl*>(p);
        std::string own;
        for (const NamePart& part : n->nested.parts)
          own += (own.empty() ? "" : "::") + std::string(symbols.name(part.symbol));
        if (own.empty())
          continue; // (an anonymous namespace's names are its enclosing's)
        out = out.empty() ? own : own + "::" + out;
      }
      return out;
    }

    void knowSymbols(const KeptProgram& program)
    {
      if (cache.symbolsKnown)
        return;
      std::vector<size_t> outside; // the functions defined outside their namespace, which may be declared in it too
      // owner: the declaration whose children decls are (a scoped library's namespace for its file's top level).
      std::function<void(Span<Decl*>, const std::string&, const Decl*)> add = [&](Span<Decl*> decls, const std::string& written, const Decl* owner)
      {
        for (Decl* d : decls)
        {
          int kind = symbolKind(d);
          if (!kind)
            continue;
          std::string name = declarationName(d, *program.symbols);
          if (name.empty() || name == "(anonymous)")
            continue;
          // `void agui::f() {...}` outside its namespace is the namespace's (attachOutOfLine gives it the namespace for
          // its parent and its own name alone): named so, not as a top-level f.
          bool moved = d->parent != owner && d->parent && d->parent->kind == NodeKind::NamespaceDecl;
          std::string container = moved ? namespaceName(d->parent, *program.symbols) : written;
          // `class Atlas::Page {...}` outside the class that declares it is that class's, and its members are named through it.
          if (d->parent != owner && d->parent && d->parent->kind == NodeKind::ClassDecl && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl))
          {
            container.clear();
            const Decl* p = d->parent;
            for (; p && p->kind == NodeKind::ClassDecl; p = p->parent)
              if (std::string own = declarationName(const_cast<Decl*>(p), *program.symbols); !own.empty())
                container = container.empty() ? own : own + "::" + container;
            if (std::string outer = namespaceName(p, *program.symbols); !outer.empty())
              container = outer + "::" + container;
          }
          // An out-of-line definition goes by its declaration.
          if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->name.parts.size() > 1 && program.global->declarationOf(static_cast<FunctionDecl*>(d)))
            continue;
          size_t colons = name.rfind("::");
          std::string own = colons == std::string::npos ? name : name.substr(colons + 2);
          std::string lower = own;
          for (char& c : lower)
            c = char(tolower((unsigned char)c));
          if (moved && d->kind == NodeKind::FunctionDecl)
            outside.push_back(cache.symbols.size());
          cache.symbols.push_back({own, lower, container + (colons == std::string::npos ? "" : (container.empty() ? "" : "::") + name.substr(0, colons)), kind, d});
          if (d->kind != NodeKind::EnumDecl || static_cast<EnumDecl*>(d)->isClass)
            add(childrenOf(d), (container.empty() ? "" : container + "::") + name, d);
          else
            add(childrenOf(d), container, d); // an unscoped enumerator is named without its enum
        }
      };
      // A scoped library's top-level names are its name's (design.md 16: `json::parseJson`).
      for (ParsedFile* f : program.files)
        add(f->decls, f->libraryScope != UINT32_MAX ? f->library : std::string(), f->libraryScope != UINT32_MAX ? f->libraryNamespace : nullptr);
      // A function defined outside its namespace that the namespace declares goes by its declaration, as a member's does.
      if (!outside.empty())
      {
        std::unordered_map<std::string, std::vector<const Ty*>> declared;
        for (const Cache::Symbol& s : cache.symbols)
          if (s.decl->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(s.decl)->body)
            declared[s.container + "::" + s.name].push_back(program.global->typeOfDecl(s.decl));
        std::vector<bool> drop(cache.symbols.size());
        for (size_t i : outside)
        {
          auto found = declared.find(cache.symbols[i].container + "::" + cache.symbols[i].name);
          const Ty* type = program.global->typeOfDecl(cache.symbols[i].decl);
          drop[i] = found != declared.end() && type && std::find(found->second.begin(), found->second.end(), type) != found->second.end();
        }
        size_t kept = 0;
        for (size_t i = 0; i < cache.symbols.size(); ++i)
          if (!drop[i])
          {
            if (kept != i) // (one before the first dropped stays: libstdc++ and libc++ empty a std::string moved onto itself)
              cache.symbols[kept] = std::move(cache.symbols[i]);
            ++kept;
          }
        cache.symbols.resize(kept);
      }
      cache.symbolsKnown = true;
    }

    // ---- completion ----

    // What an object names (`this.x`): a data member or a member function, not a static one, a type
    // or an alias.
    bool isInstanceMember(const Decl* m)
    {
      return (m->kind == NodeKind::VariableDecl || m->kind == NodeKind::FunctionDecl) && !(m->flags & DF_Static);
    }

    // A class's definition with its bases', most derived first.
    void classesOf(GlobalScope& global, Decl* c, std::vector<ClassDecl*>& out, int depth = 0)
    {
      if (!c || depth > 32)
        return;
      if (Decl* defined = global.definitionOf(c))
        c = defined;
      if (c->kind != NodeKind::ClassDecl || std::find(out.begin(), out.end(), c) != out.end())
        return;
      auto* cls = static_cast<ClassDecl*>(c);
      out.push_back(cls);
      for (const ClassDecl::Base& b : cls->bases)
        if (b.type && b.type->kind == NodeKind::NamedType)
          classesOf(global, static_cast<NamedType*>(b.type)->resolved, out, depth + 1);
    }

    // The type a declaration gives a name: its declared type, else the type of a use of it.
    const Ty* typeOf(const Decl* d, const ParsedFile* f)
    {
      if (const Ty* t = d->cachedType.load())
        return t;
      for (const Occurrence& o : occurrencesOf(f))
        if (o.decl == d && !o.declaration && (o.node->kind == NodeKind::NameExpr || o.node->kind == NodeKind::MemberExpr))
          if (const Ty* t = static_cast<Expr*>(o.node)->ty)
            return t;
      return nullptr;
    }

    // The class a type is, through references, const, and (after `->`) one pointer.
    Decl* classOfType(const Ty* t, bool arrow)
    {
      while (t && (t->isReference() || (arrow && t->kind == TyKind::Pointer)))
      {
        if (t->kind == TyKind::Pointer)
          arrow = false;
        t = t->inner;
      }
      if (t && t->kind == TyKind::Function)
        t = t->inner;
      while (t && t->isReference())
        t = t->inner;
      if (arrow && t && t->kind == TyKind::Pointer)
        t = t->inner;
      return t && (t->kind == TyKind::Class || t->kind == TyKind::Enum) ? t->decl : nullptr;
    }

    // The declaration a name before the cursor is: the nearest name spelled so before it in its
    // function that the compiler resolved, else a member of the function's class, else a top-level name.
    Decl* lookupBefore(const KeptProgram& program, const ParsedFile* f, uint32_t symbol, uint32_t before, FunctionDecl* function)
    {
      const std::vector<Token>& tokens = *f->tokens;
      const std::vector<Occurrence>& list = occurrencesOf(f);
      uint32_t from = function ? function->token : 0;
      for (auto it = std::lower_bound(list.begin(), list.end(), before, [](const Occurrence& o, uint32_t t) { return o.token < t; }); it != list.begin();)
      {
        --it;
        if (it->token < from)
          break;
        if (sameIdentifier(tokens[it->token], symbol))
          return it->decl;
      }
      if (function)
      {
        std::vector<ClassDecl*> classes;
        classesOf(*program.global, program.global->owningClass(function), classes);
        for (ClassDecl* c : classes)
          for (Decl* m : c->members)
            if (symbolOf(m) == symbol)
              return m;
      }
      knowSymbols(program);
      std::string_view name = program.symbols->name(symbol);
      for (const Cache::Symbol& s : cache.symbols)
        if (s.name == name && s.container.empty())
          return s.decl;
      return nullptr;
    }

    // The class the expression before `.` or `->` (at token op) is: names, calls and indexing,
    // chained with `.`, `->` and `this`.
    Decl* classBefore(const KeptProgram& program, const ParsedFile* f, uint32_t op, FunctionDecl* function)
    {
      const std::vector<Token>& tokens = *f->tokens;
      // The segments, last first: a name (or `this`) and whether a call or an index follows it.
      struct Segment { uint32_t token; bool call; bool arrowAfter; };
      std::vector<Segment> segments;
      int32_t k = int32_t(op) - 1;
      bool arrowAfter = tokens[op].is(P::Arrow);
      for (;;)
      {
        bool call = false;
        if (k >= 0 && (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket)))
        {
          call = tokens[k].is(P::RParen);
          int depth = 0;
          for (; k >= 0; --k)
          {
            if (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket))
              ++depth;
            else if ((tokens[k].is(P::LParen) || tokens[k].is(P::LBracket)) && --depth == 0)
              break;
          }
          --k;
        }
        if (k < 0 || !(tokens[k].getKind() == TokenKind::Identifier || tokens[k].is(Kw::this_)))
          return nullptr;
        segments.push_back({uint32_t(k), call, arrowAfter});
        if (k >= 1 && (tokens[k - 1].is(P::Dot) || tokens[k - 1].is(P::Arrow)))
        {
          arrowAfter = tokens[k - 1].is(P::Arrow);
          k -= 2;
          continue;
        }
        break;
      }
      Decl* cls = nullptr;
      for (auto it = segments.rbegin(); it != segments.rend(); ++it)
      {
        const Token& t = tokens[it->token];
        if (t.is(Kw::this_))
        {
          cls = function ? program.global->owningClass(function) : nullptr;
          continue;
        }
        Decl* d = nullptr;
        if (it == segments.rbegin())
          d = lookupBefore(program, f, t.id, it->token, function);
        else
        {
          std::vector<ClassDecl*> classes;
          classesOf(*program.global, cls, classes);
          for (ClassDecl* c : classes)
            for (Decl* m : c->members)
              if (!d && symbolOf(m) == t.id)
                d = m;
        }
        if (!d)
          return nullptr;
        const Ty* ty = d->kind == NodeKind::ClassDecl ? nullptr : typeOf(d, f);
        cls = d->kind == NodeKind::ClassDecl ? d : classOfType(ty, it->arrowAfter);
        if (!cls)
          return nullptr;
      }
      return cls;
    }

    int completionKind(const Decl* d)
    {
      switch (symbolKind(d))
      {
      case 3: return 9;   // namespace: module
      case 5: return 7;   // class
      case 23: return 22; // struct
      case 10: return 13; // enum
      case 22: return 20; // enumerator
      case 9: return 4;   // constructor
      case 6: return 2;   // method
      case 12: return 3;  // function
      case 8: return 5;   // field
      default: return 6;  // variable
      }
    }

    Json completionItem(const KeptProgram& program, Decl* d, const std::string& sortPrefix)
    {
      std::string name = declarationName(d, *program.symbols);
      size_t colons = name.rfind("::");
      if (colons != std::string::npos)
        name = name.substr(colons + 2);
      return Json::object()
        .set("label", name)
        .set("kind", completionKind(d))
        .set("detail", declarationText(program, d))
        .set("sortText", sortPrefix + name);
    }

    Json completion(const Json& params)
    {
      Json items = Json::array();
      bool incomplete = false;
      onProgram([&](const KeptProgram& program)
      {
        ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
        if (!f || !f->tokens || f->tokens->empty())
          return;
        const std::vector<Token>& tokens = *f->tokens;
        size_t offset = offsetOf(f->text, startsOf(f), params["position"]);
        // The token the cursor is in or after, and the prefix of a name typed so far: one that starts
        // at the cursor is after it (`RidingState::|)`, the `)` an editor closed the call with).
        auto it = std::lower_bound(tokens.begin(), tokens.end(), offset, [](const Token& t, size_t o) { return t.offset < o; });
        if (it == tokens.begin())
          return;
        uint32_t k = uint32_t(it - tokens.begin()) - 1;
        std::string prefix;
        if (tokens[k].getKind() == TokenKind::Identifier && offset <= size_t(tokens[k].offset) + tokens[k].length)
        {
          prefix = std::string(f->text.substr(tokens[k].offset, offset - tokens[k].offset));
          if (k == 0)
            return;
          --k;
        }
        else if (offset < size_t(tokens[k].offset) + tokens[k].length)
          return; // inside a literal or an operator
        for (char& c : prefix)
          c = char(tolower((unsigned char)c));
        auto matches = [&](std::string_view name)
        {
          if (name.size() < prefix.size())
            return false;
          for (size_t i = 0; i < prefix.size(); ++i)
            if (tolower((unsigned char)name[i]) != prefix[i])
              return false;
          return true;
        };
        FunctionDecl* function = enclosingFunction(f->decls, k);
        std::unordered_map<std::string, bool> seen;
        auto add = [&](Decl* d, const char* sortPrefix)
        {
          std::string name = declarationName(d, *program.symbols);
          size_t colons = name.rfind("::");
          std::string own = colons == std::string::npos ? name : name.substr(colons + 2);
          // (`__tag`, a typed union's, and an anonymous struct alternative's: the compiler's own names are not written.)
          if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->name.parts.size() == 1 && static_cast<ClassDecl*>(d)->name.parts[0].symbol != UINT32_MAX &&
              !alternativeStructShown(d, program.symbols->name(static_cast<ClassDecl*>(d)->name.parts[0].symbol)).empty())
            return;
          if (own.empty() || own == "(anonymous)" || !matches(own) || own.compare(0, 8, "operator") == 0 || own[0] == '~' || own.compare(0, 2, "__") == 0)
            return;
          if (d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->returnType && !static_cast<FunctionDecl*>(d)->name.empty() &&
              static_cast<FunctionDecl*>(d)->name.last().special == 0)
            return; // a constructor is not called by name
          std::string key = own + "\n" + declarationText(program, d);
          if (seen.emplace(key, true).second)
            items.push(completionItem(program, d, sortPrefix));
        };
        // `>` and `:` are trigger characters for `->` and `::` only.
        const std::string& trigger = params["context"]["triggerCharacter"].text;
        if ((trigger == ">" && !tokens[k].is(P::Arrow)) || (trigger == ":" && !tokens[k].is(P::ColonColon)))
          return;
        // Members after `.` and `->`, a scope's names after `::`.
        if (tokens[k].is(P::Dot) || tokens[k].is(P::Arrow))
        {
          Decl* cls = classBefore(program, f, k, function);
          // After `this.`: what the object names, not the class's statics and types (`This::`).
          bool onThis = k >= 1 && tokens[k - 1].is(Kw::this_) && !(k >= 2 && (tokens[k - 2].is(P::Dot) || tokens[k - 2].is(P::Arrow)));
          std::vector<ClassDecl*> classes;
          classesOf(*program.global, cls, classes);
          for (size_t c = 0; c < classes.size(); ++c)
            for (Decl* m : classes[c]->members)
              if (symbolKind(m) && (!onThis || isInstanceMember(m)))
                add(m, c == 0 ? "0" : "1");
          // A value of an enum: its instance members (str, enumeratorName), not its statics and types.
          if (cls && cls->kind == NodeKind::EnumDecl)
            for (Decl* m : static_cast<EnumDecl*>(cls)->members)
              if (isInstanceMember(m))
                add(m, "0");
          return;
        }
        if (tokens[k].is(P::ColonColon))
        {
          if (k == 0 || tokens[k - 1].getKind() != TokenKind::Identifier)
            return;
          // `This::`: the class's (or the enum's) statics, nested types and enumerators, its own first.
          if (program.symbols->name(tokens[k - 1].id) == "This" && !(k >= 2 && tokens[k - 2].is(P::ColonColon)))
          {
            Decl* cls = enclosingType(program.global, f->decls, k, function);
            std::vector<ClassDecl*> classes;
            classesOf(*program.global, cls, classes);
            for (size_t c = 0; c < classes.size(); ++c)
              for (Decl* m : classes[c]->members)
              {
                if (m->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(m)->isClass) // (an unscoped enum's are named through the class)
                  for (Decl* e : static_cast<EnumDecl*>(m)->enumerators)
                    add(e, c == 0 ? "0" : "1");
                if (symbolKind(m) && !isInstanceMember(m))
                  add(m, c == 0 ? "0" : "1");
              }
            if (cls && cls->kind == NodeKind::EnumDecl)
            {
              for (Decl* e : static_cast<EnumDecl*>(cls)->enumerators)
                add(e, "0");
              for (Decl* m : static_cast<EnumDecl*>(cls)->members)
                if (!isInstanceMember(m))
                  add(m, "0");
            }
            return;
          }
          // The scope as written, `A::B` before `A::B::`: what it names ends so.
          std::string scope(program.symbols->name(tokens[k - 1].id));
          for (uint32_t j = k - 1; j >= 2 && tokens[j - 1].is(P::ColonColon) && tokens[j - 2].getKind() == TokenKind::Identifier; j -= 2)
            scope = std::string(program.symbols->name(tokens[j - 2].id)) + "::" + scope;
          auto endsWithScope = [&](const std::string& name)
          {
            return name.size() >= scope.size() && name.compare(name.size() - scope.size(), scope.size(), scope) == 0 &&
                   (name.size() == scope.size() || name.compare(name.size() - scope.size() - 2, 2, "::") == 0);
          };
          knowSymbols(program);
          for (const Cache::Symbol& s : cache.symbols)
            if (endsWithScope(s.container))
              add(s.decl, "0");
          // An enum's enumerators (an unscoped one's are named without it, so not found above) and its
          // statics, the built-ins among them (count, values, fromStr, UnderlyingType): a typed union's
          // Tag's too, and an enum's through an alias (`using InputActionType = InputAction::Tag;`).
          for (const Cache::Symbol& s : cache.symbols)
          {
            if (!endsWithScope(s.container.empty() ? s.name : s.container + "::" + s.name))
              continue;
            Decl* d = s.decl;
            for (int depth = 0; d && d->kind == NodeKind::UsingAliasDecl && depth < 8; ++depth)
            {
              Type* type = static_cast<UsingAliasDecl*>(d)->type;
              d = type && type->kind == NodeKind::NamedType ? static_cast<NamedType*>(type)->resolved : nullptr;
            }
            if (!d || d->kind != NodeKind::EnumDecl)
              continue;
            if (Decl* defined = program.global->definitionOf(d))
              d = defined;
            if (d->kind != NodeKind::EnumDecl)
              continue;
            for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
              add(e, "0");
            for (Decl* m : static_cast<EnumDecl*>(d)->members)
              if (!isInstanceMember(m))
                add(m, "0");
          }
          return;
        }
        // A name: the function's parameters and locals declared before, its class's members, then
        // every top-level name.
        if (function)
        {
          for (Decl* p : function->params)
            add(p, "0");
          for (const Occurrence& o : occurrencesOf(f))
            if (o.declaration && o.token > function->token && o.token < k + 1 && o.decl->kind == NodeKind::VariableDecl)
              add(o.decl, "0");
          std::vector<ClassDecl*> classes;
          classesOf(*program.global, program.global->owningClass(function), classes);
          for (ClassDecl* c : classes)
            for (Decl* m : c->members)
              if (symbolKind(m))
                add(m, "1");
        }
        if (prefix.empty())
        {
          incomplete = true; // every top-level name would be too many: they come with the first letter
          return;
        }
        knowSymbols(program);
        size_t added = 0;
        // (In a scoped library's file, its own top-level names are written bare too.)
        const std::string own = f->libraryScope != UINT32_MAX ? f->library : std::string();
        for (const Cache::Symbol& s : cache.symbols)
          if ((s.container.empty() || (!own.empty() && s.container == own)) && matches(s.name))
          {
            if (++added > 300)
            {
              incomplete = true;
              break;
            }
            add(s.decl, "2");
          }
      });
      return Json::object().set("isIncomplete", incomplete).set("items", std::move(items));
    }

    // ---- code actions ----

    // The quick fixes a diagnostic's message names (docs/editors.md, "Quick fixes"): "write `NEW`, not
    // `OLD`" replaces OLD with NEW, "remove `OLD`" removes it, with the spaces after it (before it, at
    // the end of a line) or its whole line when nothing else is on it. OLD is the source's text where
    // the diagnostic starts, or its only occurrence on that line; nothing is offered when it is not there
    // (quickFixOf, `kpp fix`'s rule too).
    Json codeActions(const Json& params)
    {
      Json actions = Json::array();
      const std::string& uri = params["textDocument"]["uri"].text;
      fs::path path = uriToPath(uri);
      std::string text;
      if (auto d = documents.find(overlayKey(path)); d != documents.end())
        text = d->second.text;
      else if (!readFile(path, text))
        return actions;
      LineStarts starts(text);
      for (const Json& d : params["context"]["diagnostics"].items)
      {
        QuickFix fix;
        if (!quickFixOf(text, starts, d["message"].text, offsetOf(text, starts, d["range"]["start"]), fix))
          continue;
        const std::string& newText = fix.newText;
        const std::string& oldText = fix.oldText;
        bool removing = fix.removing;
        size_t from = fix.from, to = fix.to;
        Json edits = Json::array().push(Json::object().set("range", range(text, starts, from, to)).set("newText", newText));
        actions.push(Json::object()
                       .set("title", removing ? "remove `" + oldText + "`" : "write `" + newText + "`")
                       .set("kind", "quickfix")
                       .set("diagnostics", Json::array().push(d))
                       .set("isPreferred", true)
                       .set("edit", Json::object().set("changes", Json::object().set(uri, std::move(edits)))));
      }
      return actions;
    }

    // ---- rename ----

    // Places in files, the files in the build's order (not by address: the answer is the same every run).
    struct ByFileOrder
    {
      bool operator()(const ParsedFile* a, const ParsedFile* b) const { return a->index < b->index; }
    };
    using FilePlaces = std::map<const ParsedFile*, std::vector<uint32_t>, ByFileOrder>;

    // What a rename at a use of d renames: its canonical declaration, and for a union enum class's creator the tag of
    // its alternative, whose name it is (`Action::Move(...)` renames Action::Tag::Move and every creator call with it).
    Decl* renameTarget(GlobalScope& global, Decl* d)
    {
      d = canonical(global, d);
      Decl* tag = creatorTag(d);
      return tag ? tag : d;
    }

    // Why a declaration cannot be renamed; empty when it can.
    std::string notRenameable(const Decl* d)
    {
      if (!d->file || d->file->isImported)
        return "it is declared in an imported C header";
      if (d->file->isLibrary)
        return "it is the standard library's";
      if (d->file->path.empty() || d->file->path[0] == '<')
        return "it is the compiler's";
      switch (d->kind)
      {
      case NodeKind::ClassDecl: case NodeKind::EnumDecl: case NodeKind::EnumeratorDecl: case NodeKind::VariableDecl: case NodeKind::ParamDecl:
      case NodeKind::UsingAliasDecl: case NodeKind::TemplateParamDecl:
        break;
      case NodeKind::FunctionDecl:
        if (d->flags & (DF_Constructor | DF_Destructor))
          return "it is a constructor or destructor: rename its class";
        if (d->flags & (DF_Operator | DF_Conversion))
          return "it is an operator";
        if (d->flags & (DF_Virtual | DF_Override))
          return "it is virtual: its overrides would keep the old name (not supported yet)";
        if (d->flags & DF_ExternC)
          return "it has C linkage: its name is its symbol";
        break;
      default:
        return "renaming a declaration of this kind is not supported";
      }
      if (symbolOf(d) == UINT32_MAX)
        return "it has no name of its own";
      return {};
    }

    // Every place a declaration's name is written, the declaration's own included (its other
    // declarations too), or why that cannot be told: every identifier spelled like it in the
    // program's own files must be a use the compiler resolved, to it or to another declaration, or
    // a qualifier naming it (in a template's instances too); a name it did not resolve (a
    // template's dependent name never instantiated, a macro-like use) makes the answer unknown.
    std::string placesOf(const KeptProgram& program, Decl* target, FilePlaces& places)
    {
      GlobalScope& global = *program.global;
      knowReferences(program);
      uint32_t symbol = symbolOf(target);
      // A class's constructors and destructor are named by it.
      auto meaning = [&](Decl* d) -> Decl*
      {
        d = canonical(global, d);
        // A union enum class's creator is named by its alternative's tag (`Action::Move(...)`, Action::Tag::Move).
        if (Decl* tag = creatorTag(d))
          return tag;
        if (d->kind == NodeKind::FunctionDecl && (d->flags & (DF_Constructor | DF_Destructor)))
          if (Decl* cls = global.owningClass(d); cls && canonical(global, cls) == target)
            return target;
        return d;
      };
      // What each token spelled so is: the declarations the original trees and the instances' copies resolve it to.
      std::map<const ParsedFile*, std::map<uint32_t, std::vector<Decl*>>> meanings;
      for (const ParsedFile* f : program.files)
        for (const Occurrence& o : cache.occurrences[f])
          if (o.token < f->tokens->size() && sameIdentifier((*f->tokens)[o.token], symbol))
          {
            meanings[f][o.token].push_back(meaning(o.decl));
            if (o.listed && o.overloaded)
              for (Decl* overload : overloadsAt(program, f, o.token))
                meanings[f][o.token].push_back(meaning(overload));
          }
      global.forEachInstanceCopy([&](Node* copy, const Decl*, const ParsedFile& f)
      {
        if (!f.tokens)
          return;
        forEachNode(copy, [&](Node* n)
        {
          Decl* d = isDeclarationNode(n) ? nullptr : resolvedOf(n);
          if (!d)
            return;
          const QualifiedName* q = n->kind == NodeKind::NameExpr ? &static_cast<NameExpr*>(n)->name
                                   : n->kind == NodeKind::NamedType ? &static_cast<NamedType*>(n)->name
                                   : n->kind == NodeKind::MemberExpr ? &static_cast<MemberExpr*>(n)->member : nullptr;
          if (!q || q->empty() || q->last().symbol != symbol)
            return;
          uint32_t from = n->token;
          if (n->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(n)->base)
            forEachNode(static_cast<MemberExpr*>(n)->base, [&](Node* b) { from = std::max(from, b->token + 1); });
          uint32_t t = nameToken(*f.tokens, *q, from, from + 64);
          if (t == UINT32_MAX)
            return;
          // A copy's own declaration (a member of a class template's instance) is no declaration of the program's.
          if (d->attributes & ATTR_InstanceCopy)
            d = nullptr;
          meanings[&f][t].push_back(d ? meaning(d) : nullptr);
        });
      });
      auto where = [&](const ParsedFile* f, uint32_t token)
      {
        const LineStarts& starts = startsOf(f);
        size_t line = starts.line((*f->tokens)[token].offset);
        return f->path + ":" + std::to_string(line);
      };
      for (const ParsedFile* f : program.files)
      {
        if (!f->tokens || f->path.empty() || f->path[0] == '<')
          continue;
        const std::map<uint32_t, std::vector<Decl*>>& known = meanings[f];
        for (uint32_t k = 0; k < f->tokens->size(); ++k)
        {
          if (!sameIdentifier((*f->tokens)[k], symbol))
            continue;
          // (a name the parser made, a flags declaration's class's, stands at another token's place: renamed with
          // the source it is made from)
          if (const Token& t = (*f->tokens)[k]; f->text.substr(t.offset, t.length) != program.symbols->name(symbol))
            continue;
          auto found = known.find(k);
          bool isTarget = false, isOther = false;
          if (found != known.end())
            for (Decl* d : found->second)
              (d == target ? isTarget : isOther) = true;
          if (isTarget && isOther && isListed(f, k))
            return "the list of an audience at " + where(f, k) + " names it and its overloads in one, which would keep the old name (design.md 15)";
          if (isTarget && isOther)
            return "the name at " + where(f, k) + " means it in one instance of a template and something else in another";
          if (isTarget && (f->isLibrary || f->isImported))
            return "the standard library uses it (" + where(f, k) + ")";
          if (isTarget)
            places[f].push_back(k);
          else if (!isOther && !f->isLibrary && !f->isImported)
            return "the name at " + where(f, k) + " is one the compiler did not resolve (a template's name that depends on its parameters, never instantiated), so whether it means this cannot be told";
        }
      }
      return {};
    }

    // Why newName would change what an existing name means, or would not be a name; empty when not.
    std::string clashOf(const KeptProgram& program, Decl* target, const std::string& newName)
    {
      bool valid = !newName.empty() && (isalpha((unsigned char)newName[0]) || newName[0] == '_');
      for (char c : newName)
        valid = valid && (isalnum((unsigned char)c) || c == '_');
      if (!valid)
        return "'" + newName + "' is not a name";
      if (lookupKeyword(newName) != UINT32_MAX)
        return "'" + newName + "' is a keyword";
      GlobalScope& global = *program.global;
      auto spelled = [&](const Decl* d) { return declarationName(d, *program.symbols) == newName || (symbolOf(d) != UINT32_MAX && program.symbols->name(symbolOf(d)) == newName); };
      // Locals and parameters: any name so spelled in the function, whatever it means there.
      if (target->kind == NodeKind::ParamDecl || (target->kind == NodeKind::VariableDecl && target->parent && target->parent->kind == NodeKind::FunctionDecl) ||
          (target->kind == NodeKind::VariableDecl && enclosingFunction(target->file->decls, target->token)))
      {
        FunctionDecl* f = target->kind == NodeKind::ParamDecl && target->parent && target->parent->kind == NodeKind::FunctionDecl
                            ? static_cast<FunctionDecl*>(target->parent) : enclosingFunction(target->file->decls, target->token);
        if (f)
          for (uint32_t k = f->token; k < f->endToken && k < target->file->tokens->size(); ++k)
            if ((*target->file->tokens)[k].getKind() == TokenKind::Identifier && program.symbols->name((*target->file->tokens)[k].id) == newName)
              return "'" + newName + "' is already a name in " + declarationName(f, *program.symbols);
        return {};
      }
      // Members: the class's and its bases' members.
      if (Decl* cls = global.owningClass(target))
      {
        std::vector<ClassDecl*> classes;
        classesOf(global, cls, classes);
        for (ClassDecl* c : classes)
          for (Decl* m : c->members)
            if (spelled(m))
              return "'" + newName + "' is already a member of " + declarationName(c, *program.symbols);
        return {};
      }
      // Enumerators: the enum's (and an unscoped enum's names are its scope's too).
      if (target->kind == NodeKind::EnumeratorDecl && target->parent && target->parent->kind == NodeKind::EnumDecl)
        for (Decl* e : static_cast<EnumDecl*>(target->parent)->enumerators)
          if (spelled(e))
            return "'" + newName + "' is already an enumerator of it";
      // Everything else: one global scope (design.md), so any declaration outside a function body so named.
      knowSymbols(program);
      for (const Cache::Symbol& sym : cache.symbols)
        if (sym.name == newName)
          return "'" + newName + "' is already declared (" + (sym.container.empty() ? "" : sym.container + "::") + newName + ")";
      return {};
    }

    // The member function a rename onto a name its class already has merges target into (kovarex, 2026-11-17:
    // InputAction::getType onto the union's own tag()): the one member so named in its class and bases, a function
    // of the same type, constness and staticness, neither of them a template, virtual or under a `when`, and no
    // class derived from it declaring the name (a call through it would find that one). Every use is renamed and
    // target's declarations are removed. Null when no member is so named; why says why one so named cannot take it.
    FunctionDecl* mergeInto(const KeptProgram& program, Decl* target, const std::string& newName, std::string& why)
    {
      GlobalScope& global = *program.global;
      Decl* cls = target->kind == NodeKind::FunctionDecl ? global.owningClass(target) : nullptr;
      if (!cls)
        return nullptr;
      auto spelled = [&](const Decl* d) { return declarationName(d, *program.symbols) == newName || (symbolOf(d) != UINT32_MAX && program.symbols->name(symbolOf(d)) == newName); };
      std::vector<ClassDecl*> classes;
      classesOf(global, cls, classes);
      std::vector<Decl*> named;
      for (ClassDecl* c : classes)
        for (Decl* m : c->members)
          if (spelled(m))
            named.push_back(m);
      if (named.empty())
        return nullptr;
      Decl* other = named[0];
      std::string member = "'" + newName + "' is already a member of " + declarationName(global.owningClass(other) ? global.owningClass(other) : cls, *program.symbols);
      if (canonical(global, other) == target)
      {
        why = "it is named so already";
        return nullptr;
      }
      if (named.size() > 1 || other->kind != NodeKind::FunctionDecl)
      {
        why = member + (other->kind != NodeKind::FunctionDecl ? ", not a function to merge it into" : ", overloaded: which one it would merge into cannot be told");
        return nullptr;
      }
      auto* f = static_cast<FunctionDecl*>(target);
      auto* g = static_cast<FunctionDecl*>(other);
      const uint32_t qualifiers = DF_Static | DF_Const | DF_Volatile | DF_RefQual | DF_BothConst;
      const Ty* ft = global.typeOfDecl(f);
      if (f->isTemplate || g->isTemplate || f->when || g->when || (g->flags & (DF_Virtual | DF_Override)) || (f->flags & qualifiers) != (g->flags & qualifiers) || !ft ||
          ft != global.typeOfDecl(g))
      {
        why = member + ", of another signature: only a function of the same parameters, return type, constness and staticness is merged into it";
        return nullptr;
      }
      for (ClassDecl* d : derivedOf(program, cls))
        for (Decl* m : d->members)
          if (spelled(m))
          {
            why = member + ", and of " + declarationName(d, *program.symbols) + ", derived from it, which a call through it would find";
            return nullptr;
          }
      return g;
    }

    // A declaration's text, [from, to) in its file, with the rest of its lines when only blanks are there (the line
    // goes with it, its line break included).
    std::pair<size_t, size_t> declarationSpan(const ParsedFile* f, const Decl* d)
    {
      const std::vector<Token>& tokens = *f->tokens;
      if (d->token >= tokens.size() || d->endToken <= d->token || d->endToken > tokens.size())
        return {0, 0};
      size_t from = tokens[d->token].offset, to = size_t(tokens[d->endToken - 1].offset) + tokens[d->endToken - 1].length;
      std::string_view text = f->text;
      size_t lineStart = from, lineEnd = to;
      while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t'))
        --lineStart;
      while (lineEnd < text.size() && (text[lineEnd] == ' ' || text[lineEnd] == '\t'))
        ++lineEnd;
      if ((lineStart == 0 || text[lineStart - 1] == '\n') && (lineEnd == text.size() || text[lineEnd] == '\r' || text[lineEnd] == '\n'))
      {
        if (lineEnd < text.size() && text[lineEnd] == '\r')
          ++lineEnd;
        if (lineEnd < text.size() && text[lineEnd] == '\n')
          ++lineEnd;
        return {lineStart, lineEnd};
      }
      return {from, to};
    }

    // prepareRename: the name's range, or an error saying why it cannot be renamed.
    bool prepareRename(const Json& params, Json& result, std::string& error)
    {
      onProgram([&](const KeptProgram& program)
      {
        const ParsedFile* file = nullptr;
        const Occurrence* o = occurrenceAt(program, params, &file);
        if (!o)
        {
          error = "no name the compiler resolved is here";
          return;
        }
        Decl* target = renameTarget(*program.global, o->decl);
        const Token& t = (*file->tokens)[o->token];
        if (file->text.substr(t.offset, t.length) == "This")
        {
          error = "cannot rename `This`: it is the keyword for the class the code is in; rename " + declarationName(target, *program.symbols) + " at its name";
          return;
        }
        if (std::string why = notRenameable(target); !why.empty())
        {
          error = "cannot rename " + declarationName(target, *program.symbols) + ": " + why;
          return;
        }
        result = Json::object().set("range", tokenRange(file, o->token)).set("placeholder", std::string(file->text.substr(t.offset, t.length)));
      });
      return error.empty() && result.kind != Json::Null;
    }

    // A rename's edits: each file's, in the order the rename meets them, a range [from, to) of its text and what replaces it.
    struct TextEdit
    {
      size_t from = 0, to = 0;
      std::string text;
    };
    using FileEdits = std::vector<std::pair<const ParsedFile*, std::vector<TextEdit>>>;

    // The edits that rename target (a canonical declaration) to newName, or why it cannot be: every place its name is
    // written (placesOf); onto the name of a member its class has (mergeInto), every use, and its declarations removed.
    std::string renameEdits(const KeptProgram& program, Decl* target, const std::string& newName, FileEdits& edits)
    {
      std::string oldName = symbolOf(target) == UINT32_MAX ? declarationName(target, *program.symbols) : std::string(program.symbols->name(symbolOf(target)));
      if (std::string why = notRenameable(target); !why.empty())
        return "cannot rename " + oldName + ": " + why;
      std::string why;
      FunctionDecl* into = mergeInto(program, target, newName, why);
      if (why.empty() && !into)
        why = clashOf(program, target, newName);
      if (!why.empty())
        return "cannot rename " + oldName + " to " + newName + ": " + why;
      FilePlaces places;
      if (std::string why = placesOf(program, target, places); !why.empty())
        return "cannot rename " + oldName + ": " + why;
      // Merged into an existing member: its declarations go (whole lines where they are alone on theirs), and
      // every use names the member.
      std::map<const ParsedFile*, std::vector<std::pair<size_t, size_t>>, ByFileOrder> removed;
      if (into)
        for (const ParsedFile* f : program.files)
          for (const Occurrence& o : cache.occurrences[f])
            if (o.declaration && o.decl && canonical(*program.global, o.decl) == target)
              if (auto [from, to] = declarationSpan(f, o.decl); to > from)
                if (std::find(removed[f].begin(), removed[f].end(), std::make_pair(from, to)) == removed[f].end())
                  removed[f].push_back({from, to});
      auto edited = [&](const ParsedFile* f) -> std::vector<TextEdit>&
      {
        for (auto& [file, list] : edits)
          if (file == f)
            return list;
        edits.push_back({f, {}});
        return edits.back().second;
      };
      for (const auto& [f, tokens] : places)
      {
        // (a token the parser copied into what it writes stands at the written one's place: one edit for both, a fixture's
        // base class's)
        std::set<uint32_t> at;
        for (uint32_t k : tokens)
        {
          const Token& t = (*f->tokens)[k];
          bool inRemoved = false;
          for (const auto& [from, to] : removed[f])
            inRemoved = inRemoved || (t.offset >= from && t.offset < to);
          if (!inRemoved && at.insert(t.offset).second)
            edited(f).push_back({t.offset, size_t(t.offset) + t.length, newName});
        }
      }
      for (const auto& [f, spans] : removed)
        for (const auto& [from, to] : spans)
          edited(f).push_back({from, to, std::string()});
      return {};
    }

    bool rename(const Json& params, Json& result, std::string& error)
    {
      std::string newName = params["newName"].text;
      onProgram([&](const KeptProgram& program)
      {
        const ParsedFile* file = nullptr;
        const Occurrence* o = occurrenceAt(program, params, &file);
        if (!o)
        {
          error = "no name the compiler resolved is here";
          return;
        }
        Decl* target = renameTarget(*program.global, o->decl);
        if (const Token& t = (*file->tokens)[o->token]; file->text.substr(t.offset, t.length) == "This")
        {
          error = "cannot rename `This`: it is the keyword for the class the code is in; rename " + declarationName(target, *program.symbols) + " at its name";
          return;
        }
        FileEdits edits;
        if (error = renameEdits(program, target, newName, edits); !error.empty())
          return;
        Json changes = Json::object();
        for (const auto& [f, list] : edits)
        {
          Json changed = Json::array();
          for (const TextEdit& e : list)
            changed.push(Json::object().set("range", range(f->text, startsOf(f), e.from, e.to)).set("newText", e.text));
          changes.set(uriOf(overlayKey(f->path), f->path), std::move(changed));
        }
        result = Json::object().set("changes", std::move(changes));
      });
      return error.empty();
    }

    // ---- signature help ----

    Json signatureHelp(const Json& params)
    {
      Json result;
      onProgram([&](const KeptProgram& program)
      {
        ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
        if (!f || !f->tokens || f->tokens->empty())
          return;
        const std::vector<Token>& tokens = *f->tokens;
        size_t offset = offsetOf(f->text, startsOf(f), params["position"]);
        auto it = std::lower_bound(tokens.begin(), tokens.end(), offset, [](const Token& t, size_t o) { return size_t(t.offset) < o; });
        // The call's `(` that the cursor is in, and the argument it is at.
        int32_t k = int32_t(it - tokens.begin()) - 1;
        int depth = 0;
        uint32_t argument = 0;
        for (; k >= 0; --k)
        {
          const Token& t = tokens[k];
          if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
            ++depth;
          else if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          {
            if (depth == 0)
              break;
            --depth;
          }
          else if (t.is(P::Semi) && depth == 0)
            return;
          else if (t.is(P::Comma) && depth == 0)
            ++argument;
        }
        if (k < 1 || !tokens[k].is(P::LParen) || tokens[k - 1].getKind() != TokenKind::Identifier)
          return;
        uint32_t name = uint32_t(k - 1);
        FunctionDecl* function = enclosingFunction(f->decls, name);
        // The functions so named: a class's members after `.` and `->`, else the name's own and its overloads.
        std::vector<Decl*> candidates;
        uint32_t symbol = tokens[name].id;
        auto addFunction = [&](Decl* d)
        {
          if (d && d->kind == NodeKind::FunctionDecl && symbolOf(d) == symbol && std::find(candidates.begin(), candidates.end(), d) == candidates.end())
            candidates.push_back(d);
        };
        if (name >= 1 && (tokens[name - 1].is(P::Dot) || tokens[name - 1].is(P::Arrow)))
        {
          std::vector<ClassDecl*> classes;
          classesOf(*program.global, classBefore(program, f, name - 1, function), classes);
          for (ClassDecl* c : classes)
            for (Decl* m : c->members)
              addFunction(m);
        }
        else
        {
          addFunction(lookupBefore(program, f, symbol, name, function));
          if (function)
          {
            std::vector<ClassDecl*> classes;
            classesOf(*program.global, program.global->owningClass(function), classes);
            for (ClassDecl* c : classes)
              for (Decl* m : c->members)
                addFunction(m);
          }
          knowSymbols(program);
          std::string_view spelled = program.symbols->name(symbol);
          std::string scope = name >= 2 && tokens[name - 1].is(P::ColonColon) && tokens[name - 2].getKind() == TokenKind::Identifier
                                ? std::string(program.symbols->name(tokens[name - 2].id)) : std::string();
          for (const Cache::Symbol& sym : cache.symbols)
            if (sym.name == spelled &&
                (scope.empty() ? sym.container.empty()
                               : sym.container == scope || (sym.container.size() > scope.size() + 2 && sym.container.compare(sym.container.size() - scope.size() - 2, std::string::npos, "::" + scope) == 0)))
              addFunction(sym.decl);
        }
        if (candidates.empty())
          return;
        Json signatures = Json::array();
        uint32_t active = 0;
        for (size_t c = 0; c < candidates.size(); ++c)
        {
          auto* fn = static_cast<FunctionDecl*>(candidates[c]);
          std::string label = declarationText(program, fn);
          // Each parameter's text in the label: between the outer parentheses, split at commas.
          Json parameters = Json::array();
          size_t open = label.find('(');
          if (open != std::string::npos)
          {
            int level = 0;
            size_t start = open + 1;
            for (size_t i = open + 1; i < label.size(); ++i)
            {
              char ch = label[i];
              if (ch == '(' || ch == '<' || ch == '[' || ch == '{')
                ++level;
              else if ((ch == ')' || ch == '>' || ch == ']' || ch == '}') && level > 0)
                --level;
              else if ((ch == ',' && level == 0) || (ch == ')' && level == 0))
              {
                size_t a = start, b = i;
                while (a < b && label[a] == ' ')
                  ++a;
                if (b > a)
                  parameters.push(Json::object().set("label", Json::array().push(utf16Units(label, 0, a)).push(utf16Units(label, 0, b))));
                start = i + 1;
                if (ch == ')')
                  break;
              }
            }
          }
          if (active == 0 && fn->params.size() > argument)
            active = uint32_t(c);
          signatures.push(Json::object().set("label", label).set("parameters", std::move(parameters)));
        }
        result = Json::object().set("signatures", std::move(signatures)).set("activeSignature", active).set("activeParameter", argument);
      });
      return result;
    }

    // ---- semantic tokens ----

    // The legend's token types, in order (semanticTokensProvider.legend). kppKeyword: a word only kpp
    // has, where it is one (docs/editors.md, "Colors"): ParsedFile::kppWords, `This`, `super` and `when`.
    static constexpr const char* tokenTypes[] = {"namespace", "type", "class", "enum", "struct", "typeParameter", "parameter", "variable",
                                                 "property", "enumMember", "function", "method", "kppKeyword"};
    enum : int { TypeKppKeyword = 12 };

    int tokenType(const Decl* d)
    {
      switch (d->kind)
      {
      case NodeKind::NamespaceDecl: return 0;
      case NodeKind::UsingAliasDecl: return 1;
      case NodeKind::ClassDecl: return static_cast<const ClassDecl*>(d)->keyword == Kw::class_ ? 2 : 4;
      case NodeKind::EnumDecl: return 3;
      case NodeKind::TemplateParamDecl: return 5;
      case NodeKind::ParamDecl: return 6;
      case NodeKind::VariableDecl: return d->parent && d->parent->kind == NodeKind::ClassDecl ? 8 : 7;
      case NodeKind::EnumeratorDecl: return 9;
      case NodeKind::FunctionDecl: return symbolKind(d) == 12 ? 10 : 11;
      default: return -1;
      }
    }

    // The legend's modifiers past declaration (1) and defaultLibrary (2): static (4), a class's
    // static member; globalScope (8, clangd's), a variable of a namespace or the file. A client
    // tells a global from a local, and a static member from an instance's, by them (Visual Studio's
    // extension: kpp Global Variable, kpp Static Member).
    static constexpr const char* tokenModifiers[] = {"declaration", "defaultLibrary", "static", "globalScope"};
    enum : int { ModifierDeclaration = 1, ModifierDefaultLibrary = 2, ModifierStatic = 4, ModifierGlobalScope = 8 }; // (bits in tokenModifiers' order)

    int scopeModifiers(const KeptProgram& program, Decl* d)
    {
      if (d->kind != NodeKind::VariableDecl && d->kind != NodeKind::FunctionDecl)
        return 0;
      Decl* declared = d;
      if (d->kind == NodeKind::FunctionDecl)
        if (FunctionDecl* f = program.global->declarationOf(static_cast<FunctionDecl*>(d)))
          declared = f;
      if (program.global->owningClass(d)) // (a data member defined outside its class, `int Shape::count = 0;`, is a static one)
        return declared->flags & DF_Static || (d->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(d)->name.parts.size() > 1) ? ModifierStatic : 0;
      if (d->kind == NodeKind::VariableDecl && (!d->parent || d->parent->kind == NodeKind::NamespaceDecl))
        return ModifierGlobalScope;
      return 0;
    }

    Json semanticTokens(const Json& params)
    {
      Json data = Json::array();
      onProgram([&](const KeptProgram& program)
      {
        ParsedFile* f = fileOf(program, params["textDocument"]["uri"].text);
        if (!f || !f->tokens)
          return;
        const LineStarts& starts = startsOf(f);
        // Each token by its offset: (offset, length, type, modifiers). kpp's own words come first, so
        // that a name the parser wrote at one (a test's call of __kppRequireThrows) is not drawn there.
        struct Colored { uint32_t offset, length; int type, modifiers; };
        std::vector<Colored> colored;
        auto wordLength = [&](uint32_t offset)
        {
          uint32_t end = offset;
          while (end < f->text.size() && (isalnum((unsigned char)f->text[end]) || f->text[end] == '_'))
            ++end;
          return end - offset;
        };
        for (uint32_t offset : f->kppWords)
          colored.push_back({offset, wordLength(offset), TypeKppKeyword, 0});
        if (!f->isImported) // (C code has `This`, `super` and `when` as names)
          for (const Token& t : *f->tokens)
            if (t.is(Kw::when_) ||
                (t.getKind() == TokenKind::Identifier && (f->text.substr(t.offset, t.length) == "This" || f->text.substr(t.offset, t.length) == "super")))
              colored.push_back({t.offset, t.length, TypeKppKeyword, 0});
        for (const Occurrence& o : occurrencesOf(f))
        {
          int type = tokenType(o.decl);
          if (type < 0)
            continue;
          const Token& t = (*f->tokens)[o.token];
          int modifiers = (o.declaration ? ModifierDeclaration : 0) | (o.decl->file && o.decl->file->isLibrary ? ModifierDefaultLibrary : 0) | scopeModifiers(program, o.decl);
          colored.push_back({t.offset, t.length, type, modifiers});
        }
        std::stable_sort(colored.begin(), colored.end(), [](const Colored& a, const Colored& b) { return a.offset < b.offset; });
        size_t previousLine = 0, previousStart = 0;
        for (size_t k = 0; k < colored.size(); ++k)
        {
          const Colored& c = colored[k];
          if (k > 0 && colored[k - 1].offset == c.offset)
            continue;
          size_t line = starts.index(c.offset);
          size_t start = utf16Units(f->text, starts[line], c.offset);
          data.push(line - previousLine).push(line == previousLine ? start - previousStart : start)
            .push(utf16Units(f->text, c.offset, size_t(c.offset) + c.length)).push(c.type).push(c.modifiers);
          previousLine = line;
          previousStart = start;
        }
      });
      return Json::object().set("data", std::move(data));
    }

    Json workspaceSymbols(const Json& params)
    {
      Json result = Json::array();
      std::string query = params["query"].text;
      for (char& c : query)
        c = char(tolower((unsigned char)c));
      onProgram([&](const KeptProgram& program)
      {
        knowSymbols(program);
        // Exact names first, then prefixes, substrings and the query's letters in order; shorter first.
        std::vector<std::pair<std::pair<int, size_t>, const Cache::Symbol*>> ranked;
        for (const Cache::Symbol& s : cache.symbols)
        {
          int rank;
          if (s.lower == query)
            rank = 0;
          else if (s.lower.compare(0, query.size(), query) == 0)
            rank = 1;
          else if (s.lower.find(query) != std::string::npos)
            rank = 2;
          else
          {
            size_t q = 0;
            for (char c : s.lower)
              if (q < query.size() && c == query[q])
                ++q;
            if (q < query.size())
              continue;
            rank = 3;
          }
          ranked.push_back({{rank, s.name.size()}, &s});
        }
        size_t shown = std::min<size_t>(ranked.size(), 200);
        std::partial_sort(ranked.begin(), ranked.begin() + shown, ranked.end(), [](const auto& a, const auto& b)
        {
          const Cache::Symbol& x = *a.second;
          const Cache::Symbol& y = *b.second;
          uint32_t xf = x.decl->file ? x.decl->file->index : 0, yf = y.decl->file ? y.decl->file->index : 0;
          return std::tie(a.first, x.name, x.container, xf, x.decl->token) < std::tie(b.first, y.name, y.container, yf, y.decl->token);
        });
        for (size_t k = 0; k < shown; ++k)
        {
          const Cache::Symbol& s = *ranked[k].second;
          Json location = locationOf(s.decl);
          if (location.kind == Json::Null)
            continue;
          Json item = Json::object().set("name", s.name).set("kind", s.kind).set("location", std::move(location));
          if (!s.container.empty())
            item.set("containerName", s.container);
          result.push(std::move(item));
        }
      });
      return result;
    }

    void ensureChecked()
    {
      if (dirty)
        check();
    }

    // ---- messages queued behind a check (kovarex, 2026-11-18: "apply all changes queued, always only process the
    // last state"; docs/editors.md, "Errors as you type") ----

    // A request answered from the program, which waits for a check when a document changed since the last one.
    // The others need none: initialize, shutdown, the cells, a code action (its quick fixes read the diagnostics
    // and the document), the legend, and what the server does not support.
    static bool readsProgram(const std::string& method)
    {
      static const std::set<std::string> reading = {
        "textDocument/hover", "textDocument/definition", "textDocument/declaration", "textDocument/references",
        "textDocument/implementation", "textDocument/typeDefinition", "textDocument/documentHighlight", "textDocument/documentSymbol",
        "textDocument/foldingRange", "textDocument/semanticTokens/full", "textDocument/completion", "textDocument/signatureHelp",
        "textDocument/prepareRename", "textDocument/rename", "workspace/symbol"};
      return reading.count(method) != 0;
    }

    // A request an editor sends as the caret moves or after each check (Visual Studio's highlights, outline and
    // folding, its extension's colors): answered from the last checked program while newer text waits for its
    // check, never the reason for one. The answer is of that program's text; the next caret move, or the request
    // after the next check (kpp/semanticTokensChanged, workspace/semanticTokens/refresh), brings the newer one.
    static bool answeredFromLastCheck(const std::string& method)
    {
      return method == "textDocument/documentHighlight" || method == "textDocument/semanticTokens/full" ||
             method == "textDocument/foldingRange" || method == "textDocument/documentSymbol";
    }

    bool haveProgram() { return withKeptProgram([](const KeptProgram&) {}); }

    // The didChange notifications queued behind the message being handled, applied now, so that the check about
    // to run is of the newest text and not of each state on the way to it. The requests and cancellations between
    // them stay queued, answered from that check's program. The scan stops at what changes the open documents,
    // the cell or the session: a didOpen, didClose or didSave, a configuration change, kpp/selectCell, shutdown.
    void takeQueuedChanges(const char* self)
    {
      auto isChange = [](const Json& q) { return q["method"].text == "textDocument/didChange"; };
      auto stops = [](const Json& q)
      {
        const std::string& m = q["method"].text;
        return m == "textDocument/didOpen" || m == "textDocument/didClose" || m == "textDocument/didSave" ||
               m == "workspace/didChangeConfiguration" || m == "kpp/selectCell" || m == "shutdown" || m == "exit" ||
               m == "initialize" || m == "initialized";
      };
      for (const Json& c : inbox.takeQueued(isChange, stops))
        handle(c, self);
    }

    // Whether the editor cancelled request id: its $/cancelRequest is queued behind it.
    static bool cancelQueued(const Json& id)
    {
      return inbox.anyQueued([&](const Json& q)
      {
        if (q["method"].text != "$/cancelRequest")
          return false;
        const Json& c = q["params"]["id"];
        return c.kind == id.kind && (id.kind == Json::Number ? c.number == id.number : c.text == id.text);
      });
    }

    void open(const Json& params)
    {
      const Json& item = params["textDocument"];
      Document d;
      d.uri = item["uri"].text;
      d.path = uriToPath(d.uri);
      d.text = item["text"].text;
      d.version = item["version"].integer();
      std::string key = overlayKey(d.path);
      setFileOverlay(d.path, &d.text);
      documents[key] = std::move(d);
      dirty = true;
    }

    void change(const Json& params)
    {
      fs::path path = uriToPath(params["textDocument"]["uri"].text);
      auto found = documents.find(overlayKey(path));
      if (found == documents.end())
      {
        log("a change of %s, which is not open, ignored", params["textDocument"]["uri"].text.c_str());
        return;
      }
      Document& d = found->second;
      for (const Json& c : params["contentChanges"].items)
      {
        if (c["range"].kind != Json::Object)
        {
          d.text = c["text"].text;
          continue;
        }
        LineStarts starts(d.text);
        size_t from = offsetOf(d.text, starts, c["range"]["start"]);
        size_t to = std::max(from, offsetOf(d.text, starts, c["range"]["end"]));
        d.text.replace(from, to - from, c["text"].text);
      }
      d.version = params["textDocument"]["version"].integer();
      setFileOverlay(d.path, &d.text);
      dirty = true;
      ++changesSinceCheck;
    }

    void close(const Json& params)
    {
      fs::path path = uriToPath(params["textDocument"]["uri"].text);
      std::string key = overlayKey(path);
      inactiveSent.erase(key);
      if (documents.erase(key))
      {
        setFileOverlay(path, nullptr); // the file on disk again
        dirty = true;
      }
    }

    Json semanticTokensOptions()
    {
      Json types = Json::array();
      for (const char* t : tokenTypes)
        types.push(t);
      return Json::object().set("legend", semanticTokensLegend()).set("full", true);
    }

    // The legend: the token types (tokenTypes) and modifiers (tokenModifiers) by name, the one
    // source of both. Visual Studio's extension asks for it (kpp/semanticTokensLegend), as its
    // client is not offered the capability (semanticColors).
    Json semanticTokensLegend()
    {
      Json types = Json::array(), modifiers = Json::array();
      for (const char* t : tokenTypes)
        types.push(t);
      for (const char* m : tokenModifiers)
        modifiers.push(m);
      return Json::object().set("tokenTypes", std::move(types)).set("tokenModifiers", std::move(modifiers));
    }

    Json capabilities()
    {
      Json c = Json::object();
      c.set("positionEncoding", "utf-16")
        .set("textDocumentSync", Json::object()
                                   .set("openClose", true)
                                   .set("change", 2) // incremental
                                   .set("save", Json::object().set("includeText", false)))
        .set("hoverProvider", true)
        .set("completionProvider", Json::object().set("triggerCharacters", Json::array().push(".").push(">").push(":")))
        .set("signatureHelpProvider", Json::object().set("triggerCharacters", Json::array().push("(").push(",")))
        .set("renameProvider", Json::object().set("prepareProvider", true))
        .set("codeActionProvider", Json::object().set("codeActionKinds", Json::array().push("quickfix")));
      if (!semanticColors)
        c.set("semanticTokensProvider", semanticTokensOptions());
      c.set("definitionProvider", true)
        .set("declarationProvider", true)
        .set("referencesProvider", true)
        .set("documentSymbolProvider", true)
        .set("workspaceSymbolProvider", true)
        .set("implementationProvider", true)
        .set("typeDefinitionProvider", true)
        .set("documentHighlightProvider", true)
        .set("foldingRangeProvider", true);
      return c;
    }

    // One message; false when the server is to end (exit).
    bool handle(const Json& m, const char* self)
    {
      const std::string& method = m["method"].text;
      const Json& id = m["id"];
      bool request = id.kind != Json::Null;
      const Json& params = m["params"];
      if (method.empty())
        return true; // a response to a request of ours (none are sent that want one)
      // KPP_LSP_TRACE set: every message's method in the log (what an editor sends, docs/editors.md)
      static const bool trace = getenv("KPP_LSP_TRACE") != nullptr;
      if (trace)
        log("<- %s%s", method.c_str(), request ? " (request)" : "");
      if (!initialized && method != "initialize" && method != "exit")
      {
        if (request)
          respondError(id, -32002, "the server is not initialized");
        return true;
      }
      if (method == "initialize")
      {
        if (params["workspaceFolders"].kind == Json::Array && !params["workspaceFolders"].items.empty())
          workspace = uriToPath(params["workspaceFolders"].items[0]["uri"].text);
        else if (params["rootUri"].kind == Json::String)
          workspace = uriToPath(params["rootUri"].text);
        else if (params["rootPath"].kind == Json::String)
          workspace = params["rootPath"].text;
        // What the client renders (hover's formats, completion items'): in the log, for its editor's checks.
        {
          std::string hoverCaps, completionCaps;
          write(params["capabilities"]["textDocument"]["hover"], hoverCaps);
          write(params["capabilities"]["textDocument"]["completion"], completionCaps);
          log("client %s %s, hover %s, completion %.1200s", params["clientInfo"]["name"].text.c_str(), params["clientInfo"]["version"].text.c_str(),
              hoverCaps.c_str(), completionCaps.c_str());
        }
        // Markdown only for a client that names it: without contentFormat a client takes plain text
        // (the protocol's default), and Visual Studio's names plain text alone (docs/editors.md).
        markdownHover = false;
        for (const Json& format : params["capabilities"]["textDocument"]["hover"]["contentFormat"].items)
          markdownHover = markdownHover || format.text == "markdown";
        // clangd's capability, or initializationOptions' inactiveRegions from a client that cannot add
        // one (Visual Studio's in-process client).
        inactiveRegions = params["capabilities"]["textDocument"]["inactiveRegionsCapabilities"]["inactiveRegions"].boolean ||
                          params["initializationOptions"]["inactiveRegions"].boolean;
        // The protocol's capability (VS Code's). Visual Studio's client takes the tokens too, but
        // draws types and functions alike in kpp's colors; its extension asks for them itself and
        // draws them in classifications of its own (initializationOptions' semanticColors): the
        // client is not offered them, and the extension is told after each check.
        semanticTokensRefresh = params["capabilities"]["workspace"]["semanticTokens"]["refreshSupport"].boolean;
        semanticColors = params["initializationOptions"]["semanticColors"].boolean;
        ProjectCheck wanted = project;
        readOptions(params["initializationOptions"], wanted);
        std::string error;
        if (!chooseArguments(self, wanted, error))
        {
          showMessage(1, "kpp: " + error + "; nothing is checked.");
          checkArguments.clear();
        }
        initialized = true;
        respond(id, Json::object()
                      .set("capabilities", capabilities())
                      .set("serverInfo", Json::object().set("name", "kpp").set("version", "0.1")));
        return true;
      }
      if (method == "initialized")
      {
        dirty = true; // the first check: the whole program, before any document opens
        return true;
      }
      if (method == "shutdown")
      {
        shutdownRequested = true;
        respond(id, nullptr);
        return true;
      }
      if (method == "exit")
        return false;
      if (method == "textDocument/didOpen")
      {
        open(params);
        checkOpenedInItsCell(self, uriToPath(params["textDocument"]["uri"].text));
      }
      else if (method == "textDocument/didChange")
        change(params);
      else if (method == "textDocument/didClose")
        close(params);
      else if (method == "textDocument/didSave")
      {
        dirty = true; // files changed on disk by others are read again too
        std::string error;
        std::u8string named = uriToPath(params["textDocument"]["uri"].text).filename().u8string();
        for (char8_t& c : named)
          c = c < 0x80 ? char8_t(std::tolower(int(c))) : c;
        if (named == u8"build.kpp" &&
            !chooseArguments(self, project, error)) // the project described again
        {
          showMessage(1, "kpp: " + error + "; nothing is checked.");
          checkArguments.clear();
          enterCell("");
        }
      }
      else if (method == "workspace/didChangeConfiguration")
      {
        ProjectCheck wanted = project;
        readOptions(params["settings"]["kpp"], wanted);
        std::string error;
        if (!chooseArguments(self, wanted, error))
          showMessage(1, "kpp: " + error + "; still checking " + cellName(project) + ".");
        dirty = true;
      }
      else if (method == "kpp/semanticTokensLegend")
        respond(id, semanticTokensLegend());
      else if (method == "kpp/cells")
        respond(id, cellList());
      else if (method == "kpp/selectCell")
      {
        ProjectCheck wanted = project;
        wanted.target = params["target"].kind == Json::String ? params["target"].text : std::string();
        if (params["configuration"].kind == Json::String)
          wanted.configuration = params["configuration"].text;
        std::string error;
        if (activeCell.empty())
          respondError(id, -32803, "no build.kpp: the program has no cells");
        else if (!chooseArguments(self, wanted, error))
          respondError(id, -32803, error);
        else
          respond(id, cellJson(project));
      }
      else if (method == "textDocument/completion")
        respond(id, completion(params));
      else if (method == "textDocument/prepareRename" || method == "textDocument/rename")
      {
        Json result;
        std::string error;
        bool prepare = method == "textDocument/prepareRename";
        if (prepare ? prepareRename(params, result, error) : rename(params, result, error))
        {
          if (!prepare)
          {
            size_t edits = 0, files = 0;
            for (const auto& [uri, list] : result["changes"].members)
              edits += list.items.size(), ++files;
            log("rename to %s: %zu edits in %zu files", params["newName"].text.c_str(), edits, files);
          }
          respond(id, std::move(result));
        }
        else
        {
          if (error.empty())
            error = "nothing to rename here";
          log("%s refused: %s", prepare ? "prepareRename" : "rename", error.c_str());
          respondError(id, -32803, error); // RequestFailed
        }
      }
      else if (method == "textDocument/signatureHelp")
        respond(id, signatureHelp(params));
      else if (method == "textDocument/codeAction")
        respond(id, codeActions(params));
      else if (method == "textDocument/semanticTokens/full")
      {
        Json tokens = semanticTokens(params);
        log("semantic tokens: %s, %zu", params["textDocument"]["uri"].text.c_str(), tokens["data"].items.size() / 5);
        respond(id, std::move(tokens));
      }
      else if (method == "textDocument/hover")
        respond(id, hover(params));
      else if (method == "textDocument/definition")
        respond(id, definition(params, false));
      else if (method == "textDocument/declaration")
        respond(id, definition(params, true));
      else if (method == "textDocument/references")
      {
        auto started = std::chrono::steady_clock::now();
        Json found = references(params);
        std::string asked;
        write(params, asked);
        log("references: %zu, %.3f s, %.400s", found.items.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(),
            asked.c_str());
        respond(id, std::move(found));
      }
      else if (method == "textDocument/documentSymbol")
        respond(id, documentSymbols(params));
      else if (method == "workspace/symbol")
        respond(id, workspaceSymbols(params));
      else if (method == "textDocument/implementation")
        respond(id, implementation(params));
      else if (method == "textDocument/typeDefinition")
        respond(id, typeDefinition(params));
      else if (method == "textDocument/documentHighlight")
        respond(id, documentHighlight(params));
      else if (method == "textDocument/foldingRange")
        respond(id, foldingRanges(params));
      else if (request)
      {
        log("a request it does not support: %s", method.c_str());
        respondError(id, -32601, "kpp --lsp does not support " + method);
      }
      return true;
    }

    CompileFunction compile = nullptr;
    std::vector<std::string> explicitArguments; // `kpp --lsp OPTIONS SOURCES`
    std::set<std::string> testCells;            // the cells checked with --tests for their test code (testsChanged)
    bool checkingAgain = false;                 // check() runs itself once more after testsChanged
    fs::path workspace;                         // the editor's root folder
    fs::path projectFolder;                     // build.kpp's folder: the workspace or one above it
    ProjectCheck project;                       // the cell checked: initializationOptions, workspace/didChangeConfiguration, kpp/selectCell (docs/editors.md)
    std::vector<std::string> checkArguments;    // what a check builds (empty: nothing to check)
    std::map<std::string, Cell> parkedCells;    // by cellKey
    std::string activeCell;                     // cellKey of the cell checked now ("": no build.kpp's)
    std::vector<ProjectCell> projectCellsKnown; // build.kpp's cells as the last choice of a cell read them (checkOpenedInItsCell)
    std::vector<ProjectOption> activeOptions;   // its libraries' options (every target's, for all of them)
    std::vector<std::string> activeArguments;   // what the process's kept build was made with
    std::string announcedCell = "\n";          // the cell kpp/activeCell last named
    std::string shownFailure;                   // the diagnostic-less failure last shown (check)
    bool markdownHover = false;                 // the client renders hover's markdown (else plain text)
    bool inactiveRegions = false;               // the client takes textDocument/inactiveRegions (clangd's)
    bool semanticTokensRefresh = false;         // the client takes workspace/semanticTokens/refresh
    bool semanticColors = false;                // the client's extension asks for the tokens itself (kpp/semanticTokensChanged)
    size_t refreshes = 0;                       // the refresh requests sent (their ids)
    std::map<std::string, std::string> inactiveSent; // the regions last sent per open document (overlayKey -> JSON)
    size_t keptCells = 4, cellClock = 0;
    bool checkEachChange = false;
    bool readInputFirst = false;                // --read-input-first: the whole input queued before the first message is handled (tests)
    size_t changesSinceCheck = 0;               // didChange notifications since the last check (its log line)
    size_t answeredFromLast = 0;                // requests answered from the last checked program since (answeredFromLastCheck)
    size_t cancelledRequests = 0;               // requests answered as cancelled since
    bool initialized = false, shutdownRequested = false;
    bool dirty = false;                         // a document changed since the last check
    size_t checks = 0;
    std::map<std::string, Document> documents;  // the open documents, by overlayKey
    struct Published
    {
      std::string uri;  // the URI it went by
      std::string body; // the message's JSON
    };
    std::map<std::string, Published> published; // what was last published per file (overlayKey), its diagnostics not empty
    std::map<std::string, std::pair<fs::path, std::vector<Diagnostic>>> checkedDiagnostics; // the last check's, by file (overlayKey)
    Cache cache;
    GlobalScope* currentGlobal = nullptr; // the kept program's, while a query runs on it
    const KeptProgram* currentProgram = nullptr;
  };

#include "Lsp/CallGraph.hpp"
#include "Lsp/Queries.hpp"
#include "Lsp/CallQueries.hpp"
}

int runLanguageServer(int argc, char** argv, CompileFunction compile)
{
  Server server;
  server.compile = compile;
  for (int i = 1; i < argc; ++i)
  {
    std::string arg = argv[i];
    if (arg == "--lsp")
      continue;
    // The transport options of LSP's "Implementation Considerations": stdin and stdout is the one
    // this server has (vscode-languageclient adds --stdio for it), the others are refused.
    if (arg == "--stdio")
      continue;
    if (arg == "--pipe" || arg.rfind("--pipe=", 0) == 0 || arg.rfind("--socket", 0) == 0 || arg == "--node-ipc")
    {
      fprintf(stderr, "kpp --lsp: %s is not supported: the language server talks on stdin and stdout (--stdio)\n", arg.c_str());
      return 2;
    }
    if (arg == "--check-each-change")
      server.checkEachChange = true;
    else if (arg == "--read-input-first")
      server.readInputFirst = true;
    else if (arg == "--lsp-log" && i + 1 < argc)
    {
      logFile = host::createLog(argv[++i]);
      if (logFile == host::noStream)
        fprintf(stderr, "kpp --lsp: cannot write %s\n", argv[i]);
    }
    else
      server.explicitArguments.push_back(arg);
  }
  // The protocol has stdin and stdout to itself: the build's prints go to NUL (and are captured
  // per build: buildInThisProcess), this server's log to the stderr it was started with.
  host::takeStandardStreams(input, output, logHandle);


  std::thread([]
  {
    Reader reader;
    std::string body;
    while (reader.message(body))
    {
      JsonParser parser{body};
      Json m = parser.value();
      if (!parser.ok)
      {
        log("a message that is no JSON, ignored: %.200s", body.c_str());
        continue;
      }
      inbox.put(std::move(m));
    }
    inbox.end();
  }).detach();

  if (server.readInputFirst)
    inbox.waitForEnd(); // (tests\lsp\queue: every message queued before the first is handled, as behind a long check)
  Json m;
  while (inbox.take(m))
  {
    bool request = m["id"].kind != Json::Null && !m["method"].text.empty();
    const std::string& method = m["method"].text;
    // A request the editor has cancelled (its $/cancelRequest queued behind it) is answered so, with no check.
    if (request && server.initialized && method != "shutdown" && Server::cancelQueued(m["id"]))
    {
      server.respondError(m["id"], -32800, "cancelled"); // RequestCancelled
      ++server.cancelledRequests;
    }
    else
    {
      // A request is answered from the program as the documents are now: the changes queued behind it are taken
      // first, so that one check covers them all. A caret request is answered from the last checked program instead.
      if (request && server.dirty && Server::readsProgram(method))
      {
        if (!server.checkEachChange && Server::answeredFromLastCheck(method) && server.haveProgram())
          ++server.answeredFromLast;
        else
        {
          if (!server.checkEachChange)
            server.takeQueuedChanges(argv[0]);
          server.ensureChecked();
        }
      }
      if (!server.handle(m, argv[0]))
        break;
    }
    // Changes that came together are checked together; a check runs once no message waits.
    if (server.dirty && (server.checkEachChange || inbox.empty()))
      server.check();
  }
  int code = server.shutdownRequested ? 0 : 1;
  log("exit %d after %zu checks", code, server.checks);
  std::_Exit(code); // the kept program is not freed (seconds on a large program)
}

// ---------------- code queries (docs/code-queries.md) ----------------

namespace
{
  // A query's cell (`--target T`, `--configuration C`, `--set NAME=VALUE`) into the cell wanted; false, with error, for
  // anything else.
  bool readCell(const std::vector<std::string>& cell, ProjectCheck& wanted, std::string& error)
  {
    for (size_t i = 0; i < cell.size(); ++i)
    {
      const std::string& option = cell[i];
      if ((option != "--target" && option != "--configuration" && option != "--set") || i + 1 >= cell.size())
      {
        error = "a query's cell is --target T, --configuration C and --set NAME=VALUE, not " + option;
        return false;
      }
      const std::string& value = cell[++i];
      if (option == "--target")
        wanted.target = value;
      else if (option == "--configuration")
        wanted.configuration = value;
      else if (size_t equals = value.find('='); equals != std::string::npos)
        wanted.settings.push_back({value.substr(0, equals), value.substr(equals + 1)});
      else
      {
        error = "--set needs NAME=VALUE, not " + value;
        return false;
      }
    }
    return true;
  }

  // The folder of the build.kpp at or above directory, else directory.
  fs::path projectFolderOf(const fs::path& directory)
  {
    std::error_code ec;
    // (as one path whatever was written, `..` and an ending separator: a compile server's key holds it)
    fs::path given = fs::absolute(directory, ec).lexically_normal();
    if (!given.has_filename() && given.has_parent_path() && given != given.root_path())
      given = given.parent_path();
    for (fs::path at = given; !at.empty(); at = at.parent_path())
    {
      if (fs::is_regular_file(at / "build.kpp", ec))
        return at;
      if (at == at.parent_path())
        break;
    }
    return given;
  }

  // The folder of the git worktree named so (its folder's name, as `git worktree add` names its entry) in the repository
  // that from is in, else empty. An agent names a worktree by the short name its session gave it.
  fs::path worktreeNamed(const fs::path& from, const std::string& name)
  {
    std::error_code ec;
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos)
      return fs::path();
    for (fs::path at = fs::absolute(from, ec).lexically_normal(); !at.empty(); at = at.parent_path())
    {
      fs::path git = at / ".git";
      if (fs::exists(git, ec))
      {
        if (!fs::is_directory(git, ec))
        {
          // (a worktree's .git names its entry in the repository's, whose commondir leads back to the repository's)
          std::string line = Queries::firstLineOfFile(git);
          if (line.compare(0, 8, "gitdir: ") != 0)
            return fs::path();
          fs::path entry(line.substr(8));
          entry = entry.is_relative() ? at / entry : entry;
          std::string common = Queries::firstLineOfFile(entry / "commondir");
          if (common.empty())
            return fs::path();
          git = fs::path(common).is_relative() ? entry / common : fs::path(common);
        }
        // (the entry's gitdir is the worktree's .git file)
        std::string worktreeGit = Queries::firstLineOfFile(git / "worktrees" / name / "gitdir");
        if (worktreeGit.empty())
          return fs::path();
        fs::path named(worktreeGit);
        fs::path folder = (named.is_relative() ? git / "worktrees" / name / named : named).lexically_normal().parent_path();
        return fs::is_directory(folder, ec) ? folder : fs::path();
      }
      if (at == at.parent_path())
        break;
    }
    return fs::path();
  }

  // A file's size and time of writing, "" when it is missing: build.kpp's, whose change describes the project again.
  std::string stampOfFile(const fs::path& path)
  {
    std::error_code ec, ec2;
    uintmax_t size = fs::file_size(path, ec);
    long long time = static_cast<long long>(fs::last_write_time(path, ec2).time_since_epoch().count()); // (libc++: __int128)
    return ec || ec2 ? std::string() : std::to_string(size) + " " + std::to_string(time);
  }

  // The language server that answers this process's queries: the cell's kept build and the queries' cache, kept between
  // queries (a compile server answers each query of its cell).
  struct QueryState
  {
    Server server;
    std::vector<std::string> cell;
    fs::path folder;        // the project's: another project's query takes this one's place (one program a process)
    std::string buildStamp; // build.kpp's when the cell was chosen (chooseArguments)
    bool chosen = false;
    // What each client's last `check --since-last` found, the client asked last at the back; the one asked longest ago
    // goes when there are more than LAST_CHECKS (a client does not say when it ends).
    static constexpr size_t LAST_CHECKS = 16;
    std::vector<std::pair<std::string, std::vector<Queries::Checked>>> lastChecks;
  };
  QueryState* queryState = nullptr;

  const QueryTool* queryToolNamed(const std::string& name)
  {
    for (const QueryTool& t : queryTools())
      if (name == t.name)
        return &t;
    return nullptr;
  }

  std::string queryToolNames()
  {
    std::string out;
    for (const QueryTool& t : queryTools())
      out += (out.empty() ? "" : ", ") + std::string(t.name);
    return out;
  }

  // A parameter's values as prose: `all, fields, methods or types`.
  std::string valuesText(const char* values, const char* last)
  {
    std::string list = values, out;
    size_t from = 0;
    while (from <= list.size())
    {
      size_t comma = list.find(',', from);
      std::string value = list.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
      out += (out.empty() ? "" : comma == std::string::npos ? std::string(" ") + last + " " : ", ") + value;
      if (comma == std::string::npos)
        break;
      from = comma + 1;
    }
    return out;
  }

  // A cell's options as the compile server's key has them, in one order whatever the command line's: --configuration C,
  // then --target T, then each --set as given.
  std::vector<std::string> cellOptions(const std::string& configuration, std::vector<std::string> cell)
  {
    cell.insert(cell.begin(), {"--configuration", configuration});
    for (size_t i = 0; i + 1 < cell.size(); i += 2)
      if (cell[i] == "--target" && i != 2)
      {
        std::string target = cell[i + 1];
        cell.erase(cell.begin() + i, cell.begin() + i + 2);
        cell.insert(cell.begin() + 2, {"--target", target});
      }
    return cell;
  }

  // A request's arguments checked against its tool's parameters: none it does not have, each of its type, each one
  // required there. Empty when they are, else what is wrong.
  std::string checkArguments(const QueryTool& tool, const Json& arguments)
  {
    if (arguments.kind != Json::Object)
      return "the arguments are no JSON object";
    for (const auto& [name, value] : arguments.members)
    {
      const QueryParameter* p = nullptr;
      for (const QueryParameter& q : tool.parameters)
        if (name == q.name)
          p = &q;
      if (!p)
      {
        std::string names;
        for (const QueryParameter& q : tool.parameters)
          names += (names.empty() ? "" : ", ") + std::string(q.name);
        return std::string(tool.name) + " takes " + (names.empty() ? std::string("no arguments") : names) + ", not " + name;
      }
      std::string type = p->type;
      bool fits = type == "string" ? value.kind == Json::String
                  : type == "strings" ? value.kind == Json::String ||
                                          (value.kind == Json::Array && !value.items.empty() &&
                                           std::all_of(value.items.begin(), value.items.end(), [](const Json& item) { return item.kind == Json::String; }))
                  : type == "boolean" ? value.kind == Json::Bool
                                      : value.kind == Json::Number && value.number == double(value.integer());
      if (!fits)
      {
        std::string given;
        write(value, given);
        return std::string(tool.name) + ": " + name + " is " +
               (type == "integer" ? "an integer" : type == "strings" ? "a list of strings, at least one" : "a " + type) + ", not " + given;
      }
      if (p->values && type == "string")
      {
        std::string allowed = std::string(",") + p->values + ",";
        if (allowed.find("," + value.text + ",") == std::string::npos)
          return std::string(tool.name) + ": " + name + " is " + valuesText(p->values, "or") + ", not " + value.text;
      }
    }
    for (const QueryParameter& q : tool.parameters)
      if (q.required && !arguments.has(q.name))
        return std::string(tool.name) + (q.positional ? " needs its " + std::string(q.name) : " needs --" + std::string(q.name));
    return std::string();
  }

  // A request's argument of a parameter by another of its names (name for names, file for paths): the parameter's. A
  // strings parameter's list written as one string of JSON (`"[\"Box\"]"`, as agents send it): that list.
  void renameAliases(const QueryTool& tool, Json& arguments)
  {
    for (const QueryParameter& p : tool.parameters)
    {
      if (p.alias && !arguments.has(p.name))
      {
        std::string aliases = std::string(",") + p.alias + ",";
        for (auto& [key, value] : arguments.members)
          if (aliases.find("," + key + ",") != std::string::npos)
          {
            key = p.name;
            break;
          }
      }
      if (std::string(p.type) != "strings")
        continue;
      for (auto& [key, value] : arguments.members)
        if (key == p.name && value.kind == Json::String && value.text.size() >= 2 && value.text.front() == '[' && value.text.back() == ']')
        {
          JsonParser parser{std::string_view(value.text)};
          Json list = parser.value();
          if (parser.ok && list.kind == Json::Array && !list.items.empty() &&
              std::all_of(list.items.begin(), list.items.end(), [](const Json& item) { return item.kind == Json::String; }))
            value = std::move(list);
        }
    }
  }

  // A strings parameter's values (checkArguments': a list of strings, or one string).
  std::vector<std::string> stringsOf(const Json& value)
  {
    if (value.kind == Json::String)
      return {value.text};
    std::vector<std::string> out;
    for (const Json& item : value.items)
      out.push_back(item.text);
    return out;
  }

  // NAME:LINE as a name and, of several declarations so named, the line of the one meant; any other name, a place
  // (FILE.kpp:LINE) too, as it is.
  std::string withoutLine(const std::string& written, int64_t& line)
  {
    if (Queries::isPlace(written))
      return written;
    size_t colon = written.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= written.size() || written[colon - 1] == ':' || written.size() - colon > 10)
      return written;
    for (size_t k = colon + 1; k < written.size(); ++k)
      if (written[k] < '0' || written[k] > '9')
        return written;
    line = std::stoll(written.substr(colon + 1));
    return written.substr(0, colon);
  }

  // Whether a word of kpp query's command line goes on with the name before it, not a name of its own: after `test`,
  // `generate`, `suite` or `operator`, and while a `<`, `(` or `[` is open (`test Stacking::Empty`, `Box::operator ==`,
  // `Pair<i32, f32>::first`).
  bool continuesName(const std::string& before)
  {
    if (before == "test" || before == "generate" || before == "suite")
      return true;
    size_t op = before.rfind("operator");
    if (op != std::string::npos && op + 8 == before.size() && (op == 0 || before[op - 1] == ':'))
      return true;
    int open = 0;
    // (an operator's own `<`, `(` and `[` are not brackets)
    for (char c : op == std::string::npos ? before : before.substr(0, op))
      open += c == '<' || c == '(' || c == '[' ? 1 : c == '>' || c == ')' || c == ']' ? -1 : 0;
    return open > 0;
  }

  // A parameter's name as kpp query's command line writes it: sinceLast is --since-last.
  std::string kebabCase(const std::string& name)
  {
    std::string out;
    for (char c : name)
      if (c >= 'A' && c <= 'Z')
        out += '-', out += char(c - 'A' + 'a');
      else
        out += c;
    return out;
  }
}

namespace
{
  int answerWholeQuery(CompileFunction compile, const std::string& self, const std::vector<std::string>& cell, const std::string& tool,
                       const std::string& arguments, std::string& answer);
}

// The answer, cut as the query's maxChars and cursor say (queryTools' withAnswerCut): its lines from the cursor's on, as
// many as fit, then where the next ones start.
int answerQuery(CompileFunction compile, const std::string& self, const std::vector<std::string>& cell, const std::string& tool,
                const std::string& arguments, std::string& answer)
{
  int code = answerWholeQuery(compile, self, cell, tool, arguments, answer);
  if (code != 0)
    return code;
  JsonParser parser{arguments.empty() ? std::string_view("{}") : std::string_view(arguments)};
  Json args = parser.value();
  if (!parser.ok || args.kind != Json::Object || (!args.has("maxChars") && !args.has("cursor")))
    return 0;
  size_t limit = args["maxChars"].kind == Json::Number && args["maxChars"].integer() > 0 ? size_t(args["maxChars"].integer()) : SIZE_MAX;
  std::string cursor = args["cursor"].kind == Json::String ? args["cursor"].text : std::string();
  while (!answer.empty() && answer.back() == '\n')
    answer.pop_back(); // (an answer's last line break starts no line of its own)
  std::vector<std::string_view> lines;
  for (size_t from = 0; from <= answer.size();)
  {
    size_t end = answer.find('\n', from);
    lines.push_back(std::string_view(answer).substr(from, end == std::string::npos ? std::string::npos : end - from));
    if (end == std::string::npos)
      break;
    from = end + 1;
  }
  // A cursor is LINE@MARK: the line of the answer it resumes at, and a mark of that line's text and the two before it, their
  // leading line numbers left out. Where an edit in between moved those lines, the cursor resumes where they are now.
  auto markAt = [&](size_t at)
  {
    uint32_t hash = 2166136261u;
    for (size_t k = at >= 2 ? at - 2 : 0; k <= at; ++k)
    {
      std::string_view text = lines[k];
      text.remove_prefix(std::min(text.size(), text.find_first_not_of(" \t0123456789")));
      for (char c : text)
        hash = (hash ^ uint8_t(c)) * 16777619u;
      hash = (hash ^ uint8_t('\n')) * 16777619u;
    }
    char written[9];
    snprintf(written, sizeof written, "%08x", hash);
    return std::string(written);
  };
  size_t first = 0;
  if (!cursor.empty())
  {
    size_t at = cursor.find('@');
    std::string index = cursor.substr(0, at), mark = at == std::string::npos ? std::string() : cursor.substr(at + 1);
    bool number = !index.empty() && index.size() <= 9 && index.find_first_not_of("0123456789") == std::string::npos;
    if (!number || (mark.empty() && size_t(std::stoul(index)) >= lines.size()))
    {
      answer = tool + ": the cursor " + cursor + " is no place in the answer, which has " + std::to_string(lines.size()) +
               (lines.size() == 1 ? " line" : " lines") + " now (a cursor is the one a cut answer of this same query ended with; the program may have changed since)";
      return 1;
    }
    first = size_t(std::stoul(index));
    if (!mark.empty() && (first >= lines.size() || markAt(first) != mark))
    {
      // (the nearest lines so marked: several, when the same lines repeat)
      size_t found = SIZE_MAX;
      for (size_t k = 0; k < lines.size(); ++k)
        if ((found == SIZE_MAX || (k > first ? k - first : first - k) < (found > first ? found - first : first - found)) && markAt(k) == mark)
          found = k;
      if (found == SIZE_MAX)
      {
        answer = tool + ": the cursor " + cursor + " resumes at lines that are no longer in the answer (they changed since the answer it "
               "ended): ask again without it";
        return 1;
      }
      first = found;
    }
  }
  std::string cut;
  // (body numbers a line in ten: a page that starts between two numbers gets its first line's, counted from the number
  // above it, `N text` or a fold's `N-M text`, at most ten lines up and with no declaration's title or note in between)
  if (tool == "body" && first > 0 && first < lines.size())
  {
    auto numbered = [](std::string_view text, size_t& number)
    {
      size_t digits = text.find_first_not_of("0123456789");
      if (digits == 0 || digits == std::string_view::npos || digits > 9)
        return false;
      if (text[digits] == '-')
      {
        size_t end = text.find_first_not_of("0123456789", digits + 1);
        if (end == digits + 1 || end == std::string_view::npos || end - digits > 10 || text[end] != ' ')
          return false;
        number = size_t(std::stoul(std::string(text.substr(digits + 1, end - digits - 1))));
        return true;
      }
      if (text[digits] != ' ')
        return false;
      number = size_t(std::stoul(std::string(text.substr(0, digits))));
      return true;
    };
    auto noSource = [](std::string_view text)
    {
      return text.starts_with("...") || text.starts_with("note: ") || text.starts_with("next: ") ||
             (!text.empty() && text[0] != ' ' && text[0] != '\t' && text.find(".kpp:") != std::string_view::npos && text.find("  ") != std::string_view::npos);
    };
    size_t number = 0;
    if (!numbered(lines[first], number) && !noSource(lines[first]))
      for (size_t k = first; k-- > 0 && first - k <= 10;)
      {
        if (noSource(lines[k]))
          break;
        if (numbered(lines[k], number))
        {
          cut = std::to_string(number + (first - k)) + " ";
          break;
        }
      }
  }
  size_t next = first;
  for (; next < lines.size() && (next == first || cut.size() + lines[next].size() + 1 <= limit); ++next)
    cut += (next == first ? "" : "\n") + std::string(lines[next]);
  if (next < lines.size())
  {
    std::string written = std::to_string(next) + "@" + markAt(next);
    // (records stay records: an object a line to the end)
    if (lines[first].starts_with("{\"record\":"))
      cut += "\n{\"record\":\"next\",\"cursor\":\"" + written + "\",\"more\":" + std::to_string(lines.size() - next) + "}";
    else
      cut += "\nnext: " + written + " (" + std::to_string(lines.size() - next) + (lines.size() - next == 1 ? " more line" : " more lines") +
             "; the same query with cursor " + written + " gives them)";
  }
  answer = std::move(cut);
  return 0;
}

namespace
{
// Whether what a name found is of the kind asked for (body's only), else error says what it is.
bool onlyKind(Queries& q, const std::vector<Decl*>& found, const std::string& only, std::string& error)
{
  if (only.empty())
    return error.empty();
  for (Decl* d : found)
    if (NodeKind kind = d->kind; only == "function" ? kind != NodeKind::FunctionDecl : only == "class" ? kind != NodeKind::ClassDecl : kind != NodeKind::VariableDecl)
    {
      error = "body: of a " + only + ", not " + q.title(d) + "  " + q.place(d);
      return false;
    }
  return error.empty();
}

int answerWholeQuery(CompileFunction compile, const std::string& self, const std::vector<std::string>& cell, const std::string& tool,
                     const std::string& arguments, std::string& answer)
{
  transportOff = true; // (no editor here: what the server would tell one goes nowhere)
  answer.clear();
  // `kpp fix`'s check: every diagnostic, where check's answer has the first 200 (an agent's tool is check: this is none
  // of the list).
  bool everyDiagnostic = tool == "diagnostics";
  const QueryTool* known = queryToolNamed(everyDiagnostic ? "check" : tool);
  if (!known)
  {
    answer = "no query tool is named " + tool + " (the tools: " + queryToolNames() + ")";
    return 2;
  }
  JsonParser parser{arguments.empty() ? std::string_view("{}") : std::string_view(arguments)};
  Json args = parser.value();
  if (!parser.ok)
    args = Json();
  if (args.kind == Json::Object)
    renameAliases(*known, args);
  if (std::string wrong = checkArguments(*known, args); !wrong.empty())
  {
    answer = wrong;
    return 2;
  }
  std::error_code ec;
  fs::path folder = fs::current_path(ec);
  if (!queryState || queryState->cell != cell || queryState->folder != folder)
  {
    delete queryState;
    queryState = new QueryState;
    queryState->cell = cell;
    queryState->folder = folder;
    queryState->server.compile = compile;
    queryState->server.initialized = true;
    queryState->server.workspace = folder;
  }
  Server& server = queryState->server;
  // The cell, chosen again when build.kpp changed (its description may change what the cell compiles).
  std::string stamp = stampOfFile(projectFolderOf(folder) / "build.kpp");
  if (!queryState->chosen || stamp != queryState->buildStamp)
  {
    ProjectCheck wanted;
    std::string error;
    if (!readCell(cell, wanted, error) || !server.chooseArguments(self.c_str(), wanted, error))
    {
      answer = error;
      return 2;
    }
    queryState->chosen = true;
    queryState->buildStamp = stamp;
  }
  // The program as its files are now: the kept one when no file changed (the check replays), else checked again
  // (incrementally where it can be).
  server.check();
  auto text = [&](const char* key) { return args[key].kind == Json::String ? args[key].text : std::string(); };
  auto number = [&](const char* key, int64_t otherwise) { return args[key].kind == Json::Number ? args[key].integer() : otherwise; };
  if (tool == "check" || everyDiagnostic)
  {
    KeptProgram none;
    Queries q{server, none, folder};
    if (everyDiagnostic || !args["sinceLast"].boolean)
    {
      answer = q.check(everyDiagnostic ? SIZE_MAX : 200, nullptr, nullptr, everyDiagnostic);
      return 0;
    }
    auto& clients = queryState->lastChecks;
    std::string client = text("client").empty() ? std::string("kpp query") : text("client");
    auto known = std::find_if(clients.begin(), clients.end(), [&](const auto& c) { return c.first == client; });
    std::vector<Queries::Checked> now;
    answer = q.check(200, known == clients.end() ? nullptr : &known->second, &now);
    if (known != clients.end())
      clients.erase(known);
    clients.push_back({client, std::move(now)});
    if (clients.size() > QueryState::LAST_CHECKS)
      clients.erase(clients.begin());
    return 0;
  }
  std::string error;
  bool answered = false;
  server.onProgram([&](const KeptProgram& program)
  {
    answered = true;
    Queries q{server, program, folder};
    bool records = text("format") == "jsonl";
    size_t limit = size_t(std::max<int64_t>(1, number("limit", tool == "find" || tool == "tests" ? 50 : tool == "body" ? 400 : 200)));
    // The queries that walk the calls, and every answer as records: one of them for each name, with the request's rules,
    // which are read once (an assumption's names are looked up in the whole program).
    std::optional<CallQueries> taken;
    std::string takenWrong;
    auto calls = [&](std::string& wrong)
    {
      if (!taken)
      {
        CallQueries c(q);
        c.asked.limit = limit;
        c.asked.records = records;
        c.asked.walks = tool != "references";
        c.asked.reads = args["reads"].boolean;
        c.asked.functions = args["functions"].boolean;
        c.asked.effects = args["effects"].boolean;
        c.asked.depth = number("depth", tool == "callees" ? 1 : -1);
        c.take(args, takenWrong);
        taken.emplace(std::move(c));
      }
      wrong = takenWrong;
      return *taken;
    };
    if (tool == "reach" || tool == "graph" || tool == "changed")
    {
      CallQueries c = calls(error);
      if (!error.empty())
        return;
      if (tool == "graph")
        answer = c.graph(text("under"), error);
      else if (tool == "changed")
        answer = c.changed(text("since"), text("stamp"), args.has("cursor"), error);
      else
      {
        std::vector<std::pair<std::string, int64_t>> names;
        for (const std::string& value : stringsOf(args["names"]))
        {
          int64_t line = number("line", 0);
          std::string name = withoutLine(value, line);
          names.push_back({name, line});
        }
        answer = c.reach(names, error);
      }
      if (std::string note = q.errorsNote(); records && error.empty() && !note.empty())
        c.out.clear(), c.put(c.record("note").set("text", note.substr(note.find_first_not_of('\n')))), answer += c.out;
      return;
    }
    if (tool == "rename")
    {
      int64_t line = number("line", 0);
      std::string name = withoutLine(text("name"), line);
      answer = q.rename(name, text("to"), line, error);
      return;
    }
    if (tool == "replace" || tool == "insertAfter")
    {
      int64_t line = number("line", 0);
      std::string name = withoutLine(text("name"), line);
      // (text given empty: the declaration removed)
      answer = q.edit(tool, name, line, text("text"), text("from"), error, std::string(), std::string(), args.has("text") && text("text").empty());
      return;
    }
    if (tool == "edit")
    {
      int64_t line = number("line", 0);
      std::string name = withoutLine(text("name"), line);
      answer = q.edit(tool, name, line, text("new"), text("newFrom"), error, text("old"), text("oldFrom"));
      return;
    }
    if (tool == "path")
    {
      std::vector<std::string> ends = stringsOf(args["names"]);
      if (ends.size() != 2)
      {
        error = "path: of two functions, the one the chain starts at and the one it ends at, not " + std::to_string(ends.size());
        return;
      }
      int64_t fromLine = 0, toLine = 0;
      std::string from = withoutLine(ends[0], fromLine), to = withoutLine(ends[1], toLine);
      if (CallQueries c = calls(error); error.empty())
        answer = c.path(from, fromLine, to, toLine, error);
      return;
    }
    if (tool == "type")
    {
      answer = q.type(text("place"), error);
      return;
    }
    if (tool == "tests" && (!text("changed").empty() || !args.has("names")))
    {
      if (text("changed").empty() || args.has("names"))
        error = "tests: of names, or of what changed against a revision (changed): one of them";
      else
        answer = q.testsChanged(text("changed"), limit, error);
      return;
    }
    // Each value of the tool's strings parameter answered in turn, a blank line between; one that fails says why in its
    // place, and the query fails when all do. The note on the program's errors, which each answer ends with, once at the end.
    std::vector<std::string> values;
    for (const QueryParameter& p : known->parameters)
      if (p.positional && std::string(p.type) == "strings")
        values = stringsOf(args[p.name]);
    std::string note = q.errorsNote(), rev = text("rev"), diff = text("diff");
    if (tool == "body" && (args.has("match") || args.has("lines") || args.has("context")))
    {
      std::string lines = text("lines");
      if (!diff.empty())
        error = "body: match and lines are of a declaration's text, diff of its changes: not both";
      else if (args.has("context") && !args.has("match"))
        error = "body: context is the lines around each line match finds: give match too";
      else if (number("context", 0) < 0)
        error = "body: context is a number of lines, not " + std::to_string(number("context", 0));
      else if (args.has("lines"))
      {
        size_t dash = lines.find('-');
        std::string a = lines.substr(0, dash), b = dash == std::string::npos ? a : lines.substr(dash + 1);
        auto isLine = [](const std::string& s) { return !s.empty() && s.size() < 10 && s.find_first_not_of("0123456789") == std::string::npos; };
        if (!isLine(a) || !isLine(b) || std::stoul(a) == 0 || std::stoul(a) > std::stoul(b))
          error = "body: lines is a range of a file's lines, FIRST-LAST (820-860) or one LINE, not `" + lines + "`";
        else
          q.cut.first = std::stoul(a), q.cut.last = std::stoul(b);
      }
      if (error.empty() && args.has("match"))
      {
        try
        {
          std::regex::flag_type flags = std::regex::ECMAScript | std::regex::optimize;
#ifdef __GLIBCXX__
          // (libstdc++'s backtracking search has no step limit, where MSVC's and libc++'s throw: a pattern such as
          // `(\s*\S*)*x` would hold the server for ever. Its polynomial search takes no back-reference.)
          flags |= std::regex_constants::__polynomial;
#endif
          q.cut.match = std::regex(text("match"), flags);
          q.cut.matching = true;
          q.cut.context = size_t(number("context", 2));
        }
        catch (const std::regex_error&)
        {
          error = "body: match is no regular expression (ECMAScript's): `" + text("match") + "`";
        }
      }
      if (!error.empty())
        return;
    }
    size_t failed = 0;
    for (size_t k = 0; k < values.size(); ++k)
    {
      int64_t line = number("line", 0);
      std::string value = tool == "find" || tool == "outline" ? values[k] : withoutLine(values[k], line), one, wrong;
      if (records)
      {
        CallQueries c = calls(wrong);
        if (values.size() > 1)
          c.of = values[k];
        auto declarations = [&] { return q.atLine(q.lookup(value, wrong), line, value, wrong); };
        if (!wrong.empty())
          ;
        else if (!rev.empty() || !diff.empty() || q.cut.any())
          wrong = tool + ": format jsonl is of the program as it is now, a declaration whole: not with rev, diff, match or lines";
        else if (tool == "effects")
          one = c.effects(value, line, wrong);
        else if (tool == "callees")
          one = c.callees(value, line, wrong);
        else if (tool == "owners")
          one = c.owners(value, line, wrong);
        else if (tool == "outline")
          one = c.outlineRecords(value, number("depth", -1), wrong);
        else if (tool == "body")
        {
          std::vector<Decl*> found = declarations();
          if (wrong.empty() && onlyKind(q, found, text("only"), wrong))
            one = c.bodyRecords(found);
        }
        else if (tool == "implementations")
        {
          std::vector<Decl*> found = declarations();
          if (wrong.empty())
            one = c.implementationsRecords(found);
        }
        else if (tool == "references" && !text("as").empty())
        {
          q.holders(value, line, limit, wrong, [&](Decl* member, const ParsedFile* f, uint32_t token, const std::string& how, const std::string& captured)
          {
            Json r = c.record(member ? "field" : "capture");
            r.set(member ? "name" : "captured", member ? q.qualified(member) : captured).set("how", how);
            c.setPlace(r, f, token);
            c.put(r);
          });
          one = c.out;
        }
        else if (tool == "references")
        {
          std::vector<Decl*> found = declarations();
          if (wrong.empty() && q.accessFits(found, "references", text("access"), wrong))
            one = c.referencesRecords(found, text("access"));
        }
        if (!wrong.empty())
        {
          c.out.clear();
          c.put(c.record("error").set("text", wrong));
          one = values.size() > 1 ? c.out : wrong;
          ++failed;
        }
        answer += one;
        continue;
      }
      // (a line is of a file as it is now)
      if (!rev.empty() && (line || Queries::isPlace(value)) && tool != "outline" && tool != "find")
        wrong = "rev: " + values[k] + " picks by a line of the file as it is now: name it without one";
      else if (!rev.empty() && (!diff.empty() || args["inherited"].boolean))
        wrong = std::string("rev: not with ") + (diff.empty() ? "inherited (a revision's members are those its file declares)" : "diff (one revision)");
      else if (tool == "find" && !rev.empty())
        one = q.findAt(value, rev, limit, wrong);
      else if (tool == "members" && !rev.empty())
        one = q.membersAt(value, rev, text("what"), text("filter"), wrong);
      else if (tool == "body" && !rev.empty())
        one = q.bodyAt(value, rev, limit, args["full"].boolean, wrong);
      else if (tool == "body" && !diff.empty())
        one = q.bodyDiff(value, line, diff, wrong);
      else if (tool == "outline" && !rev.empty())
        one = q.outlineAt(value, rev, number("depth", -1), wrong);
      else if (tool == "find")
        one = q.find(value, limit, wrong, values.size() > 1); // (its lines name no text: several are headed)
      else if (tool == "declaration")
        one = q.declaration(value, line, wrong);
      else if (tool == "members")
        one = q.members(value, text("what"), args["inherited"].boolean, text("filter"), wrong);
      else if (tool == "references" && !text("as").empty() && !text("access").empty())
        wrong = "references: as is what holds a type, access a variable's reads or writes: one of them";
      else if (tool == "references" && !text("as").empty())
        one = q.holders(value, line, limit, wrong);
      else if (tool == "references")
        one = q.references(value, line, limit, text("access"), wrong);
      else if (tool == "callers" && args["runs"].boolean)
      {
        if (!text("access").empty())
          wrong = "callers: runs is of a function, access of a variable's reads or writes: one of them";
        else if (CallQueries c = calls(wrong); wrong.empty())
          one = c.callers(value, line, wrong);
      }
      else if (tool == "callers")
        one = q.callers(value, line, limit, text("access"), wrong);
      else if (tool == "body")
      {
        if (text("only").empty() || onlyKind(q, q.atLine(q.lookup(value, wrong), line, value, wrong), text("only"), wrong))
          one = q.body(value, line, limit, args["full"].boolean, wrong);
      }
      else if (tool == "implementations")
        one = q.implementations(value, line, wrong);
      else if (tool == "tests")
        one = q.tests(value, line, limit, wrong);
      else if (tool == "outline")
        one = q.outline(value, number("depth", -1), wrong);
      else if (tool == "callees")
      {
        if (CallQueries c = calls(wrong); wrong.empty())
          one = c.callees(value, line, wrong);
      }
      else if (tool == "layout")
        one = q.layout(value, wrong);
      else if (tool == "effects")
      {
        if (CallQueries c = calls(wrong); wrong.empty())
          one = c.effects(value, line, wrong);
      }
      else if (tool == "owners")
        one = calls(wrong).owners(value, line, wrong);
      if (!wrong.empty())
        one = wrong, ++failed;
      if (!note.empty() && one.size() >= note.size() && one.compare(one.size() - note.size(), note.size(), note) == 0)
        one.erase(one.size() - note.size());
      answer += (k ? "\n\n" : "") + one;
    }
    if (failed && failed == values.size())
      error = answer, answer.clear();
    else if (records && !note.empty())
    {
      CallQueries c(q);
      c.put(c.record("note").set("text", note.substr(note.find_first_not_of('\n'))));
      answer += c.out;
    }
    else
      answer += note;
  });
  if (!answered)
  {
    answer = "the program could not be checked, so there is nothing to answer from:\n" + Queries{server, KeptProgram{}, folder}.check();
    return 1;
  }
  if (!error.empty())
  {
    answer = error;
    return 1;
  }
  return 0;
}
}

int runQuery(int argc, char** argv, CompileFunction compile)
{
  // kpp query [--project DIR] [--target T] [--configuration C] [--set NAME=VALUE] [--no-server] TOOL [WORD] [--PARAMETER [VALUE]]...
  std::vector<std::string> cell;
  std::string configuration = "debug", project;
  const QueryTool* tool = nullptr;
  Json arguments = Json::object();
  // (a parameter given again, or a positional word after another: its value replaced)
  auto put = [&](const std::string& name, Json value)
  {
    for (auto& [key, existing] : arguments.members)
      if (key == name)
      {
        existing = std::move(value);
        return;
      }
    arguments.set(name, std::move(value));
  };
  bool server = true;
  // A tool's line of the usage: its words and parameters.
  auto toolUsage = [](const QueryTool& t)
  {
    std::string line = std::string("  ") + t.name;
    for (const QueryParameter& p : t.parameters)
    {
      std::string value = p.values ? p.values : std::string(p.type) == "integer" ? "N" : "TEXT";
      std::replace(value.begin(), value.end(), ',', '|');
      std::string name = p.name;
      if (name == "rev" || name == "diff")
        value = "REV";
      else if (name == "from" || name == "oldFrom" || name == "newFrom" || name == "cutFile" || name == "stamp")
        value = "FILE";
      else if (name == "since")
        value = "REV|FILE";
      else if (name == "assume")
        value = "EXPRESSION";
      std::string option = kebabCase(name);
      line += p.positional ? " " + std::string(name == "paths" ? "FILE" : name == "texts" ? "TEXT" : name == "place" ? "FILE:LINE [EXPRESSION]" : "NAME") + (std::string(p.type) == "strings" ? "..." : "")
              : p.required ? " --" + option + " " + value
                           : " [--" + option + (std::string(p.type) == "boolean" ? "]" : " " + value + "]");
    }
    return line;
  };
  auto usage = [&](const std::string& problem)
  {
    if (!problem.empty())
      fprintf(stderr, "kpp query: %s\n", problem.c_str());
    fprintf(stderr, "usage: kpp query [--project DIR] [--target T] [--configuration C] [--set NAME=VALUE] [--no-server] TOOL [WORDS]\n"
                    "                 [--PARAMETER VALUE]...\n"
                    "  in a project's folder (build.kpp) or below it, or of the project at or above DIR (--project: another\n"
                    "  checkout's, a worktree's), answered by the cell's compile server (--no-server: by this process); NAME... is\n"
                    "  one name or several, each answered in turn (NAME:LINE: of several declarations so named, the one on that\n"
                    "  line; FILE.kpp:LINE: the declaration holding that line); an operator function is named as written\n"
                    "  (Box::operator==, operator[], Box::operator new, Box::operator bool); the tools (docs/code-queries.md):\n");
    for (const QueryTool& t : queryTools())
      fprintf(stderr, "%s\n", toolUsage(t).c_str());
    return 2;
  };
  for (int i = 2; i < argc; ++i)
  {
    std::string a = argv[i];
    std::error_code ec;
    if (a == "--target" || a == "--configuration" || a == "--set" || a == "--project")
    {
      if (i + 1 >= argc)
        return usage(a + " needs a value");
      if (a == "--configuration")
        configuration = argv[++i];
      else if (a == "--project")
        project = argv[++i];
      else
      {
        cell.push_back(a);
        cell.push_back(argv[++i]);
      }
      continue;
    }
    if (a == "--no-server")
    {
      server = false;
      continue;
    }
    if (a == "--help")
      return usage(""), 0;
    if (!tool)
    {
      if (!(tool = queryToolNamed(a)))
        return usage("no tool is named " + a);
      continue;
    }
    if (a.size() > 2 && a.compare(0, 2, "--") == 0)
    {
      const QueryParameter* p = nullptr;
      for (const QueryParameter& q : tool->parameters)
        if (a.substr(2) == q.name || a.substr(2) == kebabCase(q.name) ||
            (q.alias && (std::string(",") + q.alias + ",").find("," + a.substr(2) + ",") != std::string::npos))
          p = &q;
      if (!p)
      {
        // (its own line of the usage alone: the whole usage hides what was wrong)
        fprintf(stderr, "kpp query: %s has no parameter %s; it takes:\n%s\n", tool->name, a.substr(2).c_str(), toolUsage(*tool).c_str());
        return 2;
      }
      if (std::string(p->type) == "strings")
      {
        // (a list's parameter given as an option, `--file F`: one value, a path from the current directory)
        if (i + 1 >= argc)
          return usage(a + " needs a value");
        std::string value = argv[++i];
        Json list = arguments.has(p->name) ? arguments[p->name] : Json::array();
        list.push(std::string(p->name) == "paths" ? fs::absolute(fs::path(value), ec).lexically_normal().string() : value);
        put(p->name, std::move(list));
        continue;
      }
      std::string type = p->type;
      if (type == "boolean")
      {
        put(p->name, true);
        continue;
      }
      if (i + 1 >= argc)
        return usage(a + " needs a value");
      std::string value = argv[++i];
      if (type == "integer")
      {
        char* end = nullptr;
        long long n = strtoll(value.c_str(), &end, 10);
        if (value.empty() || *end)
          return usage(a + " needs a number, not " + value);
        put(p->name, Json(n));
      }
      else if (std::string(p->name) == "from" || std::string(p->name) == "oldFrom" || std::string(p->name) == "newFrom" ||
               std::string(p->name) == "cutFile" || std::string(p->name) == "stamp" || (std::string(p->name) == "since" && fs::is_regular_file(fs::path(value), ec)))
      {
        // (a file from the current directory, which the server that answers is not in)
        std::error_code ec;
        put(p->name, fs::absolute(fs::path(value), ec).lexically_normal().string());
      }
      else
        put(p->name, value);
      continue;
    }
    const QueryParameter* positional = nullptr;
    for (const QueryParameter& q : tool->parameters)
      if (q.positional)
        positional = &q;
    if (!positional)
      return usage(std::string(tool->name) + " takes no more words: " + a);
    // (a place's file from the current directory when it is there, else the end of a path, as the server finds it)
    if (Queries::isPlace(a))
    {
      std::error_code ec;
      size_t colon = a.rfind(':');
      if (fs::path file(a.substr(0, colon)); file.is_relative() && fs::is_regular_file(file, ec))
        a = fs::absolute(file, ec).lexically_normal().string() + a.substr(colon);
    }
    if (std::string(positional->type) == "strings")
    {
      // Each word a value, of which a name may have several words (continuesName's); a file from the current directory,
      // which need not be the project's folder.
      Json list = arguments.has(positional->name) ? arguments[positional->name] : Json::array();
      std::error_code ec;
      if (std::string(positional->name) == "paths")
        list.push(fs::absolute(fs::path(a), ec).lexically_normal().string());
      else if (!list.items.empty() && continuesName(list.items.back().text))
        list.items.back().text += " " + a;
      else
        list.push(a);
      put(positional->name, std::move(list));
      continue;
    }
    // (a name of several words: `test Stacking::Empty`, `operator ==`; type's place: its file from the current directory)
    if (std::string(positional->name) == "place" && !arguments.has(positional->name))
      if (size_t colon = a.rfind(':'); colon != std::string::npos && colon > 1)
        a = fs::absolute(fs::path(a.substr(0, colon)), ec).lexically_normal().string() + a.substr(colon);
    std::string value = arguments.has(positional->name) ? arguments[positional->name].text + " " + a : a;
    put(positional->name, value);
  }
  if (!tool)
    return usage(argc > 2 ? "" : "which tool?");
  cell = cellOptions(configuration, cell);
  std::error_code ec;
  if (!project.empty() && !fs::is_directory(fs::path(project), ec))
    if (fs::path worktree = worktreeNamed(fs::current_path(ec), project); !worktree.empty())
      project = worktree.string();
  if (!project.empty() && !fs::is_directory(fs::path(project), ec))
  {
    fprintf(stderr, "kpp query: --project %s: there is no such folder, nor a worktree so named\n", project.c_str());
    return 2;
  }
  fs::path folder = projectFolderOf(project.empty() ? fs::current_path(ec) : fs::path(project));
  std::string request;
  write(arguments, request);
  std::string answer, why;
  int code = 0;
  if (server && queryThroughServer(folder.string(), cell, tool->name, request, answer, code, why))
  {
    if (!answer.empty() && answer.back() != '\n')
      answer += '\n';
    fwrite(answer.data(), 1, answer.size(), code == 0 ? stdout : stderr);
    return code;
  }
  if (server)
    fprintf(stderr, "kpp query: no compile server answered (%s); answering in this process\n", why.c_str());
  // (the check's prints are captured, and the standard streams point at the null device after it: the answer goes to
  // the streams this process was given)
  host::Stream in = host::noStream, out = host::noStream, err = host::noStream;
  host::takeStandardStreams(in, out, err);
  fs::current_path(folder, ec);
  code = answerQuery(compile, compilerPath().string(), cell, tool->name, request, answer);
  if (!answer.empty() && answer.back() != '\n')
    answer += '\n';
  host::writeStream(code == 0 ? out : err, answer.data(), answer.size());
  std::_Exit(code); // (the program checked here is not freed: seconds on a large one)
}

// ---------------- kpp fix ----------------

int runFix(int argc, char** argv, CompileFunction compile)
{
  std::vector<std::string> cell;
  std::string configuration = "debug";
  bool server = true;
  auto usage = [&](const std::string& problem)
  {
    if (!problem.empty())
      fprintf(stderr, "kpp fix: %s\n", problem.c_str());
    fprintf(stderr, "usage: kpp fix [--target T] [--configuration C] [--set NAME=VALUE] [--no-server]\n"
                    "  in a project's folder (build.kpp) or below it: checks the program as kpp query check does, makes in the\n"
                    "  project's files every fix an error or a warning states exactly (\"write `NEW`, not `OLD`\", \"remove `OLD`\"),\n"
                    "  and checks again until none is left; then what it fixed and what is left to fix by hand\n");
    return 2;
  };
  for (int i = 2; i < argc; ++i)
  {
    std::string a = argv[i];
    if (a == "--target" || a == "--configuration" || a == "--set")
    {
      if (i + 1 >= argc)
        return usage(a + " needs a value");
      if (a == "--configuration")
        configuration = argv[++i];
      else
      {
        cell.push_back(a);
        cell.push_back(argv[++i]);
      }
    }
    else if (a == "--no-server")
      server = false;
    else if (a == "--help")
      return usage(""), 0;
    else
      return usage("it takes no " + a);
  }
  cell = cellOptions(configuration, cell);
  std::error_code ec;
  fs::path folder = projectFolderOf(fs::current_path(ec));
  // (in this process the check's prints are captured, and the standard streams point at the null device after it: what
  // is said goes to the streams this process was given)
  host::Stream in = host::noStream, out = host::noStream, err = host::noStream;
  auto say = [&](host::Stream stream, FILE* file, const std::string& text)
  {
    if (stream != host::noStream)
      host::writeStream(stream, text.data(), text.size());
    else
      fwrite(text.data(), 1, text.size(), file);
  };
  auto check = [&](std::string& answer)
  {
    int code = 0;
    std::string why;
    if (server && queryThroughServer(folder.string(), cell, "diagnostics", "{}", answer, code, why))
      return code;
    if (server)
    {
      fprintf(stderr, "kpp fix: no compile server answered (%s); checking in this process\n", why.c_str());
      server = false;
    }
    if (out == host::noStream)
    {
      fflush(stdout);
      fflush(stderr);
      host::takeStandardStreams(in, out, err);
      fs::current_path(folder, ec);
    }
    return answerQuery(compile, compilerPath().string(), cell, "diagnostics", "{}", answer);
  };
  // A fix can uncover the next one (an argument's braces inside a call that was no call before), so the check runs
  // again after each round of fixes; a program whose fixes never end (none known) stops here.
  const size_t maxRounds = 50;
  std::vector<CheckRow> fixed, left;
  std::set<std::string> filesWritten;
  std::string head, problem;
  size_t rounds = 0;
  int code = 0;
  for (;;)
  {
    std::string answer;
    code = check(answer);
    std::vector<CheckRow> rows;
    readCheckAnswer(answer, head, rows);
    left.clear();
    if (code != 0)
    {
      head = answer;
      break;
    }
    size_t before = fixed.size();
    if (rounds < maxRounds)
      applyQuickFixes(folder, rows, fixed, left, problem);
    else
      left = rows;
    for (size_t i = before; i < fixed.size(); ++i)
      filesWritten.insert(fixed[i].path);
    if (fixed.size() == before)
      break;
    ++rounds;
  }
  std::string report;
  if (!fixed.empty())
    report += "fixed " + std::to_string(fixed.size()) + (fixed.size() == 1 ? " place in " : " places in ") + std::to_string(filesWritten.size()) +
              (filesWritten.size() == 1 ? " file:\n" : " files:\n") + groupedRows(fixed, false);
  report += head + "\n" + groupedRows(left, true);
  if (rounds == maxRounds)
    report += "kpp fix stopped after " + std::to_string(maxRounds) + " rounds of fixes: fixes may be left\n";
  bool errors = code != 0 || head.find("the check failed") != std::string::npos || !problem.empty();
  for (const CheckRow& row : left)
    errors = errors || row.severity == "error";
  say(out, stdout, report);
  if (!problem.empty())
    say(err, stderr, "kpp fix: " + problem + "\n");
  if (out != host::noStream)
    std::_Exit(errors ? 1 : 0); // (the program checked here is not freed: seconds on a large one)
  return errors ? 1 : 0;
}

// ---------------- kpp --mcp ----------------

namespace
{
  // The protocol versions this server speaks, the newest last: tools alone, of text, which none of them changed.
  const char* const mcpVersions[] = {"2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25"};

  // A message of MCP's stdio transport: one JSON-RPC message on a line (write escapes the line breaks of its text).
  void sendMcp(const Json& message)
  {
    std::string body;
    write(message, body);
    body += '\n';
    std::lock_guard lock(outputMutex);
    writeHandle(output, body);
  }

  void answerMcp(const Json& id, Json result) { sendMcp(Json::object().set("jsonrpc", "2.0").set("id", id).set("result", std::move(result))); }

  void refuseMcp(const Json& id, int code, const std::string& message)
  {
    sendMcp(Json::object().set("jsonrpc", "2.0").set("id", id).set("error", Json::object().set("code", code).set("message", message)));
  }

  // Each tool's parameter beside its own: the project asked, when it is not the one this server was started for. Agents
  // passed their own folder on nearly every call; it says first when to leave it out.
  const char* mcpProjectParameter =
    "Leave it out, except for another checkout: its folder or a git worktree's name";

  // A tool as tools/list gives it: its parameters as a JSON Schema object.
  Json mcpToolOf(const QueryTool& tool)
  {
    Json properties = Json::object(), required = Json::array();
    for (const QueryParameter& p : tool.parameters)
    {
      Json property = std::string(p.type) == "strings"
                        ? Json::object().set("type", "array").set("items", Json::object().set("type", "string")).set("minItems", 1).set("description", p.description)
                        : Json::object().set("type", p.type).set("description", p.description);
      if (p.values)
      {
        Json values = Json::array();
        std::string list = p.values;
        for (size_t from = 0; from <= list.size();)
        {
          size_t comma = list.find(',', from);
          values.push(list.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
          if (comma == std::string::npos)
            break;
          from = comma + 1;
        }
        property.set("enum", std::move(values));
      }
      properties.set(p.name, std::move(property));
      if (p.required)
        required.push(p.name);
    }
    properties.set("project", Json::object().set("type", "string").set("description", mcpProjectParameter));
    Json schema = Json::object().set("type", "object").set("properties", std::move(properties));
    if (!required.items.empty())
      schema.set("required", std::move(required));
    schema.set("additionalProperties", false);
    return Json::object()
      .set("name", tool.name)
      .set("description", tool.description)
      .set("inputSchema", std::move(schema))
      .set("annotations", Json::object().set("readOnlyHint", !tool.writes && std::string(tool.name) != "changed").set("openWorldHint", false)); // (changed writes its stamp)
  }

  // What an agent is told when it connects (initialize's instructions).
  const char* mcpInstructions =
    // The rule, then the order of a change, then what each tool stands in for: a client may show only the start.
    "kpp's code queries: this project's program as the kpp compiler resolved it, asked by name. Ask them before a text "
    "search and before reading a .kpp file: the answers are shorter, and a use is one the compiler resolved. The program "
    "is that of the folder this "
    "server was started in, a worktree session's own worktree (check names it and its branch): give project (a folder, "
    "or a worktree's name) only to ask about another checkout.\n\n"
    "A change, in order: outline a file you do not know; body the functions you will change; "
    "edit a few lines of one, replace the whole of one or insertAfter a new one; "
    "check with sinceLast for the errors that made or mended; tests with changed for the tests to run.\n\n"
    "Instead of a text search: find (a name you know a part of), references and callers (uses; access write: what "
    "writes a variable; as field: what holds a type), implementations (derived classes, overrides), rename (in every "
    "file). Instead of reading files: declaration (what a name is), members (a class's fields and methods), body (a "
    "long class as an overview; match or lines: only the lines of a long one you need; rev and diff: at another "
    "revision, instead of git show or diff), callees and path (what a function calls, how one "
    "reaches another; assume, as, types: given what is known), effects (what a function and all it calls can write), "
    "type (an auto's type, a call's overload), layout (offsets and padding). For a script, on the command line: kpp "
    "query reach, owners, changed, graph.\n\n"
    "Names are written as code writes them (Inserter, Inserter::update; the tail of a qualified name is enough; a test "
    "as `test Name`), and a tool takes several in one call (names: a list): ask for all you need at once. Places are "
    "path:line, from the project's folder. A place is also a name: the "
    "declaration holding that line (body src/Box.kpp:120). A long answer ends with `next: CURSOR`: the same call with "
    "that cursor gives the rest. Answers follow the files as they are now; the first query checks the whole program.";
}

int runMcpServer(int argc, char** argv, CompileFunction compile)
{
  std::vector<std::string> cell;
  std::string configuration = "debug", project;
  bool server = true;
  for (int i = 2; i < argc; ++i)
  {
    std::string a = argv[i];
    if ((a == "--target" || a == "--configuration" || a == "--set" || a == "--project") && i + 1 < argc)
    {
      if (a == "--configuration")
        configuration = argv[++i];
      else if (a == "--project")
        project = argv[++i];
      else
      {
        cell.push_back(a);
        cell.push_back(argv[++i]);
      }
    }
    else if (a == "--no-server")
      server = false;
    else
    {
      fprintf(stderr, "kpp --mcp: %s is not an option of it\nusage: kpp --mcp [--project DIR] [--target T] [--configuration C] [--set NAME=VALUE] "
                      "[--no-server], in a project's folder or for the project at or above DIR (docs/code-queries.md)\n", a.c_str());
      return 2;
    }
  }
  cell = cellOptions(configuration, cell);
  std::error_code ec;
  if (!project.empty() && !fs::is_directory(fs::path(project), ec))
  {
    fprintf(stderr, "kpp --mcp: --project %s: there is no such folder\n", project.c_str());
    return 2;
  }
  const fs::path folder = projectFolderOf(project.empty() ? fs::current_path(ec) : fs::path(project));
  fs::current_path(folder, ec);
  // The protocol has stdin and stdout to itself: what a check prints in this process goes to NUL (buildInThisProcess
  // captures it), this server's log to the stderr it was started with.
  host::takeStandardStreams(input, output, logHandle);
  logPrefix = "kpp --mcp: ";
  std::string line, pending;
  char buffer[65536];
  for (;;)
  {
    size_t end = pending.find('\n');
    if (end == std::string::npos)
    {
      size_t n = host::readStream(input, buffer, sizeof buffer);
      if (n == 0)
        break;
      pending.append(buffer, n);
      continue;
    }
    line = pending.substr(0, end);
    pending.erase(0, end + 1);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.find_first_not_of(" \t") == std::string::npos)
      continue;
    JsonParser parser{line};
    Json m = parser.value();
    if (!parser.ok)
    {
      refuseMcp(Json(), -32700, "a line that is no JSON");
      continue;
    }
    if (m.kind != Json::Object)
    {
      refuseMcp(Json(), -32600, "a message that is no JSON object (one request a line, no batches)");
      continue;
    }
    const Json& id = m["id"];
    if (m["method"].kind != Json::String)
    {
      bool answer = false; // (an answer to a request of this server's, which asks none)
      for (const auto& member : m.members)
        answer = answer || member.first == "result" || member.first == "error";
      if (!answer)
        refuseMcp(id, -32600, "a message with no method");
      continue;
    }
    const std::string& method = m["method"].text;
    if (id.kind == Json::Null)
      continue; // a notification (notifications/initialized, notifications/cancelled): nothing to answer
    const Json& params = m["params"];
    if (method == "initialize")
    {
      std::string version = mcpVersions[std::size(mcpVersions) - 1];
      for (const char* known : mcpVersions)
        if (params["protocolVersion"].text == known)
          version = known;
      answerMcp(id, Json::object()
                      .set("protocolVersion", version)
                      .set("capabilities", Json::object().set("tools", Json::object().set("listChanged", false)))
                      .set("serverInfo", Json::object().set("name", "kpp").set("version", kppVersion()))
                      .set("instructions", mcpInstructions));
    }
    else if (method == "ping")
      answerMcp(id, Json::object());
    else if (method == "tools/list")
    {
      Json tools = Json::array();
      for (const QueryTool& t : queryTools())
        if (!t.script)
          tools.push(mcpToolOf(t));
      answerMcp(id, Json::object().set("tools", std::move(tools)));
    }
    else if (method == "tools/call")
    {
      std::string tool = params["name"].text;
      if (!queryToolNamed(tool))
      {
        refuseMcp(id, -32602, "no tool is named " + tool + " (the tools: " + queryToolNames() + ")");
        continue;
      }
      if (queryToolNamed(tool)->script)
      {
        refuseMcp(id, -32602, tool + " is asked on the command line, for a script: kpp query " + tool + " (kpp query --help)");
        continue;
      }
      // The call's project, when it names one: its own folder's compile server answers, as kpp query's there would.
      Json arguments = params["arguments"].kind == Json::Null ? Json::object() : params["arguments"];
      fs::path asked = folder;
      std::string answer, why;
      int code = 0;
      if (arguments.kind == Json::Object && arguments.has("project"))
      {
        const Json given = arguments["project"];
        std::erase_if(arguments.members, [](const auto& member) { return member.first == "project"; });
        fs::path named = given.kind == Json::String ? fs::path(given.text) : fs::path();
        if (named.is_relative())
          named = folder / named;
        if (given.kind == Json::String && !fs::is_directory(named, ec))
          if (fs::path worktree = worktreeNamed(folder, given.text); !worktree.empty())
            named = worktree;
        if (given.kind != Json::String || given.text.empty() || !fs::is_directory(named, ec))
        {
          std::string written;
          write(given, written);
          answer = tool + ": project is a folder or a worktree's name, and there is no folder at " +
                   (given.kind == Json::String ? named.lexically_normal().generic_string() + " nor a worktree so named" : written);
          code = 2;
        }
        else
          asked = projectFolderOf(named.lexically_normal());
      }
      // (an agent's context is small: a long answer comes in pieces unless the call says how long)
      if (!queryToolNamed(tool)->writes && arguments.kind == Json::Object && !arguments.has("maxChars"))
        arguments.set("maxChars", Json(static_cast<long long>(20000)));
      // (check's sinceLast: this server is a client of its own)
      if (tool == "check" && arguments.kind == Json::Object && !arguments.has("client"))
        arguments.set("client", "kpp --mcp " + std::to_string(host::processId()));
      std::string request;
      write(arguments, request);
      if (code == 0 && (!server || !queryThroughServer(asked.string(), cell, tool, request, answer, code, why)))
      {
        if (server)
          log("no compile server answered (%s); answering in this process", why.c_str());
        // (in this process one program is kept: another project's takes its place)
        fs::current_path(asked, ec);
        code = answerQuery(compile, compilerPath().string(), cell, tool, request, answer);
        fs::current_path(folder, ec);
      }
      while (!answer.empty() && answer.back() == '\n')
        answer.pop_back();
      answerMcp(id, Json::object()
                      .set("content", Json::array().push(Json::object().set("type", "text").set("text", answer)))
                      .set("isError", code != 0));
    }
    else
      refuseMcp(id, -32601, "no method " + method + " here: kpp --mcp has tools alone");
  }
  std::_Exit(0); // (a program checked in this process is not freed: seconds on a large one)
}
