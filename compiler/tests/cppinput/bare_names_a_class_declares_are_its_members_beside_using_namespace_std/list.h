#pragma once

// A list item's links, which a struct declares through the macro (ThorVG's INLIST_ITEM).
#define LIST_ITEM(T) \
    T* prev; \
    T* next
