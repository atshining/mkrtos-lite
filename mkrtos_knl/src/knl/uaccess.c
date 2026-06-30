#include <uaccess.h>
#include <task.h>
#include <err.h>

/**
 * @brief 验证用户空间地址范围合法性
 *
 * VERIFY_WRITE: 地址必须在 task 的 usp_ram 范围内
 * VERIFY_READ:  地址可在 usp_ram 或 text (FLASH) 范围内
 *
 * @note 调用者必须处于 syscall 上下文中（mk_task_get_current() 有效）
 */
int mk_access_ok(int type, const void *addr, size_t size)
{
    mk_task_t *task;
    umword_t base, end;
    umword_t a = (umword_t)addr;

    /* 零长度访问始终合法 */
    if (size == 0)
        return 0;

    /* NULL 指针非法（size > 0 的前提下） */
    if (addr == NULL)
        return -EFAULT;

    task = mk_task_get_current();
    if (!task)
        return -EFAULT;

    /*
     * VERIFY_WRITE / VERIFY_READ 第一阶段：检查 RAM 区域
     * usp_ram 可能为 NULL（内核任务无用户 RAM），此时跳过 RAM 检查
     */
    if (task->mem.usp_ram)
    {
        base = (umword_t)task->mem.usp_ram;
        end  = base + task->mem.usp_ram_size;

        /* 检查地址回绕 */
        if (a + size < a)
            return -EFAULT;

        if (a >= base && (a + size) <= end)
            return 0;
    }

    /*
     * VERIFY_READ 第二阶段：检查 FLASH (text) 区域
     * text 区域在 task 创建时由 mk_app_lunch_ext 设置，只读
     */
    if (type == VERIFY_READ && task->text_addr && task->text_size)
    {
        base = task->text_addr;
        end  = base + task->text_size;

        /* 检查地址回绕 */
        if (a + size < a)
            return -EFAULT;

        if (a >= base && (a + size) <= end)
            return 0;
    }

    return -EFAULT;
}

/**
 * @brief 校验用户空间字符串并获取其长度
 *
 * 逐字节校验 [addr, addr+i] 可读，同时扫描 '\\0' 终止符。
 * 与 Linux mk_access_str_ok 不同：未在 maxlen 内找到 '\\0' 时返回 -EFAULT，
 * 确保调用者拿到的字符串一定是以 '\\0' 结尾的合法 C 字符串。
 *
 * @param addr   用户空间字符串指针
 * @param maxlen 最大期望长度（含终止符），通常为 PATH_MAX 等常量
 * @return >=0 字符串长度（不含终止符），-EFAULT 非法地址或未终止
 */
long mk_access_str_ok(const char *addr, long maxlen)
{
    long len;

    if (maxlen <= 0)
        return -EFAULT;

    /*
     * 逐字节校验并扫描终止符。
     * 不在开头做 mk_access_ok(addr, maxlen)，因为 addr+maxlen 可能刚好
     * 超出用户 RAM 边界，而实际字符串在边界内已 '\\0' 终止。
     */
    for (len = 0; len < maxlen; len++)
    {
        if (mk_access_ok(VERIFY_READ, addr + len, 1))
            return -EFAULT;

        if (addr[len] == '\0')
            return len;
    }

    /* 在 maxlen 范围内未找到终止符 → 非法字符串 */
    return -EFAULT;
}
