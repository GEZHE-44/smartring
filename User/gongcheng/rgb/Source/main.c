/**
 * @file    main.c
 * @brief   野火指南者 STM32F103VET6 —— 板载 LED 三原色依次亮，然后两两组合
 *
 * 一轮完整现象：
 *   第一阶段（三原色依次亮）：红 -> 绿 -> 蓝
 *   第二阶段（两两组合）：    黄(红+绿) -> 品红(红+蓝) -> 青(绿+蓝)
 *   每步停留 500ms，阶段之间灭灯 300ms 做分隔，一轮结束后熄灯 600ms 再循环。
 *
 * 硬件依据（野火_指南者原理图_2020-05-06.pdf）：
 *   1. 第 2 页 LED 电路：LED_R=PB5(R26 470R)、LED_G=PB0(R24 330R)、
 *      LED_B=PB1(R44 100R)，均为 3V3 -> 二极管 -> GPIO 的共阳接法，
 *      所以 GPIO 输出低电平点亮。
 *   2. 第 3 页 USB 转串口：CH340G 接 USART1（PA9=TX / PA10=RX）→ 电脑端 COM4，
 *      本工程 115200 8N1，每一步都会打印当前颜色名。
 *
 * 编译：Keil uVision5 (ARMCC V5) + STM32F1xx_DFP 标准外设库
 * 烧写：MCUISP 走串口 ISP（板载 DTR/RTS 自动进 BootLoader）
 */

#include "stm32f10x.h"
#include "bsp_led.h"
#include "bsp_debug.h"
#include "delay.h"

/* SysTick 每 1ms 中断一次，为 Delay_ms 提供时基 */
void SysTick_Handler(void)
{
    g_ticks++;
}

/* 一步：点亮指定颜色，保持 hold_ms 后熄灭 */
static void Step(uint16_t color, const char *name, uint32_t hold_ms)
{
    LED_Set(color);
    printf("  %-8s on  (PB5=%c PB0=%c PB1=%c)\r\n",
           name,
           (color & LED_RED_PIN)   ? '0' : '-',
           (color & LED_GREEN_PIN) ? '0' : '-',
           (color & LED_BLUE_PIN)  ? '0' : '-');
    Delay_ms(hold_ms);
    LED_AllOff();
    Delay_ms(150);
}

int main(void)
{
    Delay_Init();
    LED_Init();
    Debug_USART_Init(115200);

    /* 上电指示：三色全亮一下再熄灭 */
    LED_ON();
    Delay_ms(300);
    LED_AllOff();
    Delay_ms(300);

    printf("\r\n========================================\r\n");
    printf("  Wildfire Guide STM32F103VET6  RGB LED\r\n");
    printf("  LED_R=PB5  LED_G=PB0  LED_B=PB1  (active-low)\r\n");
    printf("  Phase 1: three primaries in turn (R -> G -> B)\r\n");
    printf("  Phase 2: two-color mixes (YELLOW, MAGENTA, CYAN)\r\n");
    printf("========================================\r\n");

    while (1)
    {
        /* ---- 第一阶段：三原色依次亮 ---- */
        printf("\r\n[Phase 1] three primaries\r\n");
        Step(LED_RED,   "RED",    500);
        Step(LED_GREEN, "GREEN",  500);
        Step(LED_BLUE,  "BLUE",   500);

        Delay_ms(300);   /* 阶段分隔 */

        /* ---- 第二阶段：两两组合 ---- */
        printf("\r\n[Phase 2] two-color mixes\r\n");
        Step(LED_YELLOW,   "YELLOW(R+G)",    500);
        Step(LED_MAGENTA,  "MAGENTA(R+B)",   500);
        Step(LED_CYAN,     "CYAN(G+B)",      500);

        printf("round done, restart...\r\n");
        Delay_ms(600);   /* 轮次间隔 */
    }
}
