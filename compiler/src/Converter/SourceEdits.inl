// SourceEdits.inl: overrides/source-edits.txt, hand edits of the C++ the converter reads.
// Part of convert.cpp, included after its anonymous namespace.

// The list's edits: each an `@ FILE: why` line (FILE as Factorio's repository names it: the input
// whose path ends with it), then the old text's lines, each after `- `, and the new text's, each after
// `+ ` (a lone `-` or `+` is an empty line). Every occurrence of the old text in FILE becomes the new
// text, before the configuration and the front end read it, on every platform and configuration
// alike. An edit whose file is not an input of this conversion is skipped (a conversion of a part of
// the game: convert.cmd's CommonUtil, Agui and Util); one whose old text the file does not have is
// an error, so that an edit that went stale with Factorio's source is seen. Used where the game's
// code differs between Windows and Linux by more than the converter can merge, and the edit is what
// kpp decided: kpp's strings are UTF-8 on every platform, wide only at the Windows API's boundaries (kovarex, 2026-11-05;
// design.md 12, "One spelling on every platform").
std::string applyConvertSourceEdits(const std::filesystem::path& overridesDir, const std::vector<std::filesystem::path>& paths,
                                    const std::vector<std::string*>& texts)
{
  std::string list;
  std::filesystem::path listPath = overridesDir / "source-edits.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  struct SourceEdit
  {
    std::string file, why;
    std::string from, to;
    bool hasFrom = false, hasTo = false;
    int line = 0;
  };
  std::vector<SourceEdit> edits;
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty() || line[0] == '#')
      continue;
    if (line[0] == '@')
    {
      size_t colon = line.find(": ");
      if (line.size() < 3 || line[1] != ' ' || colon == std::string::npos)
      {
        error(lineNumber, "`" + line + "` is not `@ FILE: why`");
        continue;
      }
      edits.push_back({line.substr(2, colon - 2), line.substr(colon + 2)});
      edits.back().line = lineNumber;
      continue;
    }
    if ((line[0] != '-' && line[0] != '+') || (line.size() > 1 && line[1] != ' ') || edits.empty())
    {
      error(lineNumber, "`" + line + "` is not `- old line` or `+ new line` after an `@ FILE: why` line");
      continue;
    }
    SourceEdit& e = edits.back();
    std::string text = line.size() > 1 ? line.substr(2) : std::string();
    if (line[0] == '-')
    {
      if (e.hasTo)
      {
        error(lineNumber, "an old line after the new ones (an edit is its `-` lines, then its `+` lines)");
        continue;
      }
      e.from += (e.hasFrom ? "\n" : "") + text;
      e.hasFrom = true;
    }
    else
    {
      e.to += (e.hasTo ? "\n" : "") + text;
      e.hasTo = true;
    }
  }
  for (const SourceEdit& e : edits)
    if (!e.hasFrom)
      error(e.line, "the edit of " + e.file + " has no old text");
  if (!errors.empty())
    return errors;
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  // An edit's file is the input whose path ends with it (the conversions of convert.cmd's kpp\ give
  // no --convert-base).
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  for (const SourceEdit& e : edits)
  {
    std::string suffix = lower("/" + e.file);
    size_t input = 0;
    while (input < inputPaths.size() && !(inputPaths[input].size() >= suffix.size() &&
                                          inputPaths[input].compare(inputPaths[input].size() - suffix.size(), suffix.size(), suffix) == 0))
      ++input;
    if (input == inputPaths.size())
      continue;
    std::string& text = *texts[input];
    // In the file's own line endings.
    bool crlf = text.find("\r\n") != std::string::npos;
    auto lineEndings = [&](std::string s)
    {
      if (!crlf)
        return s;
      std::string out;
      for (char c : s)
      {
        if (c == '\n')
          out += '\r';
        out += c;
      }
      return out;
    };
    std::string from = lineEndings(e.from), to = lineEndings(e.to);
    size_t count = 0;
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
    {
      text.replace(at, from.size(), to);
      ++count;
    }
    if (count == 0)
      error(e.line, e.file + " does not have the edit's old text (" + e.why + "): its source changed, the edit is to be written again");
  }
  return errors;
}

// The list's headers written in place (overrides/in-place-includes.txt): each line `FILE: HEADER`, both as
// Factorio's repository names them, says that FILE includes HEADER as its own code, which the header's text makes
// with FILE's macros where FILE includes it: each line of FILE that includes HEADER's file name, outside block
// comments, becomes HEADER's text, between two comment lines that name it, as the preprocessor reads it, before
// the configuration and the front end read FILE (after its source edits). No file includes HEADER then, so it is
// converted only as each includer's code, and on its own not at all (a header no file includes is left out, and
// so is such a header given alone: convertInPlaceOnly). imgui's stb headers: stb_textedit.h, which
// imgui_internal.h includes in its namespace ImGuiStb (its declarations, with `#define STB_TEXTEDIT_STRING
// ImGuiTextEditState`) and imgui.cpp again with its implementation and the functions and macros that
// implementation calls; stb_truetype.h, which imgui_draw.cpp includes with its implementation, static to that
// file (STBTT_STATIC), allocating through imgui (`#define STBTT_malloc(x,u) ((void)(u), ImGui::MemAlloc(x))`). A
// template's header, which its includer includes again with other macros each time, is its text each time, as C
// reads it: SDL3's yuv_rgb_std.c defines RGB_FORMAT and STD_FUNCTION_NAME and includes yuv_rgb_std_func.h, 19
// times, and SDL_x11dyn.c and SDL_x11dyn.h define SDL_X11_SYM and include the X macros' SDL_x11sym.h. FILE is the
// input whose path ends with it (an entry whose FILE is no input of this conversion is skipped, as a source
// edit's is); HEADER is the input whose path ends with it, its text after its own source edits, else the file at
// that path below the conversion's base (--convert-base): fontstash's stb_truetype.h, beside no imgui file. (A
// header that has headers of its own written in place has them in its text where its entries come before those
// that take it in.) A HEADER found nowhere, or a FILE with no line that includes it, is an error.
std::string applyConvertInPlaceIncludes(const std::filesystem::path& overridesDir, const std::filesystem::path& convertBase,
                                        const std::vector<std::filesystem::path>& paths, const std::vector<std::string*>& texts)
{
  convertInPlaceHeaders.clear();
  convertInPlaceOnly.clear();
  std::string list;
  std::filesystem::path listPath = overridesDir / "in-place-includes.txt";
  std::error_code ec;
  if (overridesDir.empty() || !std::filesystem::exists(listPath, ec) || !readFile(listPath, list))
    return std::string();
  std::string errors;
  auto error = [&](int line, const std::string& what)
  { errors += listPath.generic_string() + ":" + std::to_string(line) + ": " + what + "\n"; };
  auto lower = [](std::string s)
  {
    for (char& c : s)
      c = char(std::tolower((unsigned char)c));
    return s;
  };
  std::vector<std::string> inputPaths;
  for (const std::filesystem::path& path : paths)
    inputPaths.push_back(lower("/" + std::filesystem::absolute(path, ec).lexically_normal().generic_string()));
  auto inputEndingWith = [&](const std::string& file)
  {
    std::string suffix = lower("/" + file);
    for (size_t k = 0; k < inputPaths.size(); ++k)
      if (inputPaths[k].size() >= suffix.size() && inputPaths[k].compare(inputPaths[k].size() - suffix.size(), suffix.size(), suffix) == 0)
        return k;
    return SIZE_MAX;
  };
  // The lines of a text that include a file name (`#include "stb_textedit.h"`, `#  include <stb_truetype.h>`), by
  // where each starts and ends; not one in a block comment, which C does not read (yuv_rgb_sse.c's functions that SDL
  // does not build, `/* SDL doesn't use these atm ...`, 18 of its includes of yuv_rgb_sse_func.h).
  auto includeLines = [](const std::string& text, const std::string& name)
  {
    std::vector<std::pair<size_t, size_t>> includes;
    bool inComment = false; // (whether a block comment is open where the line starts, as preprocessText reads it)
    for (size_t lineStart = 0; lineStart < text.size();)
    {
      size_t lineEnd = logicalLineEnd(text, lineStart, inComment);
      bool commentAtStart = inComment;
      inComment = blockCommentOpenAfter(std::string_view(text).substr(lineStart, lineEnd - lineStart), inComment);
      size_t k = text.find_first_not_of(" \t", lineStart);
      if (!commentAtStart && k < lineEnd && text[k] == '#')
      {
        k = text.find_first_not_of(" \t", k + 1);
        if (k != std::string::npos && text.compare(k, 7, "include") == 0)
        {
          size_t open = text.find_first_not_of(" \t", k + 7);
          if (open < lineEnd && (text[open] == '"' || text[open] == '<'))
          {
            size_t close = text.find(text[open] == '<' ? '>' : '"', open + 1);
            std::string included = text.substr(open + 1, close - open - 1);
            if (close < lineEnd && std::filesystem::path(included).filename().generic_string() == name)
              includes.push_back({lineStart, lineEnd > lineStart && text[lineEnd - 1] == '\r' ? lineEnd - 1 : lineEnd});
          }
        }
      }
      lineStart = lineEnd + 1;
    }
    return includes;
  };
  std::set<size_t> placedInputs; // (the headers written in place that are inputs)
  int lineNumber = 0;
  for (size_t at = 0; at < list.size();)
  {
    size_t end = list.find('\n', at);
    if (end == std::string::npos)
      end = list.size();
    std::string line = list.substr(at, end - at);
    at = end + 1;
    ++lineNumber;
    size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos || line[a] == '#')
      continue;
    line = line.substr(a, b - a + 1);
    size_t colon = line.find(": ");
    if (colon == std::string::npos || colon == 0 || colon + 2 >= line.size())
    {
      error(lineNumber, "`" + line + "` is not `FILE: HEADER`");
      continue;
    }
    std::string file = line.substr(0, colon), headerPath = line.substr(colon + 2);
    size_t includer = inputEndingWith(file);
    if (includer == SIZE_MAX)
      continue;
    std::string header;
    if (size_t input = inputEndingWith(headerPath); input != SIZE_MAX)
    {
      header = *texts[input];
      placedInputs.insert(input);
    }
    else if (convertBase.empty() || !readFile(convertBase / headerPath, header))
    {
      error(lineNumber, headerPath + " is no input of this conversion and no file below its base (--convert-base)");
      continue;
    }
    std::string& text = *texts[includer];
    std::string name = std::filesystem::path(headerPath).filename().generic_string();
    std::vector<std::pair<size_t, size_t>> includes = includeLines(text, name);
    if (includes.empty())
    {
      error(lineNumber, file + " has no line that includes " + name);
      continue;
    }
    // In the includer's line endings, ending with one.
    bool crlf = text.find("\r\n") != std::string::npos;
    std::string body;
    for (size_t k = 0; k < header.size(); ++k)
      if (header[k] != '\r' || k + 1 >= header.size() || header[k + 1] != '\n')
      {
        if (header[k] == '\n' && crlf)
          body += '\r';
        body += header[k];
      }
    if (!body.empty() && body.back() != '\n')
      body += crlf ? "\r\n" : "\n";
    std::string lineEnd = crlf ? "\r\n" : "\n";
    std::string placed = "// " + name + ", written here as the preprocessor reads it (in-place-includes.txt)" + lineEnd + body +
                         "// (the end of " + name + ")";
    for (size_t k = includes.size(); k-- > 0;) // (from the last, so that the lines before keep their places)
      text.replace(includes[k].first, includes[k].second - includes[k].first, placed);
    convertInPlaceHeaders[pathKeyOf(paths[includer])].insert(name);
  }
  // A header written in place that no input includes now is its includers' code only: alone, it has none of the macros
  // they give it (yuv_rgb_sse_func.h, without RGB_FORMAT, reaches its `#error PACK_PIXEL unimplemented`, and its function
  // is named SSE_FUNCTION_NAME). Its text goes, so that nothing parses it alone, and the conversion leaves it out, where
  // it is given alone too (convertInPlaceOnly).
  for (size_t input : placedInputs)
  {
    std::string name = paths[input].filename().generic_string();
    bool included = false;
    for (size_t k = 0; k < texts.size() && !included; ++k)
      included = k != input && !includeLines(*texts[k], name).empty();
    if (included)
      continue;
    texts[input]->clear();
    convertInPlaceOnly.insert(pathKeyOf(paths[input]));
  }
  return errors;
}

// C11's keyword _Static_assert, as C23 and C++ spell it, static_assert, which kpp has: in a C library's texts before
// anything reads them, so that one at file scope is a declaration and a macro's is one where it is used (SDL_stdinc.h's
// SDL_COMPILE_TIME_ASSERT is `_Static_assert(x, #x)` for C11, which SDL_copyp asserts with). Not in a comment, a string
// or a character constant. Returns how many it spelled so.
int spellCStaticAsserts(std::string& text)
{
  static const std::string keyword = "_Static_assert";
  int count = 0;
  for (size_t i = 0; i < text.size();)
  {
    char c = text[i];
    if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
    {
      size_t end = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
      i = end == std::string::npos ? text.size() : end + (text[i + 1] == '/' ? 0 : 2);
      continue;
    }
    if (c == '"' || c == '\'')
    {
      size_t j = i + 1;
      while (j < text.size() && text[j] != c && text[j] != '\n')
        j += text[j] == '\\' ? 2 : 1;
      i = j + 1;
      continue;
    }
    if (!(isalpha((unsigned char)c) || c == '_'))
    {
      ++i;
      continue;
    }
    size_t j = i;
    while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_'))
      ++j;
    if (j - i == keyword.size() && text.compare(i, keyword.size(), keyword) == 0)
    {
      text.replace(i, keyword.size(), "static_assert");
      ++count;
      j = i + 13;
    }
    i = j;
  }
  return count;
}
