#pragma once

struct Item
{
	int key;
};

struct Tag
{
	int key;
};

bool OtherEqual(const Item &item, const Tag &tag);
