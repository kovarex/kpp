#include "laplacian.h"

namespace mesh
{
	struct LaplacianSystem
	{
		int verts = 0;
	};

	struct Link
	{
		LaplacianSystem* system = nullptr;
	};

	LaplacianSystem* makeLaplacian(int verts)
	{
		return new LaplacianSystem{verts};
	}

	int laplacianSize(const LaplacianSystem* system)
	{
		return system->verts;
	}
}

namespace mesh
{
	int laplacianCount(int verts)
	{
		LaplacianSystem* system = makeLaplacian(verts);
		int size = laplacianSize(system);
		delete system;
		return size;
	}
}
