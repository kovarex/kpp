#pragma once
namespace Engine
{
namespace Geometry
{
struct Config
{
  int size = 0;
  float distance = 1;
  bool operator==(const Config& other) const;
  bool operator!=(const Config&) const;
};
}

struct Attribute
{
  int id = 0;
  bool operator==(const Attribute& other) const;
  bool operator!=(const Attribute& other) const;
};

// (compared with another class alone)
struct Handle
{
  int id = 0;
  bool operator==(const Attribute& other) const;
  bool operator!=(const Attribute& other) const;
};

struct Numbers
{
  int values[3] = {1, 2, 3};
  struct Iterator
  {
    const int* at;
    int operator*() const { return *at; }
    Iterator& operator++();
    bool operator!=(const Iterator& other) const;
  };
  Iterator begin() const { return {values}; }
  Iterator end() const { return {values + 3}; }
};

struct Countdown
{
  struct End {};
  struct Iterator
  {
    int left;
    int operator*() const { return left; }
    Iterator& operator++();
    bool operator!=(End) const;
  };
  int from = 4;
  Iterator begin() const { return {from}; }
  End end() const { return {}; }
};

class Key
{
public:
  explicit Key(int hash) : hash(hash) {}
  friend bool operator==(const Key& a, const Key& b);
  friend bool operator!=(const Key& a, const Key& b);

private:
  int hash;
};

// (declared both and neither ever defined: no program that builds compares two)
struct NeverCompared
{
  int name = 3;
  bool operator==(const NeverCompared& other) const;
  bool operator!=(const NeverCompared& other) const;
};
}
