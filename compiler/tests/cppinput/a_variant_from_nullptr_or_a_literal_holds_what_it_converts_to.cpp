// A std::variant initialized or assigned from a nullptr or a string literal, which is of no alternative's type: C++ converts it to the
// pointer, or to the std::string ([variant.ctor] 14), where the typed union takes only a value of an alternative's own type
// (design.md 8.5), so it is built from the tag. Found by Blender's conversion (2026-12-22): data_transfer.cc's
// `std::variant<void *, bke::GSpanAttributeWriter> data_dst = nullptr;` and IMB_colormanagement.hh's `ProcessorType cpu_processor_ =
// nullptr;`, "a nullptr_t does not convert to ProcessorType".
#include <cstdio>
#include <memory>
#include <string>
#include <variant>

struct Writer
{
	int rows = 3;
};

class Processor
{
public:
	using Held = std::variant<std::shared_ptr<const Writer>, const Writer *>;

	void drop() { held_ = nullptr; }
	void take(const Writer *w) { held_ = w; }
	size_t kind() const { return held_.index(); }
	bool empty() const { return std::holds_alternative<const Writer *>(held_) && !std::get<const Writer *>(held_); }

private:
	Held held_ = nullptr;
};

using Label = std::variant<int, std::string>;

static Label shown = "none";

int main()
{
	std::variant<void *, Writer> data = nullptr;
	printf("%d %d\n", int(data.index()), std::get<void *>(data) == nullptr);
	data = Writer{7};
	printf("%d %d\n", int(data.index()), std::get<Writer>(data).rows);
	data = nullptr;
	printf("%d\n", int(data.index()));

	Processor processor;
	const Writer writer;
	printf("%d %d ", int(processor.kind()), processor.empty());
	processor.take(&writer);
	printf("%d %d ", int(processor.kind()), processor.empty());
	processor.drop();
	printf("%d %d\n", int(processor.kind()), processor.empty());

	Label label = 5;
	label = "two" " words";
	printf("%s %s\n", std::get<std::string>(shown).c_str(), std::get<std::string>(label).c_str());
	return 0;
}
