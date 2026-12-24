#pragma once

#ifndef __cplusplus
#  define static_assert(condition, message) _Static_assert(condition, message)
#endif
