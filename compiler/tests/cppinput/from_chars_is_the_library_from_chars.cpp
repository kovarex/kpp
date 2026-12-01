// cppinput: C++'s from_chars and from_chars_result (<charconv>) are the library's fromChars and FromCharsResult: an
// integer read from a range of characters, the result's ptr where the reading stopped and its ec errc() or the error.
// As OpenTTD reads numbers: network.cpp's `auto [_, err] = std::from_chars(...)` of a uint8_t compared with
// `std::errc()`, string_consumer.hpp's `result.ec == std::errc::result_out_of_range` and `result.ptr - src.data()`,
// vehicle_cmd.cpp's `std::from_chars(..., num, 10).ec`, network.cpp's bytes in hex (base 16).
#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>

int main()
{
	int failures = 0;
	std::string_view company = "12";
	uint8_t company_value = 0;
	auto [_, err] = std::from_chars(company.data(), company.data() + company.size(), company_value);
	if (err != std::errc() || company_value != 12) ++failures;

	std::string_view big = "70000";
	uint16_t port = 5;
	std::from_chars_result result = std::from_chars(big.data(), big.data() + big.size(), port);
	if (result.ec != std::errc::result_out_of_range || port != 5 || result.ptr - big.data() != 5) ++failures;

	std::string_view hex = "fF";
	uint8_t e = 0;
	std::from_chars(hex.data(), hex.data() + hex.size(), e, 16);
	if (e != 255) ++failures;

	std::string_view name = "x";
	int num = 3;
	auto ec = std::from_chars(name.data(), name.data() + name.size(), num, 10).ec;
	if (ec != std::errc::invalid_argument || num != 3 || ec == std::errc{}) ++failures;
	return failures;
}
