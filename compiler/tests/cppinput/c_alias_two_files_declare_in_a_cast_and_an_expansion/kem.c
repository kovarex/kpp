/* (an alias that mlx.c declares too, of a struct of other members, as ml_kem_kmgmt.c's and mlx_kmgmt.c's `typedef
   struct ml_kem_gen_ctx_st { ... } PROV_ML_KEM_GEN_CTX;`, and a void* given to a pointer to it, which kpp takes with a
   cast) */
typedef struct gen_ctx_st
{
  int bits;
} GEN_CTX;

static GEN_CTX kem_ctx = {768};

static int gen(void *vgctx)
{
  GEN_CTX *gctx = vgctx;
  return gctx->bits;
}

int kem_bits(void)
{
  return gen(&kem_ctx);
}
