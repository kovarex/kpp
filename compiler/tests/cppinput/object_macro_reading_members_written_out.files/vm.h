/* A virtual machine's class, and the macros its interpreter reads its stack through, as Squirrel's sqvm.h has them:
 * TARGET reads the members of the function it is used in and the instruction's argument, a macro its includer defines
 * after including this header. */
#include <cstdint>

struct Instruction {
	uint8_t op;
	int32_t a0;
	int32_t a1;
};

class VM {
public:
	int32_t Execute(const Instruction *code, int32_t count);

	int32_t _stack[8] = {};
	int32_t _base = 2;
	int32_t _literals[4] = {0, 40, 50, 60};
};

#define STK(a) _stack[_base + (a)]
#define TARGET _stack[_base + arg0]
