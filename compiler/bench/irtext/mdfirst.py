# Moves every top-level metadata definition ahead of the module's first global, type or function, keeping
# their order: the instructions' !dbg references then name nodes already defined.
import sys
src, dst = sys.argv[1], sys.argv[2]
head, md, rest = [], [], []
seen_body = False
with open(src, 'rb') as f:
    for line in f:
        if line.startswith(b'!'):
            md.append(line)
        elif not seen_body and (line.startswith(b'source_filename') or line.startswith(b'target ') or line.startswith(b';') or line.strip() == b''):
            head.append(line)
        else:
            seen_body = True
            rest.append(line)
with open(dst, 'wb') as f:
    f.writelines(head); f.writelines(md); f.writelines(rest)
