/**
 * @file    bsp_key.c
 * @brief   板载独立按键 K1(PA0) / K2(PC13) 驱动实现
 *
 * 按下接 3V3，平时被 4.7K 电阻下拉到地，所以配置为下拉输入 (IPD)，
 * 读到 1 表示按下，读到 0 表示松开。
 */

#include "bsp_key.h"
#include "delay.h"

/**
 * @brief  初始化 K1 / K2 为下拉输入
 */
void Key_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    /* 1. 打开 GPIOA / GPIOC 时钟 */
    RCC_APB2PeriphClockCmd(KEY1_GPIO_CLK | KEY2_GPIO_CLK, ENABLE);

    /* 2. K1 = PA0，下拉输入 */
    GPIO_InitStruct.GPIO_Pin   = KEY1_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(KEY1_GPIO_PORT, &GPIO_InitStruct);

    /* 3. K2 = PC13，下拉输入 */
    GPIO_InitStruct.GPIO_Pin   = KEY2_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(KEY2_GPIO_PORT, &GPIO_InitStruct);
}

uint8_t Key1_ReadLevel(void)
{
    return GPIO_ReadInputDataBit(KEY1_GPIO_PORT, KEY1_PIN) ? 1 : 0;
}

uint8_t Key2_ReadLevel(void)
{
    return GPIO_ReadInputDataBit(KEY2_GPIO_PORT, KEY2_PIN) ? 1 : 0;
}

/**
 * @brief  通用"一次按下事件"检测（消抖 + 松手锁）
 * @param  read_level 读取该按键电平的函数
 * @retval 1 本次调用检出一键刚刚按下；0 无新按下
 *
 * 逻辑：
 *   1) 检测到电平为 1（按下），先延时 20ms 再确认仍为 1 —— 消抖；
 *   2) 确认后返回 1，并原地等待直到松手（电平回 0）—— 保证按一次只翻一次，
 *      不会因为按住不放而连续翻转。
 */
static uint8_t Key_WaitPress(uint8_t (*read_level)(void))
{
    if (read_level() == 1)
    {
        Delay_ms(20);                     /* 消抖 */
        if (read_level() == 1)
        {
            while (read_level() == 1)     /* 等松手，防连发 */
            {
                Delay_ms(10);
            }
            return 1;
        }
    }
    return 0;
}

uint8_t Key1_WaitPress(void)
{
    return Key_WaitPress(Key1_ReadLevel);
}

uint8_t Key2_WaitPress(void)
{
    return Key_WaitPress(Key2_ReadLevel);
}
