.syntax unified
@ .cpu cortex-m3
.thumb

.global mpu_switch_to
.global scheduler

@ -------------------------------------------------------------------
@ Scratch globals for thread_sche_arch_direct: used to break
@ 14-register / 16-value deadlock during context restore.
@ Only accessed with interrupts disabled — no concurrency risk.
@ -------------------------------------------------------------------
	.section .bss.__sche_direct
	.align 2
	.global __sche_direct_base_save
	.global __sche_direct_ctrl_save
__sche_direct_base_save:
	.space 4           @ holds entry_frame_t *base during restore
__sche_direct_ctrl_save:
	.space 4           @ holds ctrl_reg during restore

	.text

.global PendSV_Handler
.type PendSV_Handler, %function
PendSV_Handler:
	CPSID   I

	// psp和msp作为任务切换的参数
	MRS R0,PSP
	MRS R1,MSP

	// 如果不是第一次调度了，则保存r4-r11到栈内
	TST LR,#4
	ITE EQ
	MRSEQ r3, MSP
	MRSNE r3, PSP
	mov r2, lr

	push {r4}
	ldr r4, =scheduler
	ldr r4, [r4]
	//! next_sche为零时，立刻调度一次，不保存r4-r11
	CBZ r4, thread_sche
	pop {r4}
	SUB R3, R3, #0x20 //R3 -= 32
	STM R3, {R4-R11}

	//将更改的值放回要传的参数中去
	TST LR,#4
	ITTEE EQ
	MSREQ MSP, r3
	MOVEQ r1,r3
	MSRNE PSP, r3
	MOVNE r0,r3
	b thread_sche_next
thread_sche:
	pop {r4}
thread_sche_next:
	// r0:psp r1:msp r2:(0为msp 1 psp)
	LDR.w r3,=schde_to
	BLX r3
	//取得下一个任务的参数 r1 psp r2 msp
	lDRD r1,r2,[r0]
	//用户使用的栈类型r3 0为msp 1为ps
	LDR r3,[R0,#8]

	TST r3,#4				//检测使用的寄存器
	ITE EQ
	MOVEQ R0,R2
	MOVNE R0,R1				//不等于零则使用psp
	LDM r0, {R4-R11} 		//恢复新的r4-r11的值
	ADDS r0, r0, #0x20 		//R0 += 0x20

	//保存栈的值回去
	MSR MSP,R2
	MSR PSP,R1

	//等于一跳转到用户模式
	@ CMP r3,#1
	TST r3,#4				//检测使用的寄存器
	IT EQ
	BEQ super_mode//psp模式则跳转
	B user_mode
user_mode:
	//psp模式则保存
	MSR PSP, r0
	//切换到用户线程模式
	MOV R1,#3
	MSR CONTROL, R1
	//lr 的第2位为1时自动切换到PSP
	MOV LR,r3
	B to_ret

super_mode: //更新下msp的值
	MSR MSP,R0
	MOV LR,r3
	//内核线程，设置为特权模式
	MOV R0,#0
	MSR CONTROL, R0
to_ret:
	CPSIE I
	DSB
	ISB
	BX 	LR


@ =====================================================================
@ void thread_sche_arch_direct(void);
@
@ Direct (non-PendSV) context switch callable from C in thread mode.
@ MUST be called with interrupts disabled (cpulock already held).
@ Uses __attribute__((naked)) — no compiler prologue/epilogue.
@
@ Saves the FULL context of the current thread as an entry_frame_t,
@ calls schde_to() to select the next thread, then restores the next
@ thread's full context and jumps to it.  Does NOT return to caller.
@
@ The saved frame layout is identical to what PendSV creates, so
@ threads can be saved by one path and restored by the other.
@
@ Register pressure: we have 14 GPRs (R0-R12, LR) plus xPSR to save
@ (15 values), but only 14 registers.  Two .bss globals break the
@ deadlock during restore.
@ =====================================================================
	.global thread_sche_arch_direct
	.type thread_sche_arch_direct, %function
thread_sche_arch_direct:
	@ CPSID   I                       @ double-insurance

	@ ---------------------------------------------------------------
	@ PHASE 1 — Save current context
	@ ---------------------------------------------------------------

	@ 1a. Push callee-saved regs onto current stack, freeing them
	@     as scratch for capturing volatile state.
	PUSH    {R4-R11}                @ SP -= 32; original R4-R11 on stack

	@ 1b. Capture volatile regs into now-free R4-R11.
	MOV     R4, R0                  @ R4 = saved R0
	MOV     R5, R1                  @ R5 = saved R1
	MOV     R6, R2                  @ R6 = saved R2
	MOV     R7, R3                  @ R7 = saved R3
	MOV     R8, R12                 @ R8 = saved R12
	MOV     R9, LR                  @ R9 = return address -> saved PC
	MRS     R10, APSR               @ R10 = xPSR
	ORR     R10, R10, #0x01000000   @ Ensure Thumb bit set
	MRS     R11, CONTROL            @ R11 = saved CONTROL

	@ 1c. Read active SP (after PUSH).
	TST     R11, #2                 @ SPSEL: 0=MSP, 1=PSP
	ITE     EQ
	MRSEQ   R12, MSP
	MRSNE   R12, PSP
	@ R12 = current SP (already decremented by 32 from PUSH)

	@ 1d. First-switch check: if scheduler->cur_sche is NULL,
	@     there is no current thread to save.
	LDR     R0, =scheduler
	LDR     R0, [R0]                @ R0 = scheduler.cur_sche
	CBZ     R0, call_schde_to_direct

	@ 1e. Build entry_frame_t on this thread's stack.
	@     Pushed R4-R11 are at [R12 .. R12+0x1C].
	@     We want: regs[8]  at [R12-0x20 .. R12-0x04]
	@              ef_hard  at [R12      .. R12+0x1C]
	@     So we shift the pushed values down by 0x20 (plus 0x48 if FPU).
	@
	@     With FPU, the full frame layout (matching PendSV extended frame):
	@       [base+0x00..0x1F] = regs[8]   (R4-R11)
	@       [base+0x20..0x3F] = ef_hard   (R0-R3,R12,LR,PC,xPSR)
	@       [base+0x40..0x7F] = S0-S15    (FPU regs, 64 bytes)
	@       [base+0x80..0x83] = FPSCR
	@       [base+0x84..0x87] = (padding)
#ifdef MKRTOS_USE_FPU
	TST     R11, #4                 @ FPCA (CONTROL bit 2)
	ITE     EQ
	SUBEQ   R12, R12, #0x20        @ No FPU: base = SP - 0x20
	SUBNE   R12, R12, #0x68        @ FPU:    base = SP - 0x68
	@ Copy pushed R4-R11 from [base+shift..base+shift+0x1C] to [base..base+0x1C].
	ITE     EQ
	ADDEQ   R1, R12, #0x20         @ No FPU: source at base+0x20
	ADDNE   R1, R12, #0x68         @ FPU:    source at base+0x68
#else
	SUB     R12, R12, #0x20        @ R12 = base = SP - 0x20
	ADD     R1, R12, #0x20         @ R1 = source
#endif
	@ R0-R3 are free as scratch (original values captured in R4-R7).
	MOV     R2, R12                 @ R2 = dest
	LDM     R1!, {R0, R3}
	STM     R2!, {R0, R3}
	LDM     R1!, {R0, R3}
	STM     R2!, {R0, R3}
	LDM     R1!, {R0, R3}
	STM     R2!, {R0, R3}
	LDM     R1!, {R0, R3}
	STM     R2!, {R0, R3}           @ R2 = base + 0x20

	@ Write ef_hard at [base+0x20..base+0x3C].
	@ Captured: R4-R7=saved_R0..R3, R8=saved_R12, R9=return_addr,
	@           R10=xPSR.
	STM     R2!, {R4-R7}            @ rg0[0..3]; R2 -> base+0x30
	STM     R2!, {R8, R9}           @ r12, lr;   R2 -> base+0x38
	STM     R2,  {R9, R10}          @ pc, xpsr  (no writeback)

#ifdef MKRTOS_USE_FPU
	@ 1e2. If FPU active, save FPU registers above entry_frame_t.
	@       VSTM triggers lazy-save if hardware deferred it.
	TST     R11, #4
	BEQ     no_fpu_save_direct
	ADD     R2, R12, #0x40         @ R2 = base + 0x40 (FPU area)
	VSTM    R2, {S0-S15}           @ 16 × 4 = 64 bytes
	VMRS    R0, FPSCR
	STR     R0, [R2, #0x40]        @ FPSCR at [base+0x80]
no_fpu_save_direct:
#endif

	@ 1f. Update active SP to point to entry_frame_t base.
	TST     R11, #2
	ITE     EQ
	MSREQ   MSP, R12                @ kernel: MSP = base
	MSRNE   PSP, R12                @ user:   PSP = base

	@ ---------------------------------------------------------------
	@ PHASE 2 — Call schde_to()
	@ ---------------------------------------------------------------
call_schde_to_direct:
	MRS     R0, PSP                 @ arg0 = PSP
	MRS     R1, MSP                 @ arg1 = MSP

	@ Build ctrl_reg (EXC_RETURN-like) from saved CONTROL.
	@ Kernel (SPSEL=0): 0xFFFFFFF9  (privileged, return to MSP)
	@ User   (SPSEL=1): 0xFFFFFFFD  (unprivileged, return to PSP)
	@ Use MVN: ~6 = 0xFFFFFFF9, ~2 = 0xFFFFFFFD
	TST     R11, #2
	ITE     EQ
	MVNEQ   R2, #6                  @ 0xFFFFFFF9 = ~6
	MVNNE   R2, #2                  @ 0xFFFFFFFD = ~2
#ifdef MKRTOS_USE_FPU
	@ If FPCA was set, FPU context was saved.  Clear bit 4 to
	@ indicate extended frame (0 → FPU context present).
	TST     R11, #4
	IT      NE
	BICNE   R2, R2, #0x10
#endif

	LDR.W   R3, =schde_to
	BLX     R3                      @ R0 = &next_th->sp (sp_info_t *)

	@ ---------------------------------------------------------------
	@ PHASE 3 — Restore next context
	@ ---------------------------------------------------------------

	@ 3a. Extract sp_info_t from returned pointer.
	LDRD    R1, R2, [R0]            @ R1 = user_sp, R2 = knl_sp
	LDR     R3, [R0, #8]            @ R3 = ctrl_reg
	LDR     R12, [R0, #12]          @ R12 = primask
	MSR     PRIMASK, R12            @ restore PRIMASK for new thread

	@ 3b. Stash values we'll need after registers are reloaded.
	LDR     R12, =__sche_direct_ctrl_save
	STR     R3, [R12]               @ save ctrl_reg

	@ 3c. Determine base (pointer to next thread's entry_frame_t).
	TST     R3, #4                  @ bit 2: 0=MSP(kernel), 1=PSP(user)
	ITE     EQ
	MOVEQ   R0, R2                  @ kernel: base = knl_sp
	MOVNE   R0, R1                  @ user:   base = user_sp

	LDR     R12, =__sche_direct_base_save
	STR     R0, [R12]               @ save base

	@ 3d. Set both stack pointers, then override the active one
	@     to point past the full frame.  With FPU the frame is
	@     extended by 0x48 (S0-S15 + FPSCR + padding).
	MSR     MSP, R2
	MSR     PSP, R1

	@ NOTE: no cleanup on direct-switch path — pushing to the next
	@ thread's stack here would leave an offset that PendSV restore
	@ does not account for, causing stack misalignment.
	@ Dying-thread cleanup happens exclusively in PendSV path.

#ifdef MKRTOS_USE_FPU
	@ Frame size: 0x88 with FPU (ctrl_reg bit 4 = 0), 0x40 without
	TST     R3, #0x10
	ITE     EQ
	ADDEQ   R2, R0, #0x88           @ FPU: SP = base + 0x88
	ADDNE   R2, R0, #0x40           @ No FPU: SP = base + 0x40
#else
	ADD     R2, R0, #0x40           @ SP = base + sizeof(entry_frame_t)
#endif
	TST     R3, #4
	ITE     EQ
	MSREQ   MSP, R2                 @ kernel: MSP = base + frame_size
	MSRNE   PSP, R2                 @ user:   PSP = base + frame_size

	@ 3e. Restore callee-saved registers R4-R11 from regs[8].
	@     R8-R11 will NOT be touched again below — no need to reload.
	LDM     R0, {R4-R11}

	@ 3f. Load ef_hard fields.  R0 = base; R1-R3 are free.
	@     Load saved_LR into LR and stash saved_PC on stack for POP {PC}.
	LDR     R12, [R0, #0x30]        @ R12 = saved_R12  (done)
	LDR     R3,  [R0, #0x2C]        @ R3  = saved_R3   (done)
	LDR     LR,  [R0, #0x34]        @ LR  = saved_LR   (done)
	LDR     R1,  [R0, #0x38]        @ R1  = saved_PC   (temp)
	PUSH    {R1}                     @ stash saved_PC on new stack
	LDR     R1,  [R0, #0x3C]        @ R1  = saved_xPSR (temp)
	MSR     APSR_nzcvq, R1           @ restore APSR

	LDR     R1,  [R0, #0x24]        @ R1  = saved_R1   (done)
	LDR     R2,  [R0, #0x28]        @ R2  = saved_R2   (done)
	LDR     R0,  [R0, #0x20]        @ R0  = saved_R0   (done; base lost)

	@ Now R0-R3,R12,LR are all correct. R4-R11 correct from LDM.
	@ Only R1 and R2 will be clobbered below during CONTROL setup.

	@ 3g. Set CONTROL register for the new thread.
	@     This MUST be the last privileged operation if switching to
	@     user mode (PSP / unprivileged).
	@     FPCA (bit 2) is set if FPU context present (ctrl_reg bit 4 = 0).
	LDR     R1, =__sche_direct_ctrl_save
	LDR     R1, [R1]                @ R1 = ctrl_reg (clobbers saved_R1)
	TST     R1, #4                  @ SPSEL
	ITE     EQ
	MOVEQ   R1, #0                  @ kernel: CONTROL = 0 (priv MSP)
	MOVNE   R1, #3                  @ user:   CONTROL = 3 (unpriv PSP)
#ifdef MKRTOS_USE_FPU
	LDR     R2, =__sche_direct_ctrl_save
	LDR     R2, [R2]                @ R2 = ctrl_reg
	TST     R2, #0x10               @ FPU context present?
	IT      EQ
	ORREQ   R1, R1, #4              @ Set FPCA (CONTROL bit 2)
#endif
	MSR     CONTROL, R1

#ifdef MKRTOS_USE_FPU
	@ Restore FPU registers if the next thread has FPU context.
	@ R2 still holds ctrl_reg from the test above.
	TST     R2, #0x10
	BNE     no_fpu_restore_direct

	@ FPU frame is at [base+0x40..base+0x87] (above entry_frame_t)
	LDR     R2, =__sche_direct_base_save
	LDR     R2, [R2]                @ R2 = base (clobbers saved_R2)
	ADD     R2, R2, #0x40           @ R2 = &FPU_area
	VLDM    R2, {S0-S15}            @ Restore S0-S15 (64 bytes)
	LDR     R1, [R2, #0x40]         @ FPSCR at [base+0x80]
	VMSR    FPSCR, R1

no_fpu_restore_direct:
#endif

	@ 3h. Reload R1 and R2 from the frame (clobbered during 3g).
	LDR     R2, =__sche_direct_base_save
	LDR     R2, [R2]                @ R2 = base (clobbers saved_R2)
	LDR     R1, [R2, #0x24]        @ R1 = saved_R1  (done)
	LDR     R2, [R2, #0x28]        @ R2 = saved_R2  (done)

	@ 3i. All 14 GPRs + xPSR are now correct.  POP saved_PC → PC.
	@ CPSIE   I
	DSB
	ISB
	POP     {PC}                    @ jump to saved_PC (LR = saved_LR)

	.size thread_sche_arch_direct, .-thread_sche_arch_direct
