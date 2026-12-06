"""Syntax/API check with installed Xilinx headers and Clang's ARM target.
Generated configuration is TEST ONLY, not a deployable Vitis BSP or a link test.
Usage: python check_ps_syntax.py <scratch-directory>
"""
from pathlib import Path
import subprocess
import sys

root=Path(__file__).resolve().parents[1]
scratch=Path(sys.argv[1]);scratch.mkdir(parents=True,exist_ok=True)
vendor=Path('C:/AMDDesignTools/2026.1/Vitis/data/embeddedsw')
standalone=vendor/'lib/bsp/standalone_v9_5/src'
freertos=vendor/'ThirdParty/bsp/freertos10_xilinx_v1_18/src/Source'
clang=Path('C:/Espressif/tools/esp-clang/esp-21.1.3_20260408/esp-clang/bin/clang.exe')
libc=Path('C:/Espressif/tools/riscv32-esp-elf/esp-15.2.0_20251204/riscv32-esp-elf/riscv32-esp-elf/include')
(scratch/'bspconfig.h').write_text('#define EL1_NONSECURE 1\n')
(scratch/'xparameters.h').write_text('#define XPAR_XUARTPS_0_DEVICE_ID 0\n#define XPAR_CPU_CORTEXA9_0_CPU_CLK_FREQ_HZ 650000000u\n#define XPAR_XUARTLITE_USE_DCR_BRIDGE 0\n')
(scratch/'FreeRTOSConfig.h').write_text('''
#define configUSE_PREEMPTION 1
#define configUSE_16_BIT_TICKS 0
#define configTICK_RATE_HZ 1000
#define configCPU_CLOCK_HZ 650000000u
#define configMAX_PRIORITIES 8
#define configMINIMAL_STACK_SIZE 256
#define configTOTAL_HEAP_SIZE (256*1024)
#define configUSE_IDLE_HOOK 0
#define configUSE_TICK_HOOK 0
#define configUSE_MUTEXES 1
#define configUSE_COUNTING_SEMAPHORES 1
#define configUSE_TASK_NOTIFICATIONS 1
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define configUSE_TIMERS 1
#define configTIMER_TASK_PRIORITY 4
#define configTIMER_QUEUE_LENGTH 10
#define configTIMER_TASK_STACK_DEPTH 256
#define configUNIQUE_INTERRUPT_PRIORITIES 32
#define configMAX_API_CALL_INTERRUPT_PRIORITY 18
#define configINTERRUPT_CONTROLLER_BASE_ADDRESS 0xF8F00000u
#define configINTERRUPT_CONTROLLER_CPU_INTERFACE_OFFSET 0x100u
#define configASSERT(x) do { if (!(x)) __builtin_trap(); } while(0)
#define INCLUDE_vTaskDelay 1
#define INCLUDE_vTaskDelete 1
#define INCLUDE_vTaskSuspend 1
''')
includes=[scratch,root/'software',freertos/'include',freertos/'portable/GCC/ARM_CA9',
          standalone/'common',standalone/'arm/common',standalone/'arm/common/gcc',standalone/'arm/cortexa9',
          standalone/'arm/cortexa9/gcc']
for name in ['uartlite','uartps','scugic']:
    dirs=list((vendor/'XilinxProcessorIPLib/drivers').glob(name+'_v*/src'))
    includes.append(max(dirs,key=lambda p:tuple(map(int,p.parent.name.split('_v')[1].split('_')))))
cmd=[str(clang),'--target=armv7-none-eabi','-mcpu=cortex-a9','-std=gnu11','-fsyntax-only',
     '-Wall','-Wextra','-Werror','-Wno-missing-multilib','-Wno-unused-function','-isystem',str(libc)]
for inc in includes:cmd+=['-I',str(inc)]
cmd += [str(root/'software/main.c'),str(root/'software/wifi_trend.c')]
subprocess.run(cmd,check=True)
print('PASS: Cortex-A9 C syntax and installed FreeRTOS/Xilinx API headers (synthetic BSP; no link)')
