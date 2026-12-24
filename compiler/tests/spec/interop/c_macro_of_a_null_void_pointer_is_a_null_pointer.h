/* For interop/c_macro_of_a_null_void_pointer_is_a_null_pointer.kpp: macros of C's null pointer constant written as a
   pointer, as vulkan_core.h's `#define VK_NULL_HANDLE ((void*)0)`, which every handle's pointer type takes. */
typedef struct spec_queue_T* spec_queue;
typedef struct spec_image_T* spec_image;
struct spec_slot { spec_queue queue; spec_image image; };
#define SPEC_NULL_HANDLE ((void*)0)
#define SPEC_NULL_HANDLE_AGAIN SPEC_NULL_HANDLE
#define SPEC_NULL_LONG ((void *) (0L))
#define SPEC_ONE_HANDLE ((void*)1)
static inline int spec_given(spec_queue queue, spec_image image) { return (queue ? 1 : 0) + (image ? 2 : 0); }
