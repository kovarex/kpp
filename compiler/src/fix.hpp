#pragma once
#include "LineStarts.hpp"
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The fix a diagnostic's message names (docs/editors.md, "Quick fixes"): "write `NEW`, not `OLD`" replaces OLD with
// NEW, "remove `OLD`" removes it, with the spaces after it (before it, at the end of a line) or its whole line when
// nothing else is on it. The clause ends the message, before any parenthesized note. One rule for the editor's quick
// fix and for `kpp fix`.
struct QuickFix
{
  size_t from = 0, to = 0; // the bytes of the text replaced
  std::string newText, oldText;
  bool removing = false;
};

// The fix of a diagnostic at the byte `at` of text, when its message names one and OLD is the source's text there, or
// occurs once on that line as a whole word; false otherwise: no fix that is not exact.
bool quickFixOf(std::string_view text, const LineStarts& starts, const std::string& message, size_t at, QuickFix& fix);

// One diagnostic of a check's answer (Queries::check's rows: `path:line[:column]: severity: message`).
struct CheckRow
{
  std::string path; // as the check wrote it: from the project's folder when the file is in it, else absolute
  size_t line = 0, column = 0;
  std::string severity, message;
};

// A check's answer as its first line and its rows (a line that is no row goes on with the message before it).
void readCheckAnswer(const std::string& answer, std::string& head, std::vector<CheckRow>& rows);

// The fixes of rows applied to the files of folder they name, each file written once, its fixes from the last to the
// first; a fix that overlaps one applied waits for the next check. A file outside folder is never written. fixed: the
// rows whose fix was applied, added; left: the others. The number of files written; problem: a file that could not be
// read or written.
size_t applyQuickFixes(const std::filesystem::path& folder, const std::vector<CheckRow>& rows, std::vector<CheckRow>& fixed, std::vector<CheckRow>& left,
                       std::string& problem);

// Rows as lines, by file, line and message: a message one file has on several lines once, with their count and the
// lines (`path: error: message: 3 places, lines 4, 9, 12`), any other as the check writes it.
std::string groupedRows(std::vector<CheckRow> rows, bool withSeverity);
