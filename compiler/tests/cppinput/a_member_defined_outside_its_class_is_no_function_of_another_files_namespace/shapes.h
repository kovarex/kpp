#pragma once

namespace lib {
int baked();
int cached();
namespace gpu {
struct Shader {
  int kind = 3;
  Shader(int k);
  int twice() const;
};
}
}
