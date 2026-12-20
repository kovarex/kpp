# io

File streams, string streams and console output: InFileStream, OutFileStream, StringStream, cerr.

There is no text mode, on any platform (kovarex, 2026-11-06): a file is its bytes. An OutFileStream
writes `"\n"` as the one byte 0a, also on Windows, where std::ofstream's text mode writes 0d 0a;
an InFileStream reads every byte as it is. `getline(stream, line)` with the newline as delimiter
drops a `\r` right before it, so the lines of a CRLF file come without it on every platform; a `\r`
anywhere else stays (spec library/file_streams_have_no_text_mode).

A file stream opens a file by a narrow name (a `const char*` or a String: its bytes, as fopen takes them) or by a
wide one (`const wchar_t*`, std's `const filesystem::path::value_type*` form, which C++ has on Windows and kpp, whose
path is wide on every target, has everywhere): its UTF-16 on Windows (_wfopen), its UTF-8 elsewhere, so it names the
file a path of the same text names. Off Windows a wide name with no UTF-8 form (a lone surrogate) opens nothing, as a
missing file (spec library/file_streams_of_a_wide_name).

A stream's state is std's (spec library/file_stream_state_follows_std). `if (in)` asks whether anything
failed, so a stream that only reached the end is true while `good()` is false. `getline` of a stream
that cannot read leaves the string as it was. A stream closed or default-constructed stays good until
an operation fails, so `out.close(); if (!out)` is true only when a write failed. An InFileStream's
`fail()` says whether anything failed, and `clear()` forgets the state, so the next read asks the file
again (spec library/in_file_stream_fail_and_clear_follow_std). An OutFileStream's `fail()` is `!good()` (an
output stream has no end), and `clear()` forgets the state, the file's error flag too, so a stream with a file
writes again (spec library/out_file_stream_fail_and_clear_follow_std). `tellp` and `seekp` are std's: the place of the
next write from the file's beginning, where one past the end leaves zero bytes between (spec
library/out_file_stream_seeks). Neither has `rdstate()` yet: a program
that calls it does not compile.

StringStream (std::stringstream, std::ostringstream and std::istringstream convert to it) is an OutStream over a
String: `<<` writes to it as to any OutStream, `str()` is the String and `str(text)` starts it over. As std's, writing
starts at the beginning of the text it was made with, overwriting it (`StringStream s("abc"); s << "X";` holds
"Xbc"). `getline(stream, line[, delimiter])` reads it from where the last read stopped, the last line without a
delimiter too, and keeps a `\r` (a String has no lines of a file). Its state is an InFileStream's: reading at the end
sets the end and fails when nothing was read, and a stream that failed reads nothing until `clear()` (spec
library/string_stream_writes_and_reads_a_string). `read`, `tellg`, `seekg`, `tellp` and `seekp` are std's: the places of
reading and writing are two, and one outside the text fails (spec library/string_stream_reads_and_seeks). A stream that
is not good writes nothing either. It has no `>>` or `get` yet: a program that calls one does not compile.
