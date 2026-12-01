/* For interop/c_macro_constant_of_a_choice_or_a_comma_expression.kpp: object-like macros whose value is a choice's
   second or third operand (`c ? a : b`) or a comma expression's last one, whose type is theirs, not that of the
   condition or of the operand before the comma: a float or a comparison in the condition leaves the value an int, and
   a comparison as the value is C's int. */
#define CH_THREE 3
#define CH_CHOICE_OF_INTS (CH_THREE > 1.5 ? 1 : 2)
#define CH_CHOICE_OF_A_FLOAT (CH_THREE < 2 ? 1 : 2.5)
#define CH_CHOICE_OF_COMPARISONS (CH_THREE ? CH_THREE < 4 : CH_THREE > 9)
#define CH_NESTED_CHOICE (CH_THREE > 2 ? CH_THREE > 5 ? 10 : 20 : 30)
#define CH_COMMA (CH_THREE < 2, 2.5)
#define CH_COMMA_OF_A_COMPARISON (CH_THREE, CH_THREE < 4)
