# Views: Subrange, iotaView, transformView, reverseView, takeView, dropView, filterView, ViewInterface

A view is a range computed when it is read, from what it views (what std::views and
std::ranges::subrange convert to). It has `begin()`, `end()`, `empty()` and `size()`, so a
range-for, the algorithms and other views take it like a container. A view is cheap to copy: it
holds iterators, numbers, a function, or a pointer to the container it views. A view of a container
refers to the container, which must outlive it; a view of another view holds a copy of that view, and
so does a view of a Span or a StringView, which view elements they do not own as views do (C++'s
`std::views::all` of a span is the span): a view of the Span a call returns (`orders() |
transformView(f)`) can be kept and returned. A view of a temporary container is an error, as the view
would refer to it after the statement (C++20 moves such a container into the view, an owning_view).
A view is assigned like any object, also where its function is a lambda that captures, which has no
assignment of its own: a copy of the other view's takes its place
(library/a_view_is_assigned_whatever_its_function_holds).
A view's iterators are of the category of the iterators it is made from (an iota view's are random
access; a reverse view's bidirectional).

- `Subrange<It>(first, last)`: the iterators [first, last) as a range (std::ranges::subrange).
- `iotaView(first, last)`: the numbers first, first + 1, ... up to last, last excluded
  (std::views::iota(first, last)); last is converted to first's type. Its iterator's `*` gives the
  number as a value, not a reference.
- `transformView(range, f)`: f(x) for every element x of range, called each time an element is
  read (std::views::transform(range, f)); f a pointer to a member reads x through it, as std::invoke
  does (`ranges | transformView(&Range::label)` is each element's label, its reference). `range |
  transformView(f)` is the same. `front()` and `back()` (std's view_interface) are f of the first and
  the last element (the range not empty; back() of a bidirectional one). Its iterators' `value_type` is
  f's result without its reference and const (an algorithm that keeps an element by value keeps that).
- `reverseView(range)`: the elements of a bidirectional range from the last to the first
  (std::views::reverse(range), `range | std::views::reverse`, std::ranges::reverse_view(range)).
- `takeView(range, n)`: the first n elements, or all of a shorter range (std::views::take(range, n));
  `range | takeView(n)` is the same. Over a random access range its iterators are the range's own (an
  element can be written through them); over another its iterators count down what is left to take
  (forward iterators). n is not negative.
- `dropView(range, n)`: the elements after the first n, none of a shorter range (std::views::drop(range,
  n)); `range | dropView(n)` is the same. Its iterators are the range's own; over a range that is not
  random access, begin() walks n elements each time it is called. n is not negative.
- `filterView(range, f)`: the elements of range that f accepts, in order (std::views::filter(range,
  f)), f called as invoke calls it; `range | filterView(f)` is the same. Its iterators are forward
  iterators, with `*` and `->` of the element; it has `empty()` but no `size()` (std::ranges::distance,
  `distance(view)`, counts them).

The views are of the classes `IotaView<T>`, `TransformView<Range, F>`, `ReverseView<Range>`,
`TakeView<Range>`, `DropView<Range>` and `FilterView<Range, F>`, Range the viewed range without its
reference and const: a container, which the view refers to, or a view, which it holds. A type that C++
writes out converts to them, a ref_view of a container to the container
(`std::ranges::transform_view<std::ranges::ref_view<const Vector<T>>, F>` is `TransformView<Vector<T>,
F>`, the type of `items | transformView(f)`) (library/drop_view_skips_the_first_elements).

A program's own view derives from `ViewInterface<D>`, naming itself (std::ranges::view_interface: `class Lines :
public ViewInterface<Lines>` with `begin()` and `end()`), which gives it what std's gives, from its own begin() and
end(): `empty()` of a forward range or of one with a size() (true when its size() is 0), `if (view)` and `bool(view)`
(not empty), `size()` of a forward range whose end minus its begin is its length (that difference, signed, as C++20
has it), `front()` of a forward range, `back()` of a bidirectional one whose end is an iterator, and `view[n]` of a
random access one, each a reference into the view's elements where its iterators give one, and each also for a const
view when the const view's begin() and end() allow it; front() and back() of an empty view assert. A member the view
declares itself hides the one given (empty() then asks the view's own size()). A member that the view's iterators do
not allow is not there: a call of it is an error, and a requires-expression asking for it is false. D is a class, not
const; a view may name another class, its iterator say, as C++ allows when none of the members given is used. A class
derived from ViewInterface is a view: another view holds a copy of it, and a temporary of it may be viewed
(library/view_interface_gives_a_view_its_members).

`ViewableRange<R>` (std::ranges::viewable_range) says, as C++ does, whether a range given as R (as a
forwarding reference deduces it) can be made a view: a view that R constructs (a temporary view or a
reference to one, a Span, a StringView), a container named by a reference, or a temporary movable
container that is no InitializerList, which C++ moves into the view it makes. The library's views
take fewer: one of a temporary container is an error. A constructor's `ViewableRange auto&& range`
parameter takes a container (library/viewable_range_and_a_view_of_another_class).

`base()` of an iterator of a transformView or a filterView, and of a takeView over a range that is not
random access (std::counted_iterator's), is the viewed range's iterator at the same element; of a
reverseView's, the viewed range's iterator one past the element, as std::reverse_iterator's base().

*Differences from C++*: only these seven views and ViewInterface, and the `|` form of transformView,
takeView, dropView and filterView; a filterView's begin() and a dropView's over a range that is not
random access find their first element each time, where C++'s keep it after the first call;
ViewInterface gives no `data()` (of contiguous elements) and no C++23 `cbegin()` and `cend()`, and
its `view[n]` takes an i64; a view's end is an iterator of its begin's type (no sentinels); no
owning_view (a view of a temporary container is an error). The algorithms over a whole range,
std::ranges' algorithms, are in algorithms.md. An element of a transformView is f's result with the
reference f returns (`&territories.front()` of a view returning `Territory&` is the territory's
address).
