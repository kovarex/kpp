/* A template's header, which shapes.c includes twice, with SHAPE_TYPE int and AREA area_int, then float and
   area_float (SDL3's SDL_rect_impl.h), and whose own lines #undef them after its code. */
SHAPE_TYPE AREA(SHAPE_TYPE w, SHAPE_TYPE h)
{
  return w * h;
}

#undef SHAPE_TYPE
#undef AREA
