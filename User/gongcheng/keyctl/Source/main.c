/**
 * @file    main.c
 * @brief   野火指南者 STM32F103VET6 —— 把串口调试工具的界面逻辑搬进单片机 main.c
 *
 * 【和电脑端网页工具的对应关系】
 * 之前生成的工具是运行在电脑浏览器里的 HTML/JS，不能直接放进单片机的 C 程序里执行。
 * 这里把它的每一项功能用 MCU 侧等效方式实现，全部集中在本文件：
 *
 *   工具黄色配置区（端口/波特率/校验位/数据位/停止位）
 *        -> 本文件的 UART_CFG 结构 + Report_Config()，上电打印一次，
 *           相当于"黄色区写到绿色区"。
 *   工具"配置写入接收区"按钮
 *        -> 串口收到字符 c：重新把配置打印到接收区。
 *   工具"打开串口"按钮
 *        -> 串口收到字符 o：打印"打开成功"加完整配置行。
 *   工具黑色收字符区
 *        -> USART1 发送出去的所有内容，就是电脑端接收区看到的内容。
 *   工具发送区 + 回显
 *        -> USART1 RXNE 中断收字节，主循环处理，非命令字符原样回发。
 *   工具"清空接收区"按钮
 *        -> 串口收到字符 x：发送 ANSI 清屏序列 ESC[2J ESC[H。
 *   工具"十六进制显示"勾选框
 *        -> 串口收到字符 h：切换 HEX 模式，之后收到的字节按 HEX 打印。
 *   工具"本地回显"勾选框
 *        -> 串口收到字符 e：切换回显开关。
 *   工具"接收/发送字节计数"
 *        -> 串口收到字符 k：打印接收、发送计数与灯/蜂鸣器状态。
 *   工具红/绿圆点指示灯
 *        -> 板载 LED 作为状态指示：运行中常亮循环变色。
 *
 * 【保留的原有功能】
 *   K1（PA0，轮询）：按一下 LED 每 500ms 自动换色
 *      红 -> 绿 -> 蓝 -> 黄 -> 品红 -> 青 -> 红 ...；再按停止并熄灭。
 *   K2（PC13，外部中断 EXTI13 上升沿）：按一下蜂鸣器间断鸣叫
 *      （响 300ms / 停 300ms）；再按静音。
 *
 * 【中断程序要点】
 *   1. USART1 RXNE 中断只做一件事：把字节压进环形缓冲并递增计数，
 *      立刻退出，不做发送、不做打印，避免中断占用过久影响 SysTick 与按键。
 *   2. 发送与命令解析全部放在主循环，中断与主循环通过环形缓冲交接。
 *   3. K2 走 EXTI15_10_IRQn，中断内用 g_ticks 做 200ms 消抖，只改状态标志。
 *
 * 编译：Keil uVision5 (ARMCC V5) + STM32F1xx 标准外设库
 * 烧写：串口 ISP，复位方式"DTR的低电平复位,RTS高电平进BootLoader"
 */

#include <stdio.h>
#include "stm32f10x.h"
#include "bsp_led.h"
#include "bsp_buzzer.h"
#include "bsp_key.h"
#include "delay.h"

/* ==================== 系统时基：SysTick 1ms ==================== */

__IO uint32_t g_ticks;

void SysTick_Handler(void)
{
    g_ticks++;
}

/* ==================== 参数 ==================== */

#define LED_COLOR_NUM       6
#define COLOR_STEP_MS       500U        /* 每种颜色停留时间 */
#define BUZZ_ON_MS          300U        /* 间断鸣叫：响多久 */
#define BUZZ_OFF_MS         300U        /* 间断鸣叫：停多久 */
#define KEY_SAMPLE_MS       10U         /* K1 轮询采样/消抖周期 */
#define KEY2_DEBOUNCE_MS    200U        /* K2 中断内消抖最小间隔 */
#define UART_BAUD           115200U
#define RX_FIFO_SIZE        256U        /* 环形缓冲，须为 2 的幂 */

/* ==================== 黄色配置区的等价物 ==================== */

typedef struct
{
    const char *port;                   /* 对应工具"端口"     */
    const char *baud;                   /* 对应工具"波特率"   */
    const char *parity;                 /* 对应工具"校验位"   */
    const char *databits;               /* 对应工具"数据位"   */
    const char *stopbits;               /* 对应工具"停止位"   */
} UartCfg;

static const UartCfg UART_CFG =
{
    "USART1 (PA9 TX / PA10 RX)",
    "115200",
    "None",
    "8",
    "1"
};

/* ==================== 颜色表 ==================== */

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
    BUZZ_MODE_OFF = 0,
    BUZZ_MODE_BLINK,                    /* 间断鸣叫 */
    BUZZ_MODE_HOLD                      /* 长响（上电默认）*/
} BuzzMode;

static uint8_t   g_led_run   = 1;
static uint8_t   g_color_idx = 0;
static uint32_t  g_color_tick;

static volatile BuzzMode g_buzz_mode      = BUZZ_MODE_HOLD;
static volatile uint8_t  g_buzz_event     = 0;
static volatile uint32_t g_key2_last_tick = 0;

/* 对应工具里的勾选框与计数 */
static uint8_t   g_hex_mode  = 0;       /* 十六进制显示 */
static uint8_t   g_echo_mode = 1;       /* 本地回显     */
static uint32_t  g_rx_count  = 0;       /* 接收计数     */
static uint32_t  g_tx_count  = 0;       /* 发送计数     */

/* ==================== 环形接收缓冲（中断写入，主循环读取） ==================== */

static volatile uint8_t  s_rx_fifo[RX_FIFO_SIZE];
static volatile uint16_t s_rx_head = 0; /* 中断写 */
static volatile uint16_t s_rx_tail = 0; /* 主循环读 */

/**
 * @brief  取一个收到的字节
 * @retval -1 无数据；0~255 字节值
 */
static int Rx_Get(void)
{
    int ch = -1;

    if (s_rx_tail != s_rx_head)
    {
        ch = (int)s_rx_fifo[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1U) & (RX_FIFO_SIZE - 1U));
    }
    return ch;
}

/* ==================== USART1 初始化（含 RXNE 中断） ==================== */

/**
 * @brief  初始化 USART1：115200 8N1，打开接收中断
 */
static void Uart1_Init(void)
{
    GPIO_InitTypeDef  GPIO_InitStruct;
    USART_InitTypeDef USART_InitStruct;
    NVIC_InitTypeDef  NVIC_InitStruct;

    /* 1. 时钟：GPIOA + USART1（挂在 APB2） */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1, ENABLE);

    /* 2. PA9 = USART1_TX -> CH340 RXD，复用推挽输出 */
    GPIO_InitStruct.GPIO_Pin   = GPIO_Pin_9;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    /* 3. PA10 = USART1_RX -> CH340 TXD，浮空输入 */
    GPIO_InitStruct.GPIO_Pin  = GPIO_Pin_10;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    /* 4. 115200 / 8 数据位 / 无校验 / 1 停止位 —— 与工具黄区一致 */
    USART_InitStruct.USART_BaudRate            = UART_BAUD;
    USART_InitStruct.USART_WordLength          = USART_WordLength_8b;
    USART_InitStruct.USART_StopBits            = USART_StopBits_1;
    USART_InitStruct.USART_Parity              = USART_Parity_No;
    USART_InitStruct.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStruct.USART_Mode                = USART_Mode_Tx | USART_Mode_Rx;
    USART_Init(USART1, &USART_InitStruct);

    /* 5. 接收中断：来一个字节进一次 */
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    /* 6. NVIC */
    NVIC_InitStruct.NVIC_IRQChannel                   = USART1_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority        = 1;
    NVIC_InitStruct.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStruct);

    USART_Cmd(USART1, ENABLE);
}

/**
 * @brief  USART1 中断服务函数：只入队，不发送
 *
 * 顺序：判挂起 -> 清挂起 -> 读 DR（读 DR 同时完成 ORE 清除流程）-> 入环形缓冲。
 */
void USART1_IRQHandler(void)
{
    uint8_t ch;

    if (USART_GetITStatus(USART1, USART_IT_RXNE) != RESET)
    {
        USART_ClearITPendingBit(USART1, USART_IT_RXNE);
        ch = (uint8_t)USART_ReceiveData(USART1);
        g_rx_count++;

        /* 缓冲满则丢最新一个字节，保证不会写越界 */
        uint16_t next = (uint16_t)((s_rx_head + 1U) & (RX_FIFO_SIZE - 1U));
        if (next != s_rx_tail)
        {
            s_rx_fifo[s_rx_head] = ch;
            s_rx_head = next;
        }
    }

    /* 溢出保护：ORE 置位时 RXNE 会一直有效但 DR 是旧值，必须手动清 */
    if (USART_GetFlagStatus(USART1, USART_FLAG_ORE) != RESET)
    {
        (void)USART_ReceiveData(USART1);
    }
}

/* ==================== 发送（对应工具"发出去=对方接收区"） ==================== */

static void Uart1_SendByte(uint8_t data)
{
    while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {}
    USART_SendData(USART1, data);
    while (USART_GetFlagStatus(USART1, USART_FLAG_TC) == RESET) {}
    g_tx_count++;
}

static void Uart1_SendStr(const char *s)
{
    while (*s)
    {
        Uart1_SendByte((uint8_t)*s++);
    }
}

/*
 * printf 重定向：工程内 bsp_debug.c 已提供 fputc / __stdout / _ttywrch，
 * 这里不再重复定义，否则链接期会出现 multiply defined。
 * bsp_debug.c 的 fputc 直接轮询 USART1 的 TXE/TC，只要 USART1 已由本文件的
 * Uart1_Init() 初始化好就能正常输出，无需再调用 Debug_USART_Init()。
 */

/* ==================== 工具按钮的等效命令 ==================== */

/**
 * @brief  打印配置区内容 —— 相当于把黄色区写进绿色区
 */
static void Report_Config(void)
{
    printf("\r\n");
    printf("================= UART CONFIG =================\r\n");
    printf("port      : %s\r\n", UART_CFG.port);
    printf("baudrate  : %s\r\n", UART_CFG.baud);
    printf("parity    : %s\r\n", UART_CFG.parity);
    printf("databits  : %s\r\n", UART_CFG.databits);
    printf("stopbits  : %s\r\n", UART_CFG.stopbits);
    printf("mode      : HEX=%s  ECHO=%s\r\n",
           g_hex_mode  ? "ON" : "OFF",
           g_echo_mode ? "ON" : "OFF");
    printf("===============================================\r\n");
}

/**
 * @brief  打印运行状态 —— 相当于工具右下角的计数与指示灯
 */
static void Report_Status(void)
{
    const char *buzz = (g_buzz_mode == BUZZ_MODE_HOLD)  ? "HOLD"  :
                       (g_buzz_mode == BUZZ_MODE_BLINK) ? "BEEP" : "OFF";

    printf("[status] RX=%lu TX=%lu  LED=%-6s %s  BUZZER=%s\r\n",
           (unsigned long)g_rx_count,
           (unsigned long)g_tx_count,
           g_led_run ? s_color_name[g_color_idx] : "OFF",
           g_led_run ? "(run)" : "(stop)",
           buzz);
}

/**
 * @brief  处理一个收到的字节：命令优先，非命令按回显/HEX 模式处理
 */
static void Handle_RxByte(uint8_t ch)
{
    switch (ch)
    {
        case 'c': case 'C':                 /* 配置写入接收区 */
            Report_Config();
            break;

        case 'o': case 'O':                 /* 打开串口 */
            printf("[open] serial open OK  port=%s baud=%s parity=%s databits=%s stopbits=%s\r\n",
                   UART_CFG.port, UART_CFG.baud, UART_CFG.parity,
                   UART_CFG.databits, UART_CFG.stopbits);
            break;

        case 'x': case 'X':                 /* 清空接收区 */
            Uart1_SendStr("\x1b[2J\x1b[H"); /* ANSI 清屏 + 光标归位 */
            break;

        case 'h': case 'H':                 /* 十六进制显示开关 */
            g_hex_mode = (uint8_t)!g_hex_mode;
            printf("[mode] HEX display = %s\r\n", g_hex_mode ? "ON" : "OFF");
            break;

        case 'e': case 'E':                 /* 回显开关 */
            g_echo_mode = (uint8_t)!g_echo_mode;
            printf("[mode] echo = %s\r\n", g_echo_mode ? "ON" : "OFF");
            break;

        case 'k': case 'K':                 /* 状态查询 */
            Report_Status();
            break;

        case '\r': case '\n':               /* 换行原样回，便于对齐 */
            if (g_echo_mode)
            {
                Uart1_SendByte(ch);
            }
            break;

        default:
            if (g_hex_mode)
            {
                printf("RX %02X\r\n", ch);  /* HEX 模式逐字节打印 */
            }
            else if (g_echo_mode)
            {
                Uart1_SendByte(ch);         /* 回显：原样发回 */
            }
            break;
    }
}

/* ==================== K2 外部中断（EXTI13 / PC13） ==================== */

static void Key2_EXTI_Init(void)
{
    EXTI_InitTypeDef EXTI_InitStruct;
    NVIC_InitTypeDef NVIC_InitStruct;

    /* 1. 时钟：AFIO（中断线映射必需）+ GPIOC */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO | KEY2_GPIO_CLK, ENABLE);

    /* 2. PC13 下拉输入：未按=地，按下=3V3 */
    {
        GPIO_InitTypeDef GPIO_InitStruct;
        GPIO_InitStruct.GPIO_Pin   = KEY2_PIN;
        GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
        GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
        GPIO_Init(KEY2_GPIO_PORT, &GPIO_InitStruct);
    }

    /* 3. EXTI 线 13 映射到 GPIOC */
    GPIO_EXTILineConfig(GPIO_PortSourceGPIOC, GPIO_PinSource13);

    /* 4. 上升沿触发、使能、中断模式 */
    EXTI_InitStruct.EXTI_Line    = EXTI_Line13;
    EXTI_InitStruct.EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising;
    EXTI_InitStruct.EXTI_LineCmd = ENABLE;
    EXTI_Init(&EXTI_InitStruct);

    /* 5. NVIC 使能 EXTI15_10 */
    NVIC_InitStruct.NVIC_IRQChannel                   = EXTI15_10_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority        = 0;
    NVIC_InitStruct.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStruct);
}

void EXTI15_10_IRQHandler(void)
{
    if (EXTI_GetITStatus(EXTI_Line13) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line13);        /* 必须清，否则会反复进中断 */

        if ((g_ticks - g_key2_last_tick) >= KEY2_DEBOUNCE_MS)
        {
            g_key2_last_tick = g_ticks;

            if (g_buzz_mode == BUZZ_MODE_BLINK)
            {
                g_buzz_mode = BUZZ_MODE_OFF;        /* 间断叫 -> 静音 */
            }
            else
            {
                g_buzz_mode = BUZZ_MODE_BLINK;      /* 长响/静音 -> 间断鸣叫 */
            }
            BUZZ_OFF();                             /* 节奏交给主循环 */
            g_buzz_event = 1;
        }
    }
}

/* ==================== K1 非阻塞轮询（消抖 + 松手锁） ==================== */

static uint8_t  g_k1_raw  = 0;
static uint8_t  g_k1_lock = 0;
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
        g_k1_raw = lvl;                 /* 还在抖，先不认 */
        return 0;
    }

    if (lvl && !g_k1_lock)
    {
        g_k1_lock = 1;
        return 1;
    }
    if (!lvl)
    {
        g_k1_lock = 0;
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

static void Service_Buzzer(void)
{
    static uint32_t buzz_tick  = 0;
    static uint8_t  buzz_phase = 0;     /* 0=该响 1=该停 */

    switch (g_buzz_mode)
    {
        case BUZZ_MODE_HOLD:
            BUZZ_ON();
            buzz_phase = 0;
            buzz_tick  = g_ticks;
            break;

        case BUZZ_MODE_BLINK:
            if ((g_ticks - buzz_tick) >= (buzz_phase ? BUZZ_OFF_MS : BUZZ_ON_MS))
            {
                buzz_tick  = g_ticks;
                buzz_phase = (uint8_t)!buzz_phase;
            }
            if (buzz_phase) { BUZZ_OFF(); } else { BUZZ_ON(); }
            break;

        case BUZZ_MODE_OFF:
        default:
            BUZZ_OFF();
            buzz_phase = 0;
            buzz_tick  = g_ticks;
            break;
    }
}

int main(void)
{
    /* NVIC 分组：1 位抢占 + 3 位子优先级 */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_1);

    Delay_Init();
    LED_Init();
    Buzzer_Init();
    Key_Init();
    Uart1_Init();

    /* K2 外部中断放在各驱动初始化之后，避免初始化抖动误触发 */
    Key2_EXTI_Init();

    /* ---- 上电：把配置区打印到接收区，相当于工具打开后绿色区的第一屏 ---- */
    printf("\r\n");
    printf("### Wildfire MCU Serial Assistant (firmware side) ###\r\n");
    printf("cmd: c=config  o=open  x=clear  h=hex  e=echo  k=status\r\n");
    printf("KEY1 = LED cycle on/off, KEY2 = buzzer intermittent\r\n");
    Report_Config();

    /* ---- 上电默认：LED 红色起循环 + 蜂鸣器长响 ---- */
    /* Buzzer_Init() 内部会把 PA8 拉低静音，所以初始化后要显式置一次初值 */
    g_led_run    = 1;
    g_color_idx  = 0;
    g_color_tick = g_ticks;
    g_buzz_mode  = BUZZ_MODE_HOLD;
    Apply_Led();
    Report_Status();

    while (1)
    {
        /* K1：启动 / 停止 LED 自动循环 */
        if (Key1_PollEvent())
        {
            g_led_run = (uint8_t)!g_led_run;
            if (g_led_run)
            {
                g_color_idx  = 0;
                g_color_tick = g_ticks;
            }
            Apply_Led();
            printf("[K1] LED %s\r\n", g_led_run ? "cycle start" : "stop & off");
        }

        /* K2 在中断里已处理，这里只报告一次状态 */
        if (g_buzz_event)
        {
            g_buzz_event = 0;
            printf("[K2] buzzer -> %s\r\n",
                   (g_buzz_mode == BUZZ_MODE_BLINK) ? "intermittent" : "mute");
        }

        /* 把中断收到的字节逐个交给命令处理 */
        for (;;)
        {
            int ch = Rx_Get();
            if (ch < 0) { break; }
            Handle_RxByte((uint8_t)ch);
        }

        /* 蜂鸣器间断节奏 */
        Service_Buzzer();

        /* LED 每 500ms 换一色 */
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
