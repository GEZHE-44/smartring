/**
 * @file    bsp_led.c
 * @brief   板载 RGB LED 初始化（PB5 / PB0 / PB1）
 */

#include "bsp_led.h"

/**
 * @brief  初始化三个 LED 对应的 GPIO 为推挽输出，并默认熄灭
 */
void LED_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    /* 1. 打开 GPIOB 时钟 */
    RCC_APB2PeriphClockCmd(LED_GPIO_CLK, ENABLE);

    /* 2. 配置 PB5 / PB0 / PB1 为通用推挽输出，50MHz */
    GPIO_InitStruct.GPIO_Pin   = LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(LED_GPIO_PORT, &GPIO_InitStruct);

    /* 3. 共阳 LED：输出高电平 = 熄灭，上电先全部关掉 */
    GPIO_SetBits(LED_GPIO_PORT, LED_RED_PIN | LED_GREEN_PIN | LED_BLUE_PIN);
}
