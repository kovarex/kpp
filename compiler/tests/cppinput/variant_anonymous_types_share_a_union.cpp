// Anonymous std::variant types, written where a type is and not as an alias or a member of their own (OpenTTD's
// `void GfxFillRect(..., const std::variant<PixelColour, PaletteID> &colour)`, `std::variant<TileIndex, VehicleID>
// focus`, `std::array<std::variant<CargoLabel, MixedCargoType>, N> accepts_cargo_label`): one union for each list of
// alternatives (of the types they name), named after them and declared once, in the global namespace at the end of
// the file of the first use; a member declared as a variant of the same alternatives has that union too
// (engine_type.h's cargo_label, given to `GetActiveCargoLabel(const std::variant<CargoLabel, MixedCargoType>
// &label)`): 13 errors in converted OpenTTD, "'std::Variant' is not declared".
#include <array>
#include <variant>

struct Square { int side; };
struct Circle { int radius; };

struct Shape {
	std::variant<Square, Circle> outline;
};

static int Area(const std::variant<Square, Circle> &shape)
{
	if (std::holds_alternative<Circle>(shape)) return 3 * std::get<Circle>(shape).radius * std::get<Circle>(shape).radius;
	return std::get<Square>(shape).side * std::get<Square>(shape).side;
}

struct Drawing {
	std::array<std::variant<Square, Circle>, 2> parts;
	std::variant<int, Circle> marker;
};

static int Marker(std::variant<int, Circle> marker)
{
	if (const Circle *c = std::get_if<Circle>(&marker)) return c->radius;
	return std::get<int>(marker);
}

/* A header's table of them, visited through a range-for's `auto` variable over a row (cargotype.cpp's
 * `for (const auto &cl : _default_climate_cargo[to_underlying(l)])` of table/cargo_const.h's table and
 * `std::visit(visitor{}, cl)`). */
#include "markers.h"

static int MarkerRow(int row)
{
	int sum = 0;
	for (const auto &value : _markers[row]) {
		struct visitor {
			int operator()(const int &number) { return number; }
			int operator()(const Circle &circle) { return 10 * circle.radius; }
		};
		sum += std::visit(visitor{}, value);
	}
	return sum;
}

int main()
{
	Shape shape{Circle{2}};
	Drawing drawing{{Square{3}, Circle{1}}, 7};
	int total = Area(shape.outline) + Area(drawing.parts[0]) + Area(drawing.parts[1]) + Marker(drawing.marker) + Marker(Circle{5});
	total += MarkerRow(0) + MarkerRow(1);
	return total == 12 + 9 + 3 + 7 + 5 + 21 + 34 ? 0 : 1;
}
