/**
 * @file    main.c
 * @brief   野火指南者 STM32F103VET6 —— 板载 LED + 蜂鸣器 "两短一长" 同步运行 3 次
 *
 * 现象（灯光与蜂鸣器完全同步）：
 *   亮+响 200ms -> 灭+停 200ms -> 亮+响 200ms -> 灭+停 200ms
 *   -> 亮+响 1000ms -> 灭+停 600ms
 *   以上为一轮"两短一长"，共重复 3 轮，然后停止并打印结束信息。
 *
 * 硬件依据（野火_指南者原理图_2020-05-06.pdf）：
 *   1. 第 2 页 LED 电路：LED_R=PB5、LED_G=PB0、LED_B=PB1，
 *      均为 3V3 经限流电阻接 LED 正极、负极接 GPIO 的共阳接法，
 *      所以 GPIO 输出低电平点亮。
 *   2. 第 3 页蜂鸣器电路：BEEP=PA8，经 R19 1K 接 Q4(S8050, NPN) 基极，
 *      有源蜂鸣器另一端接 3V3，所以 GPIO 输出高电平鸣响。
 *   3. 第 3 页 USB 转串口电路：CH340G 接 USART1（PA9=TX / PA10=RX），
 *      电脑端为 COM4，本工程波特率 115200，8N1。
 *
 * 编译：Keil uVision5 (ARMCC V5) + STM32F1xx_DFP 标准外设库
 * 下载：MCUISP 走串口 ISP（板载 DTR/RTS 自动进 BootLoader），
 *       或用 Keil 直接 ST-LINK/J-LINK 下载。
 */

#include "stm32f10x.h"
#include "bsp_led.h"
#include "bsp_buzzer.h"
#include "bsp_debug.h"
#include "delay.h"

/* SysTick 每 1ms 中断一次，为 Delay_ms 提供时基 */
void SysTick_Handler(void)
{
    g_ticks++;
}

/**
 * @brief  单次"亮+响"：持续 time_ms 毫秒后一起停止
 */
static void Blink_Buzz(uint32_t time_ms)
{
    LED_ON();
    BUZZ_ON();
    Delay_ms(time_ms);
    LED_OFF();
    BUZZ_OFF();
    Delay_ms(time_ms);   /* 灭/停的时间与亮/响的时间相同，节奏更清晰 */
}

/**
 * @brief  一轮 "两短一长"（灯光与蜂鸣器同步）
 */
static void Pattern_TwoShort_OneLong(void)
{
    Blink_Buzz(200);              /* 短 */
    Blink_Buzz(200);              /* 短 */
    LED_ON();
    BUZZ_ON();
    Delay_ms(1000);               /* 长亮长响 1 秒 */
    LED_OFF();
    BUZZ_OFF();
    Delay_ms(600);                /* 轮次间隔 */
}

int main(void)
{
    uint8_t round;

    Delay_Init();
    LED_Init();
    Buzzer_Init();
    Debug_USART_Init(115200);

    /* 上电指示：LED 与蜂鸣器同时响一下 */
    LED_ON();
    BUZZ_ON();
    Delay_ms(300);
    LED_OFF();
    BUZZ_OFF();
    Delay_ms(300);

    printf("\r\n========================================\r\n");
    printf("  Wildfire Guide STM32F103VET6\r\n");
    printf("  LED   = PB5(Red) / PB0(Green) / PB1(Blue), active-low\r\n");
    printf("  BEEP  = PA8, active-high\r\n");
    printf("  Pattern: 2 short + 1 long (LED + buzzer), repeat 3 times\r\n");
    printf("========================================\r\n");

    for (round = 1; round <= 3; round++)
    {
        printf("[round %d] two short + one long (LED + buzzer)\r\n", round);
        Pattern_TwoShort_OneLong();
    }

    printf("done. LEDs off, buzzer stop.\r\n");

    while (1)
    {
        /* 结束后保持熄灭静音，可通过复位键重新运行 */
        LED_OFF();
        BUZZ_OFF();
    }
}
