/**
 * @file    bsp_led.h
 * @brief   野火指南者 (STM32F103VET6) 板载 RGB LED 驱动
 *
 * 原理图依据（野火_指南者原理图_2020-05-06.pdf 第 2 页 LED 部分）：
 *   LED_R -> PB5  (限流电阻 R26 470R)
 *   LED_G -> PB0  (限流电阻 R24 330R)
 *   LED_B -> PB1  (限流电阻 R44 100R)
 *   三个 LED 均为 3V3 -> 二极管 -> 引脚 的共阳接法，
 *   因此引脚输出低电平点亮、高电平熄灭。
 */

#ifndef __BSP_LED_H
#define __BSP_LED_H

#include "stm32f10x.h"

/* 三个 LED 的引脚定义 */
#define LED_RED_PIN     GPIO_Pin_5      /* PB5 */
#define LED_GREEN_PIN   GPIO_Pin_0      /* PB0 */
#define LED_BLUE_PIN    GPIO_Pin_1      /* PB1 */
#define LED_GPIO_PORT   GPIOB
#define LED_GPIO_CLK    RCC_APB2Periph_GPIOB

/* 共阳低电平点亮，统一封装成"置 1 = 亮"的宏，便于阅读 */
#define LED_ON()    GPIO_ResetBits(LED_GPIO_PORT, LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN)
#define LED_OFF()   GPIO_SetBits  (LED_GPIO_PORT, LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN)

#define RED_ON()    GPIO_ResetBits(LED_GPIO_PORT, LED_RED_PIN)
#define RED_OFF()   GPIO_SetBits  (LED_GPIO_PORT, LED_RED_PIN)

void LED_Init(void);

#endif /* __BSP_LED_H */
