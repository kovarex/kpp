inline std::string Stem(const std::string& name)
{
  return path(name).stem().string();
}
