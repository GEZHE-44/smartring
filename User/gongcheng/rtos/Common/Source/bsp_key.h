/**
 * @file    bsp_key.h
 * @brief   野火指南者 (STM32F103VET6) 板载独立按键驱动
 *
 * 原理图依据（野火_指南者原理图_2020-05-06.pdf 按键部分）：
 *   K1 -> KEY1 -> PA0 ，经 R7 1K 串到按键，另一端接 3V3；
 *                    另有 R4 4.7K 从 PA0 下拉到地，C6 104 滤波。
 *   K2 -> KEY2 -> PC13，经 R11 1K 串到按键，另一端接 3V3；
 *                    另有 R5 4.7K 从 PC13 下拉到地，C14 104 滤波。
 *
 *   因此两个按键均为"按下接 3V3"，即：
 *      未按 -> 引脚被 4.7K 下拉到地 -> 读到低电平 0
 *      按下 -> 引脚接到 3V3        -> 读到高电平 1
 *   故 GPIO 配置为下拉输入 (IPD)，按下返回 1。
 */

#ifndef __BSP_KEY_H
#define __BSP_KEY_H

#include "stm32f10x.h"

/* K1 = PA0 */
#define KEY1_PIN       GPIO_Pin_0           /* PA0 */
#define KEY1_GPIO_PORT GPIOA
#define KEY1_GPIO_CLK  RCC_APB2Periph_GPIOA

/* K2 = PC13 */
#define KEY2_PIN       GPIO_Pin_13          /* PC13 */
#define KEY2_GPIO_PORT GPIOC
#define KEY2_GPIO_CLK  RCC_APB2Periph_GPIOC

void    Key_Init(void);

/* 直接读取按键电平：按下返回 1，松开返回 0 */
uint8_t Key1_ReadLevel(void);
uint8_t Key2_ReadLevel(void);

/* 读取一次"按下事件"：本次调用检出一键按下返回 1，否则返回 0。
 * 内部已做 20ms 软件消抖，并且必须松手后才会再次触发（不连发）。*/
uint8_t Key1_WaitPress(void);
uint8_t Key2_WaitPress(void);

#endif /* __BSP_KEY_H */
