#pragma once

namespace materialx {

class NodeParser {
 public:
  NodeParser(int value) : value_(value) {}
  virtual ~NodeParser() = default;
  virtual int compute() = 0;
  int compute_full() { return compute() + 1; }

 protected:
  int value_;
};

}  // namespace materialx

/* A node's parser: a class and the head of its function, whose body the node's file writes after a use, and the end
 * of the function, after which a function that runs it. */
#define NODE_PARSER_BEGIN \
  class NodeParserHere : public materialx::NodeParser { \
   public: \
    using materialx::NodeParser::NodeParser; \
    int compute() override; \
  }; \
\
  int NodeParserHere::compute() \
  { \
    using Item = int;

#define NODE_PARSER_END \
  } \
\
  static int node_parse(int value) \
  { \
    return NodeParserHere(value).compute_full(); \
  }
