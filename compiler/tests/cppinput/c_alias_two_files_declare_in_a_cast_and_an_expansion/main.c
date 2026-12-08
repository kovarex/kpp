/* Aliases that two files declare, each its own: the conversion names each after its file (GEN_CTXOfkem, GEN_CTXOfmlx),
   and renames them so wherever the file's code names them, in a cast the conversion writes and in a macro's expansion
   too. Until 2026-12-08 the cast of `GEN_CTX *gctx = vgctx;` spelled the alias as C does, GEN_CTX, and der.c's
   `dh_free`, `(free_key_fn *)dh_release`, kept free_key_fn in MAKE_DECODER's expansion: "not declared". */
int kem_bits(void);
int mlx_bits(void);
int der_free(void);
int msblob_free(void);

int main(void)
{
  return kem_bits() == 768 && mlx_bits() == 1025 && der_free() == 10 && msblob_free() == 7 ? 0 : 1;
}
