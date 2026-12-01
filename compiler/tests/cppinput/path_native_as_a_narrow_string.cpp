// cppinput: a path's native() given to a narrow string parameter (std::string_view, std::string) is its string(): C++'s
// path off Windows is narrow, its native() the string string() gives, where kpp's path is wide on every target, its
// native() a WString (docs/stdlib-conformance.md), which no std::StringView takes. As OpenTTD's
// `FS2OTTD(dir_entry.path().filename().native())`, its FS2OTTD taking a std::string_view off Windows. A native() the
// program declares (Handle's) stays, and so does one given to any other parameter (Size's).
#include <filesystem>
#include <string>
#include <string_view>

static std::string Narrow(std::string_view name)
{
	return std::string{name};
}

static size_t Size(const std::filesystem::path::string_type &name)
{
	return name.size();
}

struct Handle {
	int value = 3;

	std::string native() const { return std::to_string(this->value); }
};

int main()
{
	std::filesystem::path path("dir/file.txt");
	Handle handle;
	int failures = 0;
	if (Narrow(path.filename().native()) != "file.txt") ++failures;
	if (Narrow(path.parent_path().native()) != "dir") ++failures;
	if (Narrow(handle.native()) != "3") ++failures;
	if (Size(path.native()) != 12) ++failures;
	return failures;
}
