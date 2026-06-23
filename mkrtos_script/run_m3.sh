#!/bin/bash
# netduino2
if [ -z "$1" ]; then
	echo "请输入板卡名字，使用默认板卡："
	echo "netduino2"
	set $1 "netduino2"
else  
	echo "$1" 
fi
#-d guest_errors
qemu-system-arm -machine\
 	$1 -cpu cortex-m3 \
  	-m size=32 -global stm32f2xx-flash.sector-size=4096 \
	-display sdl -serial stdio -serial pty -d guest_errors \
	-kernel $PWD/mkrtos_img/out/kernel.img
 