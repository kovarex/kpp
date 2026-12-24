#pragma once

namespace sculpt::brushes
{
	struct Shared;

	int doDraw();
	int doScrape();
	int sharedValue(const Shared& shared);
}
