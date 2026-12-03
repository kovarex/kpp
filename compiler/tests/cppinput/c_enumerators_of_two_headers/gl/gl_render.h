#ifndef GL_RENDER_H
#define GL_RENDER_H

/* (gl_shaders.h's enumerators, which every includer includes first) */
typedef struct GL_RenderData
{
  int programs[NUM_SHADERS];
  GL_Shader current;
} GL_RenderData;

int gl_render(void);

#endif
