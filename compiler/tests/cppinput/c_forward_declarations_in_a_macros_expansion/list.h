#ifndef LIST_H
#define LIST_H

/* (ends with the list's struct again, for the `;` after a use) */
#define DEFINE_LIST(name, type)                                           \
  static void list_##name##_push(struct list_st_##name *list, type *item) \
  {                                                                       \
    item->next = list->head;                                              \
    list->head = item;                                                    \
    list->count++;                                                        \
  }                                                                       \
  struct list_st_##name

#define FORWARD(name) struct name;

#endif
