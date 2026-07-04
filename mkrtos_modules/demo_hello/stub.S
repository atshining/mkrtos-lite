/**
 * stub.S — 间接调用桩 (XIP · 零寄存器 · 零栈)
 *
 * ldr pc, [r9, #off] — 直接加载 PC，不经过任何寄存器
 * - 不用 r0-r3 (参数透传)
 * - 不用 r12 (不破坏调用者上下文)
 * - 不 push/pop (栈参数正确, varargs 安全)
 */

.syntax unified
.thumb
.section .text.stubs, "ax"

/* ── mk_printk ── */
.global __stub_mk_printk
.type __stub_mk_printk, %function
__stub_mk_printk:
    ldr pc, [r9, #0]        @ pc = *(R9+0), 直接跳转到 mk_printk

.global mk_printk
.set mk_printk, __stub_mk_printk
