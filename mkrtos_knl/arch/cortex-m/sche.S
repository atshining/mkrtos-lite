	.syntax unified
	.thumb

	.global scheduler

	.global PendSV_Handler
	.type PendSV_Handler, %function
@ =====================================================================
@ PendSV_Handler — ISR 路径的上下文切换
@
@ 由 mk_thread_schedule() 在 Handler 模式（ISR）中通过写 ICSR 触发。
@ 利用硬件异常机制自动管理异常帧，BX LR 正确清除 IRQ Active。
@
@ sp_info_t 布局（8 字节对齐）：user_sp[0] knl_sp[4] ctrl_reg[8] primask[12]
@ mk_scheduler_t 布局：next_sche[0] cur_sche[4] ...
@ =====================================================================
PendSV_Handler:
		CPSID   I

		@ 读取当前栈指针
		MRS     R0, PSP
		MRS     R1, MSP

		@ 根据 EXC_RETURN bit 2 确定异常前使用的栈
		TST     LR, #4
		ITE     EQ
		MRSEQ   R3, MSP              @ 内核线程：使用 MSP
		MRSNE   R3, PSP              @ 用户线程：使用 PSP
		MOV     R2, LR               @ R2 = EXC_RETURN

		@ 首次调度检测：scheduler 尚未运行时跳过保存
		PUSH    {R4}
		LDR     R4, =scheduler
		LDR     R4, [R4]             @ 加载 next_sche（offset 0）
		CBZ     R4, 1f               @ 首次调度 → 跳过保存
		POP     {R4}

		@ 保存 R4-R11 到线程栈（硬件帧下方）
		SUB     R3, R3, #0x20
		STM     R3, {R4-R11}

		@ 更新栈指针，将调整后的值传给 schde_to
		TST     LR, #4
		ITTEE   EQ
		MSREQ   MSP, R3
		MOVEQ   R1, R3               @ 内核：ksp = 更新后的 MSP
		MSRNE   PSP, R3
		MOVNE   R0, R3               @ 用户：usp = 更新后的 PSP
		B       2f
1:
		POP     {R4}
2:
		@ 调用 schde_to(usp, ksp, exc_return)
		LDR.W   R3, =schde_to
		BLX     R3                   @ R0 = &next_th->sp

		@ 从 sp_info_t 提取下一个线程的信息
		LDRD    R1, R2, [R0]         @ R1=user_sp  R2=knl_sp
		LDR     R3, [R0, #8]         @ R3=ctrl_reg

		@ 确定基址并恢复 R4-R11
		TST     R3, #4               @ ctrl_reg bit 2: 0=MSP 1=PSP
		ITE     EQ
		MOVEQ   R0, R2               @ 内核：base = knl_sp
		MOVNE   R0, R1               @ 用户：base = user_sp
		LDM     R0, {R4-R11}
		ADDS    R0, R0, #0x20        @ R0 指向硬件帧（ef_hard）

		@ 设置两个栈指针
		MSR     MSP, R2
		MSR     PSP, R1

		@ 根据栈类型设置 SP 指向硬件帧 + CONTROL + EXC_RETURN
		TST     R3, #4
		IT      EQ
		BEQ     3f                   @ 内核线程

		@ --- 用户线程 (PSP) ---
		MSR     PSP, R0
		MOV     R1, #3               @ CONTROL = 3（非特权 + PSP）
		MSR     CONTROL, R1
		MOV     LR, R3               @ LR = EXC_RETURN
		B       4f

3:		@ --- 内核线程 (MSP) ---
		MSR     MSP, R0
		MOV     LR, R3               @ LR = EXC_RETURN
		MOV     R0, #0
		MSR     CONTROL, R0          @ CONTROL = 0（特权 + MSP）

4:		@ 异常返回：硬件弹栈 + 清除 IRQ Active
		CPSIE   I
		DSB
		ISB
		BX      LR

	.global deferred_callback_entry
	.type   deferred_callback_entry, %function

/**
 * @brief 延迟回调入口蹦床
 *
 * PendSV 异常返回后进入此处（特权 Thread MSP）。
 * R1 = 原始 PC（schde_to 写入 ef_hard.rg0[1]）。
 *
 * 调用链：蹦床 → deferred_callback_dispatch(th) → th->deferred_cb(th)
 * 若回调返回，bx r1 跳回原始 PC；若回调调用 thread_exit_arch，永不返回。
 */
deferred_callback_entry:
		PUSH    {R1, R4-R11, LR}       @ 保存原始 PC (R1) + 被调用者寄存器
		BL      mk_thread_get_current
		BL      deferred_callback_dispatch  @ R0 = mk_thread_t*
		POP     {R1, R4-R11, LR}       @ 恢复上下文
		BX      R1                      @ 跳转至原始 PC（或被回调修改的地址）
