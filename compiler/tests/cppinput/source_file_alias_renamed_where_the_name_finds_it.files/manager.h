#pragma once

struct Entry
{
	int size = 1;
};

class Manager
{
public:
	using Map = Entry;
	using Small = unsigned char;
	using Link = int;

	int Count() const;
	int Add(const Map& other) const;
	int Wrapped() const;
	int Linked() const;

private:
	Map map;
};
