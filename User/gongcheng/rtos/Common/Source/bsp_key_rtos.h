/**
 * @file    bsp_key_rtos.h
 * @brief   板载独立按键 K1(PA0) / K2(PC13) 的 FreeRTOS 版驱动接口
 *
 * 与 Common/Source/bsp_key.c 的区别：
 *   老驱动用 SysTick 轮询延时做消抖，而 FreeRTOS 已独占 SysTick 作系统节拍，
 *   再自己配 SysTick 会与内核冲突。本驱动改用 vTaskDelay() 消抖，
 *   消抖等待期间任务被内核挂起，不占用 CPU，也不干扰系统节拍。
 *
 * 接线依据（野火_指南者原理图_2020-05-06.pdf 按键部分）：
 *   K1 -> PA0 ，按下接 3V3，平时经 R4 4.7K 下拉到地  => 下拉输入，按下读 1
 *   K2 -> PC13，按下接 3V3，平时经 R5 4.7K 下拉到地  => 下拉输入，按下读 1
 */

#ifndef __BSP_KEY_RTOS_H
#define __BSP_KEY_RTOS_H

#include "stm32f10x.h"

/* K1 = PA0 */
#define KEY1_PIN       GPIO_Pin_0
#define KEY1_GPIO_PORT GPIOA
#define KEY1_GPIO_CLK  RCC_APB2Periph_GPIOA

/* K2 = PC13 */
#define KEY2_PIN       GPIO_Pin_13
#define KEY2_GPIO_PORT GPIOC
#define KEY2_GPIO_CLK  RCC_APB2Periph_GPIOC

/**
 * @brief  初始化两个按键为下拉输入
 */
void Key_RTOS_Init(void);

/**
 * @brief  直接读电平：按下返回 1，松开返回 0
 */
uint8_t Key1_ReadLevel(void);
uint8_t Key2_ReadLevel(void);

/**
 * @brief  阻塞等待一次"按下事件"（20ms 消抖 + 等松手防连发）
 * @retval 恒为 1（返回时已确认一次完整按下）
 * @note   内部用 vTaskDelay 让出 CPU，必须在全局中断开启的任务上下文调用。
 */
uint8_t Key1_WaitPress(void);
uint8_t Key2_WaitPress(void);

#endif /* __BSP_KEY_RTOS_H */
