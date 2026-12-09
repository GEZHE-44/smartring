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
 *
 * 由三原色可混合出二次色：
 *   红 + 绿 = 黄    红 + 蓝 = 品红(紫)    绿 + 蓝 = 青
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

/* 颜色掩码：单色直接写三原色，两两组合用下面的二次色掩码 */
#define LED_RED         LED_RED_PIN
#define LED_GREEN       LED_GREEN_PIN
#define LED_BLUE        LED_BLUE_PIN
#define LED_YELLOW      (LED_RED_PIN  | LED_GREEN_PIN)      /* 红+绿 */
#define LED_MAGENTA     (LED_RED_PIN  | LED_BLUE_PIN)       /* 红+蓝 */
#define LED_CYAN        (LED_GREEN_PIN | LED_BLUE_PIN)      /* 绿+蓝 */
#define LED_WHITE       (LED_RED_PIN  | LED_GREEN_PIN | LED_BLUE_PIN)

/* 全亮 / 全灭（共阳：拉低=亮，拉高=灭） */
#define LED_ON()        GPIO_ResetBits(LED_GPIO_PORT, LED_WHITE)
#define LED_OFF()       GPIO_SetBits  (LED_GPIO_PORT, LED_WHITE)

/* 点亮掩码里指定的颜色组合，其余熄灭 */
void LED_Set(uint16_t color_mask);
/* 熄灭全部三个 LED */
void LED_AllOff(void);

void LED_Init(void);

#endif /* __BSP_LED_H */
