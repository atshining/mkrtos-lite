# CCM4211 GDB 调试快捷命令
# 用法: arm-none-eabi-gdb -x mkrtos_script/ccm4211/.gdbinit build/mkrtos_boot/boot_sel.elf
# 或进入 GDB 后: source mkrtos_script/ccm4211/.gdbinit

define ccm-restart
  monitor halt
  set $sp = *(unsigned int*)0x14000000
  set $pc = (*(unsigned int*)0x14000004) & ~1
  echo --- 软复位完成 ---\n
  info reg pc sp
end

define ccm-fault
  echo CFSR:\n
  x/1wx 0xE000ED28
  echo HFSR:\n
  x/1wx 0xE000ED2C
  echo UFSR:\n
  x/1wx 0xE000ED2A
end

echo --- CCM4211 GDB 命令 ---\n
echo   ccm-restart  - 软复位到 Reset_Handler(设 SP/PC)\n
echo   ccm-fault    - 查看 Fault 寄存器\n
echo\n
