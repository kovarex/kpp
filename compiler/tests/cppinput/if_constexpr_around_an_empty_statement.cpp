// cppinput: an `if constexpr` whose block holds only an empty statement (Unreal's Queue.h, `if constexpr (Mode !=
// EQueueMode::SingleThreaded) { TSAN_AFTER(&Tail->NextNode); }` with TSAN_AFTER expanded to nothing) keeps its braces,
// the `;` gone as an if's is: unbraced, its body `;` would be the error "an `if` whose body is an empty statement"
template <int Mode>
int pop(int* tail)
{
    if constexpr (Mode != 0)
    {
        ;
    }
    if (*tail > 100)
    {
        ;
    }
    return *tail;
}

int main()
{
    int value = 3;
    return pop<1>(&value) + pop<0>(&value) == 6 ? 0 : 1;
}
