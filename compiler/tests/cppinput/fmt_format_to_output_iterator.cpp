// {fmt}'s format_to into an output iterator is formatTo(iterator, pieces) (design.md 14), the iterator as it is:
// OpenTTD's gamelog, whose `virtual void FormatTo(std::back_insert_iterator<std::string> &output_iterator, ...)`
// overrides write `fmt::format_to(output_iterator, "GRF ID {}", ...)`, its StringBuilder's `fmt::format_to(builder.
// back_inserter(), ...)`, and a macro's. 58 errors in converted OpenTTD, "'fmt' is not declared", and 41 for the
// iterator's type, "'back_insert_iterator' is not declared".
#include <iterator>
#include <string>

struct Change
{
	virtual ~Change() = default;
	virtual void FormatTo(std::back_insert_iterator<std::string> &output_iterator, int index) const = 0;
};

struct ModeChange : Change
{
	int mode = 2;
	void FormatTo(std::back_insert_iterator<std::string> &output_iterator, int index) const override
	{
		fmt::format_to(output_iterator, "#{}: mode {:02}", index, this->mode);
	}
};

struct Builder
{
	std::string *dest;
	using back_insert_iterator = std::back_insert_iterator<std::string>;
	back_insert_iterator back_inserter() { return back_insert_iterator(*this->dest); }
};

#define LOG_TO(it, format, ...) fmt::format_to(it, format __VA_OPT__(,) __VA_ARGS__)

int main()
{
	std::string message = "log:";
	auto output_iterator = std::back_inserter(message);
	ModeChange change;
	change.FormatTo(output_iterator, 1);
	std::back_insert_iterator<std::string> again = std::back_inserter(message);
	again = fmt::format_to(again, ";{:x}", 255);
	*again++ = '!';
	std::string built;
	Builder builder{&built};
	fmt::format_to(builder.back_inserter(), "{} and {}", "a", 'b');
	LOG_TO(builder.back_inserter(), " [{}]", 7);
	return message == "log:#1: mode 02;ff!" && built == "a and b [7]" ? 0 : 1;
}
