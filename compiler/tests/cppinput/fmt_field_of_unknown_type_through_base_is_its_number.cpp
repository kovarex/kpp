// cppinput: a {fmt} field of a value whose type the converter does not know is fmtText(value) where the program has a
// formatter of every enumeration (fmt_field_of_unknown_type_is_an_enumerations_number), and a formatter of the types a
// concept takes that writes a member function's value (OpenTTD's core/format.hpp: ConvertibleThroughBase,
// `parent::format(t.base(), ctx)`) makes fmtText of such a value the fmtText of that member's value, its number, which
// the field's presentation takes as {fmt}'s does (`{:02x}`, `{:>4}`). A data member of a class template whose type is
// its parameter (`item.index` of a PoolItem<ClientID>, as OpenTTD's pool items have their index) is such a value.
// Until 2026-12-03 fmtText gave the value as it is, and std::hex of OpenTTD's ClientPoolID took no class
// (network_server.cpp's `{:02x}` of `ci->index`: "no overload of unsignedBits takes (ClientPoolID)").
#include <concepts>
#include <cstdint>
#include <string>
#include <type_traits>

template <typename T>
concept ConvertibleThroughBase = requires(T const a) {
	typename T::BaseType;
	{ a.base() } noexcept -> std::convertible_to<int64_t>;
};

template <typename TBaseType, typename TTag>
class PoolID {
public:
	using BaseType = TBaseType;

	constexpr PoolID(const TBaseType &value) : value(value) {}

	constexpr TBaseType base() const noexcept { return this->value; }
private:
	TBaseType value;
};

template <typename E, typename Char> requires std::is_enum_v<E>
struct fmt::formatter<E, Char> : fmt::formatter<typename std::underlying_type_t<E>> {
	using underlying_type = typename std::underlying_type_t<E>;
	using parent = typename fmt::formatter<underlying_type>;

	constexpr fmt::format_parse_context::iterator parse(fmt::format_parse_context &ctx) { return parent::parse(ctx); }
	fmt::format_context::iterator format(const E &e, fmt::format_context &ctx) const { return parent::format(underlying_type(e), ctx); }
};

template <ConvertibleThroughBase T, typename Char>
struct fmt::formatter<T, Char> : fmt::formatter<typename T::BaseType> {
	using underlying_type = typename T::BaseType;
	using parent = typename fmt::formatter<underlying_type>;

	constexpr fmt::format_parse_context::iterator parse(fmt::format_parse_context &ctx) { return parent::parse(ctx); }
	fmt::format_context::iterator format(const T &t, fmt::format_context &ctx) const { return parent::format(t.base(), ctx); }
};

enum class Kind : uint8_t { Rail, Road, Water };

using ClientID = PoolID<uint32_t, struct ClientIDTag>;

template <typename Tindex>
struct PoolItem {
	Tindex index;

	PoolItem(Tindex index) : index(index) {}
};

int main()
{
	PoolItem<ClientID> item(ClientID(42));
	PoolItem<Kind> kind(Kind::Water);
	PoolItem<std::string> label(std::string("depot"));
	int failures = 0;
	if (fmt::format("client {:02x}|{:x}|{:04X}", item.index, item.index, item.index) != "client 2a|2a|002A") ++failures;
	if (fmt::format("{} {:>4}|{}", item.index, item.index, kind.index) != "42   42|2") ++failures;
	if (fmt::format("{} {:>6}|", label.index, label.index) != "depot  depot|") ++failures;
	return failures;
}
