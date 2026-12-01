// std::monostate, the alternative of a variant that holds no value (OpenTTD's StringParameterData, NewsReference,
// ResolverResult and ClickedAtResult: `std::variant<std::monostate, uint64_t, std::string>`), is the library's
// Monostate: a value of it (`std::monostate{}`, an empty parameter of GetString), the alternative holds_alternative
// asks for and a visitor's operator() takes: 60 errors in converted OpenTTD, "'monostate' is not declared".
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

using ParameterData = std::variant<std::monostate, uint64_t, std::string>;

struct Describe
{
	std::string operator()(const std::monostate &) { return "none"; }
	std::string operator()(uint64_t value) { return value == 5 ? "5" : "?"; }
	std::string operator()(const std::string &text) { return text; }
};

static int CountEmpty(const std::vector<ParameterData> &params)
{
	int count = 0;
	for (const ParameterData &p : params) {
		if (std::holds_alternative<std::monostate>(p)) ++count;
	}
	return count;
}

int main()
{
	std::vector<ParameterData> params;
	params.emplace_back(std::monostate{});
	params.emplace_back(uint64_t{5});
	params.emplace_back(std::string("five"));
	ParameterData empty;
	params.push_back(empty);
	std::string out;
	for (const ParameterData &p : params) out += std::visit(Describe{}, p) + ",";
	bool same = std::monostate{} == std::monostate{} && !(std::monostate{} < std::monostate{});
	return out == "none,5,five,none," && CountEmpty(params) == 2 && same ? 0 : 1;
}
