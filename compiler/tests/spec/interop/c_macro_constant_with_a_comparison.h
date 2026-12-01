/* For interop/c_macro_constant_with_a_comparison.kpp: object-like macros whose body compares (`!=`, `<=`, `>=`, `==`)
   and chooses (`?:`), through a function-like macro of an enumerator too, as winbase.h's `#define
   PROC_THREAD_ATTRIBUTE_HANDLE_LIST ProcThreadAttributeValue (ProcThreadAttributeHandleList, FALSE, TRUE, FALSE)`, whose
   ProcThreadAttributeValue is `(((Number) & PROC_THREAD_ATTRIBUTE_NUMBER) | ((Thread != FALSE) ? PROC_THREAD_ATTRIBUTE_THREAD
   : 0) | ...)`, and one that takes a remainder (`%`); the last three are a logical operator's value and a comparison of
   parenthesised operands, C's int. */
typedef enum
{
  QqAttributeParentProcess = 0,
  QqAttributeHandleList = 2,
  QqAttributeGroupAffinity = 3
} QQ_ATTRIBUTE_NUM;
#define QQ_FALSE 0
#define QQ_TRUE 1
#define QQ_ATTRIBUTE_NUMBER 0x0000FFFF
#define QQ_ATTRIBUTE_THREAD 0x00010000
#define QQ_ATTRIBUTE_INPUT 0x00020000
#define QQ_ATTRIBUTE_ADDITIVE 0x00040000
#define QqAttributeValue(Number, Thread, Input, Additive) \
  (((Number) & QQ_ATTRIBUTE_NUMBER) | ((Thread != QQ_FALSE) ? QQ_ATTRIBUTE_THREAD : 0) | \
   ((Input != QQ_FALSE) ? QQ_ATTRIBUTE_INPUT : 0) | ((Additive != QQ_FALSE) ? QQ_ATTRIBUTE_ADDITIVE : 0))
#define QQ_ATTRIBUTE_PARENT_PROCESS QqAttributeValue (QqAttributeParentProcess, QQ_FALSE, QQ_TRUE, QQ_FALSE)
#define QQ_ATTRIBUTE_HANDLE_LIST QqAttributeValue (QqAttributeHandleList, QQ_FALSE, QQ_TRUE, QQ_FALSE)
#define QQ_ATTRIBUTE_GROUP_AFFINITY QqAttributeValue (QqAttributeGroupAffinity, QQ_TRUE, QQ_TRUE, QQ_FALSE)
#define QQ_BITS (sizeof(int) == 4 ? 32 : 16)
#define QQ_THREAD_FIRST (QQ_ATTRIBUTE_THREAD <= QQ_ATTRIBUTE_INPUT)
#define QQ_THREAD_LAST (QQ_ATTRIBUTE_THREAD >= QQ_ATTRIBUTE_INPUT)
#define QQ_REMAINDER (QQ_ATTRIBUTE_ADDITIVE % 1000)
#define QQ_BOTH (QQ_TRUE && QQ_FALSE)
#define QQ_NOT_FALSE (!QQ_FALSE)
#define QQ_SAME ((QQ_TRUE) == (QQ_TRUE))
