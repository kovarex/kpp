#pragma once

class Square
{
public:
  explicit Square(int side) : side(side) {}
  int area() const { return side * side; }

private:
  int side;
};
