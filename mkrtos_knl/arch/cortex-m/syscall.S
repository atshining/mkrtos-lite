.syntax unified
.thumb

.global syscall_entry

.text

/**
* @brief syscall结束时到这儿
*/
.type syscall_exit, %function
syscall_exit:
	svc 1
	b .

/**
 * @brief 内核系统调用入口。
 *
 * SYS_CALL 已在 MSP 上保存了用户线程的 r4-r11 及 CONTROL/EXC_RETURN。
 * 异常返回后，r0-r3/r12/lr 中存有用户原始值（ef_hard 内容）。
 * 本函数负责在 MSP 上拼接出完整的 entry_frame_t 并交给 C 层。
 */
.type syscall_kernel_entry, %function
syscall_kernel_entry:
	@ 异常返回后 MSP 布局 (sp 为当前 MSP):
	@ [sp+0x00] CONTROL
	@ [sp+0x04] EXC_RETURN (原始 LR)
	@ [sp+0x08..0x27] 用户 r4-r11 (entry_frame_t.regs[8])

	@ 还原用户 r4-r11
	add     r1, sp, #8
	ldm     r1, {r4-r11}

	@ 构造 ef_hard 到 [sp+0x28]，共 8 字：
	@   R0-R3  →  ef_hard.rg0[0..3]
	@   R12    →  ef_hard.r12
	@   LR     →  ef_hard.lr (即 syscall_exit)
	@   PC     →  ef_hard.pc (固定值)
	@   xPSR   →  ef_hard.xpsr
	add     r1, sp, #0x28
	stm     r1, {r0-r3, r12, lr}
	ldr     r2, =syscall_kernel_entry
	str     r2, [r1, #24]       @ ef_hard.pc
	ldr     r2, =0x01000000
	str     r2, [r1, #28]       @ ef_hard.xpsr

	@ 完整的 entry_frame_t 位于 sp+0x08
	add     r0, sp, #8          @ R0 = entry_frame_t*
	push    {lr}                @ 保存 LR (= syscall_exit)
	bl      syscall_entry
	pop     {pc}                @ 跳转到 syscall_exit → svc 1

/**
* void syscall_ret_user(int ret_val);
* @brief 回到用户模式
*
* 从 MSP 上还原用户线程的 r4-r11、CONTROL、EXC_RETURN，
* 之后通过异常返回到用户模式。
*
* 关键不变量：执行到此处时，SP 恰好等于 SYS_CALL 中全部压栈后
* 的 sp 值。因为 push {lr}/pop {pc} 成对、C 调用已正常返回、
* svc #1 的硬件压栈深度与 SYS_CALL 中 ef_hard 的栈空间相同（均为 32 字节）。
* 因此直接用 SP 即可定位所有保存的数据，无需全局变量。
*/
.type syscall_ret_user, %function
syscall_ret_user:
#ifdef MKRTOS_USE_FPU
	TST     lr, #0x10
	IT      eq
	addeq   r0, r0, #0x48
#endif
	@ SP == SYS_CALL 中 ef_hard 压栈后的 sp（保存的基址）
	@ 计算 entry_frame_t.regs[0] = SP + 0x28
	add     r0, sp, #0x28       @ R0 = &entry_frame_t.regs[0]

	@ 还原 r4-r11，R0 += 0x20 后正好等于进入 SVC_Handler 时的原始 MSP
	ldmfd   r0!, {r4-r11}

	@ 保存原始 MSP，用于最后清理内核栈
	mov     r3, r0              @ R3 = 原始 MSP

	@ 取出 CONTROL 和原始的 EXC_RETURN
	@ 位于原始 MSP - 0x28 (= R0 - 0x28)
	sub     r1, r0, #0x28
	ldr     r2, [r1]            @ R2 = CONTROL
	ldr     lr, [r1, #4]        @ LR = 原始 EXC_RETURN

	@ 清理 MSP：恢复到进入 SVC_Handler 时的位置
	msr     MSP, r3

	@ 回到用户模式
	msr     CONTROL, r2
	CPSIE   I
	dsb
	isb
	bx      lr

/**
* void SVC_Handler(void);
* @brief SVC 异常处理入口
*
* 根据 SVC 立即数分发：
*   #128 — 系统调用入口 (SYS_CALL)
*   #1   — 系统调用退出，返回用户模式 (TO_USER)
*   #2   — 保留
*/
.global SVC_Handler
.type SVC_Handler, %function
SVC_Handler:
	CPSID   I
	TST.W   LR, #4
	ITE     EQ
	MRSEQ   R1, MSP
	MRSNE   R1, PSP
	@ 获得svc的调用号
	LDR     R2, [R1, #24]
	LDRB    R2, [R2, #-2]

	cmp     r2, #128
	beq     SYS_CALL
	cmp     r2, #1
	beq     TO_USER
	cmp     r2, #2
	b       TO_END
TO_USER:
	B       syscall_ret_user

SYS_CALL:
	@ R1 = 用户栈指针 (PSP 或 MSP)，指向硬件异常帧
	mov     r0, r1
	mrs     r1, CONTROL         @ R1 = 用户 CONTROL

	@ =============================================
	@ 在 MSP 上构建 entry_frame_t
	@ 最终布局 (低地址 → 高地址):
	@   [sp+0x00..0x1F] ef_hard        (8 字，用于异常返回)
	@   [sp+0x20..0x23] CONTROL
	@   [sp+0x24..0x27] EXC_RETURN
	@   [sp+0x28..0x47] r4-r11         (entry_frame_t.regs[8])
	@ =============================================

	@ 1) 将用户 r4-r11 保存到 MSP（不再使用 PSP，避免用户栈溢出）
	push    {r4-r11}

	@ 2) 保存 CONTROL 和原始 EXC_RETURN
	push    {r1, lr}

#ifdef MKRTOS_USE_FPU
	@ 如果支持浮点，预留惰性浮点空间
	TST     lr, #0x10
	IT      eq
	subeq   sp, sp, #0x48
#endif

	@ 3) 从用户栈加载硬件异常帧
	ldmfd   r0, {r4-r11}

	@ 4) 将硬件异常帧推入 MSP 作为 ef_hard
	stmfd   sp!, {r4-r11}

	@ 5) 修改 ef_hard，构造内核入口的异常返回帧
	@    ef_hard.lr  = syscall_exit   (偏移 0x14 = 20)
	@    ef_hard.pc  = syscall_kernel_entry (偏移 0x18 = 24)
	@    ef_hard.xpsr = 0x01000000    (偏移 0x1C = 28)
	ldr     r2, =syscall_exit
	str     r2, [sp, #20]
	ldr     r3, =syscall_kernel_entry
	str     r3, [sp, #24]
	ldr     r3, =0x01000000
	str     r3, [sp, #28]

	@ 6) 切换到特权 MSP 模式，构造 EXC_RETURN
	mrs     r1, CONTROL
	bic     r1, r1, #0x03
	msr     CONTROL, r1
	orr     lr, lr, #0x08
	bic     lr, lr, #0x04

	CPSIE   I
	dsb
	isb
	bx      lr                  @ 异常返回 → syscall_kernel_entry

TO_END:
	CPSIE   I
	bx      lr
