#!/usr/bin/env python3
"""tools/ports/convert.py's passes over a conversion of this thread (work/conv/NAME-final), as convert.py runs them
over a port's: each literal 0 that is a pointer written nullptr (fix-null.py), each name the unused checks report kept
with [[maybe_unused]] (tools/unused/fix.py), then the debug and release checks, for Linux. convert.py cannot take
OpenSSL's generated files yet, so its conversion step is conv-check.sh's.

    passes.py NAME [KPP]

Writes work/passes-NAME/src (the library after the passes) and the passes' logs beside it.
"""
import importlib.util
import os
import shutil
import sys

W = '/home/kovarex/threads/openssl/work'
name = sys.argv[1]
kpp = sys.argv[2] if len(sys.argv) > 2 else '/home/kovarex/threads/openssl/kpp/compiler/build/kpp'
spec = importlib.util.spec_from_file_location('convert', '/home/kovarex/threads/openssl/kpp/tools/ports/convert.py')
convert = importlib.util.module_from_spec(spec)
spec.loader.exec_module(convert)


class Port:
    name = 'openssl'


work = os.path.join(W, 'passes-' + name)
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
src = os.path.join(work, 'src')
shutil.copytree(os.path.join(W, 'conv', name + '-final', 'libraries', 'openssl'), src)
try:
    report = convert.passes(kpp, Port(), [], work, src, [convert.Target('linux')])
    print('passes: %s; %s' % (report[0], report[1]))
except convert.Failure as e:
    print('error: %s' % e)
    sys.exit(1)
