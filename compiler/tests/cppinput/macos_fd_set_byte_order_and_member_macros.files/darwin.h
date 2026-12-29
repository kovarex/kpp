// A stand-in of the macOS SDK's headers as arm64 macOS has them, which a converted program would import (cppinput runs on
// Windows too): sys/_types/_fd_def.h's set of 1024 descriptors' bits in 32-bit words, whose FD_ macros call inline
// functions that check the descriptor against the set's size; libkern's _OSSwapInt16 and _OSSwapInt32, which
// sys/_endian.h's htons, ntohs, htonl and ntohl are (macros alone); sys/signal.h's sigaction, whose sa_handler is a
// member of a union, and sys/stat.h's times, timespecs (here in structs of other names than the SDK's).
#pragma once

typedef int __int32_t;
typedef unsigned short __uint16_t;
typedef unsigned int __uint32_t;

typedef struct fd_set
{
	__int32_t fds_bits[1024 / 32];
} fd_set;

inline int __darwin_check_fd_set(int fd, const void*) { return fd >= 0 && fd < 1024; }

inline int __darwin_fd_isset(int fd, const fd_set* p)
{
	if (__darwin_check_fd_set(fd, p))
		return p->fds_bits[(unsigned long)fd / 32] & ((__int32_t)(((unsigned long)1) << ((unsigned long)fd % 32)));
	return 0;
}

inline void __darwin_fd_set(int fd, fd_set* p)
{
	if (__darwin_check_fd_set(fd, p))
		p->fds_bits[(unsigned long)fd / 32] |= ((__int32_t)(((unsigned long)1) << ((unsigned long)fd % 32)));
}

inline void __darwin_fd_clr(int fd, fd_set* p)
{
	if (__darwin_check_fd_set(fd, p))
		p->fds_bits[(unsigned long)fd / 32] &= ~((__int32_t)(((unsigned long)1) << ((unsigned long)fd % 32)));
}

// (with the texts that the conversion has for them: any other would be a macro of the program's own, which keeps it)
#define FD_SET(n, p) __darwin_fd_set((n), (p))
#define FD_CLR(n, p) __darwin_fd_clr((n), (p))
#define FD_ISSET(n, p) (__darwin_fd_isset((n), (p)) != 0)
#define FD_ZERO(p) (*(fd_set*)(p) = fd_set{})

inline __uint16_t _OSSwapInt16(__uint16_t data) { return (__uint16_t)(data << 8 | data >> 8); }
inline __uint32_t _OSSwapInt32(__uint32_t data) { return (data << 24) | ((data & 0xff00) << 8) | ((data >> 8) & 0xff00) | (data >> 24); }

#define htons(x) ((__uint16_t)_OSSwapInt16(x))
#define ntohs(x) ((__uint16_t)_OSSwapInt16(x))
#define htonl(x) _OSSwapInt32(x)
#define ntohl(x) _OSSwapInt32(x)

union __sigaction_u
{
	void (*__sa_handler)(int);
	void (*__sa_sigaction)(int, void*, void*);
};

struct signal_action
{
	union __sigaction_u __sigaction_u;
	int sa_flags;
};

#define sa_handler __sigaction_u.__sa_handler

struct time_spec
{
	long tv_sec;
	long tv_nsec;
};

struct file_status
{
	struct time_spec st_atimespec;
	struct time_spec st_mtimespec;
	struct time_spec st_ctimespec;
};

#define st_mtime st_mtimespec.tv_sec
