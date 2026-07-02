/**
 * @file start.c
 * @brief 用户态应用 C 运行时初始化入口.
 *
 * 由 start.S 在完成 .data 段拷贝和 GOT/REL 重定位后调用.
 * 负责:
 *   1. 从栈中解析 argc / argv
 *   2. BSS 清零
 *   3. 调用 .preinit_array / .init_array 构造函数
 *   4. 调用 main(argc, argv)
 *   5. 调用 .fini_array 析构函数 (逆序)
 *   6. 调用 _exit() 终止进程并回收所有内核资源
 *
 * 架构: ARM Cortex-M3, Thumb-2, 位置无关代码 (PIC)
 * 调用约定: _start_c_init(sp, text_base, ram_base)
 *   r0 = sp        (指向内核推入栈的 argc)
 *   r1 = text_base (_start_ 运行地址)
 *   r2 = ram_base  (.data 段在 RAM 中的基址)
 */

#include "types.h"
#include "app.h"
#include "thread.h"

/*
 * linker script 中 PROVIDE_HIDDEN 定义的符号, 位于 .data 段内.
 * PIC + HIDDEN 可见性 → 编译器生成 PC 相对寻址 →
 * 取址得到 text_base + VMA (加载地址), 而非 ram_base + offset (运行地址).
 * 用 data_runtime() 换算为真正的运行地址.
 */
extern char __preinit_array_start[];
extern char __preinit_array_end[];
extern char __init_array_start[];
extern char __init_array_end[];
extern char __fini_array_start[];
extern char __fini_array_end[];

/** init / fini 数组中的函数指针类型 */
typedef void (*init_fn_t)(void);

/** 用户应用提供的入口 */
extern int main(int argc, char **argv);

/**
 * @brief 将 PC 相对寻址得到的地址换算为 .data 段运行地址.
 *
 * PIC 代码中, PROVIDE_HIDDEN 的 .data 符号通过 PC 相对方式取址,
 * 结果为 text_base + VMA_of_symbol (即二进制镜像中的加载地址).
 * 但 .data 已被拷贝到 ram_base, 运行时地址为:
 *   ram_base + (VMA_of_symbol - VMA_of_data_start)
 *
 * 换算公式:
 *   runtime = ram_base + (text_base + VMA) - text_base - data_offset
 *           = ram_base + VMA - data_offset
 *
 * @param sym_addr  对 linker symbol 取址的结果 (= text_base + VMA)
 * @param ram_base   .data 段在 RAM 中的基址
 * @param text_base  .text 段加载基址 (= _start_ 运行地址)
 * @param data_off   __data_start__ 的 VMA, 即 .data 段在二进制中的偏移
 * @return           sym_addr 在 RAM 中的真实运行地址
 */
static inline uintptr_t data_runtime(void *sym_addr, void *ram_base,
                                     void *text_base, umword_t data_off)
{
    return (uintptr_t)ram_base + (uintptr_t)sym_addr
           - (uintptr_t)text_base - data_off;
}

/**
 * @brief C 初始化入口, 由 start.S 调用.
 *
 * @param sp         栈指针, 内核在跳转前已将 argc/argv 推入栈顶:
 *                   sp[0] = argc, sp[1] = argv
 * @param text_base  _start_ 的运行地址, 同时是二进制头部 (app_info_t) 的基址
 * @param ram_base   .data 段被拷贝到的 RAM 基址
 */
void _start_c_init(void *sp, void *text_base, void *ram_base)
{
    /* ================================================================
     * Step 1 -- 读取二进制头部, 校验魔数
     * ================================================================ */
    app_info_t *app = (app_info_t *)text_base;
    {
        const char magic[8] = { 'M', 'K', 'R', 'T', 'O', 'S', '.', ' ' };
        int i;
        for (i = 0; i < 8; i++) {
            if (app->magic[i] != magic[i])
                goto fatal;
        }
    }

    /*
     * data_off = VMA of __data_start__.
     * .data 段在运行时的地址 = ram_base + (VMA - data_off).
     */
    umword_t data_off = app->i.data_offset;

    /* ================================================================
     * Step 2 -- BSS 清零
     *
     * 清零范围: __bss_start__ ~ __heap_start__
     * 不碰堆 (尚未使用) 和栈 (正在使用, 存有 argc/argv 和调用帧).
     *
     * RAM 布局 (所有偏移以 ram_base 为基):
     *   +0                     .data 拷贝
     *   + (bss_offset - data_off)   __bss_start__   ← 开始清零
     *   + (heap_offset - data_off)  __heap_start__   ← 停止清零
     *   + (stack_offset - data_off) __stack_start__  ← SP 在此附近
     * ================================================================ */
    {
        umword_t *bss = (umword_t *)((uintptr_t)ram_base
                        + (app->i.bss_offset - data_off));
        umword_t *end = (umword_t *)((uintptr_t)ram_base
                        + (app->i.heap_offset - data_off));
        while (bss < end)
            *bss++ = 0;
    }

    /* ================================================================
     * Step 3 -- 从栈解析 argc / argv
     *
     * 内核在跳转到 _start_ 之前, 向栈推送了两个 32 位值:
     *   高地址: argv  (先推入)
     *   低地址: argc  (后推入, SP 指向这里)
     *
     * 不弹栈 —— 原地读取, 保留在栈上对 main 透明.
     * ================================================================ */
    int    argc = ((int *)sp)[0];
    char **argv = (char **)(((uintptr_t *)sp) + 1);


    /* ================================================================
     * Step 4 -- pthread 库早期初始化 (在 main 之前)
     *
     * BSS 已清零, 此时调用 __pthread_ensure_init 确保:
     *   1. 全局递归锁 g_init_mutex_handle 已创建
     *   2. TLS 共享槽地址已注册到内核
     *   3. 主线程 pthread_internal_t (g_main_internal) 已分配
     *
     * 消除所有惰性初始化的竞态窗口.
     * ================================================================ */
    extern void __pthread_ensure_init(void);
    __pthread_ensure_init();


    /* ================================================================
     * Step 5 -- 遍历 .preinit_array (正序)
     *
     * 极早期构造函数, 通常为空. 很少使用.
     * ================================================================ */
    {
        init_fn_t *fn = (init_fn_t *)data_runtime(__preinit_array_start,
                                                   ram_base, text_base,
                                                   data_off);
        init_fn_t *end = (init_fn_t *)data_runtime(__preinit_array_end,
                                                    ram_base, text_base,
                                                    data_off);
        for (; fn < end; fn++) {
            if (*fn)
                (*fn)();
        }
    }

    /* ================================================================
     * Step 6 -- 遍历 .init_array (正序)
     *
     * __attribute__((constructor)) 标记的函数放入此数组.
     * 链接器按 SORT(.init_array.*) 根据优先级排序.
     * ================================================================ */
    {
        init_fn_t *fn = (init_fn_t *)data_runtime(__init_array_start,
                                                   ram_base, text_base,
                                                   data_off);
        init_fn_t *end = (init_fn_t *)data_runtime(__init_array_end,
                                                    ram_base, text_base,
                                                    data_off);
        for (; fn < end; fn++) {
            if (*fn)
                (*fn)();
        }
    }

    /* ================================================================
     * Step 7 -- 调用 main
     * ================================================================ */
    int ret = main(argc, argv);

    /* ================================================================
     * Step 7 -- 遍历 .fini_array (逆序, LIFO)
     *
     * __attribute__((destructor)) 标记的函数放入此数组.
     * 按注册的相反顺序调用 (后注册的先析构).
     *
     * 注意: 如果 main 通过 _exit() 系统调用退出则不会到达此处.
     * 当前内核未实现 SYSCALL_THREAD_EXIT, 故 main 返回即可触发.
     * ================================================================ */
    {
        init_fn_t *start = (init_fn_t *)data_runtime(__fini_array_start,
                                                      ram_base, text_base,
                                                      data_off);
        init_fn_t *fn = (init_fn_t *)data_runtime(__fini_array_end,
                                                   ram_base, text_base,
                                                   data_off);
        while (fn > start) {
            fn--;
            if (*fn)
                (*fn)();
        }
    }

    /*
     * Step 8 -- main 返回后终止进程.
     *
     * 调用 _exit() 系统调用终止整个 task:
     *   - 内核杀死 task 中所有剩余线程
     *   - 释放 task 全部资源 (线程栈、同步对象、文件描述符、
     *     MPU 内存、task 结构体)
     *   - 回收 PID 和 TID 到全局池
     *
     * 若 _exit() 因某些原因返回 (不应发生), 死循环兜底.
     */
    _exit(ret);
    while (1)
        ;

fatal:
    /* 魔数校验失败 —— 死循环 (可在此处加 BKPT 方便调试) */
    while (1)
        ;
}
