#include "fix.hpp"
#include "source.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <regex>
#include <tuple>

namespace fs = std::filesystem;

namespace
{
  bool wordCharacter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }

  // Whether text[from, to) is no part of a longer word (`count` in `counts`).
  bool wholeWord(std::string_view text, size_t from, size_t to)
  {
    if (from < to && wordCharacter(text[from]) && from > 0 && wordCharacter(text[from - 1]))
      return false;
    return !(from < to && wordCharacter(text[to - 1]) && to < text.size() && wordCharacter(text[to]));
  }
}

bool quickFixOf(std::string_view text, const LineStarts& starts, const std::string& message, size_t at, QuickFix& fix)
{
  // The clause ends the message, before any parenthesized notes: (design.md 8.4), (at '...').
  static const std::regex replaceClause("write `([^`]+)`, not `([^`]+)`(?: \\([^`]*\\))?$");
  static const std::regex removeClause("remove `([^`]+)`(?: \\([^`]*\\))?$");
  std::smatch m;
  fix = QuickFix();
  if (std::regex_search(message, m, replaceClause))
  {
    fix.newText = m[1].str();
    fix.oldText = m[2].str();
  }
  else if (std::regex_search(message, m, removeClause))
  {
    fix.oldText = m[1].str();
    fix.removing = true;
  }
  else
    return false;
  const std::string& oldText = fix.oldText;
  size_t from = std::min(at, text.size());
  size_t line = starts.index(from);
  size_t lineStart = starts[line];
  size_t lineEnd = line + 1 < starts.size() ? starts[line + 1] - 1 : text.size();
  if (text.compare(from, oldText.size(), oldText) != 0)
  {
    std::string_view lineText = text.substr(lineStart, lineEnd - lineStart);
    size_t found = lineText.find(oldText);
    if (found == std::string_view::npos || lineText.find(oldText, found + 1) != std::string_view::npos)
      return false;
    from = lineStart + found;
    if (!wholeWord(text, from, from + oldText.size()))
      return false;
  }
  size_t to = from + oldText.size();
  if (fix.removing)
  {
    auto blank = [&](size_t a, size_t b)
    {
      for (; a < b; ++a)
        if (text[a] != ' ' && text[a] != '\t' && text[a] != '\r')
          return false;
      return true;
    };
    if (to <= lineEnd && blank(lineStart, from) && blank(to, lineEnd))
    {
      from = lineStart;
      to = lineEnd < text.size() ? lineEnd + 1 : lineEnd;
    }
    else if (to < lineEnd && (text[to] == ' ' || text[to] == '\t') && !blank(to, lineEnd))
      while (to < lineEnd && (text[to] == ' ' || text[to] == '\t'))
        ++to;
    else
      while (from > lineStart && (text[from - 1] == ' ' || text[from - 1] == '\t'))
        --from;
  }
  fix.from = from;
  fix.to = to;
  return true;
}

void readCheckAnswer(const std::string& answer, std::string& head, std::vector<CheckRow>& rows)
{
  head.clear();
  rows.clear();
  auto number = [](std::string_view digits, size_t& value)
  {
    if (digits.empty() || digits.size() > 9)
      return false;
    value = 0;
    for (char c : digits)
    {
      if (c < '0' || c > '9')
        return false;
      value = value * 10 + size_t(c - '0');
    }
    return true;
  };
  size_t start = 0;
  for (bool first = true; start <= answer.size(); first = false)
  {
    size_t end = answer.find('\n', start);
    std::string_view line = std::string_view(answer).substr(start, (end == std::string::npos ? answer.size() : end) - start);
    start = end == std::string::npos ? answer.size() + 1 : end + 1;
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    if (first)
    {
      head = line;
      continue;
    }
    CheckRow row;
    bool isRow = false;
    for (std::string_view severity : {"error", "warning", "note"})
    {
      std::string mark = ": " + std::string(severity) + ": ";
      size_t at = line.find(mark);
      if (at == std::string_view::npos)
        continue;
      // path:line or path:line:column before it (a path may have a colon of its own: `C:/...`)
      std::string_view place = line.substr(0, at);
      size_t last = place.rfind(':');
      size_t one = 0, two = 0;
      if (last == std::string_view::npos || !number(place.substr(last + 1), one))
        continue;
      std::string_view before = place.substr(0, last);
      size_t previous = before.rfind(':');
      if (previous != std::string_view::npos && number(before.substr(previous + 1), two))
      {
        row.path = before.substr(0, previous);
        row.line = two;
        row.column = one;
      }
      else
      {
        row.path = before;
        row.line = one;
      }
      row.severity = severity;
      row.message = line.substr(at + mark.size());
      isRow = !row.path.empty();
      break;
    }
    if (isRow)
      rows.push_back(std::move(row));
    else if (!rows.empty() && !line.empty())
      rows.back().message += "\n" + std::string(line);
  }
}

size_t applyQuickFixes(const fs::path& folder, const std::vector<CheckRow>& rows, std::vector<CheckRow>& fixed, std::vector<CheckRow>& left, std::string& problem)
{
  // (a map by path: the files in one order whatever the rows')
  std::map<std::string, std::vector<size_t>> byFile;
  std::vector<bool> applied(rows.size(), false);
  for (size_t i = 0; i < rows.size(); ++i)
  {
    fs::path path(rows[i].path);
    // (the check names a file of the project's folder from that folder: any other is a library's, or the standard one's)
    if (!path.is_absolute() && !path.empty() && path.begin()->string() != ".." && rows[i].message.find('`') != std::string::npos)
      byFile[rows[i].path].push_back(i);
  }
  size_t written = 0;
  for (const auto& [name, indexes] : byFile)
  {
    fs::path path = folder / fs::path(name);
    std::string text;
    if (!readFile(path, text))
    {
      problem = "could not read " + name;
      continue;
    }
    LineStarts starts(text);
    struct Edit
    {
      QuickFix fix;
      size_t row;
    };
    std::vector<Edit> edits;
    for (size_t i : indexes)
    {
      const CheckRow& row = rows[i];
      if (row.line == 0 || row.line > starts.size())
        continue;
      QuickFix fix;
      if (quickFixOf(text, starts, row.message, starts[row.line - 1] + (row.column ? row.column - 1 : 0), fix) &&
          std::string_view(text).substr(fix.from, fix.to - fix.from) != fix.newText)
        edits.push_back({std::move(fix), i});
    }
    std::stable_sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return std::tie(a.fix.from, a.fix.to) > std::tie(b.fix.from, b.fix.to); });
    size_t before = std::string::npos; // where the fix applied last starts: one that reaches into it waits
    const Edit* last = nullptr;
    std::string changed = text;
    bool any = false;
    for (const Edit& e : edits)
    {
      // (the same fix from two diagnostics of one place: made once, both fixed)
      if (last && last->fix.from == e.fix.from && last->fix.to == e.fix.to && last->fix.newText == e.fix.newText)
      {
        applied[e.row] = true;
        continue;
      }
      if (e.fix.to > before)
        continue;
      changed.replace(e.fix.from, e.fix.to - e.fix.from, e.fix.newText);
      before = e.fix.from;
      last = &e;
      applied[e.row] = true;
      any = true;
    }
    if (!any)
      continue;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(changed.data(), std::streamsize(changed.size()));
    out.close();
    if (!out)
    {
      problem = "could not write " + name;
      for (const Edit& e : edits)
        applied[e.row] = false;
      continue;
    }
    ++written;
  }
  for (size_t i = 0; i < rows.size(); ++i)
    (applied[i] ? fixed : left).push_back(rows[i]);
  return written;
}

std::string groupedRows(std::vector<CheckRow> rows, bool withSeverity)
{
  std::sort(rows.begin(), rows.end(), [](const CheckRow& a, const CheckRow& b)
  {
    return std::tie(a.path, a.line, a.column, a.severity, a.message) < std::tie(b.path, b.line, b.column, b.severity, b.message);
  });
  rows.erase(std::unique(rows.begin(), rows.end(), [](const CheckRow& a, const CheckRow& b)
  {
    return std::tie(a.path, a.line, a.column, a.severity, a.message) == std::tie(b.path, b.line, b.column, b.severity, b.message);
  }), rows.end());
  // Each message of a file where it comes first, with every line that has it.
  std::map<std::tuple<std::string, std::string, std::string>, std::vector<size_t>> places;
  for (size_t i = 0; i < rows.size(); ++i)
    places[{rows[i].path, rows[i].severity, rows[i].message}].push_back(i);
  std::string out;
  for (size_t i = 0; i < rows.size(); ++i)
  {
    const CheckRow& row = rows[i];
    const std::vector<size_t>& same = places[{row.path, row.severity, row.message}];
    if (same.front() != i)
      continue;
    std::string severity = withSeverity ? row.severity + ": " : std::string();
    if (same.size() == 1)
    {
      out += row.path + ":" + std::to_string(row.line) + (row.column ? ":" + std::to_string(row.column) : "") + ": " + severity + row.message + "\n";
      continue;
    }
    out += row.path + ": " + severity + row.message + ": " + std::to_string(same.size()) + " places, lines ";
    for (size_t k = 0; k < same.size(); ++k)
      out += (k ? ", " : "") + std::to_string(rows[same[k]].line);
    out += "\n";
  }
  return out;
}
