/**
 * @file    delay.h
 * @brief   基于 SysTick 的毫秒级软件延时（72MHz）
 */

#ifndef __DELAY_H
#define __DELAY_H

#include "stm32f10x.h"

/* 只作外部声明，实体定义放在 main.c 中，
 * 否则被多个 .c 包含时，链接期会报 Symbol g_ticks multiply defined */
extern __IO uint32_t g_ticks;   /* SysTick 中断里自增的自由运行计数 */

/**
 * @brief  配置 SysTick 每 1ms 产生一次中断
 */
static void Delay_Init(void)
{
    g_ticks = 0;
    SystemCoreClockUpdate();
    SysTick_Config(SystemCoreClock / 1000);   /* 1ms 一次 */
    NVIC_SetPriority(SysTick_IRQn, 0x0F);
}

/**
 * @brief  阻塞延时 ms 毫秒
 */
static void Delay_ms(uint32_t ms)
{
    uint32_t start = g_ticks;
    while ((g_ticks - start) < ms) {}
}

/**
 * @brief  SysTick 服务函数：放在 main.c 中，供启动文件的向量表调用
 */
void SysTick_Handler(void);

#endif /* __DELAY_H */
