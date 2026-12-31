#!/usr/bin/env python3
# An unoptimized program linked in place on Linux (--incremental-link; docs/compile-speed.md, "The link"): a compile server's
# builds of a small program, each after an edit. KPP_CHECK_LINK=1 has kpp compare each link in place with a full one of the
# same objects, and the program prints what its text says:
# - after the first build's link, edits of every kind are linked in place, the first one of a file too: a function's body, more
#   of it than its place holds, functions, instances, classes and globals that come and go, literals, exceptions;
# - so is the first edit of a file with more code or more virtual functions than most, of one with a function that LLVM compiles (its
#   vectors) and of the others in its module, and of one that has templates alone;
# - what takes a full link gets one: a function of a library that the executable did not use yet, more code than there is room
#   for, an executable that runs or that has another name (a hard link), which both stay as they are;
# - another server goes on from the last one's executable;
# - an object of more sections than ELF's header can count is linked as any other.
# usage: python3 compiler/tests/link_in_place.py [KPP]   (an x86-64 Linux host; KPP: compiler/build/kpp without one)
import os
import subprocess
import sys
import tempfile

MAIN = """i32 main()
{
  std::println(number(10));
  std::println(shapes());
  return 0;
}
"""
NUMBER = """i32 number(i32 x)
{
  i32 r = x;
  return r + 1;
}
"""
SHAPES = """class Shape
{
public:
  virtual ~Shape() {}
  virtual i32 area() const = 0;
};

class Square : public Shape
{
public:
  Square(i32 side) : side(side) {}
  i32 area() const override { return this.side * this.side; }

private:
  i32 side;
};

template<typename T>
i32 areaOf(const T& shape) { return shape.area(); }

i32 shapes()
{
  Square square(3);
  const Shape& shape = square;
  return shape.area() + areaOf(square);
}
"""
WAITING = """i32 main()
{
  std::println(number(10));
  std::cout.flush();
  std::String line;
  std::getline(std::cin, line);
  std::println(number(10));
  return 0;
}
"""
STEPS = """using Step = i32 (*)(i32);

private i32 one(i32 x) { return x + 1; }

private i32 two(i32 x) { return x + 2; }

const Step steps[] = {one, two};
"""
LARGE = ''.join('i32 large%d(i32 y)\n{\n%s  return y + %d;\n}\n\n' % (n, '  y = (y * 3 + 1) % 7 + y / 9;\n' * 40, n) for n in range(60))
CLASSES = """class Animal
{
public:
  virtual ~Animal() {}
%s};

%si32 legs()
{
  Animal39 animal;
  const Animal& any = animal;
  return any.count3();
}
""" % (''.join('  virtual i32 count%d() const { return %d; }\n' % (n, n) for n in range(10)),
       ''.join('class Animal%d : public Animal\n{\npublic:\n  i32 count3() const override { return %d; }\n};\n\n' % (n, n) for n in range(40)))
VECTORS = """extern "C" import "intrin.h";

i32 widened(i32 x)
{
  __m128i sum = _mm_add_epi32(_mm_set1_epi32(x), _mm_set1_epi32(5));
  return _mm_cvtsi128_si32(sum);
}

i32 narrowed(i32 x) { return x - 5; }
"""
BOXES = """template<typename T>
struct Box
{
  T value{};

  T twice() const { return this.value * 2; }
};
"""


def main():
    kpp = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'build', 'kpp'))
    failures = []
    links = {True: 0, False: 0}
    with tempfile.TemporaryDirectory() as folder:
        source, temporary, app = os.path.join(folder, 'src'), os.path.join(folder, 'tmp'), os.path.join(folder, 'app')
        os.makedirs(source)
        os.makedirs(temporary)
        environment = dict(os.environ, TMPDIR=temporary, KPP_CHECK_LINK='1')
        texts = {'main.kpp': MAIN, 'number.kpp': NUMBER, 'shapes.kpp': SHAPES}

        def stop():
            subprocess.run([kpp, '--stop-all-servers'], cwd=folder, env=environment, stdin=subprocess.DEVNULL, capture_output=True)

        # Builds the program after an edit: each `old` in a file is `new` now. inPlace: how it must be linked (None: either way); prints:
        # what the program says then.
        def build(what, prints, inPlace, *edits):
            for name, old, new in edits:
                if texts[name].count(old) != 1:
                    raise SystemExit('%s: %r is not once in %s' % (what, old, name))
                texts[name] = texts[name].replace(old, new)
            for name, text in texts.items():
                path = os.path.join(source, name)
                if not os.path.exists(path) or open(path).read() != text:
                    with open(path, 'w') as out:
                        out.write(text)
            before = os.stat(app).st_ino if os.path.exists(app) else 0
            built = subprocess.run([kpp, '--server', '--incremental-link', '--debug-info', '--modules', '4', '--exe', './app', 'src'], cwd=folder,
                                   env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if built.returncode:
                failures.append('%s: exit code %d\n%s' % (what, built.returncode, built.stdout))
            same = os.path.exists(app) and os.stat(app).st_ino == before # (a full link writes another file)
            links[same] += 1
            if inPlace is not None and same != inPlace:
                failures.append('%s: linked %s\n%s' % (what, 'in place' if same else 'in full', notes()))
            said = subprocess.run([app], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout.split('\n')[:-1]
            if said != prints:
                failures.append('%s: the program prints %s, not %s' % (what, said, prints))

        def notes():
            lines = []
            for directory, _, files in os.walk(temporary):
                for file in files:
                    if file.endswith('.log'):
                        lines += [line for line in open(os.path.join(directory, file), errors='replace') if 'linked in' in line or 'new places' in line]
            return ''.join(lines[-4:])

        try:
            build('the first build', ['11', '18'], False)
            build("a function's body", ['12', '18'], True, ('number.kpp', 'r + 1', 'r + 2'))
            build('its body again', ['13', '18'], True, ('number.kpp', 'r + 2', 'r + 3'))
            build('more than its place holds', ['58', '18'], True,
                  ('number.kpp', '  return r + 3;', ''.join('  if (r > %d)\n    r += %d;\n' % (n, n) for n in range(1, 10)) + '  return r + 3;'))
            build('and more of it', ['448', '18'], True,
                  ('number.kpp', '  return r + 3;', ''.join('  if (r > %d)\n    r += %d;\n' % (n, n) for n in range(10, 30)) + '  return r + 3;'))
            build('the first text again', ['11', '18'], True, ('number.kpp', texts['number.kpp'], NUMBER))
            build('a new function', ['32', '18'], True, ('number.kpp', '  return r + 1;', '  return more(r) + 2;'), ('number.kpp', 'i32 number(', 'i32 more(i32 y) { return y * 3; }\n\ni32 number('))
            build('called in another file', ['32', '36'], True, ('shapes.kpp', 'areaOf(square);', 'more(areaOf(square));'))
            build('with another parameter', ['33', '37'], True, ('number.kpp', 'more(i32 y) { return y * 3', 'more(i32 y, i32 z) { return y * 3 + z'), ('number.kpp', 'more(r)', 'more(r, 1)'),
                  ('shapes.kpp', 'more(areaOf(square))', 'more(areaOf(square), 1)'))
            build('and gone', ['11', '18'], True, ('number.kpp', texts['number.kpp'], NUMBER), ('shapes.kpp', 'more(areaOf(square), 1)', 'areaOf(square)'))
            build('a literal', ['r is 10', '11', '18'], True, ('number.kpp', '  return r + 1;', '  std::println("r is ", r);\n  return r + 1;'))
            build("the literal's text", ['the value of r is 10', '11', '18'], True, ('number.kpp', 'r is ', 'the value of r is '))
            build('and lines above it', ['the value of r is 10', '11', '18'], True, ('number.kpp', 'i32 number', '\n\ni32 number'))
            build('an instance', ['11', '18'], True, ('number.kpp', texts['number.kpp'], NUMBER.replace('return r + 1', 'std::Vector<u16> words;\n  words.push_back(1);\n  return r + words[0]')))
            build("a class's virtual function", ['11', '20'], True, ('shapes.kpp', 'this.side * this.side', 'this.side * this.side + 1'))
            build('another class', ['11', '27'], True, ('shapes.kpp', '  Square square(3);', '  Square square(3);\n  Double both(square);'),
                  ('shapes.kpp', 'shape.area() + areaOf(square)', 'shape.area() + areaOf(both) - 3'), ('shapes.kpp', 'template<typename T>', """class Double : public Shape
{
public:
  Double(const Shape& shape) : shape(shape) {}
  i32 area() const override { return this.shape.area() * 2; }

private:
  const Shape& shape;
};

template<typename T>"""))
            build('its data member', ['11', '29'], True, ('shapes.kpp', 'this.shape.area() * 2', 'this.shape.area() * 2 + this.more'), ('shapes.kpp', '  const Shape& shape;\n};', '  const Shape& shape;\n  i32 more = 2;\n};'))
            build('gone again', ['11', '18'], True, ('shapes.kpp', texts['shapes.kpp'], SHAPES))
            build('an exception', ['8', '18'], True, ('number.kpp', texts['number.kpp'], NUMBER.replace('  return r + 1;', """  try
  {
    if (r == 10)
      throw r;
  }
  catch (i32 e)
  {
    r = e - 3;
  }
  return r + 1;""")))
            build('one more function that throws', ['8', '14'], True, ('shapes.kpp', '  return shape.area() + areaOf(square);', '  return thrower(shape.area()) + 5;'), ('shapes.kpp', 'i32 shapes()', """i32 thrower(i32 area)
{
  try
  {
    throw std::Exception();
  }
  catch (const std::Exception&)
  {
    return area;
  }
}

i32 shapes()"""))
            build('no exceptions', ['11', '18'], True, ('number.kpp', texts['number.kpp'], NUMBER), ('shapes.kpp', texts['shapes.kpp'], SHAPES))
            build('a global', ['14', '18'], True, ('number.kpp', texts['number.kpp'], 'private i32 counter = 3;\n\n' + NUMBER.replace('r + 1', 'r + ++counter')))
            build('its value', ['15', '18'], True, ('number.kpp', 'counter = 3', 'counter = 4'))
            build('a table', ['32', '18'], True, ('number.kpp', texts['number.kpp'], 'private const char* const names[] = {"one", "eleven"};\n\n' + NUMBER.replace('r + 1', 'r * 2 + i32(std::strlen(names[1])) * 2')))

            # Another process that has the executable: one that runs it, and one that has it under another name.
            build('a program that waits', ['11', '11'], None, ('main.kpp', MAIN, WAITING), ('number.kpp', texts['number.kpp'], NUMBER))
            running = subprocess.Popen([app], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            first = running.stdout.readline()
            build('while it runs', ['12', '12'], False, ('number.kpp', 'r + 1', 'r + 2'))
            said = [first.strip(), *running.communicate('x', timeout=60)[0].split()]
            if said != ['11', '11']:
                failures.append('the program that ran while it was built prints %s' % said)
            other = os.path.join(folder, 'other')
            os.link(app, other)
            build('with another name', ['13', '13'], False, ('number.kpp', 'r + 2', 'r + 3'))
            said = subprocess.run([other], stdin=subprocess.DEVNULL, capture_output=True, text=True).stdout.split()
            if said != ['12', '12']:
                failures.append('the executable under its other name prints %s' % said)
            build('without them', ['14', '14'], True, ('number.kpp', 'r + 3', 'r + 4'))

            build("a library's function", ['11', '11'], False, ('number.kpp', 'r + 4', 'r + 1 + i32(std::erf(f64(x - 10)))'))
            build('after it', ['12', '12'], True, ('number.kpp', 'r + 1 +', 'r + 2 +'))
            build('no call of it', ['12', '12'], True, ('number.kpp', ' + i32(std::erf(f64(x - 10)))', '')) # (the executable still has its entry)
            build('called again', ['13', '13'], True, ('number.kpp', 'r + 2', 'r + 3 + i32(std::erf(f64(x - 10)))'))
            many = ''.join('i32 many%d(i32 y)\n{\n%s  return y;\n}\n\n' % (n, '  y = y * 3 + y / 7;\n' * 400) for n in range(20))
            build('more code than there is room for', ['13', '13'], None, ('number.kpp', texts['number.kpp'], many + NUMBER.replace('r + 1', 'r + 3 + 0 * (' + ' + '.join('many%d(1)' % n for n in range(20)) + ')')))
            build('and an edit of that', ['14', '14'], True, ('number.kpp', 'r + 3 ', 'r + 4 '))
            build('gone again', ['11', '11'], None, ('number.kpp', texts['number.kpp'], NUMBER))
            build('an edit before the server stops', ['12', '12'], None, ('number.kpp', 'r + 1', 'r + 2'))
            stop()
            build('another server', ['12', '12'], None)
            build('its first edit', ['13', '13'], True, ('number.kpp', 'r + 2', 'r + 3'))

            texts.update({'large.kpp': LARGE, 'classes.kpp': CLASSES, 'vectors.kpp': VECTORS, 'boxes.kpp': BOXES})
            large = 1
            for _ in range(40):
                large = (large * 3 + 1) % 7 + large // 9
            calls = ''.join('  std::println(%s);\n' % call for call in ('large0(1)', 'legs()', 'widened(4)', 'Box<i32>{4}.twice()', 'narrowed(19)'))
            build('four more files', ['13', str(large), '39', '9', '8', '14', '13'], False, ('main.kpp', '  std::cout.flush();', calls + '  std::cout.flush();'))
            build('the first edit of a large file', ['13', str(large + 100), '39', '9', '8', '14', '13'], True,
                  ('large.kpp', 'return y + 0;', 'return y + 100;'))
            large += 100
            build('of one with many virtual functions', ['13', str(large), '40', '9', '8', '14', '13'], True, ('classes.kpp', 'return 39;', 'return 40;'))
            build('of one with templates alone', ['13', str(large), '40', '9', '12', '14', '13'], True, ('boxes.kpp', 'this.value * 2', 'this.value * 3'))
            build("of one with a function that is LLVM's", ['13', str(large), '40', '10', '12', '14', '13'], True,
                  ('vectors.kpp', '_mm_set1_epi32(5)', '_mm_set1_epi32(6)'))
            build('another function of it', ['13', str(large), '40', '10', '12', '15', '13'], True, ('vectors.kpp', 'x - 5', 'x - 4'))
            widened = VECTORS[VECTORS.index('  __m128i'):VECTORS.index('}')].replace('(5)', '(6)')
            # (two statements: one alone is inlined in main, whose object has no room for the bytes that adds where main fills its place)
            scalar = '  i32 sum = x + 7;\n  return sum;\n'
            build("no function of LLVM's", ['13', str(large), '40', '11', '12', '15', '13'], True, ('vectors.kpp', widened, scalar))
            build('one again', ['13', str(large), '40', '12', '12', '15', '13'], True, ('vectors.kpp', scalar, widened.replace('(6)', '(8)')))

            # An object of more than 65,279 sections, which ELF counts elsewhere: its private functions, whose addresses a table in another
            # object has, are named as that one names them.
            texts['steps.kpp'] = STEPS
            texts['many.kpp'] = ''.join('i32 many%d(i32 y) { return y + %d; }\n' % (n, n) for n in range(35000))
            build('an object of many sections', ['14', str(large), '40', '12', '12', '15', '14'], False, ('number.kpp', 'r + 3', 'steps[1](r) + 2'))
        finally:
            stop()
    for failure in failures:
        print('FAIL ' + failure)
    if not failures:
        print('link in place: %d builds print what they should, %d of them linked in place as a full link does, %d in full' % (sum(links.values()), links[True], links[False]))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
