/**
 * @file test_regs.c
 * @brief 系统调用寄存器保存测试
 *
 * 验证内核的 SVC handler 在系统调用前后正确保存/恢复 callee-saved 寄存器。
 *
 * 原理：
 *   __syscall() 内联汇编声明 r3/r12/memory 为 clobber，r0 为 in+out，
 *   但不声明 r4-r11 为 clobber。内核 entry_frame_t 负责保存/恢复这些寄存器。
 *   如果内核有 bug，callee-saved 寄存器会在 syscall 后被静默破坏。
 *
 * 限制：
 *   - 不测试 R5 (__syscall 显式使用它传 syscall 号)
 *   - 不测试 R7 (THUMB 模式的帧指针，GCC 不允许用作 register 变量)
 *   - 不测试 R9 (-msingle-pic-base 下编译器用作 PIC base)
 *   - 依赖 GCC register 变量扩展 (ARM 平台受良好支持)
 *
 * 测试的寄存器：R4, R6, R8, R10, R11
 */

#include "test_fw.h"
#include <syscall.h>

/* 各寄存器使用不同魔数，便于定位哪个寄存器被破坏 */
#define MAGIC_R4   0xC0040004u
#define MAGIC_R6   0xC0060006u
#define MAGIC_R8   0xC0080008u
#define MAGIC_R10  0xC00A000Au
#define MAGIC_R11  0xC00B000Bu

/**
 * @brief 验证 R4/R6/R8/R10/R11 在 syscall 前后不变
 *
 * 调用无害 syscall (close(-1), 预期 EBADF)，验证寄存器未被内核破坏。
 */
__attribute__((noinline))
static int test_regs_callee_saved_preserved(void)
{
    test_cleanup_fds();

    register volatile unsigned long _r4  asm("r4")  = MAGIC_R4;
    register volatile unsigned long _r6  asm("r6")  = MAGIC_R6;
    register volatile unsigned long _r8  asm("r8")  = MAGIC_R8;
    register volatile unsigned long _r10 asm("r10") = MAGIC_R10;
    register volatile unsigned long _r11 asm("r11") = MAGIC_R11;

    /*
     * 调用无害系统调用:
     *   close(-1) 应该返回 -EBADF，无任何副作用。
     */
    volatile long dummy = __syscall(SYS_close, -1, 0, 0);
    (void)dummy;

    /* 强制编译器确认寄存器值 */
    asm volatile("" :: "r"(_r4), "r"(_r6), "r"(_r8), "r"(_r10), "r"(_r11));

    TEST_ASSERT_FMT(_r4 == MAGIC_R4,
                    "R4 corrupted: expected 0x%lx, got 0x%lx",
                    (unsigned long)MAGIC_R4, (unsigned long)_r4);
    TEST_ASSERT_FMT(_r6 == MAGIC_R6,
                    "R6 corrupted: expected 0x%lx, got 0x%lx",
                    (unsigned long)MAGIC_R6, (unsigned long)_r6);
    TEST_ASSERT_FMT(_r8 == MAGIC_R8,
                    "R8 corrupted: expected 0x%lx, got 0x%lx",
                    (unsigned long)MAGIC_R8, (unsigned long)_r8);
    TEST_ASSERT_FMT(_r10 == MAGIC_R10,
                    "R10 corrupted: expected 0x%lx, got 0x%lx",
                    (unsigned long)MAGIC_R10, (unsigned long)_r10);
    TEST_ASSERT_FMT(_r11 == MAGIC_R11,
                    "R11 corrupted: expected 0x%lx, got 0x%lx",
                    (unsigned long)MAGIC_R11, (unsigned long)_r11);

    return 0;
}

/**
 * @brief 多次 syscall 后验证寄存器保持
 */
__attribute__((noinline))
static int test_regs_multiple_syscalls(void)
{
    test_cleanup_fds();

    register volatile unsigned long _r4  asm("r4")  = MAGIC_R4;
    register volatile unsigned long _r6  asm("r6")  = MAGIC_R6;
    register volatile unsigned long _r8  asm("r8")  = MAGIC_R8;
    register volatile unsigned long _r10 asm("r10") = MAGIC_R10;
    register volatile unsigned long _r11 asm("r11") = MAGIC_R11;

    volatile long r1 = __syscall(SYS_close, -1, 0, 0);
    volatile long r2 = __syscall(SYS_write, -1, 0, 0);
    volatile long r3 = __syscall(SYS_read, -1, 0, 0);
    volatile long r4 = __syscall(SYS_lseek, -1, 0, 0);
    (void)r1; (void)r2; (void)r3; (void)r4;

    asm volatile("" :: "r"(_r4), "r"(_r6), "r"(_r8), "r"(_r10), "r"(_r11));

    TEST_ASSERT(_r4  == MAGIC_R4,  "multi: R4 preserved");
    TEST_ASSERT(_r6  == MAGIC_R6,  "multi: R6 preserved");
    TEST_ASSERT(_r8  == MAGIC_R8,  "multi: R8 preserved");
    TEST_ASSERT(_r10 == MAGIC_R10, "multi: R10 preserved");
    TEST_ASSERT(_r11 == MAGIC_R11, "multi: R11 preserved");

    return 0;
}

/* ================================================================
 * 套件定义
 * ================================================================ */

static const test_case_t s_tests_regs[] = {
    TEST_CASE(test_regs_callee_saved_preserved),
    TEST_CASE(test_regs_multiple_syscalls),
};

const test_suite_t g_suite_regs = {
    .name  = "Register Preservation",
    .tests = s_tests_regs,
    .count = sizeof(s_tests_regs) / sizeof(s_tests_regs[0]),
};
