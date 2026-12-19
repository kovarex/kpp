/* A macro whose text is case labels, used as a label, in C: its labels, written out at the use, one label listing their
   values (macro_of_case_labels_used_as_a_label.cpp's in C++). */
typedef enum Token { TOKEN_WORD, TOKEN_NUMBER, TOKEN_PLUS, TOKEN_MINUS, TOKEN_END } Token;

#define OPERATOR_CASE case TOKEN_PLUS: case TOKEN_MINUS

static int classify(Token token)
{
  switch (token) {
    case TOKEN_WORD:
      return 1;
    OPERATOR_CASE:
      return 2;
    default:
      return 3;
  }
}

int main(void)
{
  if (classify(TOKEN_WORD) != 1 || classify(TOKEN_PLUS) != 2 || classify(TOKEN_MINUS) != 2 || classify(TOKEN_END) != 3)
    return 1;
  return 0;
}
