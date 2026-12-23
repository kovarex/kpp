/* A macro's statements on a line too long for the code style go one to a line, at the indentation of the block's other
   statements: also in code that indents by four (StyleLongLines.inl). OpenSSL's test macro ends with
   `if (fixture == NULL) return 0`: its lines went to two, and the next statement, at four, looked like the if's. */
#include <stddef.h>

struct fixture_of_a_message_check {
    const char *name;
    int expected;
};

static struct fixture_of_a_message_check storage;
static int torn_down = 0;

static struct fixture_of_a_message_check *set_up(const char *name)
{
    storage.name = name;
    return name[0] == 'c' ? &storage : NULL;
}

static void tear_down(struct fixture_of_a_message_check *fixture)
{
    fixture->name = NULL;
    torn_down++;
}

#define SETUP_TEST_FIXTURE(TYPE, set_up)     \
    struct TYPE *fixture = set_up(__func__); \
    int result = 0;                          \
                                             \
    if (fixture == NULL)                     \
    return -1

/* the first statement of a function */
static int check_of_a_message_without_protection(void)
{
    SETUP_TEST_FIXTURE(fixture_of_a_message_check, set_up);
    result = fixture->name[0] == 'c';
    tear_down(fixture);
    return result;
}

static int no_check_of_a_message_without_protection(void)
{
    SETUP_TEST_FIXTURE(fixture_of_a_message_check, set_up);
    result = fixture->name[0] == 'c';
    tear_down(fixture);
    return result;
}

#define SET_UP_AGAIN(set_up)    \
    fixture = set_up(__func__); \
    fixture->expected = 1;      \
    result = 0;                 \
                                \
    if (fixture->name == NULL)  \
    return -1

/* the first statement of a block in a block, and of a case */
static int check_of_each_message_without_protection(int count)
{
    struct fixture_of_a_message_check *fixture;
    int sum = 0, result;

    for (int i = 0; i < count; i++) {
        SET_UP_AGAIN(set_up);
        sum += fixture->expected + result;
        tear_down(fixture);
    }
    switch (count) {
    case 3:
        SET_UP_AGAIN(set_up);
        sum += fixture->expected + result;
        tear_down(fixture);
        break;
    default:
        break;
    }
    return sum;
}

int main(void)
{
    int good = check_of_a_message_without_protection() == 1;

    good += no_check_of_a_message_without_protection() == -1;
    good += check_of_each_message_without_protection(3) == 4;
    good += torn_down == 5;
    return good == 4 ? 0 : 1;
}
