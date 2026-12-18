#!/usr/bin/env python3
# adddump.py FILE: the KPP_DEBUG_MAP token map dump put into BodyGraft.cpp's functionsOnly (local debugging only).
import sys
p = sys.argv[1]
s = open(p, newline='').read()
anchor = '''  for (size_t k = 0; k < out.map.size(); ++k)
    if (out.map[k] != UINT32_MAX)
      reached[out.map[k]] = true;
    else if (!oldCovered[k])
'''
dump = '''  if (getenv("KPP_DEBUG_MAP"))
  {
    FILE* dbg = fopen(getenv("KPP_DEBUG_MAP"), "a");
    for (size_t k = 0; k < out.map.size(); ++k)
      fprintf(dbg, "old %zu '%.*s'%s -> %d%s\\n", k, int(oldTokens[k].length), oldText.data() + oldTokens[k].offset, oldCovered[k] ? " (covered)" : "",
              out.map[k] == UINT32_MAX ? -1 : int(out.map[k]), out.map[k] == UINT32_MAX ? "" : (" '" + std::string(out.text.data() + out.tokens[out.map[k]].offset, out.tokens[out.map[k]].length) + "'").c_str());
    for (size_t k = 0; k < out.tokens.size(); ++k)
      fprintf(dbg, "new %zu '%.*s'%s\\n", k, int(out.tokens[k].length), out.text.data() + out.tokens[k].offset, newCovered[k] ? " (covered)" : "");
    fclose(dbg);
  }
'''
assert s.count(anchor) == 1
s = s.replace(anchor, dump + anchor)
open(p, 'w', newline='').write(s)
