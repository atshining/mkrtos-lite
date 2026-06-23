#!/bin/sh

if [ -z "$1" ]; then
	echo "usage: ./debug.sh [tcp port]"
	exit
fi

qemu-system-arm -machine\
 	netduino2 -cpu cortex-m3 \
  	-nographic -m size=2\
	-global stm32f2xx-flash.sector-size=4096 \
	-display sdl \
	-serial stdio \
	-serial pty \
	-d guest_errors \
   	-kernel $PWD/mkrtos_img/out/kernel.img \
    -S -gdb tcp::$1
