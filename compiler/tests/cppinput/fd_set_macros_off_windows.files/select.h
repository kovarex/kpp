// A stand-in of glibc's sys/select.h as x86-64 Linux has it: a set of 1024 descriptors' bits in longs, and its macros
// (bits/select.h's, __FDS_BITS, __FD_ELT and __FD_MASK written out) with the text that the conversion has for them: any
// other text would be a macro of the program's own, which keeps it.
#pragma once

typedef long int __fd_mask;

typedef struct
{
	__fd_mask fds_bits[1024 / 64];
} fd_set;

#define FD_SET(d, s) ((void)(((__fd_mask*)(s))[(d) / (8 * (int)sizeof(__fd_mask))] |= (__fd_mask)1 << ((d) % (8 * (int)sizeof(__fd_mask)))))
#define FD_CLR(d, s) ((void)(((__fd_mask*)(s))[(d) / (8 * (int)sizeof(__fd_mask))] &= ~((__fd_mask)1 << ((d) % (8 * (int)sizeof(__fd_mask))))))
#define FD_ISSET(d, s) ((((__fd_mask*)(s))[(d) / (8 * (int)sizeof(__fd_mask))] & ((__fd_mask)1 << ((d) % (8 * (int)sizeof(__fd_mask))))) != 0)
#define FD_ZERO(s) (*(fd_set*)(s) = fd_set{})
