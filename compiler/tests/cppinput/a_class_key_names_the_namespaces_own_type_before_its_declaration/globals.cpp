union Stream { char words[64]; long long first; };
struct Table { long long count; };
struct Later { long long count; };

int other()
{
  Stream s;
  s.first = 1;
  Table t{1};
  Later l{1};
  return int(sizeof(Stream) + sizeof(Table)) + int(s.first + t.count + l.count);
}
