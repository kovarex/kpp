#pragma once
#include <string>
namespace metric
{
struct Size { int amount; };
int width();
namespace exact { struct Weight { int amount; }; }
}
namespace imperial
{
struct Size { float amount; };
float width();
namespace exact { struct Weight { float amount; }; }
}
