// cppinput: {fmt}'s formatter of a program's types is their appendTo (design.md 14), as OpenTTD's core/format.hpp has
// it: a specialization whose format writes `t.base()` through its base formatter is `void appendTo(std::String &out)
// const { out << this->base(); }` after base() in each class it formats, those whose own members meet the concept its
// parameter is constrained by (Counter, with no BaseType, gets none), a class template's for all its instances when each
// instance the program names has a number there (Slot, named as Slot<Legacy>, gets none: {fmt} wrote an enumeration's
// number, kpp's text writes its name), or the one class a specialization names (Label's name()). The formatters go; the
// enumerations' one becomes fmtText, which a field of a value of unknown type calls (an enumeration's number; a value
// of ConvertibleThroughBase, its base()'s fmtText: fmt_field_of_unknown_type_through_base_is_its_number), where a
// field of an enumeration is its number (fmtKindOf).
#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>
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

struct DestinationID {
	using BaseType = uint16_t;
	BaseType value = 0;

	constexpr BaseType base() const noexcept
	{
		return this->value;
	}
};

struct Counter {
	int count = 0;

	int base() const noexcept { return this->count; }
};

template <typename T>
struct Slot {
	using BaseType = T;
	T value{};

	constexpr T base() const noexcept { return this->value; }
};

enum Legacy { Old, Fresh };

using LegacySlot = Slot<Legacy>;

struct Label {
	std::string text;

	std::string_view name() const { return this->text; }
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

template <>
struct fmt::formatter<Label> : fmt::formatter<std::string_view> {
	fmt::format_context::iterator format(const Label &label, fmt::format_context &ctx) const
	{
		return fmt::formatter<std::string_view>::format(label.name(), ctx);
	}
};

enum class Kind : uint8_t { Rail, Road };

using VehicleID = PoolID<uint32_t, struct VehicleIDTag>;

int main()
{
	VehicleID vehicle(42);
	DestinationID destination;
	destination.value = 7;
	Label label{"depot"};
	Counter counter;
	counter.count = 3;
	Kind kind = Kind::Road;
	LegacySlot slot;
	slot.value = Fresh;
	int failures = 0;
	if (fmt::format("vehicle {} to {}", vehicle, destination) != "vehicle 42 to 7") ++failures;
	if (fmt::format("{} {:>4}|", label, vehicle) != "depot   42|") ++failures;
	if (fmt::format("{} {}", kind, counter.base()) != "1 3") ++failures;
	if (slot.base() != Fresh) ++failures;
	return failures;
}
