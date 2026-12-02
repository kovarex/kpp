# Regex

Regular expressions (std::regex and the rest of `<regex>`): a pattern compiled once (`Regex`), then matched against a
text: `regexMatch` (all of it), `regexSearch` (the leftmost part that matches), `regexReplace` (each match replaced),
`RegexIterator` (each match in turn) and `RegexTokenIterator` (the groups of each match, and the text between them).

- A pattern and a text are bytes, and a byte is a character: UTF-8 is matched byte by byte (`.` is one byte of a
  character of several; `[é]` is the set of its two bytes). The character classes are the C locale's: no byte from
  0x80 is a letter, a digit, a space or a word byte, and case is ASCII's.
- One grammar, ECMAScript's (C++'s default), below. *Difference from C++*: the other grammars (basic, extended, awk,
  grep, egrep) are not declared, so a program that names one does not compile.
- Matching backtracks on a stack of its own, in the heap: no text is too long for the thread's stack. As with any
  backtracking matcher, some patterns take time exponential in the text (`(a*)*b` against a long run of `a`).
- A Regex does not change once compiled: one can be matched by several threads at once. A copy shares the compiled
  pattern.

## Grammar

A pattern is alternatives separated by `|`, each a sequence of terms (an empty one matches empty). A term is an
assertion, or an atom with at most one quantifier.

Atoms:
- A byte other than `^ $ \ . * + ? ( ) [ { |` matches itself; `]` and `}` too.
- `.` matches any byte but `\n` and `\r`.
- `(...)` is a group that captures: groups are numbered by their `(`, from 1, left to right. `(?:...)` does not
  capture. Under `nosubs` no group captures (`\1` is then error_backref).
- `[...]` is a class, below.
- An escape: `\d` a digit, `\D` any other byte; `\s` a space, `\t`, `\n`, `\v`, `\f` or `\r`, `\S` any other; `\w` a
  letter, a digit or `_`, `\W` any other; `\f \n \r \t \v` those bytes; `\cX` for a letter X, X's code modulo 32
  (`\cJ` is `\n`); `\xHH` the byte HH; `\uHHHH` the byte HHHH, which is at most 00FF; `\0` the byte 0, when no digit
  follows; `\N`, N from 1 and every digit that follows, a back reference (below); and `\` before any other byte but `c`
  is that byte (`\.`, `\\`, `\a` is `a`).

Assertions match no byte and take no quantifier:
- `^` the text's start, and under `multiline` a position after `\n` or `\r`; `$` the text's end, and under
  `multiline` a position before `\n` or `\r`.
- `\b` a position between a word byte (as `\w`) and a byte that is none, the text's ends counting as none; `\B` any
  other position.
- `(?=...)` what follows here matches the group: its groups keep what they captured, and once it has matched its
  choices are not tried again. `(?!...)` nothing that follows here matches it; its groups stay undefined.

Quantifiers, after an atom: `*` any number of times, `+` at least once, `?` at most once, `{n}` n times, `{n,}` at
least n, `{n,m}` n to m (n ≤ m < 2^31). Followed by `?` it tries the fewest first (lazy), else the most (greedy).

Classes: `[...]` matches a byte of its items, `[^...]` a byte of none of them; `[]` matches nothing, `[^]` any byte.
An item is
- a byte: any but `\` and `]` (`-` is a byte first, last, and after a range);
- a range `a-z`: the bytes from the first to the last by their unsigned value (`[\x80-\xff]` is every byte from 0x80);
- an escape, as above, where `\b` is the byte 8 and `\N` is error_escape; `\d` and the other class escapes add their
  bytes, and may not end a range;
- `[:name:]` a class of the C locale: alnum, alpha, blank, cntrl, digit, graph, lower, print, punct, space, upper,
  xdigit, and d, s, w (`\d`, `\s`, `\w`), the name's case not minded; `[.c.]` the byte c, which may end a range;
  `[=c=]` the bytes equivalent to c, in the C locale c alone.

`icase` matches a letter in either case: a byte, a class (`[a-c]` matches `B`, `[^a]` does not match `A`), a back
reference. Under `icase` `[:lower:]` and `[:upper:]` are alpha.

A pattern outside the grammar throws RegexError, its code():

| error | when |
| --- | --- |
| error_paren | a `(` without its `)`, a `)` without its `(`, a `(?` other than `(?:`, `(?=` and `(?!` |
| error_brack | a `[` without its `]` (`[a`, `[[:alpha]`) |
| error_brace | a `{` of a quantifier without its `}` (`a{2`, `a{2,`) |
| error_badbrace | a quantifier `{}` that is not `{n}`, `{n,}` or `{n,m}` with n ≤ m < 2^31 (`a{x}`, `a{,2}`, `a{2,1}`) |
| error_badrepeat | a quantifier with no atom before it (`*a`, `a|*`, `(*)`, `^*`, `\b+`, `(?=a)?`), or after a quantifier (`a**`, `a*+`, `a{2}{3}`) |
| error_escape | a `\` at the end, `\c` not before a letter, `\x` and `\u` without their 2 and 4 hex digits, `\u` past 00FF, `\0` before a digit, `\1` to `\9` in a class |
| error_backref | `\N` for an N above the number of groups that capture |
| error_range | a range whose first byte is above its last (`[b-a]`), or that begins or ends at a class (`[\d-z]`, `[[:alpha:]-z]`) |
| error_ctype | an unknown name in `[:name:]` |
| error_collate | a name of more than one byte in `[.name.]` or `[=name=]` |
| error_space | groups and lookaheads nested more than 250 deep |

error_complexity and error_stack are never thrown.

## Matching

As ECMAScript's: alternatives are tried left to right; a greedy quantifier tries one more iteration before it tries
going on, a lazy one going on before one more; the first way the whole pattern matches in that order is the match.
regexSearch tries each position of the text in turn, from its start, and takes the first position where a match is
found (which may be its end, for a match that is empty). In particular:
- each iteration of a quantified atom begins with the groups in it undefined: `(a|(b))+` against `ba` matches `ba`,
  group 1 `a`, group 2 undefined;
- once a quantifier's minimum is met, an iteration that matches empty fails: `(a*)*` against `b` matches empty at 0
  with group 1 undefined, and `(a*)+` matches empty with group 1 empty;
- a group captures what it last matched, and a back reference matches the bytes its group captured (under `icase`
  their letters in either case); one to a group that is undefined there (not matched yet, reset by its quantifier,
  inside a `(?!...)`, or the group the reference is in) matches empty: `(a)|\1b` against `b` matches `b`.

*Where libstdc++ differs* (it does not follow the standard there; kpp does): it keeps a group's capture from an
earlier iteration (`(a|(b))+` gives group 2 `b`) and an empty one where the empty check fails (`(a*)*` gives group 1
empty), fails a back reference to an undefined group, throws error_backref for a reference to a group not closed yet
(`(a\1)`, `\1(a)`), reads `\cJ` as `J`, compares ranges as signed bytes (`[\x00-\xff]` is error_range there) and
takes a punctuation byte in `[.c.]` only by its POSIX name (`[[.-.]]` is error_collate, `[[.hyphen.]]` is `-`). It
reads some patterns outside the grammar: a quantifier after a quantifier (`a**` as `(?:a*)*`, `a{2}{3}` as
`(?:a{2}){3}`), `\c1` as `1`, `\01` as the bytes 0 and `1`, `\u0141` as the byte 0x41. For others it throws another
code: error_paren for a quantifier with nothing before it (`*a`), error_ctype for `[[:alpha]`, error_badbrace for
`a{`, error_brack for `[\1]`, error_collate for `[[:foo:]]`, error_backref for `a{2147483648}`. Their limits differ
too: libstdc++ throws error_space for `a{2147483647}`, which kpp compiles, and nests groups deeper than 250.

## Flags

`regexConstants::SyntaxOptionType` (std::regex_constants::syntax_option_type), a `flags` of icase, nosubs, optimize,
collate, ECMAScript and multiline, each also a constant of namespace regexConstants and of Regex (`Regex::icase`):
icase and nosubs as above; multiline makes `^` and `$` match at line ends; ECMAScript names the grammar, the one there
is; optimize and collate change nothing (collate's order is the C locale's, the bytes' own).

`regexConstants::MatchFlagType` (std::regex_constants::match_flag_type), a `flags` of the following, each also a
constant of regexConstants, with `match_default` and `format_default` the empty set:
- `match_not_bol`: `^` does not match at the text's start; `match_not_eol`: `$` does not match at its end.
- `match_not_bow`: `\b` does not match at the text's start (and `\B` does); `match_not_eow`: nor at its end.
- `match_prev_avail`: the byte before the text's start may be read, and is what `^`, `\b` and `\B` look at there
  (`^` then matches at the start only under multiline after `\n` or `\r`); match_not_bol and match_not_bow are then
  ignored.
- `match_not_null`: an empty match is no match (the next way in the order is tried).
- `match_continuous`: a match must begin at the text's start (regexSearch tries no other position).
- `match_any`: changes nothing (the match is always the first in the order).
- `format_sed`, `format_no_copy`, `format_first_only`: see Replacements.

## Regex

- `Regex()`: matches nothing. `Regex(StringView pattern, flags = ECMAScript)`, `Regex(const char* pattern,
  ContainerSize count, flags)`, `Regex(const char* first, const char* last, flags)`: the pattern compiled; RegexError
  when it is outside the grammar.
- `= pattern`, `assign(pattern, flags = ECMAScript)`, `assign(const Regex& other)`: the same, the Regex unchanged when
  it throws.
- `mark_count()`: the number of groups that capture. `flags()`: the flags it was compiled with.
- `swap(other)`, and `swap(a, b)`.

## SubMatch

`SubMatch<It>` (std::sub_match; `SSubMatch` and `CSubMatch` for `const char*`): what a group matched, the bytes
`[first, second)` when `matched`. Its members `first`, `second` and `matched` are public. `length()` is the bytes'
count, 0 when not matched; `str()` and the implicit conversion to String their copy, empty when not matched;
`compare(other)` with a SubMatch, a String or a `const char*` compares the bytes as strings do; `==` and `<=>`
likewise; it prints as its bytes.

## MatchResults

`MatchResults<It>` (std::match_results; `SMatch` and `CMatch` for `const char*`): a match's groups, filled by
regexMatch, regexSearch and RegexIterator.
- `ready()`: false until a match or a search has filled it. `size()`: one more than the pattern's groups after a match
  was found, 0 when none was (`empty()`).
- `[n]`: group n (0 is the whole match), and past the last group one that did not match. A group that did not match
  has `first` and `second` at the text's end.
- `length(n = 0)`, `str(n = 0)`: group n's. `position(n = 0)`: from the start of the text searched (a RegexIterator's
  whole text) to where group n begins; for a group that did not match, to the text's end.
- `prefix()`: from the start of the text searched to the match (a RegexIterator's: from the end of the last match),
  `suffix()`: from the match to the text's end; each `matched` when not empty.
- `begin()`, `end()`: the groups, from 0.
- `format(fmt, flags = format_default)`: fmt with the match's parts put in (Replacements); `format(out, fmtFirst,
  fmtLast, flags)` writes it to an output iterator.
- `==`: both not ready, or both ready with no match, or both with the same groups, prefix and suffix compared as text.
  `swap(other)`, and `swap(a, b)`.

## Algorithms

- `regexMatch(first, last, m, e, flags = match_default)`: whether all of `[first, last)` matches e, its groups in m;
  regexSearch's forms are the same. `regexMatch(const char* text, m, e, flags)`, `regexMatch(const String& text, m,
  e, flags)`: of the whole text (a temporary String does not compile: m would point into it). `regexMatch(first, last,
  e, flags)`, `regexMatch(StringView text, e, flags)`: without the groups.
- `regexSearch(...)`, the same forms: whether a part of the text matches, the leftmost (Matching). m's prefix and
  suffix are the text before and after it; after a regexMatch both are empty and not matched.
- `regexReplace(StringView text, e, StringView fmt, flags = format_default)`: the text with each match replaced by
  fmt with its parts put in, the matches found as RegexIterator finds them; `regexReplace(out, first, last, e, fmt,
  flags)` writes it to an output iterator.

The iterators are `const char*`, String's const_iterator (a non-const String's `begin()`, a `char*`, converts).
*Difference from C++*: no other iterator, and no wide characters (wregex), regex_traits or locale (imbue).

## Replacements

What format and regexReplace put in for each match:
- `$&` the match; `$n` and `$nn` group n (one digit, or two when two follow the `$`), nothing for a group that did
  not match or that the pattern does not have (`$0` and `$00` are the match); `` $` `` the prefix, `$'` the suffix;
  `$$` a `$`; a `$` before anything else, or at the end, is itself.
- Under `format_sed`: `&` the match, `\n` (one digit) group n, `\` before any other byte that byte, and a `\` at the
  end itself.
- `format_no_copy`: regexReplace writes only the replacements, not the text between them; `format_first_only`: only
  the first match is replaced.

## RegexIterator

`RegexIterator<It>` (std::regex_iterator; `SRegexIterator`, `CRegexIterator`): each match of a pattern in a text, in
turn. `RegexIterator(first, last, e, flags = match_default)` is at the first match (regexSearch's), or the end when
there is none; `RegexIterator()` is the end. `*` and `->` give the MatchResults. `++` searches again from the end of
the match, with match_prev_avail; after an empty match, first for a non-empty match right there (match_not_null and
match_continuous), and else from one byte on; at the text's end after an empty match it is the end. `==`: both the
end, or the same text, Regex, flags and whole match (as text). A Regex given as a temporary does not compile: the
iterator would point to it.

## RegexTokenIterator

`RegexTokenIterator<It>` (std::regex_token_iterator; `SRegexTokenIterator`, `CRegexTokenIterator`): for each match in
turn, the groups listed (a number, a `Vector<i32>` or a list such as `{-1, 1}`, 0 by default), where -1 is the text
before the match; and after the last match, when -1 is listed and the text after it is not empty, that text (once
alone when there is no match at all, the whole text). `RegexTokenIterator()` is the end; `*` and `->` give the
SubMatch.

## RegexError

`RegexError` (std::regex_error), a RuntimeError: `code()` is its `regexConstants::ErrorType` (error_collate,
error_ctype, error_escape, error_backref, error_brack, error_paren, error_brace, error_badbrace, error_range,
error_space, error_badrepeat, error_complexity, error_stack), and what() says it in words.
