// cppinput: a source file's namespace-scope alias named as another file's class (or enumeration) at a namespace's scope
// gets its file's name after it, as one named as another file's alias does (in C++ it is the file's own, in kpp every
// namespace-scope name is the program's): Blender's bmo_smooth_laplacian.cc's `using LaplacianSystem =
// BLaplacianSystem;` in namespace blender, beside meshlaplacian.h's and meshlaplacian.cc's `struct LaplacianSystem`
// there, was "declared twice". Not a file's alias of its own class's name, `typedef struct Link Link;` (beside another
// file's Link, each class its file's own).
namespace mesh
{
	int laplacianCount(int verts);

	struct SmoothSystem
	{
		int vertexCount = 0;
		float minArea = 0;
	};
	using LaplacianSystem = SmoothSystem;

	typedef struct Link Link;
	struct Link
	{
		int value = 2;
	};

	static int smooth(const LaplacianSystem* system)
	{
		Link link;
		return system->vertexCount + link.value;
	}

	int smoothCount()
	{
		LaplacianSystem system{3, 0.5f};
		return smooth(&system);
	}
}

int main()
{
	return mesh::smoothCount() + mesh::laplacianCount(4) == 9 ? 0 : 1;
}
