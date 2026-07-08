/**
 * @file app.c
 * @author ATShining (1358745329@qq.com)
 * @brief 用户态应用加载与启动
 * @version 0.2
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <util.h>
#include <types.h>
#include <app.h>
#include <err.h>
#include <printk.h>
#include <task.h>
#include <vfs.h>
#include <appfs_vfs.h>
#include <mpu_mem.h>
#include <shm.h>
#include <fcntl.h>
#include <xprintf.h>
#include <string.h>
#include <thread.h>
#include <asm/thread_arch.h>
#include <asm/mpu.h>
#include <kobject.h>
#include <kmem.h>
#include <cpulock.h>

#define APP_MAGIC "MKRTOS."
#define APP_TEXT_MAX_REGIONS 2
#define APP_RAM_MAX_REGIONS 3
#define APP_DEFAULT_PRIO 3

/**
 * @brief 通过地址获得app的信息
 *
 * @param addr 内存地址
 * @return mk_app_info_t* app的信息
 */
mk_app_info_t *app_info_get(void *addr)
{
    mk_app_info_t *app = (mk_app_info_t *)((umword_t)addr & (~0x3UL));
    const char *magic = APP_MAGIC;

    for (int i = 0; i < sizeof(app->magic) - 1; i++)
    {
        if (app->magic[i] != magic[i])
        {
            return NULL;
        }
    }
    return app;
}

/**
 * @brief 从 AppFS 加载用户态应用并启动执行
 *
 * 流程:
 *   1. 通过 VFS open/ioctl 获取 app 在 flash 中的地址和大小
 *   2. 解析 mk_app_info_t 头部
 *   3. 用 mk_mpu_mem_alloc 分配 RAM 并设 MPU 保护 (REGION_RWX)
 *   4. 用 mk_mpu_region_protect 保护 text (REGION_RO, 最佳努力, 允许超范围)
 *   5. 将 argc/argv 拷贝到用户栈
 *   6. 创建 task、主线程, 设置用户态初始上下文
 *   7. 启动线程执行
 *
 * @param name  应用名称 (对应 /app/<name> 路径)
 * @param argc  参数个数
 * @param argv  参数向量 (内核空间, 会被拷贝到用户栈)
 * @return 0 成功, 负值错误码
 */
int mk_app_lunch_ext(const char *name, int argc, char *argv[],
                     const mk_spawn_factions_t *file_actions,
                     pid_t *out_pid)
{
    mk_app_info_t *app;
    mk_task_t *tk = NULL;
    mk_thread_t *th = NULL;
    void *ram = NULL;
    mk_region_info_t ram_regions[MK_MPU_COVER_MAX_REGIONS];
    uint8_t ram_count = 0;
    mk_region_info_t text_regions[APP_TEXT_MAX_REGIONS];
    uint8_t text_count = 0;
    mk_appfs_file_addr_t file_addr;
    char path[64];
    umword_t text_addr, ram_base;
    size_t text_size;
    umword_t stack_top, user_sp_top;
    char **argv_user = NULL;
    int fd, ret;
    uint8_t i;

    /* ---- 默认 argv ---- */
    if (argc <= 0 || !argv)
    {
        char *default_name_ptr = (char *)name;
        char *default_argv[2] = { default_name_ptr, NULL };
        argc = 1;
        argv = default_argv;
    }

    /* ================================================================
     * Step 1 -- 通过 VFS ioctl 获取 app 在 flash 中的地址
     * ================================================================ */
    xsnprintf(path, sizeof(path), "/app/%s", name);
    fd = mk_vfs_open(path, O_RDONLY);
    if (fd < 0)
    {
        mk_printk("app %s: open failed %d\n", name, fd);
        return fd;
    }
    ret = mk_vfs_ioctl(fd, MK_APPFS_IOC_GET_FILE_ADDR, &file_addr);
    mk_vfs_close(fd);
    if (ret < 0)
    {
        mk_printk("app %s: ioctl failed %d\n", name, ret);
        return ret;
    }
    text_addr = file_addr.addr;
    text_size = file_addr.size;

    /* ================================================================
     * Step 2 -- 解析 mk_app_info_t 头部
     * ================================================================ */
    app = app_info_get((void *)text_addr);
    if (!app)
    {
        mk_printk("app %s: invalid magic\n", name);
        return -EINVAL;
    }

    mk_printk("Launching app: %s, text=0x%lx size=%lu ram=%lu\n",
           name, (void *)text_addr, (unsigned long)text_size,
           (unsigned long)app->i.ram_size);

    /* ================================================================
     * Step 3 -- 创建任务
     * ================================================================ */
    tk = mk_task_create();
    if (!tk)
    {
        mk_printk("app %s: mk_task_create failed\n", name);
        return -ENOMEM;
    }

    /* ================================================================
     * Step 4 -- MPU 保护 RAM (致命)
     *
     * 分配连续的 RAM 区域 (data + bss + heap + stack),
     * 设置 REGION_RWX 供用户态读写执行。
     * ================================================================ */
    ram = mk_mpu_mem_alloc(tk, app->i.ram_size, REGION_RWX,
                        ram_regions, &ram_count, APP_RAM_MAX_REGIONS);
    if (!ram)
    {
        mk_printk("app %s: RAM alloc failed (size=%lu)\n",
               name, (unsigned long)app->i.ram_size);
        ret = -ENOMEM;
        goto fail_task;
    }
    ram_base = (umword_t)ram;

    /* ================================================================
     * Step 5 -- MPU 保护 text (最佳努力, 非致命)
     *
     * 将地址向下对齐到 32B、size 向上取 power-of-2,
     * 允许保护范围超过实际 text 大小。
     * 用最多 APP_TEXT_MAX_REGIONS (2) 个 region 保护 flash 上的代码。
     * ================================================================ */
    {
        umword_t protect_addr = text_addr & ~(MPU_ALIGN_SIZE - 1);
        size_t protect_size = text_size + (text_addr - protect_addr);

#if CONFIG_MPU_VERSION < 2
        /* ARMv7-M: 向上取 power-of-2 (region size 必须为 2 的幂次) */
        if (protect_size < (size_t)MPU_ALIGN_SIZE)
            protect_size = MPU_ALIGN_SIZE;
        else
        {
            size_t p = MPU_ALIGN_SIZE;
            while (p < protect_size)
                p <<= 1;
            protect_size = p;
        }
#else
        /* ARMv8-M: 仅需 32B 向上对齐 (base/limit 模型, 无 2 幂次约束) */
        protect_size = ALIGN(protect_size, (size_t)MPU_ALIGN_SIZE);
        if (protect_size < (size_t)MPU_ALIGN_SIZE)
            protect_size = MPU_ALIGN_SIZE;
#endif

        ret = mk_mpu_region_protect(tk, protect_addr, protect_size,
                                 REGION_RO, text_regions, &text_count,
                                 APP_TEXT_MAX_REGIONS);
        if (ret < 0)
        {
            mk_printk("app %s: text MPU protect warning (continuing)\n", name);
            text_count = 0;
        }
    }

#if CONFIG_SHM_POOL_SIZE > 0
    /* ================================================================
     * Step 5.5 -- MPU 保护共享内存池（最佳努力，非致命）
     * ================================================================ */
    {
        void  *pool_addr = mk_shm_pool_get_addr();
        size_t pool_size = mk_shm_pool_get_size();

        if (pool_addr && pool_size > 0)
        {
            mk_region_info_t shm_regions[MK_MPU_COVER_MAX_REGIONS];
            uint8_t shm_region_count = 0;
            int free_slots = mk_mpu_count_free_slots(&tk->mem);

            ret = mk_mpu_region_protect(tk,
                                     (umword_t)pool_addr,
                                     pool_size,
                                     REGION_RWX,
                                     shm_regions,
                                     &shm_region_count,
                                     (uint8_t)free_slots);
            if (ret < 0)
            {
                mk_printk("app %s: shm pool MPU protect failed (%d), "
                       "shm disabled for this task\n", name, ret);
                tk->mem.shm_pool_mapped = FALSE;
                tk->mem.shm_pool_region_count = 0;
            }
            else
            {
                tk->mem.shm_pool_mapped = TRUE;
                memcpy(tk->mem.shm_pool_regions, shm_regions,
                       (size_t)shm_region_count * sizeof(mk_region_info_t));
                tk->mem.shm_pool_region_count = shm_region_count;
            }
        }
        else
        {
            tk->mem.shm_pool_mapped = FALSE;
            tk->mem.shm_pool_region_count = 0;
        }
    }
#endif

    /* ================================================================
     * Step 6 -- 准备 argc/argv 到用户栈
     *
     * 栈布局 (从高地址, sp[0]=argc):
     *   sp[0]     = argc  (int, 由 thread_user_ef_set 写入)
     *   sp[1..argc] = argv[0..argc-1] (char* 数组, thread_user_ef_set 写入)
     *   sp[argc+1]  = NULL
     *   entry_frame  (0x40 bytes, thread_user_ef_set 写入)
     *   args_area    参数字符串 (本函数拷贝)
     *
     * thread_user_ef_set 负责写 entry_frame + argc + argv 指针数组。
     * 此处准备参数字符串并收集指针 (通过 argv_user 传递给 thread_user_ef_set)。
     * ================================================================ */
    {
        size_t args_str_total = 0;
        size_t args_total;
        /* entry_frame(0x40) + argc(int) + argv[argc+1](char* 数组) */
        size_t frame_total = sizeof(entry_frame_t) + sizeof(int)
                             + (size_t)(argc + 1) * sizeof(char *);
        char *args_area, *str_ptr;
        int a;

        /* 计算所有参数字符串总大小（每字符串独立 4 字节对齐） */
        for (a = 0; a < argc; a++)
            args_str_total += ALIGN(strlen(argv[a]) + 1, 4);

        /* 对齐后的字符串区 + argv 指针数组 */
        args_total = args_str_total + (size_t)(argc + 1) * sizeof(char *);

        /* 校验栈空间 */
        if (args_total + frame_total > app->i.stack_size)
        {
            mk_printk("app %s: args too large for stack\n", name);
            ret = -E2BIG;
            goto fail_ram;
        }

        stack_top = ram_base + (app->i.stack_offset - app->i.data_offset) + app->i.stack_size;

        /* 将 args 放在栈最高处 (紧贴 stack_top)，entry_frame 在其下方。
         * 这样栈向下增长时远离 args 数据，避免运行时栈覆盖参数。 */
        args_area = (char *)stack_top - args_total;
        str_ptr   = args_area;
        argv_user = (char **)(args_area + ALIGN(args_str_total, 4));

        /* 拷贝字符串并填充 argv_user[] (临时数组, 供 thread_user_ef_set 读取) */
        for (a = 0; a < argc; a++)
        {
            size_t len = strlen(argv[a]) + 1;
            memcpy(str_ptr, argv[a], len);
            argv_user[a] = str_ptr;
            str_ptr += ALIGN(len, 4);
        }
        argv_user[argc] = NULL;

        /*
         * user_sp_top = entry_frame 上方 argc/argv 区域。
         * args 在 user_sp_top 上方，栈向下增长不会覆盖参数。
         *   stack_top
         *   args_area     → 参数字符串 + argv 指针数组
         *   user_sp_top   → argc + argv[] (sp[0]=argc, sp[1..]=argv)
         *   entry_frame   → 0x40 bytes
         *   free stack    → (向下增长)
         */
        user_sp_top = (umword_t)args_area - sizeof(int)
                      - (umword_t)(argc + 1) * sizeof(char *);
    }

    /* ================================================================
	     * Step 7 -- 创建主线程并设置用户态初始上下文
     * ================================================================ */
    th = mk_thread_create(THREAD_KNL_STACK_SIZE, APP_DEFAULT_PRIO);
    if (!th)
    {
        mk_printk("app %s: mk_thread_create failed\n", name);
        ret = -ENOMEM;
        goto fail_ram;
    }

    mk_task_attach_thread(tk, th);

    /* 为用户任务预打开标准输入/输出/错误 */
    {
        int fd0 = mk_vfs_open_for_task(tk, "/dev/uart0", O_RDWR); /* fd 0 = stdin  */
        int fd1 = mk_vfs_open_for_task(tk, "/dev/uart0", O_RDWR); /* fd 1 = stdout */
        int fd2 = mk_vfs_open_for_task(tk, "/dev/uart0", O_RDWR); /* fd 2 = stderr */

        if (fd0 < 0 || fd1 < 0 || fd2 < 0)
        {
            mk_printk("app %s: stdio open failed (stdin=%d stdout=%d stderr=%d)\n",
                   name, fd0, fd1, fd2);
            /*
             * 已成功打开的 fd 无需手动关闭 — task_release 中的
             * mk_vfs_fdtable_destroy 会统一释放所有 fd 及其关联资源。
             */
            ret = -ENODEV;
            goto fail_thread;
        }
    }
    // mk_printk("app %s: stack_opt:0x%x\n", name, user_sp_top);
    thread_user_ef_set(th, (void *)text_addr, ram_base,
                       (void *)user_sp_top, argc, argv_user);

    /*
     * usp_bottom / usp_size: 整个用户 RAM 块边界（data+bss+heap+stack）。
     * usp_bottom != NULL 被 sys_thread_exit 用作"主线程"判定标记。
     */
    th->usp_bottom = ram;
    th->usp_size   = app->i.ram_size;

    /*
     * usp_stack_low / usp_stack_size: 栈子区域边界（紧确值）。
     * CmBacktrace 使用这两个字段精确检测 PSP 栈溢出。
     */
    th->usp_stack_low  = (void *)(ram_base + (app->i.stack_offset - app->i.data_offset));
    th->usp_stack_size = app->i.stack_size;
    tk->mem.usp_ram = ram;
    tk->mem.usp_ram_size = app->i.ram_size;
    tk->text_addr = text_addr;
    tk->text_size = text_size;
    memcpy(tk->mem.usp_ram_regions, ram_regions,
           (size_t)ram_count * sizeof(mk_region_info_t));
    tk->mem.usp_ram_region_count = ram_count;

    /* ================================================================
     * Step 7.5 -- 应用 posix_spawn 文件操作
     *
     * 在 mk_thread_run 之前按序执行 file_actions 中的 close/open/dup2。
     * 操作在子 task 的 fdtable 上进行，不影响父 task。
     * ================================================================ */
    if (file_actions && file_actions->count > 0)
    {
        for (int a = 0; a < file_actions->count; a++)
        {
            const mk_spawn_faction_t *act = &file_actions->actions[a];
            int fret = 0;

            switch (act->type)
            {
            case MK_SPAWN_ACTION_CLOSE:
                fret = mk_vfs_close_in_task(tk, act->close_act.fildes);
                break;

            case MK_SPAWN_ACTION_OPEN:
            {
                /* 在当前 task 打开文件 */
                int tmp_fd = mk_vfs_open_for_task(tk,
                                    act->open_act.path,
                                    act->open_act.oflag);
                if (tmp_fd < 0)
                {
                    fret = tmp_fd;
                    break;
                }
                /* 将文件对象重定位到目标槽位（原子 close+set） */
                mk_vfs_file_t *f = mk_vfs_fd_get_in_task(tk, tmp_fd);
                fret = mk_vfs_fd_alloc_at_in_task(tk, f,
                                    act->open_act.fildes);
                /* 释放临时 fd 槽位（仅清空条目，不关文件） */
                if (tmp_fd != act->open_act.fildes)
                    mk_vfs_fd_free_in_task(tk, tmp_fd);
                break;
            }

            case MK_SPAWN_ACTION_DUP2:
                fret = mk_vfs_dup2_in_task(tk,
                            act->dup2_act.fildes,
                            act->dup2_act.newfildes);
                break;

            default:
                fret = -EINVAL;
                break;
            }

            if (fret < 0)
            {
                mk_printk("app %s: file_action[%d] failed %d\n",
                          name, a, fret);
                ret = fret;
                goto fail_thread;
            }
        }
    }

    /* ---- PID 输出 ---- */
    if (out_pid)
        *out_pid = tk->pid;

    mk_printk("Launched app: %s text=0x%lx ram=0x%lx pid=%d\n",
           name, (void *)text_addr, ram, (int)tk->pid);
    /* ================================================================
     * Step 8 -- 启动线程
     * ================================================================ */
    mk_thread_run(th);

    return 0;

    /* ================================================================
     * 错误回滚
     * ================================================================ */
fail_thread:
    /*
     * 线程已创建并 attach 到 task，但尚未 mk_thread_run。
     *
     * 修复要点：
     * - 必须通过 mk_kobject_list_remove 从全局 kobj_list 移除
     *   （直接 kmem_free 会导致 kobj_list 悬垂指针 → UAF）
     * - 必须调用 thread_id_free 释放 TID（否则泄漏）
     * - 先清空 th->tk 防止 thread_release 访问 task（task
     *   的引用计数和资源由 fail_ram/fail_task 统一处理）
     */
    if (th)
    {
        /* 回退 mk_task_attach_thread: 摘除 task_node，递减 task 引用 */
        {
            mword_t status = mk_cpulock_lock();
            mk_slist_del(&th->task_node);
            mk_slist_init(&th->task_node);
            mk_cpulock_set(status);
        }
        th->tk = NULL; /* ★ 阻止 thread_release 访问 task */
        mk_kobject_release_dec_and_check(&tk->kobj);

        /* 释放内核栈（thread_release 将跳过已置 NULL 的 k_stack） */
        if (th->k_stack)
        {
            mk_kmem_free_align(th->k_stack);
            th->k_stack = NULL;
        }

        thread_id_free(th->tid);

        /*
         * 通过标准路径移除并释放线程对象。
         * th->tk == NULL 确保 thread_release 不会二次操作 task。
         * 此时 tk->kobj.inc == 1（仅剩 list 引用），由 fail_task 统一回收。
         */
        mk_kobject_list_remove(&th->kobj);
        th = NULL;
    }

fail_ram:
    /* 释放 text MPU region slots */
    for (i = 0; i < text_count; i++)
        mk_mpu_free_region_slot(&tk->mem, (int)text_regions[i].slot);

    /* 释放 shm 池 MPU region slots */
#if CONFIG_SHM_POOL_SIZE > 0
    for (i = 0; i < tk->mem.shm_pool_region_count; i++)
        mk_mpu_free_region_slot(&tk->mem, (int)tk->mem.shm_pool_regions[i].slot);
    tk->mem.shm_pool_region_count = 0;
#endif

    /*
     * 释放 RAM (含 MPU region)。
     * ★ 修复: 清空 usp_ram 防止 task_release 二次释放（double-free）。
     * 用 ram 做检查（而非 tk->mem.usp_ram），因为部分错误路径中
     * ram 已分配但 usp_ram 尚未赋值（line 357 未达）。
     */
    if (ram)
    {
        mk_mpu_mem_free(tk, ram, ram_regions, ram_count);
        ram = NULL;
    }
    if (tk->mem.usp_ram)
    {
        tk->mem.usp_ram = NULL;
        tk->mem.usp_ram_size = 0;
        tk->mem.usp_ram_region_count = 0;
    }

fail_task:
    /* 释放 task */
    mk_kobject_release_dec_and_check(&tk->kobj);
    return ret;
}

/**
 * @brief 从 AppFS 加载用户态应用并启动执行（简化版）
 *
 * 等价于 mk_app_lunch_ext(name, argc, argv, NULL, NULL)。
 *
 * @param name  应用名称
 * @param argc  参数个数
 * @param argv  参数向量
 * @return 0 成功，负值错误码
 */
int mk_app_lunch(const char *name, int argc, char *argv[])
{
    return mk_app_lunch_ext(name, argc, argv, NULL, NULL);
}
