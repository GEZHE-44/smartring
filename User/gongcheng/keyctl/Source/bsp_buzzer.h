/**
 * @file    bsp_buzzer.h
 * @brief   野火指南者 (STM32F103VET6) 板载有源蜂鸣器驱动
 *
 * 原理图依据（野火_指南者原理图_2020-05-06.pdf 第 3 页蜂鸣器部分）：
 *   BEEP -> PA8，经 R19 1K 接到 Q4 (S8050, NPN) 基极；
 *   有源蜂鸣器 BEEP1 一端接 3V3，另一端接 Q4 集电极，Q4 发射极接地。
 *   因此 PA8 输出高电平 -> Q4 导通 -> 蜂鸣器鸣响（高电平有效）。
 */

#ifndef __BSP_BUZZER_H
#define __BSP_BUZZER_H

#include "stm32f10x.h"

/* 蜂鸣器引脚定义 */
#define BUZZ_PIN       GPIO_Pin_8          /* PA8 */
#define BUZZ_GPIO_PORT GPIOA
#define BUZZ_GPIO_CLK  RCC_APB2Periph_GPIOA

/* 高电平鸣响，统一封装成"置 1 = 响"的宏，便于与 LED 同步 */
#define BUZZ_ON()   GPIO_SetBits  (BUZZ_GPIO_PORT, BUZZ_PIN)
#define BUZZ_OFF()  GPIO_ResetBits(BUZZ_GPIO_PORT, BUZZ_PIN)

void Buzzer_Init(void);

#endif /* __BSP_BUZZER_H */
