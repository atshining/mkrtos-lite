.syntax unified
.thumb
.text

.global HardFault_Handler
.type HardFault_Handler, %function
HardFault_Handler:
    MOV     r0, lr                  /* r0 = EXC_RETURN */
    MOV     r1, sp                  /* r1 = current SP (MSP in Handler mode) */
    BL      mkrtos_fault_handler_finish
    /*
     * If we reach here: a user task was killed (fault_kill_current_thread
     * returned). BX LR (EXC_RETURN) returns from the exception; the pending
     * PendSV tail-chains and switches to the next ready thread.
     * If the fault was in kernel/ISR context, mkrtos_fault_handler_finish
     * never returns (while(1)).
     */
    BX      LR
