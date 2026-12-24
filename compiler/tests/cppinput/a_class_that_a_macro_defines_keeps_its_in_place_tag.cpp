// The tag std::in_place_type<T> stays the argument of a class whose constructor takes it, also where a macro's text defines
// the class, which no parser sees. (Found by Blender: abseil's any_invocable.h, whose macros define the class template Impl,
// `explicit Impl(absl::in_place_type_t<T>, Args&&... args)`, and whose AnyInvocable constructs it as its alias.)
#include <utility>

struct Core {
  int size;
  int value;
  template <class T, class... Args>
  explicit Core(std::in_place_type_t<T>, Args&&... args) : size(int(sizeof(T))), value((0 + ... + int(args))) {}
};

#define DEFINE_IMPLS()                                                       \
  template <class Sig>                                                       \
  class Impl : public Core {                                                 \
   public:                                                                   \
    template <class T, class... Args>                                        \
    explicit Impl(std::in_place_type_t<T>, Args&&... args)                   \
        : Core(std::in_place_type<T>, std::forward<Args>(args)...) {}        \
  }

DEFINE_IMPLS();

template <class Sig>
class Invocable : private Impl<Sig> {
  using Base = Impl<Sig>;

 public:
  template <class T, class... Args>
  explicit Invocable(std::in_place_type_t<T>, Args&&... args)
      : Base(std::in_place_type<T>, std::forward<Args>(args)...) {}
  int sum() const { return this->size * 100 + this->value; }
};

int main() {
  Invocable<int> made(std::in_place_type<short>, 3, 4);
  return made.sum() == 207 ? 0 : 1;
}
