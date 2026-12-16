/**
 * @file    FreeRTOSConfig.h
 * @brief   FreeRTOS V9.0.0 内核配置 —— 野火指南者 STM32F103VET6 (Cortex-M3, 72MHz)
 *
 * 本文件按官方《Using the FreeRTOS Real Time Kernel - Cortex-M3 Edition》
 * 与《FreeRTOS Reference Manual V9.0.0》的要求编写，五个工程共用一份。
 *
 * 关键说明
 *  1. SysTick / PendSV / SVC 三个内核异常：
 *     启动文件 startup_stm32f10x_hd.s 里这三个向量都是 [WEAK] 弱定义，
 *     下面通过宏把 port.c 的 xPortSysTickHandler / xPortPendSVHandler /
 *     vPortSVCHandler 改名成向量表里的名字，链接器就会用内核的实现
 *     覆盖弱函数。因此本工程里绝不能再自己写 SysTick_Handler，
 *     SysTick 已由内核独占（1ms 一次节拍）。
 *  2. 中断优先级（Cortex-M3 只有 4 位实现，见 core_cm3.h 的 __NVIC_PRIO_BITS）：
 *     数值越小优先级越高。
 *       configKERNEL_INTERRUPT_PRIORITY          = 15(0xF0) 最低，给 SysTick/PendSV
 *       configMAX_SYSCALL_INTERRUPT_PRIORITY     =  5(0x50) 分界线
 *     规则：任何在中断里调用 xxxFromISR() 系列内核函数的外设中断，
 *     抢占优先级数值必须 >= 5（即优先级不高于 5）。本目录下的 EXTI、USART
 *     都按 6 配置，属于安全范围；若设为 0~4 则内核禁止其调用 FromISR 接口。
 *     优先级分组必须在 main() 里 NVIC_SetPriorityGrouping(0)。
 *  3. 堆：configSUPPORT_DYNAMIC_ALLOCATION=1，内核从下面的静态数组里给
 *     任务/队列/信号量分配内存（heap_4.c，带内存合并，能减少碎片）。
 *     指南者有 64KB SRAM，这里给 16KB，足够五个工程使用。
 */

#ifndef __FREERTOS_CONFIG_H
#define __FREERTOS_CONFIG_H

/*-----------------------------------------------------------*/
/* 内核异常对接启动文件的向量名（必须放在包含任何 FreeRTOS 头之前）*/
/*-----------------------------------------------------------*/
#define vPortSVCHandler         SVC_Handler
#define xPortPendSVHandler      PendSV_Handler
#define xPortSysTickHandler     SysTick_Handler

/*-----------------------------------------------------------*/
/* 必须提供 stdint 类型：portable.h 里用到 uint32_t 等 */
/*-----------------------------------------------------------*/
#include <stdint.h>
extern uint32_t SystemCoreClock;      /* system_stm32f10x.c 中定义，72000000 */

/*-----------------------------------------------------------*/
/* 基本行为 */
/*-----------------------------------------------------------*/
#define configUSE_PREEMPTION                    1       /* 抢占式调度 */
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1       /* CM3 用 CLZ 指令选任务，更快 */
#define configUSE_TICKLESS_IDLE                 0
#define configCPU_CLOCK_HZ                      ( ( uint32_t ) SystemCoreClock )
#define configTICK_RATE_HZ                      ( ( TickType_t ) 1000 )  /* 1 tick = 1ms */
#define configMAX_PRIORITIES                    ( 7 )
#define configMINIMAL_STACK_SIZE                ( ( unsigned short ) 128 ) /* 单位是字，512B */
#define configMAX_TASK_NAME_LEN                 ( 16 )
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configUSE_TIME_SLICING                  0       /* 同优先级不强制轮转，行为更可控 */

/* 让 vTaskDelay() 在任务挂起时把它占用的栈底以下内容清零，便于观察 */
#define configUSE_NEWLIB_REENTRANT              0

/*-----------------------------------------------------------*/
/* 内存 */
/*-----------------------------------------------------------*/
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#define configTOTAL_HEAP_SIZE                   ( ( size_t ) ( 16 * 1024 ) )
#define configAPPLICATION_ALLOCATED_HEAP        0

/*-----------------------------------------------------------*/
/* 钩子与调试 */
/*-----------------------------------------------------------*/
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0

/* 断言失败时停在原地，便于用调试器定位；同时打开 port.c 里的
   vPortValidateInterruptPriority()，可检查中断里是否误用了内核接口 */
#define configASSERT( x )                       if( ( x ) == 0 ) { taskDISABLE_INTERRUPTS(); for( ;; ); }

/*-----------------------------------------------------------*/
/* 统计信息（串口打印任务运行时间/栈余量时用到，这里默认关闭）*/
/*-----------------------------------------------------------*/
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

/*-----------------------------------------------------------*/
/* 内核用到的软件定时器 / 信号量 / 事件组 / 队列 / 协程 */
/*-----------------------------------------------------------*/
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                8
#define configTIMER_TASK_STACK_DEPTH            ( configMINIMAL_STACK_SIZE * 2 )

#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_QUEUE_SETS                    0
#define configQUEUE_REGISTRY_SIZE               4
#define configUSE_CO_ROUTINES                   0
#define configMAX_CO_ROUTINE_PRIORITIES         2

/*-----------------------------------------------------------*/
/* 中断优先级换算（4 位实现 → 左移 4 位写入寄存器）*/
/*-----------------------------------------------------------*/
#define configPRIO_BITS                         4

#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY             15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY        5

/* 内核异常（SysTick / PendSV）用最低优先级，保证不会打断外设中断 */
#define configKERNEL_INTERRUPT_PRIORITY       ( configLIBRARY_LOWEST_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )
/* 外设中断抢占优先级数值必须 >= 此值，才允许在 ISR 里调用 xxxFromISR 接口 */
#define configMAX_SYSCALL_INTERRUPT_PRIORITY  ( configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )

/* 关中断时写 BASEPRI 用的值，与上面一致 */
#define configMAX_SYSCALL_INTERRUPT_PRIORITY_MASK   configMAX_SYSCALL_INTERRUPT_PRIORITY

/*-----------------------------------------------------------*/
/* 需要的 API 函数（关掉不用的可省 Flash）*/
/*-----------------------------------------------------------*/
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1

/* xPortSysTickHandler 内部会调用 traceSTOP/traceSTART 宏，这里留空即可 */
#define traceTASK_SWITCHED_IN()
#define traceTASK_SWITCHED_OUT()

#endif /* __FREERTOS_CONFIG_H */
