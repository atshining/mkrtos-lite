	.syntax unified
	@ .cpu cortex-m3
	.thumb

	.global scheduler

	@ -------------------------------------------------------------------
	@ thread_sche_arch_direct 使用的临时全局变量：
	@ 用于打破上下文恢复时的 14 寄存器 / 16 值的死锁。
	@ 仅在关中断下访问，无并发风险。
	@ -------------------------------------------------------------------
		.section .bss.__sche_direct
		.align 2
		.global __sche_direct_base_save
		.global __sche_direct_ctrl_save
		.global __sche_direct_primask_save
	__sche_direct_base_save:
		.space 4           @ 恢复期间暂存 entry_frame_t *base
	__sche_direct_ctrl_save:
		.space 4           @ 恢复期间暂存 ctrl_reg
	__sche_direct_primask_save:
		.space 4           @ 恢复期间暂存 primask

		.text

	@ .global PendSV_Handler
	@ .type PendSV_Handler, %function
	@ PendSV_Handler:
	@ 	CPSID   I

	@ 	// psp和msp作为任务切换的参数
	@ 	MRS R0,PSP
	@ 	MRS R1,MSP

	@ 	// 获取当前堆栈指针
	@ 	TST LR,#4
	@ 	MRSEQ r3, MSP
	@ 	MRSNE r3, PSP
	@ 	mov r2, lr

	@ 	push {r4}
	@ 	ldr r4, =scheduler
	@ 	ldr r4, [r4]
	@ 	//! next_sche为零时，不保存r4-r11，立刻调度一次
	@ 	CBZ r4, thread_sche
	@ 	pop {r4}
	@ 	SUB R3, R3, #0x20 //R3 -= 32
	@ 	STM R3, {R4-R11} //把r4-r11保存到使用的栈中去

	@ 	//将更改的值放回要传的参数中去
	@ 	TST LR,#4
	@ 	MSREQ MSP, r3
	@ 	MOVEQ r1,r3
	@ 	MSRNE PSP, r3
	@ 	MOVNE r0,r3
	@ 	b thread_sche_next
	@ thread_sche:
	@ 	pop {r4}
	@ thread_sche_next:
	@ 	// r0:psp r1:msp r2:(lr 返回后的状态)
	@ 	LDR.w r3,=schde_to
	@  	BLX r3
	@ 	//取得下一个任务的参数 r1 psp r2 msp
	@ 	lDRD r1,r2,[r0]
	@ 	//获得返回的LR值
	@ 	LDR r3,[R0,#8]

	@ 	TST r3,#4				//检测使用的寄存器
	@ 	MOVEQ R0,R2
	@ 	MOVNE R0,R1				//不等于零则使用psp
	@ 	LDM r0, {R4-R11} 		//恢复新的r4-r11的值
	@ 	ADDS r0, r0, #0x20 		//R0 += 0x20

	@ 	//保存栈的值回去
	@ 	MSR MSP,R2
	@ 	MSR PSP,R1

	@ 	//等于一跳转到用户模式
	@ 	TST r3,#4				//检测使用的寄存器
	@ 	BEQ super_mode//psp模式则跳转
	@ 	B user_mode
	@ user_mode:
	@ 	//psp模式则保存
	@ 	MSR PSP, r0
	@ 	//切换到用户线程模式
	@ 	MOV R1,#3
	@ 	MSR CONTROL, R1
	@ 	//lr 的第2位为1时自动切换到PSP
	@ 	MOV LR,r3
	@ 	B to_ret

	@ super_mode: //更新下msp的值
	@ 	MSR MSP,R0
	@ 	MOV LR,r3
	@ 	//内核线程，设置为特权模式
	@ 	MOV R0,#0
	@ 	MSR CONTROL, R0
	@ to_ret:
	@ 	CPSIE I
	@ 	DSB
	@ 	ISB
	@ 	BX 	LR

	@ =====================================================================
	@ void thread_sche_arch_direct(void);
	@
	@ 直接（非 PendSV）上下文切换，可在线程模式下从 C 代码调用。
	@ 必须在关中断下调用（cpulock 已持有）。
	@ 使用 __attribute__((naked))，无编译器生成的序言/尾声。
	@
	@ 保存当前线程的完整上下文为 entry_frame_t，调用 schde_to()
	@ 选择下一个线程，然后恢复下一个线程的完整上下文并跳转过去。
	@ 不会返回到调用者。
	@
	@ 保存的帧布局与 PendSV 创建的完全一致，因此线程可以
	@ 由一条路径保存、另一条路径恢复。
	@
	@ 寄存器压力：需要保存 14 个 GPR（R0-R12, LR）加上 xPSR
	@ （共 15 个值），但只有 14 个寄存器可用。
	@ 两个 .bss 全局变量用于打破恢复时的死锁。
	@ =====================================================================
		.global thread_sche_arch_direct
		.type thread_sche_arch_direct, %function
	thread_sche_arch_direct:
		@ CPSID   I                       @ 双重保险（调用者已关中断）

		@ ---------------------------------------------------------------
		@ 阶段 1 — 保存当前上下文
		@ ---------------------------------------------------------------

		@ 1a. 将被调用者保存寄存器压入当前栈，释放它们作为暂存器
		@     用于捕获易失状态。
		PUSH    {R4-R11}                @ SP -= 32; 原始 R4-R11 已入栈

		@ 1b. 将易失寄存器捕获到已释放的 R4-R11 中。
		MOV     R4, R0                  @ R4 = 保存的 R0
		MOV     R5, R1                  @ R5 = 保存的 R1
		MOV     R6, R2                  @ R6 = 保存的 R2
		MOV     R7, R3                  @ R7 = 保存的 R3
		MOV     R8, R12                 @ R8 = 保存的 R12
		MOV     R9, LR                  @ R9 = 返回地址 -> 保存的 PC
		MRS     R10, APSR               @ R10 = xPSR
		ORR     R10, R10, #0x01000000   @ 确保 Thumb 位置位
		MRS     R11, CONTROL            @ R11 = 保存的 CONTROL

		@ 1c. 读取当前活动 SP（在 PUSH 之后）。
		MRS     R12, MSP
		@ R12 = 当前 SP（已因 PUSH 递减了 32）

		@ 1d. 首次切换检查：如果 scheduler->cur_sche 为 NULL，
		@     则没有当前线程需要保存。
		LDR     R0, =scheduler
		LDR     R0, [R0]                @ R0 = scheduler.cur_sche
		CBZ     R0, call_schde_to_direct

		@ 1e. 在当前线程的栈上构建 entry_frame_t。
		@     已入栈的 R4-R11 位于 [R12 .. R12+0x1C]。
		@     我们想要:  regs[8]  位于 [R12-0x20 .. R12-0x04]
		@               ef_hard  位于 [R12      .. R12+0x1C]
		@     所以我们将已压入的值向下平移 0x20（如果有 FPU 则再加 0x48）。
		@
		@     启用 FPU 时的完整帧布局（与 PendSV 扩展帧一致）：
		@       [base+0x00..0x1F] = regs[8]   (R4-R11)
		@       [base+0x20..0x3F] = ef_hard   (R0-R3,R12,LR,PC,xPSR)
		@       [base+0x40..0x7F] = S0-S15    (FPU 寄存器, 64 字节)
		@       [base+0x80..0x83] = FPSCR
		@       [base+0x84..0x87] = (填充)
	#ifdef MKRTOS_USE_FPU
		TST     R11, #4                 @ FPCA (CONTROL 位 2)
		SUBEQ   R12, R12, #0x20        @ 无 FPU: base = SP - 0x20
		SUBNE   R12, R12, #0x68        @ 有 FPU: base = SP - 0x68
		@ 将已压入的 R4-R11 从 [base+偏移..base+偏移+0x1C] 拷贝到 [base..base+0x1C]。
		ADDEQ   R1, R12, #0x20         @ 无 FPU: 源地址 = base+0x20
		ADDNE   R1, R12, #0x68         @ 有 FPU: 源地址 = base+0x68
	#else
		SUB     R12, R12, #0x20        @ R12 = base = SP - 0x20
		ADD     R1, R12, #0x20         @ R1 = 源地址
	#endif
		@ R0-R3 作为暂存器空闲（原始值已捕获到 R4-R7 中）。
		MOV     R2, R12                 @ R2 = 目标地址
		LDM     R1!, {R0, R3}
		STM     R2!, {R0, R3}
		LDM     R1!, {R0, R3}
		STM     R2!, {R0, R3}
		LDM     R1!, {R0, R3}
		STM     R2!, {R0, R3}
		LDM     R1!, {R0, R3}
		STM     R2!, {R0, R3}           @ R2 = base + 0x20

		@ 将 ef_hard 写入 [base+0x20..base+0x3C]。
		@ 已捕获: R4-R7=保存的_R0..R3, R8=保存的_R12, R9=返回地址,
		@          R10=xPSR。
		STM     R2!, {R4-R7}            @ rg0[0..3]; R2 -> base+0x30
		STM     R2!, {R8, R9}           @ r12, lr;   R2 -> base+0x38
		STM     R2,  {R9, R10}          @ pc, xpsr  (无回写)

	#ifdef MKRTOS_USE_FPU
		@ 1e2. 如果 FPU 处于活跃状态，将 FPU 寄存器保存到 entry_frame_t 上方。
		@       VSTM 会在硬件延迟保存时触发惰性保存。
		TST     R11, #4
		BEQ     no_fpu_save_direct
		ADD     R2, R12, #0x40         @ R2 = base + 0x40 (FPU 区域)
		VSTM    R2, {S0-S15}           @ 16 × 4 = 64 字节
		VMRS    R0, FPSCR
		STR     R0, [R2, #0x40]        @ FPSCR 位于 [base+0x80]
	no_fpu_save_direct:
	#endif

		@ 1f. 更新活动 SP 指向 entry_frame_t 基址。
		MSR     MSP, R12                @ 内核: MSP = base

		@ ---------------------------------------------------------------
		@ 阶段 2 — 调用 schde_to()
		@ ---------------------------------------------------------------
	call_schde_to_direct:
		MRS     R0, PSP                 @ 参数0 = PSP
		MRS     R1, MSP                 @ 参数1 = MSP

		@ 构造 ctrl_reg。直接切换仅处理内核线程，始终使用特权 MSP。
		@ MVN ~6 = 0xFFFFFFF9（特权模式，返回到 MSP）
		MVN     R2, #6                  @ ctrl_reg = 0xFFFFFFF9
	#ifdef MKRTOS_USE_FPU
		@ 如果 FPCA 被置位，说明 FPU 上下文已保存。
		@ 清除位 4 以指示扩展帧（0 → FPU 上下文存在）。
		TST     R11, #4
		BICNE   R2, R2, #0x10
	#endif

		LDR.W   R3, =schde_to
		BLX     R3                      @ R0 = &next_th->sp (sp_info_t *)

		@ ---------------------------------------------------------------
		@ 阶段 3 — 恢复下一个上下文
		@ ---------------------------------------------------------------

		@ 3a. 从返回的指针中提取 sp_info_t。
		LDRD    R1, R2, [R0]            @ R1 = user_sp, R2 = knl_sp
		LDR     R3, [R0, #8]            @ R3 = ctrl_reg
		LDR     R12, [R0, #12]          @ R12 = primask
		@ 将 primask 延迟到所有状态就绪后再恢复，避免中途中断破坏上下文。
		LDR     R0, =__sche_direct_primask_save
		STR     R12, [R0]               @ 暂存 primask

		@ 3b. 暂存寄存器重载后还需要用到的值。
		LDR     R12, =__sche_direct_ctrl_save
		STR     R3, [R12]               @ 保存 ctrl_reg

		@ 3c. 确定基址（指向下一个线程 entry_frame_t 的指针）。
		@      直接切换仅处理内核线程，始终使用 MSP (knl_sp)。
		MOV     R0, R2                  @ base = knl_sp

		LDR     R12, =__sche_direct_base_save
		STR     R0, [R12]               @ 保存 base

		@ 3d. 设置两个栈指针，然后将活动栈指针覆盖为
		@     指向完整帧之后的位置。启用 FPU 时帧会扩展 0x48
		@     （S0-S15 + FPSCR + 填充）。
		MSR     MSP, R2
		MSR     PSP, R1

		@ 注意：直接切换路径不做清理 —— 在此处压入下一个线程的栈
		@ 会留下 PendSV 恢复路径无法处理的偏移量，导致栈未对齐。
		@ 死亡线程的清理仅在 PendSV 路径中完成。

	#ifdef MKRTOS_USE_FPU
		@ 帧大小: 有 FPU 时为 0x88（ctrl_reg 位 4 = 0），无 FPU 时为 0x40
		TST     R3, #0x10
		ADDEQ   R2, R0, #0x88           @ 有 FPU: SP = base + 0x88
		ADDNE   R2, R0, #0x40           @ 无 FPU: SP = base + 0x40
	#else
		ADD     R2, R0, #0x40           @ SP = base + sizeof(entry_frame_t)
	#endif
		@      直接切换仅处理内核线程，始终更新 MSP。
		MSR     MSP, R2                 @ MSP = base + frame_size

		@ 3e. 从 regs[8] 中恢复被调用者保存寄存器 R4-R11。
		@     R8-R11 之后不会再被触碰，无需重载。
		LDM     R0, {R4-R11}

		@ 3f. 加载 ef_hard 各字段。R0 = base; R1-R3 空闲。
		@     将 saved_LR 加载到 LR，将 saved_PC 暂存到栈上用于 POP {PC}。
		LDR     R12, [R0, #0x30]        @ R12 = saved_R12  (完成)
		LDR     R3,  [R0, #0x2C]        @ R3  = saved_R3   (完成)
		LDR     LR,  [R0, #0x34]        @ LR  = saved_LR   (完成)
		LDR     R1,  [R0, #0x38]        @ R1  = saved_PC   (临时)
		PUSH    {R1}                     @ 将 saved_PC 暂存到新栈上
		LDR     R1,  [R0, #0x3C]        @ R1  = saved_xPSR (临时)
		MSR     APSR_nzcvq, R1           @ 恢复 APSR

		LDR     R1,  [R0, #0x24]        @ R1  = saved_R1   (完成)
		LDR     R2,  [R0, #0x28]        @ R2  = saved_R2   (完成)
		LDR     R0,  [R0, #0x20]        @ R0  = saved_R0   (完成; base 丢失)

		@ 现在 R0-R3,R12,LR 均已正确。R4-R11 已通过 LDM 恢复。
		@ 仅有 R1 和 R2 会在下面的 CONTROL 设置中被破坏。

		@ 3g. 为新线程设置 CONTROL 寄存器。
		@      直接切换仅处理内核线程，始终使用特权 MSP 模式。
		@      FPCA（位 2）在 FPU 上下文存在时置位（ctrl_reg 位 4 = 0）。
		MOV     R1, #0                  @ CONTROL = 0 (特权 MSP)
	#ifdef MKRTOS_USE_FPU
		LDR     R2, =__sche_direct_ctrl_save
		LDR     R2, [R2]                @ R2 = ctrl_reg
		TST     R2, #0x10               @ FPU 上下文是否存在?
		ORREQ   R1, R1, #4              @ 设置 FPCA (CONTROL 位 2)
	#endif
		MSR     CONTROL, R1

	#ifdef MKRTOS_USE_FPU
		@ 如果下一个线程有 FPU 上下文，恢复 FPU 寄存器。
		@ R2 仍保存着上面测试过的 ctrl_reg。
		TST     R2, #0x10
		BNE     no_fpu_restore_direct

		@ FPU 帧位于 [base+0x40..base+0x87]（entry_frame_t 上方）
		LDR     R2, =__sche_direct_base_save
		LDR     R2, [R2]                @ R2 = base（破坏 saved_R2）
		ADD     R2, R2, #0x40           @ R2 = &FPU_area
		VLDM    R2, {S0-S15}            @ 恢复 S0-S15（64 字节）
		LDR     R1, [R2, #0x40]         @ FPSCR 位于 [base+0x80]
		VMSR    FPSCR, R1

	no_fpu_restore_direct:
	#endif

		@ 3h. 从帧中重载 R1 和 R2（在 3g 阶段被破坏）。
		LDR     R2, =__sche_direct_base_save
		LDR     R2, [R2]                @ R2 = base（破坏 saved_R2）
		LDR     R1, [R2, #0x24]        @ R1 = saved_R1  (完成)
		LDR     R2, [R2, #0x28]        @ R2 = saved_R2  (完成)

		@ 3i. 恢复新线程的 PRIMASK，然后跳转。
		@     所有状态已就绪，此时开中断是安全的。
		PUSH    {R2}                     @ 暂存 saved_R2
		LDR     R2, =__sche_direct_primask_save
		LDR     R2, [R2]                @ R2 = 新线程的 primask
		MSR     PRIMASK, R2             @ 恢复 PRIMASK
		POP     {R2}                    @ 恢复 saved_R2
		DSB
		ISB
		POP     {PC}                    @ 跳转到 saved_PC（LR = saved_LR）

		.size thread_sche_arch_direct, .-thread_sche_arch_direct
