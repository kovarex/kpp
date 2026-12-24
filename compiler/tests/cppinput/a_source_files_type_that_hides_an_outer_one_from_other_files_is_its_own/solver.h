#pragma once
enum Axis { AxisX = 0, AxisY = 1 };
struct Limits { int most = 10; };
struct Handle { int number = 3; };
int limitOf(Axis axis);
namespace app
{
int first();
int second();
int third();
}
