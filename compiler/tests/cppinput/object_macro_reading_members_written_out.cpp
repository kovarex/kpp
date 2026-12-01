// An object-like macro whose body reads a member or an element is written out at its uses, as the preprocessor writes
// it, its names the use's (a local, a member of the function's class), the macros its text names that hold there
// written out in turn: Squirrel's sqvm.h `#define TARGET _stack._vals[_stackbase+arg0]`, sqvm.cpp's `#define arg0
// (_i_._arg0)` (`_i_` its interpreter loop's instruction) and `#define COND_LITERAL (arg3!=0?ci->_literals[arg1]:
// STK(arg1))`. A constant at the file's scope, `const auto arg0 = (_i_._arg0);`, sees no `_i_` (4 errors in converted
// OpenTTD), and TARGET was left a TODO: 44 errors "'TARGET' is not declared", sarg1 9, sarg3 4, COND_LITERAL 3.
#include "vm.h"

#define arg0 (_i_.a0)
#define arg1 (_i_.a1)
#define COND_VALUE (arg0 != 0 ? _literals[arg1] : STK(arg1))

enum Op : uint8_t { OP_LOAD, OP_MOVE, OP_COND };

int32_t VM::Execute(const Instruction *code, int32_t count)
{
	for (int32_t pc = 0; pc < count; ++pc) {
		const Instruction &_i_ = code[pc];
		switch (_i_.op) {
			case OP_LOAD: TARGET = _literals[arg1]; break;
			case OP_MOVE: TARGET = STK(arg1); break;
			case OP_COND: STK(3) = COND_VALUE; break;
		}
	}
	return STK(0) + STK(1) + STK(3);
}

int main()
{
	VM vm;
	const Instruction code[] = {{OP_LOAD, 0, 1}, {OP_MOVE, 1, 0}, {OP_COND, 1, 2}, {OP_LOAD, 2, 3}};
	int32_t result = vm.Execute(code, 4);
	return result == 40 + 40 + 50 && vm._stack[4] == 60 ? 0 : 1;
}
