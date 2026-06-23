/**
 * @file disp.h
 * @author ATShining (1358745329@qq.com)
 * @brief 用户态显示设备 API — 帧缓冲设备 (/dev/fbN) 的 ioctl 命令
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2024-2026
 *
 * 用法示例:
 * @code
 *   #include <disp.h>
 *   #include <unistd.h>
 *   #include <fcntl.h>
 *
 *   int fd = open("/dev/fb0", O_RDWR);
 *   disp_info_t info;
 *   ioctl(fd, DISP_IOC_GET_INFO, &info);
 *   write(fd, pixel_data, info.fb_size);
 *   ioctl(fd, DISP_IOC_FLUSH);
 *   close(fd);
 * @endcode
 */
#pragma once

#include <stdint.h>

/**
 * @brief 显示设备固定参数
 */
typedef struct disp_info
{
    uint16_t width;   /**< 显示宽度 (像素) */
    uint16_t height;  /**< 显示高度 (像素) */
    uint8_t  bpp;     /**< 每像素位数 */
    uint32_t fb_size; /**< 帧缓冲大小 (字节) */
} disp_info_t;

/**
 * @brief 获取显示参数
 * @arg disp_info_t* 输出: width/height/bpp/fb_size
 */
#define DISP_IOC_GET_INFO   0x10

/**
 * @brief 设置帧缓冲写入位置
 * @arg const uint32_t* 字节偏移 (0 ~ fb_size-1)
 */
#define DISP_IOC_SEEK       0x11

/**
 * @brief 增量刷新脏矩形到显示屏
 * @arg NULL
 */
#define DISP_IOC_FLUSH      0x20

/**
 * @brief 强制全屏刷新 (忽略脏矩形)
 * @arg NULL
 */
#define DISP_IOC_FLUSH_ALL  0x21

/**
 * @brief 清屏 (填充 0x00 并全屏刷新)
 * @arg NULL
 */
#define DISP_IOC_CLEAR      0x30
