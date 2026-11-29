/* (included by main.c after its statics, which these tables name) */
typedef struct
{
  const int *values;
  int (*scale)(int);
} template_t;

static const template_t templates[2] = {{nominal, twice}, {nominal, twice}};
