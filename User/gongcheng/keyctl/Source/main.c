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
 *   接收类型：字符型（已从原来的字符串型改过来）
 *        -> 一串字符连发过来时，只取最后进来的那一个字符回显并执行，
 *           前面的字节直接丢弃。发 "abc" 接收区只出现 "c"。
 *   字符命令 '1' / '0'（把 LED 和蜂鸣器接到字符型接收上）
 *        -> 最后一个字符是 '1'：LED 开，进入自动换色循环（从红灯开始）；
 *           最后一个字符是 '0'：蜂鸣器开，长响。
 *           例：发 "led1"  -> 取 '1'，灯开；发 "stop0" -> 取 '0'，蜂鸣器响。
 *           要关：按板上 K1 熄灯、按 K2 静音（蜂鸣器也可由 K2 切间断鸣叫）。
 *   DHT11 温湿度（接 E6 / PE6）
 *        -> 每 2s 自动读一次，把当前温湿度打印到调试助手的黑色接收区；
 *           串口发字符 t 可立刻读一次。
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
 *      这里的 500ms 计时与换色动作全部在 SysTick 中断里完成（见 SysTick_Handler），
 *      主循环不再为 LED 做任何延时或时间判断。
 *   K2（PC13，外部中断 EXTI13 上升沿）：按一下蜂鸣器间断鸣叫
 *      （响 300ms / 停 300ms）；再按静音。
 *
 * 【中断程序要点】
 *   0. SysTick 每 1ms 中断一次：递增 g_ticks 作为全局时基，并在此中断内
 *      累加 500ms 软定时直接切换 LED 颜色 —— LED 的变化由 SysTick 驱动。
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

/* ==================== 系统时基：SysTick 1ms ====================
 * g_ticks 在此定义，SysTick_Handler 放在颜色表与状态变量之后定义，
 * 因为该中断需要直接用 500ms 软定时驱动 LED 换色。
 */

__IO uint32_t g_ticks;

/* ==================== 参数 ==================== */

#define LED_COLOR_NUM       6
#define COLOR_STEP_MS       500U        /* 每种颜色停留时间 */
#define BUZZ_ON_MS          300U        /* 间断鸣叫：响多久 */
#define BUZZ_OFF_MS         300U        /* 间断鸣叫：停多久 */
#define KEY_SAMPLE_MS       10U         /* K1 轮询采样/消抖周期 */
#define KEY2_DEBOUNCE_MS    200U        /* K2 中断内消抖最小间隔 */
#define UART_BAUD           115200U
#define RX_FIFO_SIZE        256U        /* 环形缓冲，须为 2 的幂 */
/* 字符型接收：最后一个字节落地后静默这么久，才算"这一串发完"。
 * 115200 下一个字节约 87µs，15ms 足够覆盖连发间隔，人手敲也不会误判。 */
#define RX_IDLE_MS          15U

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

static volatile uint8_t   g_led_run   = 1;
static volatile uint8_t   g_color_idx = 0;
static volatile uint8_t   g_color_event = 0;  /* 中断换色后，由主循环打印 */
static uint32_t           g_led_ms;           /* 当前颜色已累计毫秒（仅中断递增）*/

static volatile BuzzMode g_buzz_mode      = BUZZ_MODE_HOLD;
static volatile uint8_t  g_buzz_event     = 0;
static volatile uint32_t g_key2_last_tick = 0;

/* 对应工具里的勾选框与计数 */
static uint8_t   g_hex_mode  = 0;       /* 十六进制显示 */
static uint8_t   g_echo_mode = 1;       /* 本地回显     */
static uint32_t  g_rx_count  = 0;       /* 接收计数     */
static uint32_t  g_tx_count  = 0;       /* 发送计数     */

/* ==================== SysTick 中断服务函数：驱动时基 + LED 换色 ==================== */

/**
 * @brief  SysTick 每 1ms 进入一次
 *
 *   1) g_ticks++  —— 全局毫秒时基，供按键消抖 / 蜂鸣器节奏 / 串口计数使用
 *   2) LED 自动换色 —— 500ms 到点就在本中断内直接写 GPIO 换下一种颜色，
 *      所以灯的变化完全由 SysTick 驱动，主循环不参与定时。
 *
 * 中断内只做：一次比较、一次自增、一次 GPIO 掩码写（几行 C，微秒级），
 * 串口打印仍留给主循环，避免中断长时间占用。
 */
void SysTick_Handler(void)
{
    g_ticks++;

    if (g_led_run)
    {
        g_led_ms++;
        if (g_led_ms >= COLOR_STEP_MS)
        {
            g_led_ms = 0;

            g_color_idx++;
            if (g_color_idx >= LED_COLOR_NUM)
            {
                g_color_idx = 0;      /* 六色循环：青之后回到红 */
            }
            LED_Set(s_color[g_color_idx]);
            g_color_event = 1;        /* 通知主循环打印当前颜色 */
        }
    }
    /* 停止状态无需在此反复写灯：K1 处理里 Apply_Led() 已经熄灭一次 */
}

/* ==================== 环形接收缓冲（中断写入，主循环读取） ==================== */

static volatile uint8_t  s_rx_fifo[RX_FIFO_SIZE];
static volatile uint16_t s_rx_head = 0; /* 中断写 */
static volatile uint16_t s_rx_tail = 0; /* 主循环读 */

/* 串结束判定的依据：中断每收到一个字节，就把当前 1ms 时基记下来。
 * 主循环看到"距最后一个字节已经静默若干毫秒"，才认为这一串发完了。 */
static volatile uint32_t g_rx_last_tick;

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

/**
 * @brief  字符型接收：一串字符只认最后一个
 *
 *   中断是按字节入队的，发 "abc" 会有 3 个字节排队。本函数把已到达的字节
 *   全部取走，但只保留最后进来的那一个，前面的直接丢弃 —— 这就是把
 *   "字符串型"改成"字符型"：接收区只回显最后一个字符，命令也只执行最后一个。
 *
 *   【为什么必须等静默】主循环一圈只要几微秒，而一个字节要 87µs 才发完。
 *   若不等，'a' 刚落地就被取走回显，'b'、'c' 到齐后又各自单独取走，
 *   整串照样全显示出来（这正是上一版没生效的原因）。
 *   所以这里先确认"距最后一个字节已静默 RX_IDLE_MS 毫秒"，即判定这一串发完，
 *   再一次性取走、只回最后一个。
 *
 *   勾选"发送新行"时附带的 \r \n 属于换行不算内容，会被跳过，
 *   所以发 "abc" + 回车，最后回显的仍然是 'c'。
 *
 * @retval -1 没有内容字符（或这一串还没发完）；0~255 最后一个字符
 */
static int Rx_GetLast(void)
{
    int ch = -1;
    int t;
    uint32_t stamp;

    /* 判静默 + 取空缓冲 必须一口气做完：否则刚判完又有字节进来，
     * 那个字节会被下一轮当成"单独一串"回显，整串就又被拆开显示了。
     * 这段只读几个变量，微秒级，短暂关中断不影响其它中断节奏。 */
    __disable_irq();
    stamp = g_rx_last_tick;
    if ((g_ticks - stamp) >= RX_IDLE_MS && s_rx_tail != s_rx_head)
    {
        while ((t = Rx_Get()) >= 0)
        {
            if (t == '\r' || t == '\n')
            {
                continue;                       /* 换行不算内容字符 */
            }
            ch = t;                             /* 不断覆盖，留下的是最后一个 */
        }
    }
    __enable_irq();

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
        g_rx_last_tick = g_ticks;   /* 刷新"最后一个字节到达"时刻 */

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

/* ==================== DHT11 温湿度（接 E6 / PE6 单总线） ==================== */
/*
 * 接线：模块 VCC -> 3V3，GND -> GND，DATA -> E6（= PE6）
 *
 * 时序全部取自《DHT11温湿度传感器说明书_奥松电子》表7 的典型值：
 *   Tbe  起始拉低      20ms  (18~30)
 *   Tgo  主机释放总线  13µs  (10~35)
 *   Trel 应答低电平    83µs  (78~88)
 *   Treh 应答高电平    87µs  (80~92)
 *   TLOW 数据位低电平  54µs  (50~58)
 *   TH0  数据位"0"高   24µs  (23~27)
 *   TH1  数据位"1"高   71µs  (68~74)
 * 表2：采样周期最小 2s；5.1 节：上电后先等 2s 再读，通信间隔不得小于 2s。
 * 表6：40bit 高位先发 = 湿度整数 + 湿度小数 + 温度整数 + 温度符号/小数 + 校验，
 *       校验 = 前 4 字节之和；温度符号位在**温度低字节**的 Bit7（1 为负温）。
 */

#define DHT_PIN           GPIO_Pin_6
#define DHT_GPIO_PORT     GPIOE
#define DHT_GPIO_CLK      RCC_APB2Periph_GPIOE
#define DHT_SAMPLE_MS     2000U         /* 表2 最小采样周期 */
#define DHT_POWERUP_MS    2000U         /* 5.1 节 上电等待 */
#define DHT_TIMEOUT_US    120U          /* 单段电平等待上限，超时判通信失败 */
#define DHT_GO_US         13U           /* 表7 Tgo 主机释放单总线时间典型值 */
#define DHT_BIT_TH_US     40U           /* "0"(24µs) 与 "1"(71µs) 的判决分界 */

static uint32_t g_dht_next_tick;        /* 下一次允许读取的时刻 */
static uint32_t g_dht_fail;             /* 累计读取失败次数 */
static uint8_t  g_humi_int, g_humi_dec;
static uint8_t  g_temp_int, g_temp_dec, g_temp_neg;

/**
 * @brief  用内核 DWT 周期计数器做微秒级延时
 *
 *   DHT11 的最小时间单位是µs，本工程的 delay.h 只有毫秒级 SysTick 延时；
 *   工程又没有参与编译 stm32f10x_tim.c，所以借用 Cortex-M3 自带的 DWT：
 *   72MHz 下每计一个数就是约 13.9ns，精度足够，且不占用任何定时器与引脚。
 */
static void DWT_Init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;  /* 使能跟踪单元 */
    DWT->CYCCNT = 0;                                  /* 计数清零 */
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;             /* 开始计数 */
}

static void delay_us(uint32_t us)
{
    uint32_t start  = DWT->CYCCNT;
    uint32_t cycles = us * (SystemCoreClock / 1000000U);

    while ((DWT->CYCCNT - start) < cycles) {}
}

/* 说明书 5.4：主机驱动总线时用开漏（配外部上拉），要读传感器时切输入 */
static void DHT_PinOut(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.GPIO_Pin   = DHT_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &GPIO_InitStruct);
    GPIO_SetBits(DHT_GPIO_PORT, DHT_PIN);     /* 输出高 = 释放总线，保持空闲 */
}

static void DHT_PinIn(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.GPIO_Pin  = DHT_PIN;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IPU;      /* 输入上拉，读线上电平 */
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(DHT_GPIO_PORT, &GPIO_InitStruct);
}

static uint8_t DHT_PinLevel(void)
{
    return GPIO_ReadInputDataBit(DHT_GPIO_PORT, DHT_PIN) ? 1U : 0U;
}

/**
 * @brief  等待单总线变成指定电平
 * @retval 1 等到了；0 超时（传感器没接 / 没应答）
 */
static uint8_t DHT_WaitLevel(uint8_t expect)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t limit = (uint32_t)DHT_TIMEOUT_US * (SystemCoreClock / 1000000U);

    while (DHT_PinLevel() != expect)
    {
        if ((DWT->CYCCNT - start) >= limit)
        {
            return 0;
        }
    }
    return 1;
}

static void DHT_Init(void)
{
    DWT_Init();
    RCC_APB2PeriphClockCmd(DHT_GPIO_CLK, ENABLE);
    DHT_PinOut();
    g_dht_next_tick = g_ticks + DHT_POWERUP_MS;     /* 上电先等 2s */
}

/**
 * @brief  读一次 DHT11
 *
 *   时序段里（应答 + 40bit，共约 4.5ms）必须关中断：否则 SysTick 每 1ms 进来
 *   一次，一打断就把 54µs 的低电平拉成几百µs，位宽判断全乱。
 *   前面那 20ms 的起始拉低不敏感，仍用带中断的 Delay_ms，少占用时基。
 *
 * @retval 1 数据有效，结果在 g_humi_* / g_temp_*；0 无应答或校验不符
 */
static uint8_t DHT11_Read(void)
{
    uint8_t  data[5];
    uint8_t  i, j;
    uint8_t  ok = 0;

    for (i = 0; i < 5; i++)
    {
        data[i] = 0;
    }

    /* 1. 起始信号：拉低 20ms（表7 18~30ms） */
    DHT_PinOut();
    GPIO_ResetBits(DHT_GPIO_PORT, DHT_PIN);
    Delay_ms(20);
    GPIO_SetBits(DHT_GPIO_PORT, DHT_PIN);           /* 释放总线 */
    DHT_PinIn();
    delay_us(DHT_GO_US);        /* 表7 Tgo 典型 13µs；这里不能等 1ms，
                                 * 否则传感器 83µs 的应答低电平已经过去 */

    __disable_irq();

    /* 2. 应答：低 83µs -> 高 87µs */
    if (!DHT_WaitLevel(0)) { goto done; }
    if (!DHT_WaitLevel(1)) { goto done; }

    /* 3. 40bit，高位先发。每位：先等到低电平(54µs)出现并结束，
     *    再量随后那段高电平有多宽 —— 24µs 是 0，71µs 是 1。 */
    for (i = 0; i < 5; i++)
    {
        for (j = 0; j < 8; j++)
        {
            uint32_t start, high_us;

            if (!DHT_WaitLevel(0)) { goto done; }   /* 等本位低电平开始 */
            if (!DHT_WaitLevel(1)) { goto done; }   /* 等本位低电平结束 */

            start = DWT->CYCCNT;
            if (!DHT_WaitLevel(0)) { goto done; }   /* 等本位高电平结束 */
            high_us = (DWT->CYCCNT - start) / (SystemCoreClock / 1000000U);

            data[i] = (uint8_t)(data[i] << 1);
            if (high_us > DHT_BIT_TH_US)
            {
                data[i] |= 1U;
            }
        }
    }

    /* 4. 校验：湿度高 + 湿度低 + 温度高 + 温度低 == 校验字节 */
    if ((uint8_t)(data[0] + data[1] + data[2] + data[3]) == data[4])
    {
        g_humi_int  = data[0];
        g_humi_dec  = data[1];
        g_temp_int  = data[2];
        g_temp_neg  = (uint8_t)((data[3] & 0x80U) ? 1U : 0U);  /* Bit7 = 符号位 */
        g_temp_dec  = (uint8_t)(data[3] & 0x7FU);
        ok = 1;
    }

done:
    __enable_irq();
    DHT_PinOut();                                   /* 交还总线，保持空闲高电平 */
    return ok;
}

/**
 * @brief  读一次并把温湿度打到调试助手接收区（面板上就是黑色接收区）
 */
static void DHT11_Show(void)
{
    if (DHT11_Read())
    {
        printf("[DHT11] Temp = %s%u.%02d C    Humi = %u.%u %%RH\r\n",
               g_temp_neg ? "-" : "",
               (unsigned)g_temp_int, (unsigned)g_temp_dec,
               (unsigned)g_humi_int, (unsigned)g_humi_dec);
    }
    else
    {
        g_dht_fail++;
        printf("[DHT11] read FAIL  fail=%lu  (check: DATA->E6/PE6, VCC->3V3, GND)\r\n",
               (unsigned long)g_dht_fail);
    }
}

/* Apply_Led 定义在文件后部（紧贴硬件输出区），命令处理要先用它，故先行声明 */
static void Apply_Led(void);

/**
 * @brief  处理一个收到的字节：命令优先，非命令按回显/HEX 模式处理
 */
static void Handle_RxByte(uint8_t ch)
{
    switch (ch)
    {
        case '1':                           /* LED 开：启动自动换色循环 */
            if (!g_led_run)
            {
                g_led_run   = 1;
                g_color_idx = 0;            /* 从红灯起 */
                g_led_ms    = 0;            /* 重新计 500ms */
            }
            Apply_Led();
            printf("[CMD] LED ON  -> color cycle start from RED\r\n");
            break;

        case '0':                           /* 蜂鸣器开：长响 */
            g_buzz_mode = BUZZ_MODE_HOLD;
            BUZZ_ON();
            printf("[CMD] Buzzer ON -> hold\r\n");
            break;

        case 't': case 'T':                 /* 立刻读一次温湿度 */
            DHT11_Show();
            g_dht_next_tick = g_ticks + DHT_SAMPLE_MS;
            break;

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

    /* DHT11 接 E6(PE6)：使能 DWT 微秒延时 + 配总线引脚，内部已安排上电等 2s */
    DHT_Init();

    /* ---- 上电：把配置区打印到接收区，相当于工具打开后绿色区的第一屏 ---- */
    printf("\r\n");
    printf("### Wildfire MCU Serial Assistant (firmware side) ###\r\n");
    printf("cmd: c=config  o=open  x=clear  h=hex  e=echo  k=status  t=temp+humi\r\n");
    printf("KEY1 = LED cycle on/off, KEY2 = buzzer intermittent\r\n");
    printf("DHT11 on E6(PE6): auto print every 2s\r\n");
    Report_Config();

    /* ---- 上电默认：LED 红色起循环 + 蜂鸣器长响 ---- */
    /* Buzzer_Init() 内部会把 PA8 拉低静音，所以初始化后要显式置一次初值 */
    g_led_run    = 1;
    g_color_idx  = 0;
    g_led_ms     = 0;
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
                g_color_idx = 0;
                g_led_ms    = 0;      /* 重新开始计 500ms，先亮红色 */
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

        /* 字符型接收：一次突发只取最后一个字符交给命令处理 */
        {
            int ch = Rx_GetLast();
            if (ch >= 0)
            {
                Handle_RxByte((uint8_t)ch);
            }
        }

        /* 蜂鸣器间断节奏 */
        Service_Buzzer();

        /* DHT11：按表2 最小采样周期 2s 读一次温湿度，打到接收区显示。
         * 放在主循环里而不是中断里，因为读一次要关中断约 4.5ms，
         * 放中断会破坏 SysTick 时基与按键消抖。 */
        if ((g_ticks - g_dht_next_tick) < 0x80000000U)
        {
            g_dht_next_tick = g_ticks + DHT_SAMPLE_MS;
            DHT11_Show();
        }

        /* LED 换色已在 SysTick 中断内完成，这里只负责把变化打印到串口 */
        if (g_color_event)
        {
            g_color_event = 0;
            printf("[SysTick] LED -> %s\r\n", s_color_name[g_color_idx]);
        }
    }
}
