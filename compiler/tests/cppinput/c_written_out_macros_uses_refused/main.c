int later(void);
const char *quoted(void);
int self(void);

int main(void)
{
    return later() == 3 && quoted()[0] == 'N' && self() == 4 ? 0 : 1;
}
