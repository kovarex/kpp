#pragma once

namespace __tsan
{
// Loads what a report's names need, DbgHelp and the DLLs it loads at its first use. Loaded for the first report, whose
// thread has this runtime's locks, they would wait for the loader's, whose holder can be waiting in a library's TLS callback
// for a lock of the program's, and that one's holder for this runtime's.
void loadDbgHelp();
}
