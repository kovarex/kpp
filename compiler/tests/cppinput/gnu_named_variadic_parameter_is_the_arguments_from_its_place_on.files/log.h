#pragma once

int count(const char *text);
int count(const char *text, int a);
int count(const char *text, int a, int b);

#define WARN(format, args...) count("warning: " format, ##args)
