/**
 * @file shell_cfg.h
 * @brief MKRTOS 平台的 Letter Shell 配置
 *
 * 基于 shell/src/shell_cfg.h 定制，覆盖默认配置以适配 MKRTOS 环境。
 * 此文件通过 include 路径优先级覆盖 shell/src/shell_cfg.h。
 */

#ifndef __SHELL_CFG_H__
#define __SHELL_CFG_H__

/**
 * @brief MKRTOS 平台头文件
 *
 * shell 源文件不直接依赖 MKRTOS 头文件，通过此配置强制预包含后，
 * 所有 shell 源文件都能使用以下声明。
 */
#include <arch.h>       /* mk_sys_tick_cnt_get() */
#include <xprintf.h>    /* xvsnprintf() */
#include <kmem.h>       /* mk_kmem_alloc() / mk_kmem_free() */

/**
 * @brief 将标准 vsnprintf 映射到 MKRTOS 的 xvsnprintf
 *
 * Letter Shell 内部使用 vsnprintf 进行格式化输出，但嵌入式环境
 * (-nostdlib) 没有标准 C 库。MKRTOS 提供 xvsnprintf 作为替代。
 */
#define vsnprintf       xvsnprintf

/**
 * @brief 是否使用默认shell任务while循环
 *        关闭此宏，由外部线程循环调用 shellTask()
 */
#define     SHELL_TASK_WHILE            1

/**
 * @brief 是否使用命令导出方式
 */
#define     SHELL_USING_CMD_EXPORT      1

/**
 * @brief 是否使用shell伴生对象
 */
#define     SHELL_USING_COMPANION       1

/**
 * @brief 支持shell尾行模式
 */
#define     SHELL_SUPPORT_END_LINE      0

/**
 * @brief 是否在输出命令列表中列出用户
 */
#define     SHELL_HELP_LIST_USER        0

/**
 * @brief 是否在输出命令列表中列出变量
 */
#define     SHELL_HELP_LIST_VAR         0

/**
 * @brief 是否在输出命令列表中列出按键
 */
#define     SHELL_HELP_LIST_KEY         0

/**
 * @brief 是否在输出命令列表中展示命令权限
 */
#define     SHELL_HELP_SHOW_PERMISSION  0

/**
 * @brief 使用LF作为命令行回车触发
 */
#define     SHELL_ENTER_LF              1

/**
 * @brief 使用CR作为命令行回车触发
 */
#define     SHELL_ENTER_CR              1

/**
 * @brief 使用CRLF作为命令行回车触发
 */
#define     SHELL_ENTER_CRLF            0

/**
 * @brief 使用执行未导出函数的功能
 */
#define     SHELL_EXEC_UNDEF_FUNC       0

/**
 * @brief shell命令参数最大数量
 */
#define     SHELL_PARAMETER_MAX_NUMBER  8

/**
 * @brief 历史命令记录数量
 */
#define     SHELL_HISTORY_MAX_NUMBER    5

/**
 * @brief 双击间隔(ms)
 */
#define     SHELL_DOUBLE_CLICK_TIME     200

/**
 * @brief 快速帮助
 */
#define     SHELL_QUICK_HELP            1

/**
 * @brief 保存命令返回值
 */
#define     SHELL_KEEP_RETURN_VALUE     0

/**
 * @brief 管理的最大shell数量
 */
#define     SHELL_MAX_NUMBER            5

/**
 * @brief shell格式化输出的缓冲大小
 */
#define     SHELL_PRINT_BUFFER          128

/**
 * @brief shell格式化输入的缓冲大小
 */
#define     SHELL_SCAN_BUFFER           0

/**
 * @brief 获取系统时间(ms)
 *        使用 MKRTOS 的 mk_sys_tick_cnt_get()
 */
#define     SHELL_GET_TICK()            mk_sys_tick_cnt_get()

/**
 * @brief 使用锁
 */
#define     SHELL_USING_LOCK            0

/**
 * @brief shell内存分配
 */
#define     SHELL_MALLOC(size)          mk_kmem_alloc(size)

/**
 * @brief shell内存释放
 */
#define     SHELL_FREE(obj)             mk_kmem_free(obj)

/**
 * @brief 是否显示shell信息
 */
#define     SHELL_SHOW_INFO             0

/**
 * @brief 是否在登录后清除命令行
 */
#define     SHELL_CLS_WHEN_LOGIN        0

/**
 * @brief shell默认用户
 */
#define     SHELL_DEFAULT_USER          "mkrtos-dev"

/**
 * @brief shell默认用户密码
 */
#define     SHELL_DEFAULT_USER_PASSWORD ""

/**
 * @brief shell自动锁定超时(0=关闭)
 */
#define     SHELL_LOCK_TIMEOUT          0

#endif
