/**
 * @file test_touch_draw.c
 * @brief 触控画点测试 — 鼠标在 OLED 上移动时实时画点
 * @version 0.4
 * @date 2026-06-24
 */
#include <test.h>
#include <input_core.h>
#include <disp_core.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>
#include <timer.h>

#define DISP_WIDTH   128
#define DISP_HEIGHT  64
#define DEMO_DURATION_NS  15000000000ULL  /* 15 秒 */

/* 在 /dev/fb0 上直接画点 (读-改-写一个 nibble) */
static void fb_draw_pixel(mk_chardev_t *fb, int x, int y, uint8_t color)
{
    uint32_t off;
    uint8_t  byte;
    if (x < 0 || x >= DISP_WIDTH || y < 0 || y >= DISP_HEIGHT) return;
    color &= 0x0F;
    off = (uint32_t)y * (DISP_WIDTH / 2) + (uint32_t)(x / 2);

    mk_chardev_ioctl(fb, MK_DISP_IOC_SEEK, &off);
    mk_chardev_read(fb, &byte, 1, O_NONBLOCK);
    if (x & 1) byte = (byte & 0xF0) | color;
    else       byte = (byte & 0x0F) | (color << 4);
    mk_chardev_ioctl(fb, MK_DISP_IOC_SEEK, &off);
    mk_chardev_write(fb, &byte, 1, 0);
}

static int test_touch_draw(void)
{
    mk_chardev_t *input, *fb;
    int cur_x = -1, cur_y = -1, last_x = -1, last_y = -1;
    bool_t touched = FALSE;
    int events = 0;

    input = mk_chardev_find("input0");
    fb    = mk_chardev_find("fb0");
    if (!input || !fb) return -1;
    mk_chardev_open(input, O_RDONLY);
    mk_chardev_open(fb, O_RDWR);

    /* 清屏 */
    {
        uint32_t pos = 0;
        uint8_t zero[64] = {0}; /* 一行 64 字节 */
        for (int row = 0; row < DISP_HEIGHT; row++)
        {
            pos = (uint32_t)row * (DISP_WIDTH / 2);
            mk_chardev_ioctl(fb, MK_DISP_IOC_SEEK, &pos);
            mk_chardev_write(fb, zero, DISP_WIDTH / 2, 0);
        }
        mk_chardev_ioctl(fb, MK_DISP_IOC_FLUSH_ALL, NULL);
    }

    mk_printk("touch_draw: ready, move mouse over OLED...\n");

    {
        uint64_t deadline = mk_time_now_ns() + DEMO_DURATION_NS;
        while (mk_time_now_ns() < deadline)
        {
            mk_input_event_t ev;
            int r = mk_chardev_poll(input, POLLIN);
            if (!(r & POLLIN)) { mk_schedule_timeout(10); continue; }
            r = mk_chardev_read(input, (uint8_t *)&ev, sizeof(ev), O_NONBLOCK);
            if (r <= 0) continue;
            events++;

            switch (ev.type)
            {
            case EV_KEY:
                if ((uint16_t)ev.code == BTN_TOUCH)
                    touched = (ev.value != 0);
                break;
            case EV_ABS:
                if ((uint16_t)ev.code == ABS_MT_POSITION_X || (uint16_t)ev.code == ABS_X)
                    cur_x = ev.value;
                else if ((uint16_t)ev.code == ABS_MT_POSITION_Y || (uint16_t)ev.code == ABS_Y)
                    cur_y = ev.value;
                break;
            case EV_SYN:
                if (touched && cur_x >= 0 && cur_y >= 0)
                {
                    if (last_x >= 0 && (last_x != cur_x || last_y != cur_y))
                    {
                        int dx = cur_x - last_x, dy = cur_y - last_y;
                        int steps = (ABS(dx) > ABS(dy)) ? ABS(dx) : ABS(dy);
                        for (int s = 0; s <= steps; s++)
                            fb_draw_pixel(fb, last_x + dx * s / steps,
                                          last_y + dy * s / steps, 0x0F);
                    }
                    fb_draw_pixel(fb, cur_x, cur_y, 0x0F);
                    mk_chardev_ioctl(fb, MK_DISP_IOC_FLUSH, NULL);
                    last_x = cur_x; last_y = cur_y;
                }
                break;
            }
        }
    }

    mk_printk("touch_draw: done (%d events)\n", events);
    mk_chardev_close(input);
    mk_chardev_close(fb);
    return 0;
}

static test_case_t touch_draw_cases[] = {{ "touch_draw", test_touch_draw }};
test_suite_t touch_draw_test_suite = {
    .name = "Touch Draw Demo", .tests = touch_draw_cases,
    .count = (int)ARRARY_LEN(touch_draw_cases),
};
