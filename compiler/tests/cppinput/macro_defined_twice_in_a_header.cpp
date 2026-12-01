// An object-like macro a header defines twice (OpenTTD's table/engines.h: `#define S LandscapeType::Tropic`, `#undef
// S`, later `#define S EngineClass::Steam`) is written at each use with the definition that holds there. The converter
// knew the last one only: the first table's S and A stayed, 252 errors in converted OpenTTD ("'S' is not declared"),
// and where the last one is a value, made a constant, a use of it got the text of the one before, compiling.
#include <initializer_list>

enum class LandscapeType { Temperate, Arctic, Tropic, Toyland };
enum class EngineClass { Steam, Diesel };

struct LandscapeTypes
{
	LandscapeTypes(std::initializer_list<LandscapeType> types)
	{
		for (LandscapeType type : types) {
			++this->count;
			this->last = type;
		}
	}
	int count = 0;
	LandscapeType last = LandscapeType::Temperate;
};

struct EngineInfo
{
	int base;
	LandscapeTypes climates;
};

struct Limits
{
	static const int small = 2;
};

#include "table/engines.h"

int main()
{
	return _engine_info[0].climates.count == 1 && _engine_info[1].climates.count == 2 && _engine_info[1].climates.last == LandscapeType::Tropic &&
		_engine_classes[2] == EngineClass::Steam && _small_limit == 2 && _limit == 5 ? 0 : 1;
}
