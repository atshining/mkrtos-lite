
#include <asm/thread_arch.h>

typedef long (syscall_t)(entry_frame_t *entry);

#define SYSCALL_REBOOT 0
#define SYCALL_OPEN 1
#define SYSCALL_CLOSE 2
#define SYSCALL_READ 3
#define SYSCALL_WRITE 4
#define SYSCALL_LSEEK 5
#define SYSCALL_IOCTL 6
#define SYSCALL_STAT 7
#define SYSCALL_FSTAT 8
#define SYSCALL_LSTAT 9
#define SYSCALL_MKDIR 10
#define SYSCALL_RMDIR 11
#define SYSCALL_UNLINK 12
#define SYSCALL_RENAME 13
#define SYSCALL_MKFIFO 17
#define SYSCALL_THREAD_CREATE 18
#define SYSCALL_THREAD_EXIT 19

const syscall_t *syscall_table[] = {
    NULL, // 0
    NULL, // 1
    NULL, // 2
    NULL, // 3
    NULL, // 4
    NULL, // 5
    NULL, // 6
    NULL, // 7
    NULL, // 8
    NULL, // 9
    NULL, // 10
    NULL, // 11
    NULL, // 12
    NULL, // 13
    NULL, // 14
    NULL, // 15
    NULL, // 16
    NULL, // 17
    NULL, // 18
    NULL, // 19
};

void syscall_entry(entry_frame_t *entry)
{

}