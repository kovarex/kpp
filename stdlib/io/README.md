# io

Streams over files, strings and the console, and their formatting: docs/stdlib/streams.md.

- Ios.kpp: the state and formatting every stream has (std::ios_base); OpenMode, SeekDir, StreamPos.
- OutStream.kpp, InStream.kpp, IoStream.kpp: writing and reading, as std::ostream's and std::istream's inserters and
  extractors in the C locale (libstdc++'s rules).
- Manipulators.kpp: `<ios>`'s and `<iomanip>`'s (hex, fixed and scientific are core/TextPieces.kpp's objects).
- FileStreams.kpp, StringStreams.kpp, StandardStreams.kpp: the streams over C's stdio files, a String, and stdin,
  stdout and stderr.
- StreamMisc.kpp: StreamSize and IstreambufIterator.
