// re2's differential harness (docs/path-to-factorio.md, "re2 converts"): built once with the C++ library and once
// converted with it, it must print the same bytes, and the library's messages on stderr the same text. The game
// matches with RE2 on patterns of its own (RE2::FullMatch with RE2::Arg's parsers, Consume, Replace, and Match
// through RegexUtil::replace); the harness runs those, and the rest of the library the game links:
// - the game's patterns on texts as the game gives them: technology names, addresses, versions, dependencies,
//   package names, mouse buttons, exchange strings, URLs to log, a debug adapter's headers, checksum lines and the
//   path macros of its configuration;
// - patterns of each construct of RE2's syntax, valid ones and each kind of error, with each set of options: whether
//   each compiles, its error and the text it names, its groups, its programs' sizes and fanout, the expression it
//   parsed, and its matches in texts unanchored, anchored at the start and at both ends, with RE2 choosing the
//   engine (the DFA, the one-pass, the bit-state and the NFA ones), and in parts of the texts;
// - each engine on its own on the same programs (Prog::SearchDFA, SearchNFA, SearchOnePass, SearchBitState), with
//   each kind of match; the programs' and their reverse programs' instructions, the simplified expressions, whole
//   DFAs, the ranges of what matches and the required prefixes;
// - Replace, GlobalReplace, Extract, QuoteMeta, Rewrite, CheckRewriteString, MaxSubmatch, Consume and
//   FindAndConsume;
// - RE2::Arg's parsers for each type they take, in base 10, 16, 8 and C's, at and past each type's limits;
// - memory limits: programs too large, DFAs that run out of memory and the engines after them;
// - random patterns on random texts, in UTF-8 and Latin-1;
// - threads matching with one RE2 at once (its DFAs' reader-writer lock);
// - StringPiece's own functions, and UTF-8 as the parser reads it (util/utf.h) and in patterns and texts: runes of 1 to
//   4 bytes, surrogates, runes past the last, and bytes that are no UTF-8;
// - LogMessage, the library's log line, on stderr (the library's own messages name their source file, whose path
//   differs between builds: the harness turns them off).
//
//   re2 > output.txt (harness.cmd re2 builds and compares both)
#include "re2/re2.h"
#include "re2/prog.h"
#include "re2/regexp.h"
#include "util/logging.h"
#include "util/utf.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <map>
#include <string>
#include <thread>
#include <vector>

using re2::RE2;
using re2::StringPiece;

static std::string out;

static void flushOut()
{
  fwrite(out.data(), 1, out.size(), stdout);
  out.clear();
}

static void endLine()
{
  out += '\n';
  if (out.size() > 65536)
    flushOut();
}

static void put(const char* text)
{
  out += text;
}

// Bytes as text: printable ASCII as it is, a backslash doubled, any other byte \xNN.
static void putBytes(const char* data, size_t size)
{
  static const char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < size; i++)
  {
    unsigned char c = (unsigned char)data[i];
    if (c == '\\')
      out += "\\\\";
    else if (c >= 0x20 && c < 0x7f)
      out += (char)c;
    else
    {
      out += "\\x";
      out += digits[c >> 4];
      out += digits[c & 15];
    }
  }
}

static void putText(const std::string& text)
{
  out += '"';
  putBytes(text.data(), text.size());
  out += '"';
}

static void putPiece(const StringPiece& piece)
{
  if (piece.data() == NULL)
  {
    out += "null";
    return;
  }
  out += '"';
  putBytes(piece.data(), piece.size());
  out += '"';
}

static void putInt(long long value)
{
  out += std::to_string(value);
}

static void putUnsigned(unsigned long long value)
{
  out += std::to_string(value);
}

static void putHex(unsigned long long value, int digits)
{
  static const char hex[] = "0123456789abcdef";
  for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4)
    out += hex[(value >> shift) & 15];
}

static void putBool(bool value)
{
  out += value ? '1' : '0';
}

// A submatch as its place in text: start-end, or - when it took no part.
static void putSpan(const StringPiece& match, const StringPiece& text)
{
  if (match.data() == NULL)
  {
    out += '-';
    return;
  }
  putInt((long long)(match.data() - text.data()));
  out += '-';
  putInt((long long)(match.data() + match.size() - text.data()));
}

static uint64_t state = 0x2545F4914F6CDD1Dull;

static uint32_t nextRandom()
{
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return (uint32_t)(state >> 32);
}

// A number below n (0 when n is 0).
static uint32_t below(uint32_t n)
{
  return n == 0 ? 0 : nextRandom() % n;
}

// The LogMessage of util/logging.h, which the library writes its errors with: each kind of value it is given.
static void logMessages()
{
  StringPiece piece("piece");
  std::string text = "text";
  LogMessage("harness.cc", 1).stream() << "an int " << 42 << ", a negative one " << -7 << ", an unsigned one " << 4000000000u;
  LogMessage("harness.cc", 2).stream() << "an enumerator " << RE2::ErrorBadEscape << " and " << re2::kRegexpStar;
  LogMessage("harness.cc", 3).stream() << "a string " << text << ", a piece " << piece << ", a char " << 'c';
  LogMessage("harness.cc", 4).stream() << "sizes " << text.size() << " " << (size_t)1 << " " << (int64_t)-5000000000ll;
  LogMessage("harness.cc", 5).stream() << "a uint16_t " << (uint16_t)65535 << " and a uint8_t as its character " << (uint8_t)'A';
  LogMessage message("harness.cc", 6);
  message.stream() << "flushed by hand";
  message.Flush();
  LogMessage("harness.cc", 7).stream() << "";
}

// The game's patterns, as its code writes them, on texts it gives them.
static void gamePatterns()
{
  put("== the game's patterns");
  endLine();
  // TechnologyPrototype: a technology's name and level.
  {
    static const RE2 pattern("(.*?)(?:-(\\d+))?", RE2::Latin1);
    const char* names[] = {"automation", "mining-productivity-3", "physical-projectile-damage-07", "a-b-c-12", "x-", "-5", "", "-",
                           "steel-axe-", "worker-robots-speed-1000000000000", "electric-energy-distribution-2x", "rocket-silo-1-2"};
    for (const char* name : names)
    {
      std::string rawName;
      StringPiece levelString;
      bool matched = RE2::FullMatch(name, pattern, &rawName, &levelString);
      unsigned int level = 1;
      bool parsed = false;
      if (!levelString.empty())
        parsed = RE2::Arg(&level).Parse(levelString.data(), levelString.size());
      put("technology ");
      putText(name);
      put(" ");
      putBool(matched);
      put(" ");
      putText(rawName);
      put(" ");
      putPiece(levelString);
      put(" ");
      putBool(parsed);
      put(" ");
      putUnsigned(level);
      endLine();
    }
  }
  // Util::parseAddressAndPort: an IPv4 address, an IPv6 one in brackets or a name, each with a port or not.
  {
    static const RE2 ipv4WithPort("((?:[0-9]{1,3}\\.){3}[0-9]{1,3})(?::([0-9]{1,5}))?", RE2::Latin1);
    static const RE2 ipv6WithPort("\\[([0-9a-fA-F:.]*:[0-9a-fA-F:.]*)\\](?::([0-9]+))?", RE2::Latin1);
    static const RE2 nameWithPort("([^:]+)(?::([0-9]+))?", RE2::Latin1);
    const char* addresses[] = {"127.0.0.1", "127.0.0.1:34197", "192.168.0.255:123456", "1.2.3", "1.2.3.4.5", "999.999.999.999:99999",
                               "[::1]", "[::1]:34197", "[fe80::1%eth0]:1", "[2001:db8::ff00:42:8329]:65535", "[1.2.3.4]", "localhost",
                               "localhost:80", "factorio.com:", "a:b:c", ":34197", "", "host name:7", "\xe9t\xe9:1", "[::ffff:10.0.0.1]:8"};
    for (const char* address : addresses)
    {
      std::string host;
      std::string port;
      bool v4 = RE2::FullMatch(address, ipv4WithPort, &host, &port);
      put("address ");
      putText(address);
      put(" v4 ");
      putBool(v4);
      put(" ");
      putText(host);
      put(" ");
      putText(port);
      host.clear();
      port.clear();
      bool v6 = RE2::FullMatch(address, ipv6WithPort, &host, &port);
      put(" v6 ");
      putBool(v6);
      put(" ");
      putText(host);
      put(" ");
      putText(port);
      host.clear();
      port.clear();
      bool name = RE2::FullMatch(address, nameWithPort, &host, &port);
      put(" name ");
      putBool(name);
      put(" ");
      putText(host);
      put(" ");
      putText(port);
      endLine();
    }
  }
  // GameVersion and ModVersion: major.minor[.sub], the first two into u16s, the third a piece parsed after.
  {
    static const RE2 pattern("([0-9]+)\\.([0-9]+)(?:\\.([0-9]+))?", RE2::Latin1);
    const char* versions[] = {"2.0", "2.0.28", "1.1.110", "0.18.47", "65535.65535.65535", "65536.0", "1.65536", "2.0.65536",
                              "02.007.0009", "2..0", "2.0.", "2", "a.b.c", "1.2.3.4", "-1.2", "+1.2", " 1.2", "1.2 ", ""};
    for (const char* version : versions)
    {
      uint16_t major = 7;
      uint16_t minor = 7;
      StringPiece subVersionString;
      bool matched = RE2::FullMatch(version, pattern, &major, &minor, &subVersionString);
      uint16_t subVersion = 0;
      bool parsed = false;
      if (matched && !subVersionString.empty())
        parsed = RE2::Arg(&subVersion).Parse(subVersionString.data(), subVersionString.size());
      put("version ");
      putText(version);
      put(" ");
      putBool(matched);
      put(" ");
      putUnsigned(major);
      put(" ");
      putUnsigned(minor);
      put(" ");
      putPiece(subVersionString);
      put(" ");
      putBool(parsed);
      put(" ");
      putUnsigned(subVersion);
      endLine();
    }
  }
  // ModDependency: a mod's dependency, its kind, name, comparison and version.
  {
    static const RE2 pattern("^(?:(\\?|\\(\\?\\)|!|~|\\+) *)?(.+?)(?: *([<>]=?|=) *([0-9.]+))?$", RE2::Latin1);
    const char* dependencies[] = {"base", "base >= 1.1.0", "? space-age", "(?) quality >= 2.0.0", "! bobs-mod", "~ elevated-rails = 2.0.7",
                                  "+ x", "base>=1.0", "base >1", "base <= 0.0.1", "base < 1", "base = ", "?", "!  spaced name  > 3.4",
                                  "mod with spaces", "", "  ", "a=b", "x >= 1.2.3.4.5", "?? double"};
    for (const char* dependency : dependencies)
    {
      StringPiece type;
      std::string name;
      StringPiece requirement;
      StringPiece version;
      bool matched = RE2::FullMatch(dependency, pattern, &type, &name, &requirement, &version);
      put("dependency ");
      putText(dependency);
      put(" ");
      putBool(matched);
      put(" ");
      putPiece(type);
      put(" ");
      putText(name);
      put(" ");
      putPiece(requirement);
      put(" ");
      putPiece(version);
      endLine();
    }
  }
  // Package: a package's name and version, `name_1.2.3`.
  {
    static const RE2 pattern("(.+?)(?:_([0-9]+\\.[0-9]+\\.[0-9]+))?", RE2::Latin1);
    const char* packages[] = {"base", "base_2.0.28", "my_mod_1.0.0", "my_mod_1.0", "_1.0.0", "a_1.0.0_2.0.0", "x_01.02.03", ""};
    for (const char* package : packages)
    {
      StringPiece name;
      StringPiece version;
      bool matched = RE2::FullMatch(package, pattern, &name, &version);
      put("package ");
      putText(package);
      put(" ");
      putBool(matched);
      put(" ");
      putPiece(name);
      put(" ");
      putPiece(version);
      endLine();
    }
  }
  // ControlInputValue: a mouse button's name, its number parsed into a u32.
  {
    static const RE2 buttonPattern("mouse-button-(\\d+)", RE2::Latin1);
    const char* buttons[] = {"mouse-button-1", "mouse-button-12", "mouse-button-4294967295", "mouse-button-4294967296", "mouse-button-",
                             "mouse-button-1x", "Mouse-button-1", "mouse-button-0", "mouse-button-007"};
    for (const char* button : buttons)
    {
      StringPiece buttonString;
      bool matched = RE2::FullMatch(button, buttonPattern, &buttonString);
      uint32_t number = 0;
      bool parsed = matched && RE2::Arg(&number).Parse(buttonString.data(), buttonString.size());
      put("button ");
      putText(button);
      put(" ");
      putBool(matched);
      put(" ");
      putBool(parsed);
      put(" ");
      putUnsigned(number);
      endLine();
    }
  }
  // ExchangeString: the text between >>> and <<<, in UTF-8.
  {
    const char* strings[] = {">>>abc<<<", " > > >abc< < < ", ">>>\n0eNqrVkrKKEpNLlayiq5RKkktLlGyMjQ\n<<<", ">>abc<<<", ">>>a<<<b<<<",
                             ">>>\xc3\xa9t\xc3\xa9<<<", ">>><<<", "x>>>abc<<<", ">>>\n\t<<<\n"};
    for (const char* text : strings)
    {
      StringPiece result;
      bool matched = RE2::FullMatch(text, RE2("(?:\\s*>){3}(.*)(?:<\\s*){3}"), &result);
      put("exchange ");
      putText(text);
      put(" ");
      putBool(matched);
      put(" ");
      putPiece(result);
      endLine();
    }
  }
  // ModPortal and HttpSharedState: a URL's token and user name hidden before it is logged.
  {
    const char* urls[] = {"https://mods.factorio.com/api/downloads?username=someone&token=0123abcd",
                          "https://example.com/a?x=1&token=secret&username=me&token=again", "https://example.com/?token=x", "none"};
    for (const char* url : urls)
    {
      std::string urlToLog = url;
      bool token = RE2::Replace(&urlToLog, RE2("\\&token=[^\\&]*", RE2::Latin1), "&token=<private>");
      bool user = RE2::Replace(&urlToLog, RE2("\\?username=[^\\&]*", RE2::Latin1), "?username=<private>");
      bool user2 = RE2::Replace(&urlToLog, RE2("\\&username=[^\\&]*", RE2::Latin1), "&username=<private>");
      put("url ");
      putBool(token);
      putBool(user);
      putBool(user2);
      put(" ");
      putText(urlToLog);
      endLine();
    }
  }
  // PlayerData: whether a user name has only the characters allowed.
  {
    static const RE2 pattern("[a-zA-Z0-9_.\\-]*", RE2::Latin1);
    const char* names[] = {"someone", "some.one-2_x", "a b", "", "\xe9", "name!", "-.-"};
    for (const char* name : names)
    {
      put("username ");
      putText(name);
      put(" ");
      putBool(RE2::FullMatch(name, pattern));
      endLine();
    }
  }
  // LuaDebugAdapter: a message's header lines, consumed one by one, and its Content-Length into a u32.
  {
    static const RE2 headerPattern("^(.*)\r\n", RE2::Latin1);
    static const RE2 contentLengthPattern("^Content-Length: (\\d+)$", RE2::Latin1);
    const char* buffers[] = {"Content-Length: 119\r\n\r\n{\"seq\":1}", "Content-Type: x\r\nContent-Length: 4294967295\r\n\r\nbody",
                             "Content-Length: 4294967296\r\n\r\n", "Content-Length:12\r\n\r\n", "no header", "\r\n\r\n",
                             "Content-Length: 5\nContent-Length: 6\r\n\r\n"};
    for (const char* buffer : buffers)
    {
      StringPiece input(buffer);
      StringPiece headerLine;
      put("headers ");
      putText(buffer);
      while (RE2::Consume(&input, headerPattern, &headerLine))
      {
        uint32_t contentLength = 0;
        bool length = RE2::FullMatch(headerLine, contentLengthPattern, &contentLength);
        put(" [");
        putPiece(headerLine);
        put(" ");
        putBool(length);
        put(" ");
        putUnsigned(contentLength);
        put("]");
        if (headerLine.empty())
          break;
      }
      put(" rest ");
      putPiece(input);
      endLine();
    }
  }
  // InstallModsListGui: a mod's checksum in the log, in UTF-8.
  {
    static const RE2 pattern("\\d*\\.\\d{3} Checksum of (.*): \\d+");
    const char* lines[] = {"   1.234 Checksum of base: 123456", "0.000 Checksum of space-age: 0", "12.34 Checksum of x: 1",
                           "1.234 Checksum of a: b: 77", "1.234 Checksum of \xc3\xa9: 5", ".123 Checksum of : 9"};
    for (const char* line : lines)
    {
      std::string match;
      bool matched = RE2::FullMatch(line, pattern, &match);
      put("checksum ");
      putText(line);
      put(" ");
      putBool(matched);
      put(" ");
      putText(match);
      endLine();
    }
  }
  // MacroReplacer (RegexUtil::replace): __PATH__name__ replaced by what the callback gives for each match, Match
  // with its groups, unanchored, from where the last match ended.
  {
    static const RE2 pattern("__PATH__(.*?)__", RE2::Latin1);
    const char* paths[] = {"__PATH__system-write-data__/config.ini", "a__PATH__x__b__PATH__y__c", "__PATH____", "__PATH__unterminated",
                           "no macro", "__PATH__a__PATH__b__", "____PATH__x____"};
    for (const char* path : paths)
    {
      StringPiece it(path);
      StringPiece matches[3];
      std::string result;
      while (pattern.Match(it, 0, it.size(), RE2::UNANCHORED, matches, 3))
      {
        result.append(it.data(), matches[0].data() - it.data());
        result += "<";
        result.append(matches[1].data(), matches[1].size());
        result += ">";
        it.remove_prefix(matches[0].data() + matches[0].size() - it.data());
      }
      result.append(it.data(), it.size());
      put("macro ");
      putText(path);
      put(" ");
      putText(result);
      endLine();
    }
  }
}

// Patterns of each construct of RE2's syntax, and of each of its errors.
static const char* const patterns[] = {
  // literals, escapes and the dot
  "abc", "a.c", "a\\.c", "\\x41\\x{263a}\\x{1F600}", "\\101\\0", "\\a\\f\\t\\n\\r\\v", "\\Qa.b*c\\E+", "\\Qa.b", "\\C", "a\\Cb",
  ".", "(?s).", "\\.\\*\\+\\?\\(\\)\\[\\]\\{\\}\\|\\^\\$\\\\", "\\-\\_", "\xc3\xa9t\xc3\xa9", "\xe9", "\xe2\x98\xba+",
  // classes
  "[a-z]+", "[^a-z]", "[a-]", "[]a]", "[^]a]", "[\\]]", "[[:alpha:]]+", "[[:^digit:]]+", "[[:word:]]", "[[:space:][:punct:]]",
  "[\\d\\s]", "[^\\D]", "[\\x{100}-\\x{200}]", "[\\x00-\\x{10FFFF}]", "[\xc3\xa9-\xc3\xb6]", "[a-c[:digit:]x-z]", "[^\\n]",
  "[\\p{Lu}\\d]+", "\\d+", "\\D", "\\w+", "\\W", "\\s+", "\\S", "\\pN", "\\p{Greek}+", "\\P{L}", "\\p{^Han}", "\\PZ", "\\pL+",
  "\\p{Any}", "[\\p{Han}\\p{Hiragana}]+", "[a-a]",
  // anchors and boundaries
  "^", "$", "^$", "^abc$", "(?m)^a$", "(?m)$", "\\Aa", "a\\z", "\\b\\w+\\b", "\\B", "\\bx", "a$\\n?", "(?m)^\\s*$",
  // repetition
  "a*", "a+", "a?", "a*?", "a+?", "a??", "a{2}", "a{2,}", "a{2,5}", "a{,5}", "a{2,5}?", "(?U)a+", "(?U)a+?", "x*y*z*",
  "(a*)*", "(a*)+", "(a|)+", "(?:a*)*b", "(a+|b+)*c", "a{0}", "(?:a{2}){3}", "a{3}{2}", "(ab){2,3}", "a{1000}", "[a-c]{3,}",
  "(ab*)*",
  // groups and alternation
  "a|b|c", "(a)|(b)", "(a)(b)(c)", "((a)|b)+", "(a+)(b+)?(c+)", "(.*)(.*)", "(.*?)(.*)", "x|", "|x", "(|a)*", "(?:a|b)*",
  "(?:(?:a)|b)c", "a(?:b|c|d){6,7}?(.)", "(?P<first>\\w+)\\s(?P<second>\\w+)", "(?P<a>x)(y)(?P<c>z)?", "(a)(?:b)(c)",
  "((((((((((a))))))))))", "(a|ab)(c|bcd)(d*)", "(?:abc|abd|aef|bcx)", "foo|foobar|foobarbaz", "(a|b)*abb",
  "(a)b|a(b)", "(a)b()|a(b)()",
  // flags
  "(?i)straße", "(?i)k", "(?i)\xc7\x85", "(?i:A)b", "(?i)a(?-i)b", "(?i)[k-m]", "(?i)\\x{212a}", "(?s:.)a", "(?ms)^.$",
  "(?i)[^k]", "(?i)\xce\xa3", "(?U)(a+)(a*)",
  // errors
  "a)", "(a", "[a", "[z-a]", "[a-\\d]", "*", "a**", "a++", "+a", "?", "a{1001}", "a{2,1}", "(?P<n>a)(?P<n>b)", "(?P<>a)",
  "(?P<na-me>a)", "(?<name>a)", "(?#comment)", "\\8", "\\", "a\\", "\\pX", "\\p{Foo}", "\\x{110000}", "\\xZ", "(?z)",
  "(?i", "[[:foo:]]", "x{2}{3}{4}{5}{6}", "\\Z", "\\Ca\\C*", "(?P=name)", "a\\Q", "[\\Q]\\E]", "(a)(b)\\2", "\xff", "\xc3",
  "a{2}{2}{2}{2}{2}{2}{2}{2}{2}{2}",
};

// Texts to match them in: empty, short, with newlines, in UTF-8 and not, and long ones.
static std::vector<std::string> texts;

static void makeTexts()
{
  const char* fixed[] = {"", "a", "abc", "aaa", "abcabc", "ab\ncd", "\n", "a.c", "xyz", "ABC", "Stra\xc3\x9f" "e", "STRASSE",
                         "kK\xe2\x84\xaa", "123 456", "foo bar_baz", "\xce\xb1\xce\xb2\xce\xb3", "\xe6\x97\xa5\xe6\x9c\xac", "\xff\xfe",
                         "\xc3", "\xc3\xa9t\xc3\xa9", "\xe9t\xe9", "foobarbaz", "abbabb", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaab",
                         " \t\n\r\v\f", "a\\b[c]{d}", "\xc7\x84\xc7\x85\xc7\x86", "\xcf\x83\xcf\x82\xce\xa3", "_x_ y-z",
                         "abcd"};
  for (const char* text : fixed)
    texts.push_back(text);
  // (a NUL among the bytes)
  texts.push_back(std::string("a\0b", 3));
  // (long ones, past the bit-state engine's limit: words, newlines and UTF-8)
  const char* words[] = {"abc", "foo", "bar", "baz", "\xc3\xa9t\xc3\xa9", "123", "a", "aab", "\n", " ", "xyz", "Stra\xc3\x9f" "e"};
  for (int length : {300, 5000, 40000})
  {
    std::string text;
    while ((int)text.size() < length)
    {
      text += words[below(12)];
      text += ' ';
    }
    texts.push_back(text);
  }
  std::string many(20000, 'a');
  texts.push_back(many);
  texts.push_back(many + "b");
}

// The option sets the patterns are compiled with.
static const int optionSets = 10;

static const char* configure(RE2::Options& options, int which)
{
  options.set_log_errors(false);
  switch (which)
  {
  case 0:
    return "utf8";
  case 1:
    options.set_encoding(RE2::Options::EncodingLatin1);
    return "latin1";
  case 2:
    options.set_longest_match(true);
    return "longest";
  case 3:
    options.set_posix_syntax(true);
    options.set_longest_match(true);
    return "posix";
  case 4:
    options.set_case_sensitive(false);
    return "nocase";
  case 5:
    options.set_never_nl(true);
    return "nevernl";
  case 6:
    options.set_dot_nl(true);
    return "dotnl";
  case 7:
    options.set_never_capture(true);
    return "nevercapture";
  case 8:
    options.set_literal(true);
    return "literal";
  case 9:
    options.set_posix_syntax(true);
    options.set_perl_classes(true);
    options.set_word_boundary(true);
    options.set_one_line(true);
    options.set_encoding(RE2::Options::EncodingLatin1);
    return "posix-perl-latin1";
  }
  return "?";
}

static const char* anchorNames[] = {"U", "S", "B"};

// Each match of re in text: unanchored, anchored at the start and at both ends, each group's span.
static void putMatches(const RE2& re, const StringPiece& text, size_t start, size_t end)
{
  int groups = re.NumberOfCapturingGroups() + 1;
  std::vector<StringPiece> submatches(groups);
  for (int anchor = 0; anchor < 3; anchor++)
  {
    put(" ");
    put(anchorNames[anchor]);
    put(":");
    if (!re.Match(text, start, end, (RE2::Anchor)anchor, submatches.data(), groups))
    {
      put("no");
      continue;
    }
    for (int i = 0; i < groups; i++)
    {
      if (i > 0)
        put(",");
      putSpan(submatches[i], text);
    }
  }
}

// Each pattern with each option set: what it compiled to and its matches in each text (in fewer texts for the option
// sets after the first two).
static void syntax()
{
  put("== syntax");
  endLine();
  for (int which = 0; which < optionSets; which++)
    for (const char* pattern : patterns)
    {
      RE2::Options options;
      const char* name = configure(options, which);
      RE2 re(pattern, options);
      put(name);
      put(" ");
      putText(pattern);
      put(" ok ");
      putBool(re.ok());
      put(" code ");
      putInt((long long)re.error_code());
      put(" error ");
      putText(re.error());
      put(" arg ");
      putText(re.error_arg());
      if (!re.ok())
      {
        endLine();
        continue;
      }
      put(" groups ");
      putInt(re.NumberOfCapturingGroups());
      const std::map<std::string, int>& named = re.NamedCapturingGroups();
      for (const auto& entry : named)
      {
        put(" ");
        put(entry.first.c_str());
        put("=");
        putInt(entry.second);
      }
      const std::map<int, std::string>& names = re.CapturingGroupNames();
      for (const auto& entry : names)
      {
        put(" ");
        putInt(entry.first);
        put(":");
        put(entry.second.c_str());
      }
      put(" size ");
      putInt(re.ProgramSize());
      put(" reverse ");
      putInt(re.ReverseProgramSize());
      std::vector<int> histogram;
      put(" fanout ");
      putInt(re.ProgramFanout(&histogram));
      for (int count : histogram)
      {
        put(",");
        putInt(count);
      }
      histogram.clear();
      put(" reversefanout ");
      putInt(re.ReverseProgramFanout(&histogram));
      for (int count : histogram)
      {
        put(",");
        putInt(count);
      }
      put(" regexp ");
      putText(re.Regexp()->ToString());
      std::string min;
      std::string max;
      bool range = re.PossibleMatchRange(&min, &max, 10);
      put(" range ");
      putBool(range);
      put(" ");
      putText(min);
      put(" ");
      putText(max);
      endLine();
      size_t count = which < 2 ? texts.size() : 12;
      for (size_t t = 0; t < count; t++)
      {
        StringPiece text(texts[t]);
        put("  t");
        putInt((long long)t);
        putMatches(re, text, 0, text.size());
        // (and in a part of the text, whose context is the whole: ^, $ and \b look past its ends)
        if (text.size() >= 4)
        {
          put(" part");
          putMatches(re, text, 1, text.size() - 1);
        }
        endLine();
      }
    }
}

static const char* kindNames[] = {"first", "longest", "full"};

// One engine's match: its groups' spans, or no.
static void putEngine(const char* name, bool found, const StringPiece* match, int count, const StringPiece& text)
{
  put(" ");
  put(name);
  put(":");
  if (!found)
  {
    put("no");
    return;
  }
  for (int i = 0; i < count; i++)
  {
    if (i > 0)
      put(",");
    putSpan(match[i], text);
  }
}

// Each pattern parsed by Regexp::Parse as RE2 parses it (Perl's syntax), in UTF-8 and in Latin-1: the expression,
// simplified, its required prefix, its program and reverse program, and each engine on its own in each text, anchored
// and not, for each kind of match.
static void engines()
{
  put("== engines");
  endLine();
  for (int latin1 = 0; latin1 < 2; latin1++)
    for (const char* pattern : patterns)
    {
      re2::RegexpStatus status;
      re2::Regexp::ParseFlags flags = re2::Regexp::LikePerl;
      if (latin1)
        flags = (re2::Regexp::ParseFlags)(flags | re2::Regexp::Latin1);
      re2::Regexp* re = re2::Regexp::Parse(pattern, flags, &status);
      put(latin1 ? "latin1 " : "utf8 ");
      putText(pattern);
      if (re == NULL)
      {
        put(" error ");
        putInt((long long)status.code());
        put(" ");
        putText(status.Text());
        put(" ");
        putPiece(status.error_arg());
        endLine();
        continue;
      }
      put(" parsed ");
      putText(re->ToString());
      put(" captures ");
      putInt(re->NumCaptures());
      re2::Regexp* simple = re->Simplify();
      put(" simplified ");
      if (simple == NULL)
        put("null");
      else
      {
        putText(simple->ToString());
        simple->Decref();
      }
      std::string prefix;
      bool foldcase = false;
      re2::Regexp* suffix = NULL;
      bool required = re->RequiredPrefix(&prefix, &foldcase, &suffix);
      put(" prefix ");
      putBool(required);
      if (required)
      {
        put(" ");
        putText(prefix);
        put(" ");
        putBool(foldcase);
        put(" ");
        putText(suffix->ToString());
        suffix->Decref();
      }
      std::string accel;
      bool accelFoldcase = false;
      bool forAccel = re->RequiredPrefixForAccel(&accel, &accelFoldcase);
      put(" accel ");
      putBool(forAccel);
      put(" ");
      putText(accel);
      put(" ");
      putBool(accelFoldcase);
      endLine();
      re2::Prog* prog = re->CompileToProg(0);
      re2::Prog* reverse = re->CompileToReverseProg(0);
      if (prog == NULL || reverse == NULL)
      {
        put("  no program");
        endLine();
        delete prog;
        delete reverse;
        re->Decref();
        continue;
      }
      put("  prog size ");
      putInt(prog->size());
      put(" lists ");
      putInt(prog->list_count());
      put(" bytemap ");
      putInt(prog->bytemap_range());
      put(" anchored ");
      putBool(prog->anchor_start());
      putBool(prog->anchor_end());
      put(" prefixaccel ");
      putBool(prog->can_prefix_accel());
      put(" onepass ");
      bool onePass = prog->IsOnePass();
      putBool(onePass);
      put(" bitstate ");
      putBool(prog->CanBitState());
      endLine();
      put("  dump ");
      putText(prog->Dump());
      endLine();
      put("  unanchored ");
      putText(prog->DumpUnanchored());
      endLine();
      put("  bytes ");
      putText(prog->DumpByteMap());
      endLine();
      put("  reverse ");
      putText(reverse->Dump());
      endLine();
      std::string min;
      std::string max;
      bool range = prog->PossibleMatchRange(&min, &max, 6);
      put("  range ");
      putBool(range);
      put(" ");
      putText(min);
      put(" ");
      putText(max);
      // (the whole DFA, its states counted and their arrows hashed, unless it is too large for its memory)
      if (prog->size() <= 300)
      {
        uint64_t hash = 1469598103934665603ull;
        int states = 0;
        bool exhausted = false;
        int built = prog->BuildEntireDFA(re2::Prog::kLongestMatch, [&](const int* next, bool match) {
          if (next == NULL)
          {
            exhausted = true;
            return;
          }
          states++;
          for (int i = 0; i <= prog->bytemap_range(); i++)
            hash = (hash ^ (uint64_t)(uint32_t)next[i]) * 1099511628211ull;
          hash = (hash ^ (match ? 1u : 0u)) * 1099511628211ull;
        });
        put(" dfa ");
        putInt(built);
        put(" ");
        putInt(states);
        put(" ");
        putBool(exhausted);
        put(" ");
        putHex(hash, 16);
      }
      endLine();
      int ncap = 1 + re->NumCaptures();
      std::vector<StringPiece> match(ncap);
      for (size_t t = 0; t < texts.size(); t++)
      {
        StringPiece text(texts[t]);
        put("  t");
        putInt((long long)t);
        for (int anchored = 0; anchored < 2; anchored++)
          for (int kind = 0; kind < 3; kind++)
          {
            if (kind == 2 && !anchored)
              continue;
            re2::Prog::Anchor anchor = anchored ? re2::Prog::kAnchored : re2::Prog::kUnanchored;
            re2::Prog::MatchKind matchKind = (re2::Prog::MatchKind)kind;
            put(" |");
            put(anchored ? "A" : "U");
            put(kindNames[kind]);
            bool found = prog->SearchNFA(text, text, anchor, matchKind, match.data(), ncap);
            putEngine("nfa", found, match.data(), ncap, text);
            StringPiece match0;
            bool failed = false;
            found = prog->SearchDFA(text, text, anchor, matchKind, &match0, &failed, NULL);
            put(" dfa:");
            if (failed)
              put("failed");
            else if (!found)
              put("no");
            else
              putInt((long long)(match0.data() + match0.size() - text.data()));
            if (onePass && anchored)
            {
              int count = ncap < 5 ? ncap : 5;
              found = prog->SearchOnePass(text, text, anchor, matchKind, match.data(), count);
              putEngine("onepass", found, match.data(), count, text);
            }
            if (prog->CanBitState() && text.size() <= 300)
            {
              found = prog->SearchBitState(text, text, anchor, matchKind, match.data(), ncap);
              putEngine("bitstate", found, match.data(), ncap, text);
            }
          }
        // (the reverse program's DFA, anchored at the text's end, as RE2 finds where a match starts)
        StringPiece start;
        bool failed = false;
        bool found = reverse->SearchDFA(text, text, re2::Prog::kAnchored, re2::Prog::kLongestMatch, &start, &failed, NULL);
        put(" |reverse:");
        if (failed)
          put("failed");
        else if (!found)
          put("no");
        else
          putInt((long long)(start.data() - text.data()));
        endLine();
      }
      delete prog;
      delete reverse;
      re->Decref();
    }
}

// Replace, GlobalReplace, Extract, Rewrite and their rewrite strings; QuoteMeta; Consume and FindAndConsume.
static void rewrites()
{
  put("== rewrites");
  endLine();
  struct Case
  {
    const char* pattern;
    const char* text;
    const char* rewrite;
  };
  const Case cases[] = {
    {"b+", "abbbcbbd", "x"}, {"(b+)", "abbbcbbd", "<\\1>"}, {"(\\w+) (\\w+)", "hello world again", "\\2 \\1"}, {"a*", "baaac", "-"},
    {"", "abc", "-"}, {"", "\xc3\xa9t\xc3\xa9", "."}, {"x*", "\xc3\xa9t\xc3\xa9", "."}, {"(a)(b)?", "ac", "[\\0|\\1|\\2]"},
    {"(.)", "abc", "\\\\\\1"}, {"(.)", "abc", "\\9"}, {"(.)", "abc", "\\"}, {"(.)", "abc", "\\x"}, {"\\b", "foo bar", "|"},
    {"$", "line\nline\n", "!"}, {"(?m)$", "line\nline\n", "!"}, {"(?m)^", "line\nline\n", ">"}, {"\\s+", " a  b   c ", " "},
    {"(?i)ß", "STRASSE stra\xc3\x9f" "e", "ss"}, {"\xc3\xa9", "\xc3\xa9t\xc3\xa9", "e"}, {"", "", "x"}, {"$", "", "end"},
    {"(?:)", "ab", "\\0\\0"}, {"a|", "aXa", "_"}, {"(a)|(b)", "abab", "<\\1\\2>"},
  };
  for (const Case& c : cases)
  {
    RE2::Options options;
    options.set_log_errors(false);
    for (int latin1 = 0; latin1 < 2; latin1++)
    {
      if (latin1)
        options.set_encoding(RE2::Options::EncodingLatin1);
      RE2 re(c.pattern, options);
      std::string error;
      bool valid = re.CheckRewriteString(c.rewrite, &error);
      std::string once = c.text;
      bool replaced = valid && RE2::Replace(&once, re, c.rewrite);
      std::string global = c.text;
      int count = valid ? RE2::GlobalReplace(&global, re, c.rewrite) : -1;
      std::string extracted;
      bool extract = valid && RE2::Extract(c.text, re, c.rewrite, &extracted);
      put(latin1 ? "latin1 " : "utf8 ");
      putText(c.pattern);
      put(" ");
      putText(c.text);
      put(" ");
      putText(c.rewrite);
      put(" check ");
      putBool(valid);
      put(" ");
      putText(error);
      put(" max ");
      putInt(RE2::MaxSubmatch(c.rewrite));
      put(" replace ");
      putBool(replaced);
      put(" ");
      putText(once);
      put(" global ");
      putInt(count);
      put(" ");
      putText(global);
      put(" extract ");
      putBool(extract);
      put(" ");
      putText(extracted);
      // (Rewrite itself, given the groups of a match)
      StringPiece groups[4];
      int n = re.NumberOfCapturingGroups() + 1;
      if (n <= 4 && valid && re.Match(c.text, 0, strlen(c.text), RE2::UNANCHORED, groups, n))
      {
        std::string rewritten;
        bool done = re.Rewrite(&rewritten, c.rewrite, groups, n);
        put(" rewrite ");
        putBool(done);
        put(" ");
        putText(rewritten);
      }
      endLine();
    }
  }
  // QuoteMeta: each byte, and UTF-8; what it gives matches the text literally.
  {
    std::string all;
    for (int c = 0; c < 256; c++)
      all += (char)c;
    const std::string quotes[] = {"", "a.b*c", "1+1=2?", "\xc3\xa9t\xc3\xa9 \xe2\x98\xba", std::string("nul\0nul", 7), all,
                                  "[](){}|^$\\", "_-~`'\"<>,;:/!@#%&"};
    for (const std::string& unquoted : quotes)
    {
      std::string quoted = RE2::QuoteMeta(unquoted);
      RE2::Options options;
      options.set_log_errors(false);
      options.set_encoding(RE2::Options::EncodingLatin1);
      RE2 literal(quoted, options);
      put("quote ");
      putText(unquoted);
      put(" ");
      putText(quoted);
      put(" ");
      putBool(literal.ok());
      put(" ");
      putBool(RE2::FullMatch(unquoted, literal));
      endLine();
    }
  }
  // Consume and FindAndConsume, pair by pair, and with no groups.
  {
    const char* inputs[] = {"k1=v1;k2=v2;k3=v3", "  a=1; b=2 ;c=3;", "x=;=y;", "", "\xc3\xa9=\xc3\xa9;"};
    for (const char* text : inputs)
    {
      StringPiece input(text);
      std::string key;
      std::string value;
      put("consume ");
      putText(text);
      while (RE2::Consume(&input, "(\\w*)=(\\w*);", &key, &value))
      {
        put(" [");
        putText(key);
        put(" ");
        putText(value);
        put("]");
      }
      put(" rest ");
      putPiece(input);
      input = StringPiece(text);
      put(" find");
      int found = 0;
      while (RE2::FindAndConsume(&input, "(\\w+)=", &key) && found < 10)
      {
        put(" ");
        putText(key);
        found++;
      }
      put(" rest ");
      putPiece(input);
      input = StringPiece(text);
      put(" nogroup ");
      putBool(RE2::Consume(&input, "\\s*\\w"));
      put(" ");
      putPiece(input);
      endLine();
    }
  }
  // FullMatch and PartialMatch with more groups than arguments, fewer, and none.
  {
    int a = -1;
    int b = -1;
    put("args ");
    putBool(RE2::FullMatch("12-34", "(\\d+)-(\\d+)", &a, &b));
    put(" ");
    putInt(a);
    put(" ");
    putInt(b);
    a = -1;
    put(" ");
    putBool(RE2::FullMatch("12-34", "(\\d+)-\\d+", &a, &b));
    put(" ");
    putBool(RE2::FullMatch("12-34", "(\\d+)-(\\d+)", &a));
    put(" ");
    putInt(a);
    put(" ");
    putBool(RE2::PartialMatch("x 12 y", "(\\d+)", &a));
    put(" ");
    putInt(a);
    put(" ");
    putBool(RE2::PartialMatch("x 12 y", "(\\d+)", (void*)NULL));
    put(" ");
    putBool(RE2::FullMatch("x 12 y", "x (\\d+) y", (int*)NULL));
    endLine();
  }
}

// RE2::Arg's parsers: a type's value from the whole text, or false.
template <typename T>
static void parseSigned(const std::string& text, const RE2& any)
{
  T value = 0;
  bool parsed = RE2::FullMatch(text, any, &value);
  put(" ");
  putBool(parsed);
  put(":");
  putInt((long long)value);
}

template <typename T>
static void parseUnsigned(const std::string& text, const RE2& any)
{
  T value = 0;
  bool parsed = RE2::FullMatch(text, any, &value);
  put(" ");
  putBool(parsed);
  put(":");
  putUnsigned((unsigned long long)value);
}

// In base 16, 8 and C's (0x for 16, 0 for 8).
template <typename T>
static void parseRadixes(const std::string& text, const RE2& any)
{
  T value = 0;
  bool parsed = RE2::FullMatch(text, any, RE2::Hex(&value));
  put(" h");
  putBool(parsed);
  put(":");
  putHex((unsigned long long)value, 16);
  value = 0;
  parsed = RE2::FullMatch(text, any, RE2::Octal(&value));
  put(" o");
  putBool(parsed);
  put(":");
  putHex((unsigned long long)value, 16);
  value = 0;
  parsed = RE2::FullMatch(text, any, RE2::CRadix(&value));
  put(" c");
  putBool(parsed);
  put(":");
  putHex((unsigned long long)value, 16);
}

static void arguments()
{
  put("== arguments");
  endLine();
  const char* numbers[] = {"", "0", "-0", "+1", "1", " 1", "1 ", "0x1f", "0X1F", "1f", "077", "08", "-1", "127", "128", "-128", "-129",
                           "255", "256", "32767", "32768", "-32768", "-32769", "65535", "65536", "2147483647", "2147483648",
                           "-2147483648", "-2147483649", "4294967295", "4294967296", "9223372036854775807", "9223372036854775808",
                           "-9223372036854775808", "-9223372036854775809", "18446744073709551615", "18446744073709551616", "1e3",
                           "1.5", "-1.5e-3", ".5", "5.", "nan", "-nan", "inf", "-inf", "Infinity", "1e400", "1e-400", "0x1p3", "abc",
                           "12abc", "000000000000000000000000000000000000000001", "0000000000000000000000000000001",
                           "00000000000000000000000000000001", "-0x80000000", "0x80000000", "0xffffffffffffffff",
                           "0x10000000000000000", "1.7976931348623157e308", "3.4028235e38", "3.4028236e38", "1e-45", "0.1", "-",
                           "+", "0x", "\xc3\xa9", "\xef\xbc\x91", "1_000", "x", "\t7", "-0x1", "0x-1", "--1", "1e", "0.0000001"};
  static const RE2 any("(?s)(.*)", RE2::Latin1);
  for (const char* number : numbers)
  {
    std::string text = number;
    put("parse ");
    putText(text);
    put(" char");
    {
      char value = 0;
      bool parsed = RE2::FullMatch(text, any, &value);
      put(" ");
      putBool(parsed);
      put(":");
      putInt((long long)value);
    }
    parseSigned<signed char>(text, any);
    parseUnsigned<unsigned char>(text, any);
    put(" short");
    parseSigned<short>(text, any);
    parseUnsigned<unsigned short>(text, any);
    put(" int");
    parseSigned<int>(text, any);
    parseUnsigned<unsigned int>(text, any);
    put(" long");
    parseSigned<long>(text, any);
    parseUnsigned<unsigned long>(text, any);
    put(" longlong");
    parseSigned<long long>(text, any);
    parseUnsigned<unsigned long long>(text, any);
    put(" float");
    {
      float value = 0;
      bool parsed = RE2::FullMatch(text, any, &value);
      uint32_t bits = 0;
      memcpy(&bits, &value, sizeof(bits));
      put(" ");
      putBool(parsed);
      put(":");
      putHex(bits, 8);
    }
    put(" double");
    {
      double value = 0;
      bool parsed = RE2::FullMatch(text, any, &value);
      uint64_t bits = 0;
      memcpy(&bits, &value, sizeof(bits));
      put(" ");
      putBool(parsed);
      put(":");
      putHex(bits, 16);
    }
    put(" string");
    {
      std::string value = "?";
      StringPiece piece;
      bool parsed = RE2::FullMatch(text, any, &value);
      bool pieceParsed = RE2::FullMatch(text, any, &piece);
      put(" ");
      putBool(parsed);
      putBool(pieceParsed);
      put(":");
      putText(value);
      putPiece(piece);
    }
    put(" radix short");
    parseRadixes<short>(text, any);
    parseRadixes<unsigned short>(text, any);
    put(" int");
    parseRadixes<int>(text, any);
    parseRadixes<unsigned int>(text, any);
    put(" long");
    parseRadixes<long>(text, any);
    parseRadixes<unsigned long>(text, any);
    put(" longlong");
    parseRadixes<long long>(text, any);
    parseRadixes<unsigned long long>(text, any);
    endLine();
  }
}

// Programs too large for the memory they are given, and DFAs that run out of it, after which RE2 matches with the
// other engines.
static void memory()
{
  put("== memory");
  endLine();
  const char* large[] = {"((a{100}){100}){100}", "(\\w+\\s*){50}", "[a-z]{1000}", "(?:(?:(?:a|b)*c){10}){10}", "x{1000}y{1000}",
                         "(a|b|c|d|e|f|g|h)*[aeiou](\\w){20}", "\\p{L}{300}", "(?i)\\w{200}x"};
  const long long limits[] = {1, 2000, 100000, 1 << 20, 8 << 20};
  std::string text;
  while (text.size() < 20000)
  {
    text += "abcdefgh"[below(8)];
    if (below(20) == 0)
      text += ' ';
  }
  text += "x";
  for (const char* pattern : large)
    for (long long limit : limits)
    {
      RE2::Options options;
      options.set_log_errors(false);
      options.set_max_mem(limit);
      RE2 re(pattern, options);
      put("memory ");
      putText(pattern);
      put(" ");
      putInt(limit);
      put(" ok ");
      putBool(re.ok());
      put(" code ");
      putInt((long long)re.error_code());
      put(" ");
      putText(re.error());
      if (re.ok())
      {
        put(" size ");
        putInt(re.ProgramSize());
        StringPiece groups[3];
        int n = re.NumberOfCapturingGroups() + 1;
        if (n > 3)
          n = 3;
        put(" match");
        putBool(re.Match(text, 0, text.size(), RE2::UNANCHORED, groups, n));
        for (int i = 0; i < n; i++)
        {
          put(" ");
          putSpan(groups[i], StringPiece(text));
        }
        put(" partial ");
        putBool(RE2::PartialMatch(text, re));
      }
      // (the DFA on its own, of a program compiled with the memory RE2 gives its forward program, two thirds of the
      // limit: the states it builds before it runs out of memory, and a first match in the text)
      re2::RegexpStatus status;
      re2::Regexp* parsed = re2::Regexp::Parse(pattern, re2::Regexp::LikePerl, &status);
      re2::Prog* prog = parsed == NULL ? NULL : parsed->CompileToProg(limit * 2 / 3);
      put(" dfa");
      if (prog == NULL)
        put(" none");
      else
      {
        int states = 0;
        bool exhausted = false;
        int built = prog->BuildEntireDFA(re2::Prog::kLongestMatch, [&](const int* next, bool) {
          if (next == NULL)
            exhausted = true;
          else
            states++;
        });
        put(" ");
        putInt(built);
        put(" ");
        putInt(states);
        put(" ");
        putBool(exhausted);
        StringPiece match0;
        bool failed = false;
        bool found = prog->SearchDFA(text, text, re2::Prog::kUnanchored, re2::Prog::kFirstMatch, &match0, &failed, NULL);
        put(" search ");
        if (failed)
          put("failed");
        else if (!found)
          put("no");
        else
          putInt((long long)(match0.data() + match0.size() - text.data()));
        delete prog;
      }
      if (parsed != NULL)
        parsed->Decref();
      endLine();
    }
}

// A random pattern: literals (some of them UTF-8), classes, anchors, groups, alternation and repetition.
static std::string randomPattern(int depth)
{
  static const char* const atoms[] = {"a", "b", "c", "\xc3\xa9", ".", "[ab]", "[^a]", "[a-c\xc3\xa9]", "\\d", "\\w", "\\s", "\\b", "\\B",
                                      "^", "$", "(?i:A)", "\\n", "1", " ", "\\pL", "[[:upper:]]", "(?s:.)", "\\C", "\\x{e9}", ""};
  static const char* const repeats[] = {"*", "+", "?", "*?", "+?", "??", "{2}", "{1,3}", "{0,2}?", "{2,}"};
  std::string pattern;
  int parts = 1 + below(4);
  for (int i = 0; i < parts; i++)
  {
    std::string piece;
    if (depth < 3 && below(4) == 0)
    {
      std::string inner = randomPattern(depth + 1);
      if (below(3) == 0)
        inner += "|" + randomPattern(depth + 1);
      piece = (below(2) == 0 ? "(" : "(?:") + inner + ")";
    }
    else
      piece = atoms[below(25)];
    if (below(3) == 0)
      piece += repeats[below(10)];
    pattern += piece;
  }
  if (below(8) == 0)
    pattern += "|" + randomPattern(depth + 1);
  return pattern;
}

static std::string randomText()
{
  static const char* const pieces[] = {"a", "b", "c", "\xc3\xa9", "\n", " ", "1", "A", "\xe9", "_"};
  std::string text;
  int length = below(16);
  for (int i = 0; i < length; i++)
    text += pieces[below(10)];
  return text;
}

static void randomPatterns()
{
  put("== random");
  endLine();
  std::vector<std::string> randomTexts;
  for (int i = 0; i < 10; i++)
    randomTexts.push_back(randomText());
  for (int i = 0; i < 800; i++)
  {
    std::string pattern = randomPattern(0);
    RE2::Options options;
    options.set_log_errors(false);
    if (below(2) == 0)
      options.set_encoding(RE2::Options::EncodingLatin1);
    if (below(3) == 0)
      options.set_longest_match(true);
    RE2 re(pattern, options);
    put("random ");
    putText(pattern);
    put(options.encoding() == RE2::Options::EncodingLatin1 ? " latin1" : " utf8");
    put(options.longest_match() ? " longest" : " first");
    put(" ok ");
    putBool(re.ok());
    put(" ");
    putText(re.error_arg());
    endLine();
    if (!re.ok())
      continue;
    if (i % 50 == 0)
    {
      randomTexts.clear();
      for (int j = 0; j < 10; j++)
        randomTexts.push_back(randomText());
    }
    for (const std::string& text : randomTexts)
    {
      put("  ");
      putText(text);
      putMatches(re, StringPiece(text), 0, text.size());
      endLine();
    }
  }
}

// Threads matching with one RE2 at once: its DFAs are made and grown under their reader-writer lock.
static void threads()
{
  put("== threads");
  endLine();
  RE2 re("(\\w+)@(\\w+)\\.(?:com|org)");
  std::vector<std::string> inputs;
  for (int i = 0; i < 2000; i++)
  {
    std::string text;
    int words = 1 + below(6);
    for (int w = 0; w < words; w++)
    {
      text += "user" + std::to_string(static_cast<int>(below(100)));
      text += below(3) == 0 ? "@" : " ";
      text += "site" + std::to_string(static_cast<int>(below(10)));
      text += below(2) == 0 ? ".com " : ".net ";
    }
    inputs.push_back(text);
  }
  long long totals[4] = {0, 0, 0, 0};
  std::vector<std::thread> workers;
  for (int t = 0; t < 4; t++)
    workers.push_back(std::thread([&re, &inputs, &totals, t]() {
      long long total = 0;
      for (int round = 0; round < 5; round++)
        for (size_t i = (size_t)t; i < inputs.size(); i += 2)
        {
          StringPiece groups[3];
          if (re.Match(inputs[i], 0, inputs[i].size(), RE2::UNANCHORED, groups, 3))
            total += (long long)(groups[1].size() * 7 + groups[2].size());
          if (RE2::PartialMatch(inputs[i], re))
            total++;
        }
      totals[t] = total;
    }));
  for (std::thread& worker : workers)
    worker.join();
  for (int t = 0; t < 4; t++)
  {
    put("thread ");
    putInt(t);
    put(" ");
    putInt(totals[t]);
    endLine();
  }
}

// A position in a piece, or npos.
static void putPosition(size_t position)
{
  if (position == StringPiece::npos)
    out += "npos";
  else
    putUnsigned(position);
}

// StringPiece's own functions, which hold the game's submatches: find and rfind of a piece and of a char, substr, copy,
// compare, starts_with, ends_with, contains and the comparisons, at each position and past the end (rfind of a char
// from npos finds nothing: re2's `pos + 1` wraps to 0). Then UTF-8 as the parser reads it (util/utf.h: runetochar,
// chartorune, fullrune, utflen, utfrune) and in patterns and texts: runes of 1 to 4 bytes, surrogates, runes past the
// last, sequences cut short or too long, and bytes that are no UTF-8, in UTF-8 and in Latin-1.
static void pieces()
{
  put("== pieces");
  endLine();
  static const char* const pieceTexts[] = {"", "a", "ab", "abcabc", "cab", "xyz", "aaa", "b\xc3\xa9", "abc\0abc"};
  static const size_t pieceSizes[] = {0, 1, 2, 6, 3, 3, 3, 3, 7};
  const size_t pieceCount = sizeof(pieceSizes) / sizeof(pieceSizes[0]);
  const size_t positions[] = {0, 1, 2, 3, 5, 6, 7, 100, StringPiece::npos};
  const size_t lengths[] = {0, 1, 2, 100, StringPiece::npos};
  const char chars[] = {'a', 'b', 'c', '\0', 'z'};
  for (size_t i = 0; i < pieceCount; i++)
  {
    StringPiece text(pieceTexts[i], pieceSizes[i]);
    for (size_t j = 0; j < pieceCount; j++)
    {
      StringPiece other(pieceTexts[j], pieceSizes[j]);
      putPiece(text);
      put(" ");
      putPiece(other);
      put(":");
      for (size_t pos : positions)
      {
        put(" ");
        putPosition(text.find(other, pos));
        put("/");
        putPosition(text.rfind(other, pos));
      }
      int order = text.compare(other);
      put(" compare ");
      putInt(order < 0 ? -1 : order > 0 ? 1 : 0);
      put(" ");
      putBool(text.starts_with(other));
      putBool(text.ends_with(other));
      putBool(text.contains(other));
      putBool(text == other);
      putBool(text != other);
      putBool(text < other);
      putBool(text <= other);
      putBool(text > other);
      putBool(text >= other);
      endLine();
    }
    putPiece(text);
    put(" chars:");
    for (char c : chars)
      for (size_t pos : positions)
      {
        put(" ");
        putPosition(text.find(c, pos));
        put("/");
        putPosition(text.rfind(c, pos));
      }
    endLine();
    putPiece(text);
    put(" parts:");
    for (size_t pos : positions)
      for (size_t n : lengths)
      {
        put(" ");
        putPiece(text.substr(pos, n));
        if (pos > text.size())
          continue;
        char buffer[8];
        size_t copied = text.copy(buffer, n < sizeof(buffer) ? n : sizeof(buffer), pos);
        put("=");
        putBytes(buffer, copied);
      }
    endLine();
  }
  // Each rune written and read back, and whether each prefix of its bytes is a whole rune.
  const re2::Rune runes[] = {0, 0x41, 0x7f, 0x80, 0xe9, 0x7ff, 0x800, 0xd7ff, 0xd800, 0xdfff, 0xe000, 0xfffd, 0xffff, 0x10000, 0x1f600,
                             0x10ffff, 0x110000, 0x7fffffff, -1};
  for (re2::Rune rune : runes)
  {
    char bytes[re2::UTFmax + 1] = {0, 0, 0, 0, 0};
    int written = re2::runetochar(bytes, &rune);
    re2::Rune back = 0;
    int read = re2::chartorune(&back, bytes);
    putHex((uint32_t)rune, 8);
    put(" ");
    putBytes(bytes, (size_t)written);
    put(" ");
    putInt(read);
    put(" ");
    putHex((uint32_t)back, 8);
    put(" ");
    for (int k = 0; k <= written; k++)
      putBool(re2::fullrune(bytes, k) != 0);
    endLine();
  }
  // Each sequence read: its rune and length, the runes of the whole (utflen), whether each prefix is a whole rune.
  static const char* const sequences[] = {"\x80", "\xbf", "\xc0\x80", "\xc1\xbf", "\xc2\x80", "\xdf\xbf", "\xe0\x80\x80", "\xe0\x9f\xbf",
                                          "\xe0\xa0\x80", "\xed\xa0\x80", "\xef\xbf\xbf", "\xf0\x80\x80\x80", "\xf0\x8f\xbf\xbf",
                                          "\xf0\x90\x80\x80", "\xf4\x8f\xbf\xbf", "\xf4\x90\x80\x80", "\xf7\xbf\xbf\xbf",
                                          "\xf8\x88\x80\x80\x80", "\xff", "\xc3", "\xe2\x82", "\xf0\x9f\x98", "\xc3\x28", "\xe2\x28\xa1",
                                          "\xf0\x28\x8c\xbc", "\xf0\x9f\x98\x80\xc3\xa9z\xff\x80"};
  for (const char* sequence : sequences)
  {
    size_t size = strlen(sequence);
    re2::Rune rune = 0;
    int read = re2::chartorune(&rune, sequence);
    putBytes(sequence, size);
    put(" ");
    putInt(read);
    put(" ");
    putHex((uint32_t)rune, 8);
    put(" ");
    putInt(re2::utflen(sequence));
    put(" ");
    for (size_t k = 0; k <= size; k++)
      putBool(re2::fullrune(sequence, (int)k) != 0);
    endLine();
  }
  // A rune's first place in a text (utfrune), or none.
  const char* runeText = "a\xc3\xa9" "b\xe2\x82\xac\xf0\x9f\x98\x80" "c\xff" "d";
  const re2::Rune sought[] = {'a', 'c', 'd', 0xe9, 0x20ac, 0x1f600, 0xfffd, 'z', 0x80, 0x10ffff};
  for (re2::Rune rune : sought)
  {
    const char* found = re2::utfrune(runeText, rune);
    putHex((uint32_t)rune, 8);
    put(" ");
    putInt(found == NULL ? -1 : (long long)(found - runeText));
    endLine();
  }
  // Patterns of 4-byte runes, in classes and ranges, and of bytes that are no UTF-8, in UTF-8 and in Latin-1.
  static const char* const utfPatterns[] = {"\xf0\x9f\x98\x80+", "[\xf0\x9f\x98\x80-\xf0\x9f\x98\x8f]+", "[^\xf0\x9f\x98\x80]", "\xf4\x8f\xbf\xbf",
                                            "(?i)\xc3\xa9", "a\xff", "\xc3(", "[\x80-\xff]+", "\\x{1F600}", "\\x{10FFFF}", "\\x{110000}",
                                            "\\x{D800}", "(.)(.)", "\\C+", "[\xe2\x82\xac-\xf0\x9f\x98\x80]", "\xf0\x9f\x98", "[\xf0\x9f\x98]",
                                            "\\p{Greek}+", "[[:^ascii:]]+"};
  static const char* const utfTexts[] = {"\xf0\x9f\x98\x80\xf0\x9f\x98\x81z", "a\xff", "\xc3(\xc3\xa9\xc3\x89", "x\xf4\x8f\xbf\xbf",
                                         "x\xf0\x9f\x98", "\xce\xb1\xce\xb2\xce\xb3 \xe2\x82\xac", "\xed\xa0\x80\x80"};
  for (int which = 0; which < 2; which++)
    for (const char* pattern : utfPatterns)
    {
      RE2::Options options;
      const char* name = configure(options, which);
      RE2 re(pattern, options);
      put(name);
      put(" ");
      putText(pattern);
      put(" ok ");
      putBool(re.ok());
      put(" code ");
      putInt((long long)re.error_code());
      put(" arg ");
      putText(re.error_arg());
      if (!re.ok())
      {
        endLine();
        continue;
      }
      put(" regexp ");
      putText(re.Regexp()->ToString());
      endLine();
      for (const char* text : utfTexts)
      {
        put(" ");
        putText(text);
        putMatches(re, StringPiece(text), 0, strlen(text));
        endLine();
      }
    }
}

int main()
{
  logMessages();
  makeTexts();
  gamePatterns();
  syntax();
  engines();
  rewrites();
  arguments();
  memory();
  randomPatterns();
  threads();
  pieces();
  flushOut();
  return 0;
}
