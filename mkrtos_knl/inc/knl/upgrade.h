/**
 * @file upgrade.h
 * @brief 固件升级系统 — 内核侧 API
 *
 * 提供固件升级的核心功能:
 *   - 镜像校验 (mk_image_header_t + payload CRC32)
 *   - Bootloader A/B 交替升级
 *   - Kernel 冷升级 (备份 → 暂存 → 重启后 boot 搬移)
 *   - App 文件系统升级
 *   - cfg 双分区读写
 *   - 金内核管理
 */

#pragma once

#include <stdint.h>
#include <upgrade_flags.h>

/* ================================================================
 * 初始化
 * ================================================================ */

/**
 * @brief 升级子系统初始化
 *
 * 由 start_kernel() 在 INIT 阶段调用。功能：
 *   1. 校验 cfg 双分区, 选择有效 cfg
 *   2. 自动修复损坏的 cfg 槽
 *   3. 清零 boot_count (正常启动)
 *   4. 检查是否有未完成的升级操作
 */
int mk_upgrade_init(void);

/* ================================================================
 * 镜像校验
 * ================================================================ */

/**
 * @brief 校验镜像头部 CRC
 * @param hdr  镜像头部指针
 * @return 0=有效, -1=无效
 */
int mk_upgrade_verify_header(const mk_image_header_t *hdr);

/**
 * @brief 校验镜像 payload CRC (逐块读取文件)
 * @param path  文件路径 (VFS)
 * @param hdr   已校验的头部
 * @return 0=有效, -1=无效
 */
int mk_upgrade_verify_payload(const char *path, const mk_image_header_t *hdr);

/* ================================================================
 * 升级操作
 * ================================================================ */

/**
 * @brief 升级 Bootloader (A/B 交替)
 *
 * 流程:
 *   1. 读取 cfg, 确定非活跃 boot 槽
 *   2. 写新 bootloader 到非活跃槽
 *   3. 读回校验
 *   4. 翻转 cfg.active_boot_slot
 *
 * @param path  升级包路径 (VFS, 带头部)
 * @return 0=成功, <0=错误码
 */
int mk_upgrade_boot(const char *path);

/**
 * @brief 暂存内核升级 (冷升级, 需 reboot)
 *
 * 流程:
 *   1. 校验镜像
 *   2. 备份当前内核到 SPI Flash kernel_bak 分区
 *   3. 暂存新内核到 SPI Flash kernel_golden 暂存区
 *   4. 写 cfg: KERNEL_PENDING + pending 信息
 *
 * @param path  升级包路径 (VFS, 带头部)
 * @return 0=成功, <0=错误码
 */
int mk_upgrade_kernel(const char *path);

/**
 * @brief 升级/安装 App
 *
 * 流程:
 *   1. 校验 mk_app_info_t 头部 (魔数 "MKRTOS.")
 *   2. 创建/覆盖 AppFS 文件
 *   3. 写入 app 数据 (AppFS 原子操作)
 *
 * @param path  升级包路径 (VFS)
 * @return 0=成功, <0=错误码
 */
int mk_upgrade_app(const char *path);

/* ================================================================
 * 状态查询
 * ================================================================ */

/**
 * @brief 确认当前内核正常
 *
 * 清零 boot_count, 更新金内核 (复制当前 kernel → SPI Flash kernel_golden)
 */
int mk_upgrade_confirm(void);

/**
 * @brief 强制刷新金内核
 *
 * 从当前 kernel 分区复制到 SPI Flash kernel_golden
 */
int mk_upgrade_golden_update(void);

/**
 * @brief 打印升级状态
 */
void mk_upgrade_status_print(void);

/**
 * @brief 打印版本信息
 */
void mk_upgrade_version_print(void);

/* ================================================================
 * cfg 分区操作
 * ================================================================ */

/**
 * @brief 获取当前有效配置
 *
 * 读取 cfg_a 和 cfg_b, 选择 CRC 合法且 seq 较大的
 *
 * @param cfg  输出配置
 * @return 0=成功, <0=失败 (两个都损坏)
 */
int mk_upgrade_cfg_read(upgrade_cfg_t *cfg);

/**
 * @brief 写入配置 (原子操作)
 *
 * 选择 seq 较小或 CRC 损坏的 cfg 槽写入
 *
 * @param cfg  新配置
 * @return 0=成功, <0=失败
 */
int mk_upgrade_cfg_write(const upgrade_cfg_t *cfg);
