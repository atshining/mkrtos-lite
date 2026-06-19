/**
 * @file strerror.c
 * @brief strerror — 返回 errno 值的描述字符串 (简化版)
 */

#include <string.h>
#include <errno.h>

static const char *const errmsg[] = {
    [EPERM]         = "Operation not permitted",
    [ENOENT]        = "No such file or directory",
    [ESRCH]         = "No such process",
    [EINTR]         = "Interrupted system call",
    [EIO]           = "I/O error",
    [ENXIO]         = "No such device or address",
    [E2BIG]         = "Argument list too long",
    [ENOEXEC]       = "Exec format error",
    [EBADF]         = "Bad file descriptor",
    [ECHILD]        = "No child processes",
    [EAGAIN]        = "Resource temporarily unavailable",
    [ENOMEM]        = "Cannot allocate memory",
    [EACCES]        = "Permission denied",
    [EFAULT]        = "Bad address",
    [EBUSY]         = "Device or resource busy",
    [EEXIST]        = "File exists",
    [EXDEV]         = "Cross-device link",
    [ENODEV]        = "No such device",
    [ENOTDIR]       = "Not a directory",
    [EISDIR]        = "Is a directory",
    [EINVAL]        = "Invalid argument",
    [ENFILE]        = "Too many open files",
    [EMFILE]        = "Too many open files",
    [ENOSPC]        = "No space left on device",
    [ESPIPE]        = "Illegal seek",
    [EROFS]         = "Read-only file system",
    [EPIPE]         = "Broken pipe",
    [EDOM]          = "Numerical argument out of domain",
    [ERANGE]        = "Numerical result out of range",
    [ENOSYS]        = "Function not implemented",
    [ENOTEMPTY]     = "Directory not empty",
};

static const size_t nerr = sizeof(errmsg) / sizeof(errmsg[0]);

char *strerror(int err)
{
    if ((unsigned)err >= nerr || !errmsg[err])
        return "Unknown error";
    return (char *)errmsg[err];
}
