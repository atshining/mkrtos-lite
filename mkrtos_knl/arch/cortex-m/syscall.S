.syntax unified
.thumb

.global syscall_entry

/**
* @brief syscall结束时到这儿
*/
.type syscall_exit, %function
syscall_exit:
	svc 1
	b .

.type syscall_kernel_entry, %function
syscall_kernel_entry:
	mrs r0, psp
	push {lr}
	bl syscall_entry
	pop {pc}

/**
* void syscall_ret_user(int ret_val);
* @brief 回到用户模式
*/
.type syscall_ret_user, %function
syscall_ret_user:
#ifdef MKRTOS_USE_FPU
	// 如果支持浮点，则要把惰性浮点得位置留查出来
	TST lr, #0x10
	IT eq
	addeq r0,r0,#0x48
#endif
	//还原msp的值
	mrs		r0, psp
	ldmfd	r0!,{r4-r11} //将r4-r11还原
	msr		psp,r0 //重新设置psp
	add		sp,0x20 //还原msp
	pop 	{r1, lr} //获得control与lr寄存器

    msr     CONTROL, r1
	CPSIE I
    dsb
    isb
    bx      lr

/**
* void SVC_Handler(void);
* @brief
*/
.global SVC_Handler
.type SVC_Handler, %function
SVC_Handler:
	CPSID   I
	TST.W LR, #4
	ITE EQ
 	MRSEQ R1, MSP
	MRSNE R1, PSP
	//获得svc的调用号
	LDR     R2, [R1, #24]
	LDRB    R2, [R2, #-2]

	cmp r2,#128
	beq SYS_CALL
	cmp r2,#1
	beq TO_USER
	cmp r2,#2
	b TO_END
TO_USER:
	B syscall_ret_user

SYS_CALL:
	//获取堆栈地址
	mov r0,r1
	//放入之前的栈地址
	mrs r1,CONTROL

	push {r1,lr}
	//将r4-r11压入到用户栈中，不改变r0的值
	stmfd r0,{r4-r11}
#ifdef MKRTOS_USE_FPU
	// 如果支持浮点，则里则要把惰性浮点得位置留查出来
	TST lr, #0x10
	IT eq
	subeq sp,sp,#0x48
#endif
	//取出PSR PC LR R12 R3 R2 R1 R0
	ldmfd r0,{r4-r11}
	//构造系统入口参数，用硬件压入的r0-r3 r12 lr pc psr
	stmfd sp!,{r4-r11}
	//r0(栈)向下减
	sub r0, 0x20
	msr psp, r0

	//取出lr与pc放到栈中
	mov		r0,sp
	ldr     r2, =syscall_exit
	//lr 设置系统调用执行完成后退出的函数
	str     r2, [r0, #20]
	//pc 设置系统调用入口函数
	ldr		r3, = syscall_kernel_entry
	//pc
	str     r3, [r0, #24]
	ldr		r3, =0x01000000
	str		r3, [r0, #28]

	//重新设置control，以便在syscall_kernel_entry中能正确的切换到内核栈
    mrs     r1, CONTROL
    bic     r1, r1, #0x03
    msr     CONTROL, r1
    orr     lr, lr, #0x08
    bic		lr, lr, #0x04
	CPSIE I
	dsb
    isb
    bx      lr

TO_END:
CPSIE I
	bx	lr
