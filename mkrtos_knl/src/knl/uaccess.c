#include <uaccess.h>
#include <task.h>
#include <err.h>

int mk_access_ok(int type, const void *addr, size_t size)
{
    mk_task_t *task;
    umword_t base, end;
    umword_t a = (umword_t)addr;

    /* 零长度访问始终合法 */
    if (size == 0)
        return 0;

    task = mk_task_get_current();
    if (!task)
        return -EFAULT;

    /* 内核任务（无 usp_ram）是可信上下文 */
    if (!task->mem.usp_ram)
        return 0;

    /* NULL 指针非法（size > 0 的前提下） */
    if (addr == NULL)
        return -EFAULT;

    /* VERIFY_WRITE / VERIFY_READ：检查 RAM 区域 */
    base = (umword_t)task->mem.usp_ram;
    end  = base + task->mem.usp_ram_size;

    if (a + size < a)
        return -EFAULT;

    if (a >= base && (a + size) <= end)
        return 0;

    /* VERIFY_READ：检查 FLASH (text) 区域 */
    if (type == VERIFY_READ && task->text_addr && task->text_size)
    {
        base = task->text_addr;
        end  = base + task->text_size;

        if (a + size < a)
            return -EFAULT;

        if (a >= base && (a + size) <= end)
            return 0;
    }

    return -EFAULT;
}

long mk_access_str_ok(const char *addr, long maxlen)
{
    long len;

    if (maxlen <= 0)
        return -EFAULT;

    for (len = 0; len < maxlen; len++)
    {
        if (mk_access_ok(VERIFY_READ, addr + len, 1))
            return -EFAULT;

        if (addr[len] == '\0')
            return len;
    }

    return -EFAULT;
}
