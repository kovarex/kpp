// cppinput: two headers declare a global alias of one name for different types, and no file includes both (OpenTTD's
// linkgraph_base.h `typedef LinkGraph::BaseNode Node;` for the game's files, linkgraphjob_base.h `typedef
// LinkGraphJob::NodeAnnotation Node;` for the link graph's jobs): C++ compiles each in the files that include it, but
// kpp's top-level names are the program's, so each gets its header's name after it, in the header and in the files
// that include it, directly or through another header.
#include "graph_base.h"

int DefaultDemand();

int main()
{
	Node node;
	return node.supply == 1 && DefaultDemand() == 2 ? 0 : 1;
}
