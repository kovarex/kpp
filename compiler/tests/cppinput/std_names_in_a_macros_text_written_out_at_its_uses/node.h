#pragma once

#include <memory>
#include <string>
#include <vector>

namespace ccl {

using std::make_unique;
using std::string;
using std::unique_ptr;

struct NodeType {
  string name;
};

struct Node {
  virtual ~Node() = default;
  int value = 0;
};

/* Declarations written out where a class names the macro (Cycles' graph/node.h). */
#define NODE_DECLARE \
  static const NodeType *get_node_type(); \
  static unique_ptr<Node> create(const NodeType *type); \
  std::vector<string> names;

/* Definitions written out where a source file calls the macro. */
#define NODE_DEFINE(structname) \
  const NodeType *structname::get_node_type() \
  { \
    static NodeType type = {#structname}; \
    return &type; \
  } \
  unique_ptr<Node> structname::create(const NodeType *) \
  { \
    return make_unique<structname>(); \
  }

}  // namespace ccl
