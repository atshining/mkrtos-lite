#include <task_mem.h>
#include <string.h>
void task_mem_init(task_mem_t *mem)
{
    memset(mem, 0, sizeof(task_mem_t));
}
