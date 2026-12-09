/**
 * @file    bsp_led.c
 * @brief   板载 RGB LED 初始化与颜色组合控制
 *
 * 接线（野火_指南者原理图 第 2 页）：LED_R=PB5、LED_G=PB0、LED_B=PB1，共阳低电平点亮。
 */

#include "bsp_led.h"

/**
 * @brief  初始化 PB5 / PB0 / PB1 为推挽输出，并默认熄灭
 */
void LED_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    /* 1. 打开 GPIOB 时钟 */
    RCC_APB2PeriphClockCmd(LED_GPIO_CLK, ENABLE);

    /* 2. 配置三个 LED 引脚为通用推挽输出，50MHz */
    GPIO_InitStruct.GPIO_Pin   = LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStruct);

    /* 3. 共阳低电平点亮：输出高电平 = 熄灭，上电先把三个都关掉 */
    GPIO_SetBits(LED_GPIO_PORT, LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN);
}

/**
 * @brief  点亮 color_mask 指定的颜色组合，其余熄灭
 * @param  color_mask  LED_RED / LED_GREEN / LED_BLUE
 *                     或组合 LED_YELLOW / LED_MAGENTA / LED_CYAN / LED_WHITE
 */
void LED_Set(uint16_t color_mask)
{
    uint16_t all = LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN;

    /* 先全部拉高熄灭，避免切换时残留上一个颜色 */
    GPIO_SetBits(LED_GPIO_PORT, all);
    /* 再拉低需要点亮的引脚（低电平有效） */
    GPIO_ResetBits(LED_GPIO_PORT, color_mask & all);
}

/**
 * @brief  熄灭全部 LED
 */
void LED_AllOff(void)
{
    GPIO_SetBits(LED_GPIO_PORT, LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN);
}
