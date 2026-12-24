#include "brushes.h"

namespace sculpt::brushes
{
	struct LocalData
	{
		double y = 3;
	};

	enum class Mode
	{
		Scrape
	};

	static int calc(const LocalData& data, Mode)
	{
		return int(data.y);
	}

	int doScrape()
	{
		LocalData data;
		return calc(data, Mode::Scrape);
	}
}
