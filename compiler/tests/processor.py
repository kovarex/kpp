#!/usr/bin/env python3
# The processor that --clang-flags name (`-march=x86-64-v3`, `-mavx2`; docs/build.md, "Processors"): it is the one that an
# optimized build's code is for, whoever generates it, clang for a module or the link (ThinLTO, --lto full). A function with
# instruction sets of its own (GCC's target attribute) has them beside the processor's.
# usage: python3 compiler/tests/processor.py [KPP]   (KPP: compiler/build/kpp without one)
import os
import platform
import re
import subprocess
import sys
import tempfile

SUFFIX = '.exe' if os.name == 'nt' else ''
SOURCE = """extern "C" import "intrin.h";
extern "C" i32 printf(const char* format, ...);

[[noinline]] void scale(f32* values, i32 count, f32 by)
{
  for (i32 i = 0; i < count; ++i)
    values[i] *= by;
}

[[noinline]] __attribute__((target("sse4.1"))) i32 products(__m128i a, __m128i b)
{
  return _mm_cvtsi128_si32(_mm_mullo_epi32(a, b));
}

i32 main(i32 argc, char** /*argv*/)
{
  f32 values[64];
  for (i32 i = 0; i < 64; ++i)
    values[i] = f32(i + argc);
  scale(values, 64, 0.5f);
  printf("%g %d\\n", f64(values[9]), products(_mm_set1_epi32(argc + 5), _mm_set1_epi32(argc * 7)));
  return 0;
}
"""


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp' + SUFFIX))
    if platform.machine().lower() not in ('x86_64', 'amd64'):
        print('ok   processor: nothing to look at on this machine (x86-64 processors are named)')
        return 0
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        source = os.path.join(folder, 'program.kpp')
        with open(source, 'w') as out:
            out.write(SOURCE)

        # The assembly of the two functions in an optimized build with these options.
        def code(name, *options):
            assembly = os.path.join(folder, name + '.s')
            command = [kpp, '--quiet', '--no-std', '--release', *options, '--emit-asm', assembly, '--exe', os.path.join(folder, name + SUFFIX), source]
            done = subprocess.run(command, env=dict(os.environ, TMPDIR=folder), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if done.returncode or not os.path.exists(assembly):
                failures.append('%s: exit code %d\n%s' % (' '.join(options), done.returncode, done.stdout))
                return '', ''
            with open(assembly) as file:
                text = file.read()
            found = [re.search(r'^"?%s[^\n]*?:.*?^\s+ret' % function, text, re.M | re.S) for function in ('scale', 'products')]
            return [f.group() if f else '' for f in found]

        for build in (['--modules', '4'], ['--modules', '4', '--lto', 'full'], ['--modules', '1']):
            for flags in (None, '-march=x86-64-v3', '-mavx2', '-mllvm -enable-misched=false'):
                named = flags is not None and '-mllvm' not in flags
                options = build + (['--clang-flags', flags] if flags else [])
                scale, products = code('program%d' % len(os.listdir(folder)), *options)
                what = '%s: ' % ' '.join(options)
                if ('%ymm' in scale or 'ymmword' in scale) != named:
                    failures.append(what + ('no AVX in' if named else 'AVX, which nothing asks for, in') + ' the loop\n' + scale)
                if ('vpmulld' in products) != named or 'pmulld' not in products:
                    failures.append(what + 'the function with SSE4.1 of its own is not compiled for ' + ('both' if named else 'it') + '\n' + products)
    for failure in failures:
        print('FAIL processor: ' + failure)
    if not failures:
        print('ok   processor: the one that --clang-flags name, in ThinLTO, in full LTO and in a build of one module')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
