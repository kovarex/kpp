// A variant in a function's body that has an alternative of main.cpp's Entry::value, Pointer (Blender's
// interface_handlers.cc's `std::variant<bool, int, float, std::string, PointerRNA>` beside BKE_context.hh's
// bContextStoreEntry::value): its union is the type of nothing that main.cpp reads, so it leaves main.cpp's
// std::get<Pointer> on an `auto` iterator's member, whose variant the converter cannot tell, to the member's union.
#include <variant>

#include "pointer.h"

int setting_id(bool use_pointer)
{
  std::variant<bool, Pointer> setting = use_pointer;
  if (use_pointer) {
    setting = Pointer{11};
  }
  return std::holds_alternative<Pointer>(setting) ? std::get<Pointer>(setting).id : -1;
}
