/**
 * @file app.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <util.h>
#include <types.h>
#include <app.h>
#include <err.h>
#if !IS_ENABLED(CONFIG_VFS_APPFS)
#include <appfs_tiny.h>
#endif
#include <printk.h>
#include <task.h>
#include <kmem.h>

#define APP_MAGIC "MKRTOS."

/**
 * @brief 通过地址获得app的信息
 *
 * @param addr 内存地址
 * @return app_info_t* app的信息
 */
app_info_t *app_info_get(void *addr)
{
    app_info_t *app = (app_info_t *)((umword_t)addr & (~0x3UL));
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
#define INIT_APP_NAME "init"
static int app_mem_init(app_info_t *app, task_t *tk)
{
    void *ram = kmem_alloc_align(app->i.ram_size, 0 /*TODO:*/);
    if (!ram)
    {
        printk("Failed to request process memory.\n");
        return -ENOMEM;
    }
    return 0;
}

#if !IS_ENABLED(CONFIG_VFS_APPFS)
int app_lunch(const char *name)
{
    app_info_t *app;
    umword_t ret_addr;
    umword_t size;
    task_t *tk;

    ret_addr = appfs_find_file_addr_by_name(0 /*TODO:*/, name, &size);
    if (!ret_addr)
    {
        printk("app %s not found\n", name);
        return -ENOENT;
    }
    app = app_info_get((void *)ret_addr);
    if (!app)
    {
        printk("app %s is not valid\n", name);
        return -EINVAL;
    }
    printk("Launching app: %s, text: %p\n", name, (void *)ret_addr);

    tk = task_create();
    if (!tk)
    {
        printk("failed to create task for app %s\n", name);
        return -ENOMEM;
    }

    // TODO: Execute the application
    return 0;
}
#endif /* !CONFIG_VFS_APPFS */