#pragma once

struct Job
{
	struct NodeAnnotation
	{
		int demand = 2;
	};
};

typedef Job::NodeAnnotation Node;
