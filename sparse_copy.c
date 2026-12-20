#define _POSIX_C_SOURCE 200809L

/*
 * sparse_copy.c
 * Systems Programming - Exercise 1: Sparse File Copy using Linux System Calls.
 *
 * Strictly avoids <stdio.h>; all file and console I/O is performed directly
 * via POSIX/Linux system calls (open, read, write, lseek, ftruncate, stat,
 * fstat, fchmod, close).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* Buffer size constraints defined by the specification */
#define DEFAULT_BUFFER_SIZE 4096UL      /* 4 KiB (matches standard EXT4 block / page size) */
#define MIN_BUFFER_SIZE     64UL        /* 64 bytes minimum */
#define MAX_BUFFER_SIZE     1048576UL   /* 1 MiB maximum */

/*
 * write_all:
 * Writes exactly `count` bytes from `buf` to file descriptor `fd` using write().
 * Loops until all bytes are written to handle:
 *   1. Partial writes (write() returning fewer bytes than requested).
 *   2. EINTR (system call interrupted by a signal before writing).
 *
 * Returns 0 on success, or -1 on error (with errno preserved).
 */
static int write_all(int fd, const void *buf, size_t count) {
    const unsigned char *ptr = (const unsigned char *)buf;
    size_t total_written = 0;

    while (total_written < count) {
        ssize_t n = write(fd, ptr + total_written, count - total_written);
        if (n < 0) {
            if (errno == EINTR) {
                continue; /* Retry if interrupted by a signal */
            }
            return -1; /* Real write error; caller inspects errno */
        }
        total_written += (size_t)n;
    }

    return 0;
}

/*
 * write_str:
 * Convenience wrapper to write a null-terminated string to `fd`
 * (typically STDOUT_FILENO or STDERR_FILENO) without using stdio.h.
 */
static int write_str(int fd, const char *s) {
    return write_all(fd, s, strlen(s));
}

/*
 * print_sys_error:
 * Prints an informative error message to STDERR_FILENO using strerror(errno)
 * and write(), replacing perror() which is forbidden (<stdio.h>).
 */
static void print_sys_error(const char *action, const char *target) {
    int saved_errno = errno; /* Preserve errno before issuing write() calls */
    const char *err_msg = strerror(saved_errno);

    (void)write_str(STDERR_FILENO, "Error: ");
    (void)write_str(STDERR_FILENO, action);
    if (target != NULL) {
        (void)write_str(STDERR_FILENO, " '");
        (void)write_str(STDERR_FILENO, target);
        (void)write_str(STDERR_FILENO, "'");
    }
    (void)write_str(STDERR_FILENO, ": ");
    (void)write_str(STDERR_FILENO, err_msg);
    (void)write_str(STDERR_FILENO, "\n");

    errno = saved_errno;
}
