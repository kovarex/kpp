/* A file that does not include defines.h: its RADIANCE_FORMAT is its namespace's constant. */
namespace shading
{
const int RADIANCE_FORMAT = 5;

int radiance()
{
  return shading::RADIANCE_FORMAT;
}
}
