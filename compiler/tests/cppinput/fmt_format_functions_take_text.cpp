// OpenTTD's own format functions are function templates that take {fmt}'s format_string and pass their arguments on to
// fmt::format or fmt::format_to (console_func.h: `template <typename A, typename ... Args> void
// IConsolePrint(ExtendedTextColour colour_code, fmt::format_string<A, Args...> format, A&& first_arg, Args&&...
// other_args)`; saveload_error.hpp's SlErrorCorruptFmt, core/format.hpp's format_append). Each takes a Text
// (design.md 14), its calls the pieces, in a macro's expansion too: 145 errors in converted OpenTTD, "no IConsolePrint
// takes (const TextColour, const char[28], std::StringView)". A call of no value keeps the overload of a string.
#include <string>

std::string console;
int failures = 0;

void Print(int colour, const std::string &string) { console += std::to_string(colour) + ":" + string + "\n"; }

/* The separate first_arg keeps a call of no value to the overload above, as IConsolePrint's does. */
template <typename A, typename ... Args>
inline void Print(int colour, fmt::format_string<A, Args...> format, A&& first_arg, Args&&... other_args)
{
	Print(colour, fmt::format(format, std::forward<A>(first_arg), std::forward<Args>(other_args)...));
}

template <class... Args>
void format_append(std::string &out, fmt::format_string<Args...> &&fmt, Args&&... args)
{
	fmt::format_to(std::back_inserter(out), std::forward<decltype(fmt)>(fmt), std::forward<decltype(args)>(args)...);
}

template <typename ... Args>
void Fail(const fmt::format_string<Args...> format, Args&&... fmt_args)
{
	Print(9, fmt::format(format, std::forward<Args>(fmt_args)...));
	++failures;
}

#define LOG_VALUE(name, value) Print(4, "{} = {:>3}", name, value)
#define TWICE(statement) do { statement; statement; } while (false)

int main()
{
	Print(1, "plain {{text}}");
	Print(2, "{} of {}", 3, 4);
	Print(3, "{:04x}", 255);
	std::string out = "a";
	format_append(out, "{}{}", 'b', 7);
	format_append(out, "!");
	Fail("broken {{}}");
	Fail("bad {}", out);
	LOG_VALUE("count", 42);
	/* A call in a use's argument is written where it is, and the expansion keeps it as it is. */
	TWICE(Print(5, "{} and {}", 1, out));
	TWICE(LOG_VALUE("twice", 7));
	return console == "1:plain {{text}}\n2:3 of 4\n3:00ff\n9:broken {}\n9:bad ab7!\n4:count =  42\n5:1 and ab7!\n5:1 and ab7!\n4:twice =   7\n4:twice =   7\n" && out == "ab7!" && failures == 2 ? 0 : 1;
}
