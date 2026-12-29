// cppinput: macros that open and close namespaces, whose braces stand partly in their texts and partly after their
// uses, several times in a file (toml++'s TOML_NAMESPACE_START { ... } TOML_NAMESPACE_END;): the parse reads the file
// only where all of them are written out (until 2026-12-29 one at a time, "expected '}' to close namespace").
#include "names.h"

LIB_NAMESPACE_START
{
	struct Table { int rows = 4; };
}
LIB_NAMESPACE_END;

LIB_IMPL_NAMESPACE_START
{
	int rowsOf(const Table& table) { return table.rows; }
}
LIB_IMPL_NAMESPACE_END;

LIB_NAMESPACE_START
{
	int doubled(const Table& table) { return shown(impl::rowsOf(table)); }
}
LIB_NAMESPACE_END;

int main() { return lib::doubled(lib::Table{}) == 9 && lib::v3::shown(1) == 3 ? 0 : 1; }
