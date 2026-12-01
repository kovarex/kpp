// cppinput: C++'s any (<any>) is the library's Any: std::any, std::any_cast (a value, a reference, a pointer from a
// pointer), std::make_any and std::bad_any_cast. As OpenTTD's fontcache keeps a native font's handle (fontcache.h's
// `std::any os_handle;` member and `const std::any &os_handle = {}` parameters, font_win32.cpp's
// `if (auto ptr = std::any_cast<LOGFONT>(&os_handle))`).
#include <any>
#include <string>

struct LogFont {
	int height = 0;
	std::string face;
};

struct FontCacheSubSetting {
	std::string font;
	std::any os_handle; ///< Optional native OS font info.
};

static FontCacheSubSetting setting;

static void AddFallback(const std::string &name, const std::any &os_handle = {})
{
	setting.font = name;
	setting.os_handle = os_handle;
}

static int LoadFont(const std::any &os_handle)
{
	if (auto ptr = std::any_cast<LogFont>(&os_handle)) return ptr->height;
	return -1;
}

int main()
{
	int failures = 0;
	AddFallback("sans");
	if (setting.os_handle.has_value()) ++failures;
	if (LoadFont(setting.os_handle) != -1) ++failures;
	LogFont logfont;
	logfont.height = 12;
	logfont.face = "Arial";
	AddFallback("arial", logfont);
	if (!setting.os_handle.has_value()) ++failures;
	if (LoadFont(setting.os_handle) != 12) ++failures;
	if (std::any_cast<const LogFont &>(setting.os_handle).face != "Arial") ++failures;
	std::any count = std::make_any<int>(3);
	std::any_cast<int &>(count) += 1;
	if (std::any_cast<int>(count) != 4) ++failures;
	try {
		std::any_cast<std::string>(count);
		++failures;
	} catch (const std::bad_any_cast &) {
	}
	count.reset();
	if (count.has_value()) ++failures;
	return failures;
}
