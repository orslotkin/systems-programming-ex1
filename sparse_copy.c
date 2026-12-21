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

/*
 * print_usage:
 * Prints CLI usage instructions to STDERR_FILENO when argc is invalid.
 */
static void print_usage(const char *prog_name) {
    (void)write_str(STDERR_FILENO, "Usage: ");
    (void)write_str(STDERR_FILENO, prog_name);
    (void)write_str(STDERR_FILENO, " <source_file> <destination_file> [buffer_size]\n");
}

/*
 * parse_buffer_size:
 * Converts the optional [buffer_size] CLI argument using strtol() and
 * validates that it is a strict integer within [MIN_BUFFER_SIZE, MAX_BUFFER_SIZE]
 * (64 bytes to 1,048,576 bytes / 1 MiB).
 *
 * Returns 0 on success (storing result in *out_size), or -1 on invalid input.
 */
static int parse_buffer_size(const char *arg, size_t *out_size) {
    char *endptr = NULL;
    long val;

    if (arg == NULL || arg[0] == '\0') {
        (void)write_str(STDERR_FILENO, "Error: buffer_size must be a valid integer between 64 and 1048576.\n");
        return -1;
    }

    errno = 0;
    val = strtol(arg, &endptr, 10);

    /* Reject overflow/underflow, trailing non-numeric characters, or out-of-range values */
    if (errno == ERANGE || endptr == arg || *endptr != '\0' ||
        val < (long)MIN_BUFFER_SIZE || val > (long)MAX_BUFFER_SIZE) {
        (void)write_str(STDERR_FILENO, "Error: buffer_size must be an integer between 64 and 1048576 bytes.\n");
        return -1;
    }

    *out_size = (size_t)val;
    return 0;
}

/*
 * open_and_validate_source:
 * Opens the source file with O_RDONLY, queries its metadata via fstat(),
 * and ensures it is a regular file (S_ISREG) rather than a directory or
 * special device file.
 *
 * Returns the open file descriptor (>= 0) on success, or -1 on failure.
 */
static int open_and_validate_source(const char *src_path, struct stat *src_stat) {
    /* O_RDONLY: open source strictly for reading */
    int src_fd = open(src_path, O_RDONLY);
    if (src_fd < 0) {
        print_sys_error("Failed to open source file", src_path);
        return -1;
    }

    /* fstat() operates on the open fd, avoiding TOCTOU races */
    if (fstat(src_fd, src_stat) < 0) {
        print_sys_error("Failed to inspect source file metadata", src_path);
        (void)close(src_fd);
        return -1;
    }

    /* Reject directories, FIFOs, sockets, or device nodes */
    if (!S_ISREG(src_stat->st_mode)) {
        (void)write_str(STDERR_FILENO, "Error: Source '");
        (void)write_str(STDERR_FILENO, src_path);
        (void)write_str(STDERR_FILENO, "' is not a regular file.\n");
        (void)close(src_fd);
        return -1;
    }

    return src_fd;
}

/*
 * check_destination_status:
 * Inspects the destination path with stat() to determine:
 *   1. Whether the destination already exists (*dst_exists = 1 or 0).
 *   2. Whether source and destination refer to the exact same file (self-overwrite),
 *      checked reliably by comparing device ID (st_dev) and inode number (st_ino).
 *
 * Returns 0 on success (safe to proceed), or -1 on error / self-overwrite.
 */
static int check_destination_status(const struct stat *src_stat,
                                    const char *dst_path,
                                    int *dst_exists) {
    struct stat dst_stat;

    if (stat(dst_path, &dst_stat) == 0) {
        /* Destination exists: verify it is not the exact same file as source */
        if (src_stat->st_dev == dst_stat.st_dev &&
            src_stat->st_ino == dst_stat.st_ino) {
            (void)write_str(STDERR_FILENO,
                            "Error: Source and destination refer to the same file (self-overwrite prevented).\n");
            return -1;
        }
        *dst_exists = 1;
        return 0;
    }

    if (errno == ENOENT) {
        /* Destination does not exist yet — safe to create */
        *dst_exists = 0;
        return 0;
    }

    /* Unexpected stat() error (e.g., EACCES on parent directory, ENOTDIR) */
    print_sys_error("Failed to check destination path", dst_path);
    return -1;
}

/*
 * prompt_overwrite:
 * Interactively asks the user whether to overwrite an existing destination file.
 * Uses only write() to STDOUT_FILENO and read() from STDIN_FILENO.
 * Repeats the question on invalid input or empty lines until 'y'/'Y', 'n'/'N',
 * or EOF is received.
 *
 * Returns:
 *   1  -> User confirmed overwrite ('y' or 'Y').
 *   0  -> User declined ('n', 'N', or EOF); caller should exit cleanly with code 0.
 *  -1  -> I/O error while prompting or reading from stdin.
 */
static int prompt_overwrite(const char *dst_path) {
    if (write_str(STDOUT_FILENO, "Destination file '") < 0 ||
        write_str(STDOUT_FILENO, dst_path) < 0 ||
        write_str(STDOUT_FILENO, "' already exists. Copying will overwrite its contents.\n") < 0) {
        print_sys_error("Failed to write overwrite warning to stdout", NULL);
        return -1;
    }

    for (;;) {
        char ch = '\0';
        char first_char = '\0';
        size_t line_len = 0;
        ssize_t n;

        if (write_str(STDOUT_FILENO, "Do you want to continue? (y/n): ") < 0) {
            print_sys_error("Failed to write prompt to stdout", NULL);
            return -1;
        }

        /* Read an entire line from STDIN_FILENO until '\n' or EOF */
        for (;;) {
            n = read(STDIN_FILENO, &ch, 1);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                print_sys_error("Failed to read user response from stdin", NULL);
                return -1;
            }
            if (n == 0) {
                /* EOF reached on stdin */
                if (line_len == 0) {
                    (void)write_str(STDOUT_FILENO, "\nCopy operation aborted by user.\n");
                    return 0;
                }
                break;
            }
            if (ch == '\n') {
                break;
            }
            if (ch == '\r') {
                continue; /* Ignore CR in CRLF line endings */
            }
            if (line_len == 0) {
                first_char = ch;
            }
            line_len++;
        }

        /* Accept strictly a single 'y'/'Y' or 'n'/'N' character on the line */
        if (line_len == 1 && (first_char == 'y' || first_char == 'Y')) {
            return 1;
        }
        if (line_len == 1 && (first_char == 'n' || first_char == 'N')) {
            (void)write_str(STDOUT_FILENO, "Copy operation aborted by user.\n");
            return 0;
        }
        /* Any other input (empty line or invalid characters): loop and re-prompt */
    }
}

/*
 * open_destination:
 * Opens the destination file for writing:
 *   - If dst_exists == 0: uses O_WRONLY | O_CREAT | O_EXCL to create a new file
 *     atomically without clobbering a file created concurrently.
 *   - If dst_exists == 1 (after user confirmation): uses O_WRONLY | O_CREAT | O_TRUNC
 *     to truncate and overwrite the existing file.
 *
 * Returns the open file descriptor (>= 0) on success, or -1 on failure.
 */
static int open_destination(const char *dst_path, int dst_exists) {
    int flags = dst_exists ? (O_WRONLY | O_CREAT | O_TRUNC)
                           : (O_WRONLY | O_CREAT | O_EXCL);
    int dst_fd = open(dst_path, flags, 0600);
    if (dst_fd < 0) {
        print_sys_error("Failed to open destination file", dst_path);
        return -1;
    }
    return dst_fd;
}

