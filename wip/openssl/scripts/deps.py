"""The files the library objects read: from each object's .d file (make's dependency list).
Prints counts; writes SRC-relative paths of the source tree's files and BUILD-relative paths of generated files."""
import json, os, sys, re
objs = json.load(open(sys.argv[1]))
build, src = os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
out = sys.argv[4]
upstream, generated = set(), set()
for o, info in objs.items():
    d = os.path.join(build, o[:-2] + '.d')
    text = open(d).read().replace('\\\n', ' ')
    deps = text.split(':', 1)[1].split()
    for p in deps:
        full = os.path.normpath(os.path.join(build, p))
        if full.startswith(src + os.sep):
            upstream.add(os.path.relpath(full, src))
        elif full.startswith(build + os.sep):
            generated.add(os.path.relpath(full, build))
        # else: system headers
with open(out + '.upstream', 'w') as f:
    f.write('\n'.join(sorted(upstream)) + '\n')
with open(out + '.generated', 'w') as f:
    f.write('\n'.join(sorted(generated)) + '\n')
print(len(upstream), 'upstream files', len(generated), 'generated files')
