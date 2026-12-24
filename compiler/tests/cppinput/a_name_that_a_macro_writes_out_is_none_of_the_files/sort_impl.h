// A sort of a linked list that a file writes in place for each type it sorts, as Blender's list_sort_impl.h: the file
// defines SORT_LINK (the link's type), SORT_FUNC (the function's name) and SORT_DATA (the member compared, or none: the
// link itself). Its own names are macros, one of each for each sort: sort_words_CompareFn, ...
#define SORT_CONCAT_AUX(a, b) a##b
#define SORT_CONCAT(a, b) SORT_CONCAT_AUX(a, b)
#define SORT_PREFIX(id) SORT_CONCAT(SORT_FUNC, _##id)

#define list_node SORT_LINK
#ifdef SORT_DATA
#  define SORT_ARG(n) ((n)->SORT_DATA)
#else
#  define SORT_ARG(n) (n)
#endif

// As many links as 4 KB hold.
#define MAX_LINKS (4096 / sizeof(list_node))

#define CompareFn SORT_PREFIX(CompareFn)
#define insert_node SORT_PREFIX(insert_node)

typedef int (*CompareFn)(const void *, const void *);

inline list_node *insert_node(list_node *sorted, list_node *node, CompareFn compare)
{
  if (!sorted || compare(SORT_ARG(node), SORT_ARG(sorted)) < 0) {
    node->next = sorted;
    return node;
  }
  list_node *after = sorted;
  while (after->next && compare(SORT_ARG(node), SORT_ARG(after->next)) >= 0)
    after = after->next;
  node->next = after->next;
  after->next = node;
  return sorted;
}

static list_node *SORT_FUNC(list_node *list, CompareFn compare)
{
  list_node *sorted = nullptr;
  for (int left = int(MAX_LINKS); list && left > 0; --left) {
    list_node *next = list->next;
    sorted = insert_node(sorted, list, compare);
    list = next;
  }
  return sorted;
}

#undef list_node
#undef MAX_LINKS
#undef SORT_ARG
#undef CompareFn
#undef insert_node
#undef SORT_PREFIX
#undef SORT_CONCAT
#undef SORT_CONCAT_AUX
