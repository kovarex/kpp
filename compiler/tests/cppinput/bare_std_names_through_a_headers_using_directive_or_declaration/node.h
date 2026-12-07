#pragma once
#include <string>
#include <vector>

using namespace std;

namespace Freestyle
{
class Node
{
public:
  explicit Node(const string& name) : name_(name) {}
  const string& name() const { return name_; }

  vector<Node*> children;

private:
  string name_;
};
}
