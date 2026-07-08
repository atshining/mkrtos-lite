/*!
    \file    readme.txt
    \brief   description of the communication_among_CANS demo
    
    \version 2026-01-31, V1.4.0, firmware for GD32F527
*/

/*
    Copyright (c) 2026, GigaDevice Semiconductor Inc.

    Redistribution and use in source and binary forms, with or without modification, 
are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this 
       list of conditions and the following disclaimer.
    2. Redistributions in binary form must reproduce the above copyright notice, 
       this list of conditions and the following disclaimer in the documentation 
       and/or other materials provided with the distribution.
    3. Neither the name of the copyright holder nor the names of its contributors 
       may be used to endorse or promote products derived from this software without 
       specific prior written permission.

    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" 
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED 
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. 
IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, 
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT 
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR 
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, 
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) 
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY 
OF SUCH DAMAGE.
*/

  This demo is based on the GD32F527I-EVAL-V1.0 board, it shows how to configure the 
CAN0 and CAN1 peripherals to send and receive CAN frames in normal mode. Because the 
GD32F527I-EVAL-V1.0 board just has only one transceiver for CAN0, so you can test the 
function with the help of hyperterminal and CAN box. 

  If the other board has two transceivers for CAN0 and CAN1 respectively. The whole 
function can be test by connect the CAN0_H with the CAN1_H and the CAN0_L with the 
CAN1_L.

  When Tamper button is pressed, CAN0 sends a message to CAN box and print it.
when the hyperterminal correctly receive this message, the receive data will be 
show on the hyperterminal. 

  When the hyperterminal sends a message to CAN0. The CAN0 receives correctly 
this message,the receive data will be printed and LED2 toggles one time.

  The baudrate is correct only when the APB1 clock frequency is 50M.

  JP35/36 must be fit to CAN.

  JP21 must be fit to USART.
  
  The CAN transceiver on the GD32F527I-EVAL-V1.0 board needs 5V power supply.
