#pragma once

namespace mesh
{
	struct LaplacianSystem;

	LaplacianSystem* makeLaplacian(int verts);
	int laplacianSize(const LaplacianSystem* system);
}
