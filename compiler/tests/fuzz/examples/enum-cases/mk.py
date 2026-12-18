# mk.py NAME: writes /tmp/icx/en5/NAME/stepK from the CASES below
import os, sys, shutil
CASES = {
 'dup': ({'use.kpp': 'i32 two() { return i32(Color::count); }\n'},
         ['enum class Color : u8\n{\n  Red,\n  Green,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n  Red,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n};\n'],
         'i32 main()\n{\n  std::println(two());\n  return 0;\n}\n'),
 'cvalues': ({'use.kpp': 'constexpr Color LAST = Color::values[Color::count - 1];\ni32 last() { return u8(LAST); }\n'},
         ['enum class Color : u8\n{\n  Red,\n  Green,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n  Blue,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n};\n'],
         'i32 main()\n{\n  std::println(last());\n  return 0;\n}\n'),
 'forward': ({'use.kpp': 'i32 first() { return u8(Color::Red); }\n'},
         ['enum class Color : u8\n{\n  Red = Blue,\n  Green,\n  Blue = 3,\n};\n', 'enum class Color : u8\n{\n  Red = Blue,\n  Green,\n  Blue = 5,\n};\n', 'enum class Color : u8\n{\n  Red = Blue,\n  Green,\n  Blue = 3,\n};\n'],
         'i32 main()\n{\n  std::println(first());\n  return 0;\n}\n'),
 'method': ({'use.kpp': 'i32 warm() { return Color::Red.isWarm() ? 1 : 0; }\n'},
         ['enum class Color : u8\n{\n  { Red, Green }\n\n  bool isWarm() const { return this == Red; }\n};\n',
          'enum class Color : u8\n{\n  { Red, Green, Orange }\n\n  bool isWarm() const { return this == Red || this == Orange; }\n  bool isCold() const { return this == Green; }\n};\n',
          'enum class Color : u8\n{\n  { Red, Green }\n\n  bool isWarm() const { return this == Red; }\n};\n'],
         'i32 main()\n{\n  std::println(warm());\n  return 0;\n}\n'),
 'table': ({'use.kpp': 'template<typename E>\nstruct Table\n{\n  std::Array<i32, E::count> cells;\n};\n\nTable<Color> table;\n\ni32 size() { return i32(sizeof(table)); }\n'},
         ['enum class Color : u8\n{\n  Red,\n  Green,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n  Blue,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n};\n'],
         'i32 main()\n{\n  std::println(size());\n  return 0;\n}\n'),
 'member': ({'use.kpp': 'struct Palette\n{\n  std::Array<i32, Color::count> weights;\n};\n\ni32 size() { return i32(sizeof(Palette)); }\n'},
         ['enum class Color : u8\n{\n  Red,\n  Green,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n  Blue,\n};\n', 'enum class Color : u8\n{\n  Red,\n  Green,\n};\n'],
         'i32 main()\n{\n  std::println(size());\n  return 0;\n}\n'),
 'twoenums': ({'use.kpp': 'i32 sum() { return i32(Color::count) * 10 + i32(Size::count); }\n'},
         ['enum class Color : u8\n{\n  Red,\n  Green,\n};\n\nenum class Size : u8\n{\n  Small,\n};\n\ni32 helper() { return 1; }\n',
          'enum class Color : u8\n{\n  Red,\n  Green,\n  Blue,\n};\n\nenum class Size : u8\n{\n  Small,\n  Big,\n};\n\ni32 helper() { return 2; }\n\ni32 other() { return 3; }\n',
          'enum class Color : u8\n{\n  Red,\n  Green,\n};\n\nenum class Size : u8\n{\n  Small,\n};\n\ni32 helper() { return 1; }\n'],
         'i32 main()\n{\n  std::println(sum(), " ", helper());\n  return 0;\n}\n'),
}
name = sys.argv[1]
fixed, colors, main = CASES[name]
d = f'/tmp/icx/en5/{name}'
shutil.rmtree(d, ignore_errors=True)
for k, c in enumerate(colors, 1):
    s = f'{d}/step{k}'; os.makedirs(s)
    open(f'{s}/main.kpp', 'w').write(main)
    open(f'{s}/color.kpp', 'w').write(c)
    for f, t in fixed.items():
        open(f'{s}/{f}', 'w').write(t)
print(len(colors))
