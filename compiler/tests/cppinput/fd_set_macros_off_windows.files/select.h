// A stand-in of glibc's sys/select.h as x86-64 Linux has it: a set of 1024 descriptors' bits in longs, and its macros
// (bits/select.h's, __FD_ELT and __FD_MASK written out).
#pragma once

typedef long int __fd_mask;

typedef struct
{
	__fd_mask fds_bits[1024 / 64];
} fd_set;

#define FD_SET(d, s) ((void) ((s)->fds_bits[(d) / 64] |= ((__fd_mask) (1UL << ((d) % 64)))))
#define FD_CLR(d, s) ((void) ((s)->fds_bits[(d) / 64] &= ~((__fd_mask) (1UL << ((d) % 64)))))
#define FD_ISSET(d, s) (((s)->fds_bits[(d) / 64] & ((__fd_mask) (1UL << ((d) % 64)))) != 0)
#define FD_ZERO(s) (*(s) = fd_set())
