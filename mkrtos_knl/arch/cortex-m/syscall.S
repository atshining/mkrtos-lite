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
 * SYS_CALL 已在 MSP 上保存了用户线程的 r4-r11 及 CONTROL/EXC_RETURN，
 * 并预留了 0x20 字节空间供 ef_hard 使用。
 * 异常返回后，r0-r3/r12/lr 中存有用户原始值（ef_hard 内容）。
 * 本函数负责在预留空间内构建 ef_hard 并交给 C 层。
 *
 * 所有栈偏移均以 M0（SVC_Handler 进入时的 MSP）为基准：
 *   [M0-0x48] = CONTROL
 *   [M0-0x44] = EXC_RETURN（原始）
 *   [M0-0x40..M0-0x21] = 用户 r4-r11 (entry_frame_t.regs[8])
 *   [M0-0x20..M0-0x01] = 预留区 (ef_hard 构造位置)
 *
 * r4/r5 在 ldmia 前为内核残留值，可安全用作临时寄存器。
 */
.type syscall_kernel_entry, %function
syscall_kernel_entry:
#ifdef MKRTOS_USE_FPU
	@ 计算 M0 = SP + 0x4C + fp_flag
	ldr     r4, [sp, #0]           @ fp_flag (0 = 无预留，0x48 = 有预留)
	add     r4, sp, r4
	add     r4, r4, #0x4C          @ r4 = M0
#else
	add     r4, sp, #0x48          @ r4 = M0
#endif

	@ r5 = M0 - 0x20 = ef_hard 构造位置（在预留区内）
	sub     r5, r4, #0x20

	@ 构造 ef_hard 到预留区，共 8 字：
	@   r0-r3  →  ef_hard.rg0[0..3]
	@   r12    →  ef_hard.r12
	@   lr     →  ef_hard.lr (即 syscall_exit)
	@   PC     →  ef_hard.pc
	@   xPSR   →  ef_hard.xpsr
	@ stmia 基址寄存器 r5 不在列表中，不会被覆写
	stmia   r5, {r0-r3, r12, lr}
	ldr     r1, =syscall_kernel_entry
	str     r1, [r5, #24]       @ ef_hard.pc
	ldr     r1, =0x01000000
	str     r1, [r5, #28]       @ ef_hard.xpsr

	@ entry_frame_t* = M0 - 0x40（指向 regs[0]）
	@   regs[0..7] at entry+0x00..0x1F → [M0-0x40..M0-0x21]
	@   ef_hard    at entry+0x20..0x3F → [M0-0x20..M0-0x01]
	sub     r0, r4, #0x40

	@ 还原用户 r4-r11 (位于 M0-0x40)
	@ 此后 r4/r5 恢复为用户值，不再可用作临时寄存器
	sub     r1, r4, #0x40
	ldmia   r1, {r4-r11}

	push    {lr}                @ 保存 LR (= syscall_exit)
	bl      syscall_entry
	pop     {pc}                @ 跳转到 syscall_exit → svc 1

/**
* void syscall_ret_user(void);
* @brief 回到用户模式
*
* 从 MSP 上还原用户线程的 r4-r11、CONTROL、EXC_RETURN，
* 将系统调用返回值写回用户栈帧的 R0 槽位后异常返回到用户模式。
*
* 关键不变量：执行到此处时，SP 恰好等于 SYS_CALL 中 ef_hard 压栈后
* 的 sp 值。因为 push {lr}/pop {pc} 成对、C 调用已正常返回、
* svc #1 的硬件压栈深度与 SYS_CALL 中 ef_hard 的栈空间相同（均为 32 字节）。
*
* 返回值回写逻辑：
*  - 用户使用 PSP（非特权线程）：syscall_entry() 将返回值写入 MSP 上的
*    ef_hard.rg0[0]（位于 M0-0x20），但异常返回时 CPU 从 PSP 弹出 R0。
*    必须在此处将返回值拷贝到 PSP 栈帧的 R0 位置。
*  - 用户使用 MSP（特权线程）：ef_hard 在 M0-0x20 处构建，syscall_kernel_entry
*    的 sub sp,#0x20 预留了该区域，异常返回可得到正确 R0，无需额外处理。
*
* 所有栈偏移均以 M0 为基准：
*   [M0-0x48] = CONTROL
*   [M0-0x44] = EXC_RETURN（原始）
*   [M0-0x40] = regs[0]（用户 r4）
*   [M0-0x20] = ef_hard.rg0[0]（系统调用返回值）
*/
.type syscall_ret_user, %function
syscall_ret_user:
#ifdef MKRTOS_USE_FPU
	@ 计算 M0 = SP + 0x6C + fp_flag
	ldr     r3, [sp, #0x20]        @ fp_flag (0 或 0x48)
	add     r3, sp, r3
	add     r3, r3, #0x6C          @ r3 = M0
#else
	add     r3, sp, #0x68          @ r3 = M0
#endif

	@ 将返回值写回用户栈帧的 R0 位置
	sub     r1, r3, #0x20          @ r1 = &ef_hard.rg0[0] (= M0-0x20)
	ldr     r0, [r1, #0]           @ r0 = 返回值
	mrs     r1, psp                @ r1 = 用户 PSP（内核从未修改）
	str     r0, [r1, #0]           @ 写入用户栈硬件帧的 R0 槽位
	@ 还原 r4-r11 (位于 M0-0x40)
	sub     r0, r3, #0x40          @ r0 = &regs[0]
	ldmfd   r0!, {r4-r11}          @ r0 += 0x20 → r0 = M0-0x20

	@ 取出 CONTROL 和原始的 EXC_RETURN (位于 M0-0x48 和 M0-0x44)
	sub     r1, r3, #0x48
	ldr     r2, [r1]               @ r2 = CONTROL
	ldr     lr, [r1, #4]           @ lr = 原始 EXC_RETURN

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
*/
.global SVC_Handler
.type SVC_Handler, %function
SVC_Handler:
	CPSID   I
	TST.W   LR, #4
	MRSEQ   R1, MSP
	MRSNE   R1, PSP
	@ 获得svc的调用号
	LDR     R2, [R1, #24]          @ R2 = 硬件压栈的 PC
	LDRB    R2, [R2, #-2]          @ R2 = SVC 立即数字节

	cmp     r2, #128
	beq     SYS_CALL
	cmp     r2, #1
	beq     TO_USER
	@ 未识别的 SVC 号：直接返回
	b       TO_END
TO_USER:
	B       syscall_ret_user

SYS_CALL:
	@ R1 = 用户栈指针 (PSP 或 MSP)，指向硬件异常帧
	mov     r0, r1                  @ R0 = 用户栈指针
	mrs     r1, CONTROL             @ R1 = 用户 CONTROL

	@ =============================================
	@ 在 MSP 上构建 entry_frame_t。
	@ 先预留 0x20 字节，确保 syscall_kernel_entry 构建 ef_hard
	@ 时不会访问栈顶之上。所有数据保存位置均以 M0（当前 MSP）为基准：
	@
	@   [M0-0x20..M0-0x01] 预留区（供 kernel_entry 构建 ef_hard）
	@   [M0-0x40..M0-0x21] 用户 r4-r11 (entry_frame_t.regs[8])
	@   [M0-0x48]           CONTROL
	@   [M0-0x44]           EXC_RETURN（原始）
	@
	@  ef_hard 在 stmfd 后位于 SP 处，异常返回时被硬件弹出。
	@ =============================================

	@ 1) 预留 ef_hard 空间，防止 syscall_kernel_entry 越栈访问
	sub     sp, sp, #0x20

	@ 2) 将用户 r4-r11 保存到 MSP
	@    SVC_Handler 未修改 r4-r11，此处保存的即为用户原值
	push    {r4-r11}

	@ 3) 保存 CONTROL 和原始 EXC_RETURN
	push    {r1, lr}

#ifdef MKRTOS_USE_FPU
	@ 4) FPU 惰性上下文处理：
	@    若用户尚未使用 FPU（bit 4 = 0），硬件未压栈扩展帧，
	@    但我们需要预留 0x48 字节空间以备后续惰性保存。
	@    将预留量保存为标志字，供返回路径计算 M0 偏移。
	mov     r3, #0                  @ 默认：无预留
	tst     lr, #0x10              @ 检查原始 EXC_RETURN bit 4
	subeq   sp, sp, #0x48          @ 分配 FPU 预留空间
	moveq   r3, #0x48              @ 记录预留量
	push    {r3}                   @ 保存 FPU 偏移标志字
#endif

	@ 5) 从用户栈加载硬件异常帧 (R0-R3, R12, LR, PC, xPSR)
	ldmfd   r0, {r4-r11}

	@ 6) 将硬件异常帧推入 MSP 作为 ef_hard（用于异常返回）
	stmfd   sp!, {r4-r11}

	@ 7) 修改 ef_hard，构造内核入口的异常返回帧
	@    ef_hard.lr   = syscall_exit
	@    ef_hard.pc   = syscall_kernel_entry
	@    ef_hard.xpsr = 0x01000000
	ldr     r2, =syscall_exit
	str     r2, [sp, #20]
	ldr     r3, =syscall_kernel_entry
	str     r3, [sp, #24]
	ldr     r3, =0x01000000
	str     r3, [sp, #28]

	@ 8) 切换到特权 MSP 模式，构造 EXC_RETURN
	mrs     r1, CONTROL
	bic     r1, r1, #0x03           @ 清除 nPRIV 和 SPSEL → 特权 MSP
	msr     CONTROL, r1
	orr     lr, lr, #0x08           @ 返回 Thread 模式
	bic     lr, lr, #0x04           @ 使用标准帧（无 FPU 扩展帧）

	CPSIE   I
	dsb
	isb
	bx      lr                      @ 异常返回 → syscall_kernel_entry

TO_END:
	CPSIE   I
	bx      lr
