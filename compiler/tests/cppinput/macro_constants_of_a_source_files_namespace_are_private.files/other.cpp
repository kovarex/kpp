namespace mesh
{
#define EDGE_MARK 7
#define FACE_NEW 8
#define KIND_COUNT 9
#define WEIGHTS_OFFSET 10
#define STEP 11

int otherMarks() { return EDGE_MARK + FACE_NEW + KIND_COUNT + WEIGHTS_OFFSET + STEP; }
}
