// The module's configuration: its macros are the later headers' too, which include nothing (as Eigen's
// util/ConfigureVectorization.h and util/Macros.h are the other headers' that Eigen/Core includes after them).
#pragma once

#define ALIGN_TO(n) alignas(n)
#define ALIGN16 ALIGN_TO(16)
#define MAX_STATIC_ALIGN 32
#define ALIGN_MAX ALIGN_TO(MAX_STATIC_ALIGN)
#define RETHROW throw
#define SKIP_ODD continue
#define STOP_AT_TEN break
#define DONE return
