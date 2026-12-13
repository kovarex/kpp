#pragma once
#define STRINGIFY_ARG(x) "" #x
#define STRINGIFY_APPEND(a, b) "" a #b
#define STRINGIFY(x) STRINGIFY_APPEND("", x)
#define AT __FILE__ ":" STRINGIFY(__LINE__)
#define WHERE AT
#define LINE_TEXT STRINGIFY(__LINE__)
#define LINE_WORD STRINGIFY_ARG(__LINE__)
#define GLUE_NAME_PASTED(base, line) base##line
#define GLUE_NAME(base, line) GLUE_NAME_PASTED(base, line)
#define LOCAL_NAME GLUE_NAME(count_, __LINE__)
#define NAME_PASTED_ONCE GLUE_NAME_PASTED(count_, __LINE__)
