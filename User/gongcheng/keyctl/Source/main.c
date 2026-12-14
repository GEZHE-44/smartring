/**
 * @file    main.c
 * @brief   野火指南者 STM32F103VET6 —— K1 控 LED 自动循环，K2 外部中断控蜂鸣器间断鸣叫
 *
 * 功能说明：
 *   1. 打开板子电源开关后：LED 从红色开始自动循环变色，蜂鸣器长响。
 *   2. K1（PA0，轮询）：
 *          按一下 -> LED 每 500ms 自动换一色：红 -> 绿 -> 蓝 -> 黄 -> 品红 -> 青 -> 红 ...
 *          再按一下 -> 停止循环并熄灭全部 LED。
 *      K1 只管灯，不影响蜂鸣器。
 *   3. K2（PC13，外部中断 EXTI13 上升沿）：
 *          按一下 -> 蜂鸣器变为"间断鸣叫"（响 300ms / 停 300ms 一直循环）。
 *          再按一下 -> 停止鸣叫（静音）。之后再按继续间断鸣叫。
 *      K2 只管蜂鸣器，不影响灯。
 *
 *   前三种颜色是三原色，后三种是两两组合得到的二次色：
 *          红+绿=黄    红+蓝=品红    绿+蓝=青
 *
 * 中断程序要点（本次新增）：
 *   1. 硬件依据：K2 -> KEY2 -> PC13，经 R11 1K 接按键到 3V3，另有 R5 4.7K 下拉到地、
 *      C14 104 滤波。所以"按下"是 PC13 由低变高，用 EXTI13 的上升沿触发，
 *      PC13 对应中断线 13，共用中断向量 EXTI15_10_IRQn。
 *   2. 配置顺序：开 AFIO + GPIOC 时钟 -> GPIO 下拉输入 -> EXTI 线映射到 PortSourceGPIOC
 *      -> EXTI_Init(线上/上升沿/使能) -> NVIC_Init(抢占/子优先级并使能该 IRQ)。
 *   3. 中断服务函数里必须第一时间 EXTI_ClearITPendingBit 清挂起位，否则不进主循环。
 *   4. 机械按键抖动会连发多次中断，所以用 SysTick 的 g_ticks 做 200ms 中断内软件消抖，
 *      抖动期间直接返回。
 *   5. 中断里只改状态标志，不做 printf、不做延时；实际的"响 300ms / 停 300ms"由主循环
 *      根据 g_ticks 计时输出，避免长时间待在中断里影响 LED 换色。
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

/* ==================== 系统时基：SysTick 1ms ==================== */

/* SysTick 时基计数的实体定义（delay.h 中为 extern 声明） */
__IO uint32_t g_ticks;

/* SysTick 每 1ms 中断一次，为延时、LED 换色计时、蜂鸣器间断计时提供统一时基 */
void SysTick_Handler(void)
{
    g_ticks++;
}

/* ==================== 颜色表 ==================== */

#define LED_COLOR_NUM       6
#define COLOR_STEP_MS       500U        /* 每种颜色停留时间 */
#define BUZZ_ON_MS          300U        /* 间断鸣叫：响多久 */
#define BUZZ_OFF_MS         300U        /* 间断鸣叫：停多久 */
#define KEY_SAMPLE_MS       10U         /* K1 轮询采样/消抖周期 */
#define KEY2_DEBOUNCE_MS    200U        /* K2 中断内消抖：两次有效按键最小间隔 */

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

/* ==================== 运行状态 ==================== */

typedef enum
{
    BUZZ_MODE_OFF = 0,                  /* 静音           */
    BUZZ_MODE_BLINK,                    /* 间断鸣叫       */
    BUZZ_MODE_HOLD                      /* 长响（上电默认）*/
} BuzzMode;

static uint8_t   g_led_run    = 1;      /* 1=LED 自动循环中  0=熄灭 */
static uint8_t   g_color_idx  = 0;      /* 当前颜色下标 */
static uint32_t  g_color_tick;          /* 上次换色时刻(ms) */

static volatile BuzzMode g_buzz_mode  = BUZZ_MODE_HOLD; /* K2 中断里修改，主循环读取 */
static volatile uint8_t  g_buzz_event = 0;              /* 中断置 1，主循环打印后清 0 */
static volatile uint32_t g_key2_last_tick = 0;          /* 上次 K2 有效触发时刻，用于消抖 */

/* ==================== K2 外部中断初始化（EXTI13 / PC13） ==================== */

/**
 * @brief  把 K2(PC13) 配置成上升沿触发的外部中断，并使能 NVIC
 *
 * PC13 -> EXTI 线 13 -> 中断向量 EXTI15_10_IRQn
 */
static void Key2_EXTI_Init(void)
{
    EXTI_InitTypeDef       EXTI_InitStruct;
    NVIC_InitTypeDef       NVIC_InitStruct;

    /* 1. 开时钟：AFIO（中断线映射必须）+ GPIOC */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO | KEY2_GPIO_CLK, ENABLE);

    /* 2. PC13 下拉输入：未按=地，按下=3V3（与 bsp_key.c 的初始化保持一致） */
    {
        GPIO_InitTypeDef GPIO_InitStruct;
        GPIO_InitStruct.GPIO_Pin   = KEY2_PIN;
        GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
        GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
        GPIO_Init(KEY2_GPIO_PORT, &GPIO_InitStruct);
    }

    /* 3. 把 EXTI 线 13 映射到 GPIOC */
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource13);

    /* 4. EXTI13：上升沿触发、使能、非事件模式 */
    EXTI_InitStruct.EXTI_Line    = EXTI_Line13;
    EXTI_InitStruct.EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising;
    EXTI_InitStruct.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStruct);

    /* 5. NVIC：使能 EXTI15_10 通道，给它一个高于 SysTick 的抢占优先级 */
    NVIC_InitStruct.NVIC_IRQChannel                   = EXTI15_10_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority        = 0;
    NVIC_InitStruct.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStruct);
}

/**
 * @brief  K2 外部中断服务函数（EXTI15_10 共用向量，需自己判断是哪条线）
 *
 * 只做三件事：判线 -> 清挂起位 -> 消抖并翻转蜂鸣器模式。
 * 不做 printf / 不做延时，保证中断尽可能短。
 */
void EXTI15_10_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line13) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line13);        /* 必须清，否则会反复进中断 */

        /* 软件消抖：一次按键的抖动期内只认第一次触发 */
        if ((g_ticks - g_key2_last_tick) >= KEY2_DEBOUNCE_MS)
        {
            g_key2_last_tick = g_ticks;

            if (g_buzz_mode == BUZZ_MODE_BLINK)
            {
                g_buzz_mode = BUZZ_MODE_OFF;        /* 正在间断叫 -> 静音 */
            }
            else
            {
                g_buzz_mode = BUZZ_MODE_BLINK;      /* 长响/静音 -> 间断鸣叫 */
            }
            BUZZ_OFF();                             /* 先静音，间断节奏交给主循环 */
            g_buzz_event = 1;                       /* 通知主循环打印一次状态 */
        }
    }
}

/* ==================== K1 非阻塞轮询（消抖 + 松手锁） ==================== */

static uint8_t g_k1_raw   = 0;
static uint8_t g_k1_lock  = 0;
static uint32_t g_k1_tick = 0;

static uint8_t Key1_PollEvent(void)
{
    uint32_t now = g_ticks;
    uint8_t  lvl;

    if ((now - g_k1_tick) < KEY_SAMPLE_MS)
    {
        return 0;
    }
    g_k1_tick = now;

    lvl = Key1_ReadLevel();
    if (lvl != g_k1_raw)
    {
        g_k1_raw = lvl;                 /* 电平还在变 = 抖动，先不认 */
        return 0;
    }

    if (lvl && !g_k1_lock)
    {
        g_k1_lock = 1;                  /* 稳定按下：记一次事件，锁住防连发 */
        return 1;
    }
    if (!lvl)
    {
        g_k1_lock = 0;                  /* 松手解锁 */
    }
    return 0;
}

/* ==================== 输出到硬件 ==================== */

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

/**
 * @brief  按当前蜂鸣器模式输出。间断鸣叫靠 g_ticks 计时，全程不阻塞。
 */
static void Service_Buzzer(void)
{
    static uint32_t buzz_tick = 0;
    static uint8_t  buzz_phase = 0;     /* 0=该响 1=该停 */

    switch (g_buzz_mode)
    {
        case BUZZ_MODE_HOLD:            /* 长响 */
            BUZZ_ON();
            buzz_phase = 0;
            buzz_tick  = g_ticks;
            break;

        case BUZZ_MODE_BLINK:           /* 间断鸣叫：响 300ms / 停 300ms */
            if ((g_ticks - buzz_tick) >= (buzz_phase ? BUZZ_OFF_MS : BUZZ_ON_MS))
            {
                buzz_tick = g_ticks;
                buzz_phase = (uint8_t)!buzz_phase;
            }
            if (buzz_phase)
            {
                BUZZ_OFF();
            }
            else
            {
                BUZZ_ON();
            }
            break;

        case BUZZ_MODE_OFF:             /* 静音 */
        default:
            BUZZ_OFF();
            buzz_phase = 0;
            buzz_tick  = g_ticks;
            break;
    }
}

static void Report(const char *who)
{
    const char *buzz;

    buzz = (g_buzz_mode == BUZZ_MODE_HOLD)  ? "HOLD"  :
           (g_buzz_mode == BUZZ_MODE_BLINK) ? "BEEP" : "OFF";

    printf("[%s] LED=%-6s %s  BUZZER=%s\r\n",
           who,
           g_led_run ? s_color_name[g_color_idx] : "OFF",
           g_led_run ? "(run)" : "(stop)",
           buzz);
}

int main(void)
{
    /* NVIC 分组：1 位抢占 + 3 位子优先级（StdPeriph 库函数按此分组解释优先级） */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_1);

    Delay_Init();
    LED_Init();
    Buzzer_Init();
    Key_Init();
    Debug_USART_Init(115200);

    /* 关键：K2 的外部中断放在各驱动初始化之后配置，
     * 这样初始化期间的电平变化不会误触发一次鸣叫切换。 */
    Key2_EXTI_Init();

    printf("\r\n========================================\r\n");
    printf("  Wildfire Guide STM32F103VET6  (EXTI version)\r\n");
    printf("  Power on -> LED auto cycle + buzzer long beep\r\n");
    printf("  K1 (PA0)  polled : start/stop RED-GREEN-BLUE-YELLOW-MAGENTA-CYAN\r\n");
    printf("  K2 (PC13) EXTI13 : intermittent beep <-> mute\r\n");
    printf("========================================\r\n");

    /* ---- 上电：LED 从红色开始自动循环 + 蜂鸣器长响 ---- */
    /* 注意：Buzzer_Init() 内部会把 PA8 拉低静音，所以初始化完成后
     * 必须显式再置一次初始状态，否则一上电是静音的。 */
    g_led_run    = 1;
    g_color_idx  = 0;
    g_color_tick = g_ticks;
    g_buzz_mode  = BUZZ_MODE_HOLD;
    Apply_Led();
    Report("power-on");

    while (1)
    {
        /* K1：启动 / 停止 LED 自动循环（轮询方式） */
        if (Key1_PollEvent())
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

        /* K2 的事件在中断里已经处理完，这里只负责把状态打印出来 */
        if (g_buzz_event)
        {
            g_buzz_event = 0;
            Report("K2 -> BUZZER");
        }

        /* 蜂鸣器间断节奏（不阻塞，LED 照常换色） */
        Service_Buzzer();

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
