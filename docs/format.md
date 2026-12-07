# kpp format

`kpp format` lays out kpp source in kpp's style: the layout rules of [code-style.md](code-style.md)
(Factorio's style guide carried over to kpp), done by a program. It changes whitespace only. The
decisions behind it are in [design.md](design.md), "kpp format". This page lists its commands, its
settings and its rules, each with its number (format.cpp's KPP_FORMAT_RULES, in this order).

Built: kpp's default style, with wrapping at 130 columns, and the 13 settings (a project's `.kppstyle`,
`--style`, `--set`). Not built yet: personal styles, the git filter and the language server's formatting;
kpp's own code and the game formatted by it, once kovarex has seen what formatting changes (`kpp format
--stats`), and then `kpp format --check` in run_tests instead of kppstyle.py's layout rules.

## Commands

```
kpp format PATH...                         rewrites the .kpp files (a directory: every .kpp under it)
kpp format --check PATH...                 changes nothing; lists the files not in the style, exit 1 if one is
kpp format --stdout FILE                   writes the file formatted to stdout
kpp format --stats [--examples N] PATH...  changes nothing; counts the changes by rule, with N examples of each
kpp format --style FILE ...                this style for every file, not the project's
kpp format --set KEY=VALUE ...             one setting, over the style's (repeatable)
kpp format --from DIR --to DIR             each .kpp under the first written formatted into the second, at its path
kpp format --perturb SEED --from DIR --to DIR  copies with the whitespace the formatter decides moved (the tests')
kpp format --list-settings                 each setting: its name, its default, its other values
kpp format --columns 0 ...                 no wrapping: the writer's line breaks stay (for the counts)
```

A directory's `build`, `bin` and dot directories are skipped (not under `--from`). Exit codes: 0; 1 when a
file is refused or `--check` finds one not in the style; 2 for a wrong command or style, nothing written.

## Settings

A project's style is the `.kppstyle` beside its build.kpp (the nearest one above the file; a build.kpp
without one is kpp's default): `key = value` lines, `#` starts a comment. A setting not named keeps its
default. An unknown name, a value not listed, or a setting given twice is an error naming the line.

| setting | values (default first) | what it changes |
|---|---|---|
| `indent` | `2`, `4`, `tab` | one level's width; `tab` writes levels as tabs (4 columns each for the limit) and aligns with spaces |
| `columns` | `130`, `100`, `80`, `160` | the limit wrapping works to |
| `braces` | `own-line`, `end-of-line` | where an expanded body's `{` goes (also `case 1: {`). A bare block's stays on its line, one after a `//` comment too; `else` and `catch` stay on the line after the `}` |
| `case-indent` | `yes`, `no` | `case` one level inside its `switch`, or at the switch's column |
| `namespace-indent` | `yes`, `no` | a `namespace`'s contents one level in, or not (`extern "C"` and suites stay indented) |
| `access-label` | `class`, `member` | `public:` at the class's column, or at the members' |
| `wrap-operator` | `end`, `start` | a broken line ends with its operator, or the next starts with it (never a comma or an assignment) |
| `continuation` | `align`, `4`, `8` | a continued line lines up as the rules below say; or goes that many columns in, a wrapped argument list starting on its own line. The `(` of an `if`, `while`, `for`, `switch`, `catch` or `when` stays aligned |
| `pointer` | `type`, `name`, `both` | `T* x`, `T *x` or `T * x` (also `&`, `&&`, `^`); a member pointer's `C::*x` in all three |
| `braced-list-spaces` | `no`, `yes` | `{1, 2}` or `{ 1, 2 }`; `{}` in both |
| `template-space` | `no`, `yes` | `template<typename T>` or `template <typename T>` |
| `initializer-commas` | `leading`, `trailing` | in a list one item to a line, `, b(...)` first on its line, or `a(...),` last on its line and the next item under the first (a comma right after a comment stays first) |
| `blank-lines-between-functions` | `1`, `2` | the empty lines around an expanded definition |

Every value can be undone: formatting a file in any style and then in kpp's default gives the file back.

## How it works

1. The file is lexed by the compiler's lexer. The whitespace and comments between two tokens are a
   *gap*; the formatter writes each gap anew and nothing else.
2. The parser reads the file in its format mode (ParsedFile::formatRoles): every operator and brace token gets the
   role of the first node the parser made at it. That tells `a * b` from `T* p`, `x < y` from `Vector<i32>`, a block
   from a braced list, and so on. A token without a role (in what the parser skips) keeps the writer's spacing,
   counted as "kept as written". Format mode reads both sides of a `when`, every `if constexpr` branch and test code
   as written.
3. A walk over the tokens gives each one its statement, indentation level, kind of brace and kind of
   colon.
4. Each gap is decided by the rules below, in order: whether a line break comes before the token,
   then the empty lines and the indentation, or the spaces.
5. With a limit, each line's statement is laid out flat. If it fits, the writer's breaks inside it
   go, apart from an empty line. Otherwise it is broken after its loosest operators outside brackets
   (`?` and `:`, then `||`, `&&`, comparisons, `+`, `*`...; an assignment last), else the arguments of
   the bracket that passes the limit go one per line, lined up after its `(`. Each part that still
   does not fit is broken the same way.
6. The output is lexed again: it must have the input's tokens and comments, else the file is left as
   it is and reported (a formatter bug can refuse a file, never change a program).

A file with a parse error, or with a line splice outside a literal, is not formatted at all.

## What the writer keeps

- An empty line (several count as one), in every style, where a rule does not refuse one (rules 7 and
  8, or a gap a rule joins). Inside a statement it is a line break the wrapping cannot remove; next to
  an operator it is before or after it, as `wrap-operator` breaks the line. Before a body's `{` it
  keeps that brace on its own line under `braces = end-of-line`.
- A comment on its own line or at the end of a line.
- A body written on one line (`i32 getX() const { return this.x; }`) or over several.
- An initializer list on one line or over several; within a list over several lines, where its lines
  break.
- A constructor's initializer list or a base clause one item to a line, or not: it is, when its `:` starts
  a line. Written otherwise, it is laid out as the rest of the statement.
- A label's statement on the label's line (`case 1: return 1;`) or on the next.
- A declaration after a template header or a `when`, on the same line or the next.
- `else` or `catch` after a one-liner's `}`, on its line or the next.

Everything else is derived from the tokens. With a limit, the line breaks inside a statement are the
formatter's (rules 19 and 20).

## The rules

`kpp format --stats PATH...` counts, for each rule, the files and the input lines it changes (`--columns 0`
leaves out the wrapping, rules 19 and 20). An indentation rule counts every line it moves, so a block
indented one level less than its rule wants counts all its lines.

| # | rule | what it does |
|---|---|---|
| 1 | `trailing-space` | no space or tab at a line's end |
| 2 | `final-line-end` | the file ends with one line end |
| 3 | `tabs` | indentation with spaces, never a tab |
| 4 | `line-ends` | every line end is the file's (its first line end's, LF or CRLF) |
| 5 | `blank-lines-max-one` | never two empty lines in a row |
| 6 | `blank-start-of-file` | no empty line or space before the file's first line |
| 7 | `blank-after-open-brace` | no empty line after a body's { |
| 8 | `blank-before-close-brace` | no empty line before a body's } |
| 9 | `blank-around-definition` | an empty line before and after an expanded definition (above its comment) |
| 10 | `brace-own-line` | an expanded body's { on a line of its own |
| 11 | `brace-contents-next-line` | nothing after an expanded body's { on its line |
| 12 | `close-brace-own-line` | an expanded body's } first on its line |
| 13 | `close-brace-else` | else and catch on the line after a } |
| 14 | `close-brace-join` | what ends a statement stays on its line: };  });  } while (x);  and an empty loop body's ; |
| 15 | `one-statement-per-line` | each statement or declaration starts a line (a label's may follow it) |
| 16 | `braceless-body-own-line` | the body of an if, else, for or while without braces on a line of its own |
| 17 | `else-if-one-line` | else if on one line |
| 18 | `access-label-own-line` | public:, protected: and private: on a line of their own |
| 19 | `wrap-join` | a statement's lines are joined where they fit within the limit (the writer's breaks are not kept) |
| 20 | `wrap-break` | a statement over the limit is broken: after its loosest operators, else one argument per line after its ( |
| 21 | `indent-block` | a block's statements one level in |
| 22 | `indent-namespace` | a namespace's declarations one level in |
| 23 | `indent-class` | a class's members one level in |
| 24 | `indent-case` | case labels one level inside their switch, their statements one more |
| 25 | `indent-access-label` | public:, protected: and private: at the class's column |
| 26 | `indent-braceless-body` | a body without braces one level in |
| 27 | `indent-brace` | a body's { and } at the column of what it belongs to |
| 28 | `indent-continuation-paren` | a continued line inside parentheses: under the start of its argument (a new argument under the first, after the () |
| 29 | `indent-continuation` | another continued line: under what it continues (the value after return or an assignment), else one level in (a method chain's .f()) |
| 30 | `indent-initializer` | a constructor's initializer list or a base clause continued one level in |
| 31 | `indent-list` | the lines of an initializer list or an enum one level in |
| 32 | `indent-comment` | a comment on its own line indented as the code after it |
| 33 | `space-binary-operator` | one space on each side of a binary operator, an assignment, ? and : |
| 34 | `space-unary-operator` | no space after a unary operator |
| 35 | `space-pointer` | *, &, && and ^ with the type: T* p, const T& r |
| 36 | `space-template` | no space before or inside template brackets: Vector<i32>, template<typename T> |
| 37 | `space-braced-list` | no space inside an initializer list's braces: {1, 2} |
| 38 | `space-one-liner` | one space inside a one-liner body's braces: { return x; }, and {} when empty |
| 39 | `space-before-brace` | one space before a body's { on its line, none between a name and its initializer list |
| 40 | `space-keyword-paren` | one space between if, for, while, switch, catch, when, requires or return and ( |
| 41 | `space-call-paren` | no space between a name and the ( of its call or parameters, or the [ of an index |
| 42 | `space-inside-parens` | no space after ( or [ or before ) or ] |
| 43 | `space-comma` | no space before a comma, one after |
| 44 | `space-semicolon` | no space before ;, one after inside for (...) |
| 45 | `space-member-access` | no space around ., ->, ?-> and :: |
| 46 | `space-trailing-comment` | one space before a comment at a line's end |
| 47 | `space-between-words` | one space between two names, keywords or literals |
| 48 | `space-label-colon` | no space before the colon of a label, a case or an access label |
| 49 | `space-other` | the rest of the spacing rules (operator names, ..., lambda captures) |
| 50 | `initializer-list-lines` | a constructor's initializer list or a base clause whose : starts a line: one item to a line, its commas first (initializer-commas) |

## Tests

`compiler\tests\format.ps1` (run_tests' "format"): `tests\format\*.kpp` are in the style and come back
unchanged; `tests\format\fix\NAME.kpp` formats to `NAME.expected`, which formatting leaves as it is;
`--check` exits 0 and 1 as it should.

`compiler\tests\format\run_format.py` (test-suites' runner) tests each configuration: kpp's default, each
other value of each setting, and `combinations\NAME.kppstyle`, the settings that interact (`kr`,
`narrow`, `spaces`, `tabs-continuation`, `tabs-initializers`): 24 in all. For each file: back to the
default gives the file, formatting twice is formatting once, perturbed copies format the same, each file
keeps its line ends, `--check` agrees. `settings\NAME.kpp` in each value is
`settings\NAME.VALUE.expected`. run_tests runs it over the snippets, and its full run over a copy of our
code (`format ours`); `programs\factorio\format-check.cmd` runs the round trip over the converted game.
