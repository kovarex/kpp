#include "paths.h"

std::string Up(const std::string& name)
{
  return path(name).parent_path().string();
}
