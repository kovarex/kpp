// cppinput: {fmt}'s println, to_string and memory buffer, and a format that N_ marks for translation or fmt::runtime
// wraps, as Blender uses them: mesh_bevel.cc's debug dumps `fmt::println("{}:", label);` and `fmt::println("");`,
// interface.cc's `fmt::to_string(int(...))`, timeit.cc's `fmt::memory_buffer buf; fmt::format_to(fmt::appender(buf),
// ...)` and dna_genfile.cc's `fmt::appender dst{buf};`, the asset indexer's `fmt::format(N_("file does not exist:
// {:s}"), filepath)`, whose N_ is the literal itself, and node_geo_rename_attribute.cc's `fmt::runtime("...")` of a
// literal. Until 2026-12-08 each stayed as it was, "'fmt' is not declared" in kpp.
#include <cstdio>
#include <string>

#define N_(msgid) msgid

static void dump(fmt::appender out, int value)
{
	fmt::format_to(out, "[{}]", value);
}

int main()
{
	int failures = 0;
	const char *label = "edges";
	fmt::println("{}:", label);
	fmt::println("");
	fmt::println(stderr, "to stderr {}", 1);
	if (fmt::to_string(42) != "42") ++failures;
	if (fmt::to_string(2.5) != "2.5") ++failures;
	fmt::memory_buffer buf;
	fmt::format_to(fmt::appender(buf), "{} ns", 12);
	fmt::appender dst{buf};
	fmt::format_to(dst, ", {}", "x");
	dump(fmt::appender(buf), 3);
	if (fmt::to_string(buf) != "12 ns, x[3]") ++failures;
	if (std::string(buf.data(), buf.size()) != "12 ns, x[3]") ++failures;
	std::string path = "a.json";
	if (fmt::format(N_("file does not exist: {:s}"), path) != "file does not exist: a.json") ++failures;
	if (fmt::format(fmt::runtime("{} of {}"), 1, 2) != "1 of 2") ++failures;
	return failures;
}
