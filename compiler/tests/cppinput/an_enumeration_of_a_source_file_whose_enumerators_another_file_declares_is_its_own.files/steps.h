#pragma once

enum Step : int
{
	Zero,
	One,
	Three
};

enum Declared : int;

inline int last(Step step)
{
	return step;
}

int stepsSum();
int limitOf();
