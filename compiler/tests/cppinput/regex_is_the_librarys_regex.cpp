// cppinput: C++'s regular expressions (<regex>) are the library's Regex (docs/stdlib/regex.md): std::regex and
// std::regex_error, the flags of std::regex_constants and of std::regex (std::regexConstants::icase, std::Regex::icase)
// and their types (syntax_option_type, match_flag_type, error_type), std::smatch, std::cmatch and std::csub_match,
// regex_search, regex_match and regex_replace, std::sregex_iterator and std::sregex_token_iterator. As OpenTTD reads
// its intro game's signs (intro_gui.cpp's `std::regex re(sign_language, std::regex_constants::icase)` and
// `std::regex_search(sign->name, match, re)`) and finds a text file's Markdown links (textfile_gui.cpp's
// `std::sregex_iterator matcher{ line.text.cbegin(), line.text.cend(), _markdown_link_regex}`).
#include <regex>
#include <string>
#include <string_view>
#include <vector>

static const std::regex _markdown_link_regex{"\\[(.+?)\\]\\((.+?)\\)", std::regex_constants::ECMAScript | std::regex_constants::optimize};

struct Hyperlink {
	size_t begin;
	std::string destination;
};

static std::string FixLinks(const std::string &text, std::vector<Hyperlink> &links)
{
	std::string::const_iterator last_match_end = text.cbegin();
	std::string fixed_line;
	std::sregex_iterator matcher{ text.cbegin(), text.cend(), _markdown_link_regex};
	while (matcher != std::sregex_iterator()) {
		std::smatch match = *matcher;
		fixed_line.append(std::string_view(last_match_end, match[0].first));
		links.push_back(Hyperlink{fixed_line.length(), match[2].str()});
		fixed_line.append(match[1].str());
		last_match_end = match[0].second;
		++matcher;
	}
	fixed_line.append(std::string_view(last_match_end, text.cend()));
	return fixed_line;
}

static int ParseSign(const std::string &name, int &delay)
{
	/* Regular expression matching the commands: T, spaces, integer, spaces, flags, spaces, integer */
	static const std::string sign_language = "^T\\s*([0-9]+)\\s*([-+A-Z0-9]+)\\s*([0-9]+)";
	std::regex re(sign_language, std::regex_constants::icase);
	std::smatch match;
	if (!std::regex_search(name, match, re)) return -1;
	delay = std::stoi(match[3].str()) * 1000;
	return std::stoi(match[1].str());
}

static std::regex_constants::syntax_option_type Options(bool caseless)
{
	return caseless ? std::regex::icase : std::regex::ECMAScript;
}

static bool Throws(const char *pattern, std::regex_constants::error_type code)
{
	try {
		std::regex re(pattern);
		return re.mark_count() > 100;
	} catch (const std::regex_error &e) {
		return e.code() == code;
	}
}

static bool Found(const std::string &text, const std::regex &re, std::regex_constants::match_flag_type flags = std::regex_constants::match_default)
{
	return std::regex_search(text, re, flags);
}

int main()
{
	int failures = 0;
	std::vector<Hyperlink> links;
	if (FixLinks("see [the wiki](https://wiki.openttd.org) and [docs](docs/readme.md).", links) != "see the wiki and docs.") ++failures;
	if (links.size() != 2 || links[0].begin != 4 || links[0].destination != "https://wiki.openttd.org") ++failures;
	if (links.size() != 2 || links[1].begin != 17 || links[1].destination != "docs/readme.md") ++failures;
	int delay = 0;
	if (ParseSign("t 12  -ab3 300", delay) != 12 || delay != 300000) ++failures;
	if (ParseSign("Station", delay) != -1) ++failures;
	if (!Throws("(a", std::regex_constants::error_paren) || !Throws("a{2,1}", std::regex_constants::error_badbrace)) ++failures;
	std::regex word("\\w+", Options(true));
	if (!Found("  Ab", word) || Found("  Ab", word, std::regex_constants::match_continuous)) ++failures;
	std::cmatch digits;
	if (!std::regex_match("2025", digits, std::regex("[0-9]{4}")) || digits.length(0) != 4) ++failures;
	std::csub_match year = digits[0];
	if (year.str() != "2025" || !year.matched) ++failures;
	if (std::regex_replace(std::string("a1b22"), std::regex("[0-9]+"), "<$&>") != "a<1>b<22>") ++failures;
	std::string csv = "x,y,,z";
	std::regex comma(",");
	std::vector<std::string> fields;
	for (std::sregex_token_iterator it(csv.cbegin(), csv.cend(), comma, -1), end; it != end; ++it) fields.push_back(*it);
	if (fields.size() != 4 || fields[2] != "" || fields[3] != "z") ++failures;
	return failures;
}
