namespace app
{
struct Handle *handle();
int numberOf(struct Handle *handle);
int third() { return numberOf(handle()); }
}
