// cppinput: `union Stream` in a declaration, where nothing of the name is visible yet, declares the type in the namespace
// it stands in ([basic.lookup.elab] 3): it is no name of what the scopes around have, another file's global type least of all.
// `union ::Stream` was written: Unreal's trace library holds an LZ4 of its own in a namespace, beside the global one, and ten
// calls with its streams were ambiguous; where nothing overloads, the size and the members were the other type's, silently.
namespace trace
{
typedef union Stream StreamT;                 // trace::Stream, declared here
typedef struct Table TableT;
struct Keeper { struct Later *next; int own; }; // trace::Later
int length(const StreamT *s);
int length(const TableT *t);
union Stream { int words[4]; int first; };
struct Table { int count; };
struct Later { int count; };
int length(const StreamT *s) { return s->first; }
int length(const TableT *t) { return t->count; }
int length(const Keeper &k) { return k.next->count + k.own; }
int sizes() { return int(sizeof(StreamT) + sizeof(TableT)); } // 16 + 4, not the 64 + 8 of the global ones
}

int other();

int main()
{
  trace::Stream s;
  s.first = 5;
  trace::Table t{6};
  trace::Later l{7};
  trace::Keeper k{&l, 8};
  if (trace::length(&s) != 5 || trace::length(&t) != 6 || trace::length(k) != 15)
    return 1;
  if (trace::sizes() != 20)
    return 2;
  return other() == 75 ? 0 : 3;
}
