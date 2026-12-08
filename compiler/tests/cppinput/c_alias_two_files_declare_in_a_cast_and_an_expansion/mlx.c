typedef struct gen_ctx_st
{
  int selection;
  int bits;
} GEN_CTX;

static GEN_CTX mlx_ctx = {1, 1024};

int mlx_bits(void)
{
  void *vgctx = &mlx_ctx;
  GEN_CTX *gctx = vgctx;
  return gctx->bits + gctx->selection;
}
