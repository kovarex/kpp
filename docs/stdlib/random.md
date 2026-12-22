# Random numbers

An **engine** is a source of random whole numbers: `engine()` is the next one, from `engine.min()` to `engine.max()`,
each equally likely. Any class with those three members is one, to every distribution and to `shuffle` and `sample`
([Algorithms](algorithms.md)). A **distribution** makes numbers of another kind from an engine's:
`distribution(engine)`.

Engines:
- `Mt19937`, `Mt19937_64` (std::mt19937, std::mt19937_64): the Mersenne twister with 32 and 64 bits a call, u32 and u64.
  A seed gives the same numbers on every target, and the ones C++'s engine gives. `Mt19937(seed)` takes any integer, of
  which the low 32 (64) bits count; without a seed it is 5489. Both are `MersenneTwisterEngine<...>`
  (std::mersenne_twister_engine) with their parameters. One is 2.5 KB.
- `DefaultRandomEngine` (std::default_random_engine): xoshiro256**, 64 bits a call, u64; small (32 bytes) and fast. A
  seed gives the same numbers on every target. They are not the ones of C++'s, which differ from library to library.
- `RandomDevice` (std::random_device): 64 bits a call, u64, different in every run: what an engine is seeded with.

Members of an engine: `seed(value)` starts it again as a new one of that seed, `discard(n)` goes n numbers on (Mt19937
without making them one by one). A copy goes on as the engine it copies. `==` of two Mt19937 says whether they go on
alike.

Distributions, each a small object that holds its parameters:
- `UniformIntDistribution<T>(a, b)` (std::uniform_int_distribution): every whole number from a to b, both included,
  equally likely; b is T's greatest value where it is left out, a is 0. The numbers of a seed are the same on every
  target, not C++'s, which differ from library to library.
- `UniformRealDistribution<T>(a, b)` (std::uniform_real_distribution): a number of [a, b), 0 and 1 by default. It is
  never b, also where the rounding would give it (C++'s libraries return b there).
- `NormalDistribution<T>(mean, deviation)` (std::normal_distribution): the normal distribution, 0 and 1 by default.
  It makes two numbers at once and keeps the second for the next call; `reset()` drops it.
- `BernoulliDistribution(p)` (std::bernoulli_distribution): true with the probability p, 0.5 by default.

T is i32 (UniformIntDistribution) or f64 by default. Each has `min()`, `max()` and `reset()`, and its parameters by
their C++ names: `a()`, `b()`, `mean()`, `stddev()`, `p()`.

`generateCanonical<T, bits>(engine)` (std::generate_canonical): a number of [0, 1) of at least that many random bits, at
most the ones T holds. It takes as many of the engine's numbers as those bits need, g0, g1, ..., and is
(g0 + g1 * R + ...) / R^count, where R is the count of numbers the engine has. With Mt19937, the last three
distributions give the numbers that C++ programs built with GCC's library print.

The rest of C++'s `<random>` (other engines, the engine adaptors, seed_seq, the other distributions) is not there: a use
is an error that names it.
