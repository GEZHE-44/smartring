/**
 * @file    main.c
 * @brief   野火指南者 STM32F103VET6 —— 上电自动跑马灯，K1 启停，K2 管蜂鸣器
 *
 * 要求与实现：
 *   1. 打开板子电源开关后：LED 开始自动循环变色（从红色起），同时蜂鸣器长响。
 *   2. 按一下 K1：LED 自动按
 *          红 -> 绿 -> 蓝 -> 黄 -> 品红 -> 青 -> 红 ...
 *      每 500ms 换一种颜色一直循环下去（不需要一直按键）。
 *   3. 再按一下 K1：停止循环并熄灭所有 LED。之后按 K1 会重新从红色开始循环。
 *      K1 只管灯，不影响蜂鸣器。
 *   4. 按一下 K2：只在蜂鸣器之间切换 —— 响 <-> 停，不影响 LED。
 *
 * 前三种是三原色，后三种是两两组合得到的二次色：
 *      红+绿=黄    红+蓝=品红    绿+蓝=青
 *
 * 硬件依据（野火_指南者原理图_2020-05-06.pdf）：
 *   1. 第 2 页 LED 电路：LED_R=PB5(R26 470R)、LED_G=PB0(R24 330R)、
 *      LED_B=PB1(R44 100R)，均为 3V3 -> 二极管 -> GPIO 的共阳接法，
 *      所以 GPIO 输出低电平点亮。单色=只拉低一个引脚，
 *      二次色=同时拉低两个引脚（两颗 LED 一起亮，视觉上混出黄/品红/青）。
 *   2. 第 3 页蜂鸣器：BEEP=PA8 -> R19 1K -> Q4(S8050 NPN) 基极，
 *      有源蜂鸣器另一端接 3V3。PA8 输出高电平 -> Q4 导通 -> 长响（高电平有效）。
 *   3. 按键：K1=PA0(R7 1K + R4 4.7K 下拉 + C6 104)、
 *      K2=PC13(R11 1K + R5 4.7K 下拉 + C14 104)，按下接 3V3，
 *      所以按下读到 1、松开读到 0，GPIO 配成下拉输入。
 *   4. 第 3 页 USB 转串口：CH340G 接 USART1（PA9=TX / PA10=RX）→ 电脑端 COM4，
 *      本工程 115200 8N1，每次按键都会打印当前状态。
 *
 * 编译：Keil uVision5 (ARMCC V5) + STM32F1xx 标准外设库
 * 烧写：MCUISP 走串口 ISP，复位方式选"DTR的低电平复位,RTS高电平进BootLoader"
 */

#include "stm32f10x.h"
#include "bsp_led.h"
#include "bsp_buzzer.h"
#include "bsp_key.h"
#include "bsp_debug.h"
#include "delay.h"

/* SysTick 时基计数的实体定义（delay.h 中为 extern 声明） */
__IO uint32_t g_ticks;

/* SysTick 每 1ms 中断一次，为延时与软件计时提供时基 */
void SysTick_Handler(void)
{
    g_ticks++;
}

/* ---------------- 颜色表：6 种颜色自动循环 ---------------- */
#define LED_COLOR_NUM       6
#define COLOR_STEP_MS       500         /* 每种颜色停留时间 */
#define KEY_SAMPLE_MS       10          /* 按键采样/消抖周期 */

static const uint16_t s_color[LED_COLOR_NUM] =
{
    LED_RED,                            /* 红   */
    LED_GREEN,                          /* 绿   */
    LED_BLUE,                           /* 蓝   */
    LED_YELLOW,                         /* 黄   = 红 + 绿 */
    LED_MAGENTA,                        /* 品红 = 红 + 蓝 */
    LED_CYAN                            /* 青   = 绿 + 蓝 */
};

static const char *s_color_name[LED_COLOR_NUM] =
{
    "RED", "GREEN", "BLUE", "YELLOW", "MAGENTA", "CYAN"
};

/* ---------------- 运行状态 ---------------- */
static uint8_t  g_led_run    = 1;       /* 1=LED 自动循环中  0=熄灭 */
static uint8_t  g_color_idx  = 0;       /* 当前颜色下标 */
static uint8_t  g_buzz_on    = 1;       /* 1=长响  0=静音 */
static uint32_t g_color_tick;           /* 上次换色的时刻(ms) */

/* ---------------- 非阻塞按键检测（消抖 + 松手锁） ---------------- */
typedef struct
{
    uint8_t  (*read)(void);             /* 读电平函数 */
    uint8_t   raw;                      /* 上次原始采样 */
    uint8_t   locked;                   /* 已触发，等待松手 */
    uint32_t  tick;                     /* 上次采样时刻 */
} KeyState;

static KeyState g_k1 = { Key1_ReadLevel, 0, 0, 0 };
static KeyState g_k2 = { Key2_ReadLevel, 0, 0, 0 };

/**
 * @brief  轮询一个按键，检测到一次"按下"事件返回 1，否则返回 0。
 *         全程不阻塞主循环，因此 LED 可以一边按 500ms 换色一边响应按键。
 */
static uint8_t Key_PollEvent(KeyState *k)
{
    uint32_t now = g_ticks;

    if ((now - k->tick) < KEY_SAMPLE_MS)
    {
        return 0;                       /* 未到采样时刻 */
    }
    k->tick = now;

    uint8_t lvl = k->read();
    if (lvl != k->raw)
    {
        k->raw = lvl;                   /* 电平还在变 = 抖动，先不认 */
        return 0;
    }

    if (lvl && !k->locked)
    {
        k->locked = 1;                  /* 稳定按下：记一次事件，锁住防连发 */
        return 1;
    }
    if (!lvl)
    {
        k->locked = 0;                  /* 松手后解锁，允许下一次按键 */
    }
    return 0;
}

/* ---------------- 输出到硬件 ---------------- */
static void Apply_Led(void)
{
    if (g_led_run)
    {
        LED_Set(s_color[g_color_idx]);
    }
    else
    {
        LED_AllOff();
    }
}

static void Apply_Buzzer(void)
{
    if (g_buzz_on)
    {
        BUZZ_ON();                      /* PA8 拉高 -> Q4 导通 -> 长响 */
    }
    else
    {
        BUZZ_OFF();
    }
}

static void Report(const char *who)
{
    printf("[%s] LED=%-6s %s  BUZZER=%s\r\n",
           who,
           g_led_run ? s_color_name[g_color_idx] : "OFF",
           g_led_run ? "(run)" : "(stop)",
           g_buzz_on ? "ON " : "OFF");
}

int main(void)
{
    Delay_Init();
    LED_Init();
    Buzzer_Init();
    Key_Init();
    Debug_USART_Init(115200);

    printf("\r\n========================================\r\n");
    printf("  Wildfire Guide STM32F103VET6\r\n");
    printf("  Power on -> LED auto cycle + buzzer long beep (PA8)\r\n");
    printf("  K1 (PA0)  : start/stop  RED-GREEN-BLUE-YELLOW-MAGENTA-CYAN\r\n");
    printf("  K2 (PC13) : toggle buzzer only\r\n");
    printf("========================================\r\n");

    /* ---- 上电：LED 从红色开始自动循环 + 蜂鸣器长响 ---- */
    /* 注意：Buzzer_Init() 内部会把 PA8 拉低静音，所以初始化完成后
     * 必须显式再置一次初始状态，否则一上电是静音的。 */
    g_led_run    = 1;
    g_color_idx  = 0;
    g_buzz_on    = 1;
    g_color_tick = g_ticks;
    Apply_Led();
    Apply_Buzzer();
    Report("power-on");

    while (1)
    {
        /* K1：启动 / 停止 LED 自动循环 */
        if (Key_PollEvent(&g_k1))
        {
            g_led_run = (uint8_t)!g_led_run;
            if (g_led_run)
            {
                g_color_idx  = 0;       /* 重新从红色开始 */
                g_color_tick = g_ticks;
            }
            Apply_Led();
            Report("K1 -> LED");
        }

        /* K2：只切换蜂鸣器 */
        if (Key_PollEvent(&g_k2))
        {
            g_buzz_on = (uint8_t)!g_buzz_on;
            Apply_Buzzer();
            Report("K2 -> BUZZER");
        }

        /* 循环运行时，每 500ms 换一种颜色 */
        if (g_led_run && (g_ticks - g_color_tick) >= COLOR_STEP_MS)
        {
            g_color_tick = g_ticks;
            g_color_idx++;
            if (g_color_idx >= LED_COLOR_NUM)
            {
                g_color_idx = 0;
            }
            Apply_Led();
        }
    }
}
