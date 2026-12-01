// A variant named by a typedef (OpenTTD's settings_internal.h: `typedef std::variant<IntSettingDesc, BoolSettingDesc,
// ...> SettingVariant;`) is a typed union as an alias's is, and a construction in place, in braces or parentheses
// (`SettingVariant { std::in_place_type<BoolSettingDesc>, ... }`, written by table/settings.h's NSD macro), builds that
// alternative: 427 errors in converted OpenTTD, "'std::in_place_type' is not declared". In parentheses the
// alternative's type once came out as a call, `DescVariant(::DescVariant::IntDesc("last", ...))`.
#include <string>
#include <variant>

struct Desc
{
	std::string name;
	Desc(const std::string &name) : name(name) {}
};

struct IntDesc : Desc
{
	int def;
	int min;
	int max;
	IntDesc(const std::string &name, int def, int min, int max) : Desc(name), def(def), min(min), max(max) {}
};

struct BoolDesc : Desc
{
	bool def;
	BoolDesc(const std::string &name, bool def) : Desc(name), def(def) {}
};

typedef std::variant<IntDesc, BoolDesc> DescVariant;

static const Desc *GetDesc(const DescVariant &desc)
{
	return std::visit([](auto &&arg) -> const Desc * { return &arg; }, desc);
}

#define NSD(type, ...) DescVariant { std::in_place_type<type##Desc>, __VA_ARGS__ }

static const DescVariant _table[] = {
	NSD(Int, "speed", 5, 0, 10),
	NSD(Bool, "flag", true),
	DescVariant { std::in_place_type<IntDesc>, "count", 7, 1, 9 },
	DescVariant(std::in_place_index<1>, "other", false),
	DescVariant(std::in_place_type<IntDesc>, "last", 11, 0, 20),
};

int main()
{
	std::string names;
	int sum = 0;
	for (const DescVariant &desc : _table) {
		names += GetDesc(desc)->name + ",";
		if (std::holds_alternative<IntDesc>(desc)) {
			sum += std::get<IntDesc>(desc).def;
		} else if (const BoolDesc *b = std::get_if<BoolDesc>(&desc)) {
			sum += b->def ? 100 : 1000;
		}
	}
	return names == "speed,flag,count,other,last," && sum == 5 + 100 + 7 + 1000 + 11 ? 0 : 1;
}
