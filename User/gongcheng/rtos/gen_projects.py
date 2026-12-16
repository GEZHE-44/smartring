#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
生成五个 FreeRTOS 工程的 Keil uvprojx 文件。
做法：以已验证可编译的 KEY_CTL.uvprojx 为模板，只替换
输出名 / 分散加载文件 / 头文件搜索路径 / 源码分组 四处，
其余芯片设置（STM32F103VE、Cortex-M3、RAM/ROM 布局）原样继承。
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TEMPLATE = os.path.join(ROOT, "..", "keyctl", "KEY_CTL.uvprojx")

COMMON = "..\\Common"
INC = ";".join([
    COMMON + "\\libs",
    COMMON + "\\Source",
    COMMON + "\\Config",
    COMMON + "\\FreeRTOS",
    COMMON + "\\FreeRTOS\\include",
    COMMON + "\\FreeRTOS\\portable\\RVDS\\ARM_CM3",
    ".\\Source",
])

BSP = ["bsp_led.c", "bsp_buzzer.c", "bsp_debug.c", "bsp_key_rtos.c"]
DRIVER = ["stm32f10x_gpio.c", "stm32f10x_rcc.c", "stm32f10x_exti.c",
          "stm32f10x_usart.c", "misc.c", "system_stm32f10x.c"]
RTOS_SRC = ["tasks.c", "queue.c", "list.c", "timers.c", "event_groups.c"]
RTOS_PORT = ["portable\\MemMang\\heap_4.c", "portable\\RVDS\\ARM_CM3\\port.c"]

# 目录名 -> 工程/输出名
PROJECTS = {
    "p1_blink_buzz":      "RT_P1_BLINK",
    "p2_rgb_sequence":    "RT_P2_RGB",
    "p3_key_switch":      "RT_P3_KEY",
    "p4_key_color_cycle": "RT_P4_CYCLE",
    "p5_exti_buzzer":     "RT_P5_EXTI",
}


def file_entry(name, path):
    return (
        "            <File>\n"
        f"              <FileName>{name}</FileName>\n"
        "              <FileType>1</FileType>\n"
        f"              <FilePath>{path}</FilePath>\n"
        "            </File>\n"
    )


def group(name, entries):
    return (
        "        <Group>\n"
        f"          <GroupName>{name}</GroupName>\n"
        "          <Files>\n"
        + "".join(entries) +
        "          </Files>\n"
        "        </Group>\n"
    )


def build_groups():
    out = []
    out.append(group("Source", [file_entry("main.c", ".\\Source\\main.c")]))
    out.append(group("BSP", [file_entry(f, COMMON + "\\Source\\" + f) for f in BSP]))
    out.append(group("Driver", [file_entry(f, COMMON + "\\libs\\" + f) for f in DRIVER]))
    out.append(group("FreeRTOS", [file_entry(f, COMMON + "\\FreeRTOS\\" + f) for f in RTOS_SRC]
                                 + [file_entry(os.path.basename(p), COMMON + "\\FreeRTOS\\" + p)
                                    for p in RTOS_PORT]))
    out.append(group("Startup", [
        '            <File>\n'
        '              <FileName>startup_stm32f10x_hd.s</FileName>\n'
        '              <FileType>2</FileType>\n'
        f'              <FilePath>{COMMON}\\libs\\startup_stm32f10x_hd.s</FilePath>\n'
        '            </File>\n']))
    return "".join(out)


def make(proj_dir, out_name):
    with open(TEMPLATE, "r", encoding="utf-8", errors="ignore") as f:
        txt = f.read()

    txt = txt.replace("<OutputName>KEY_CTL</OutputName>",
                      f"<OutputName>{out_name}</OutputName>")
    scatter = f"<ScatterFile>{COMMON}\\libs\\RT.sct</ScatterFile>"
    txt = re.sub(r"<ScatterFile>.*?</ScatterFile>", lambda _m: scatter, txt)
    txt = txt.replace("<IncludePath>.\\libs;.\\Source</IncludePath>",
                      f"<IncludePath>{INC}</IncludePath>")

    m = re.search(r"      <Groups>.*?      </Groups>\n", txt, re.S)
    if not m:
        raise SystemExit("template: <Groups> block not found")
    new_groups = "      <Groups>\n" + build_groups() + "      </Groups>\n"
    txt = txt[:m.start()] + new_groups + txt[m.end():]

    os.makedirs(os.path.join(ROOT, proj_dir), exist_ok=True)
    dst = os.path.join(ROOT, proj_dir, out_name + ".uvprojx")
    with open(dst, "w", encoding="utf-8", newline="\r\n") as f:
        f.write(txt)
    print("generated:", dst)


def main():
    for d, n in PROJECTS.items():
        src = os.path.join(ROOT, d, "Source", "main.c")
        if not os.path.exists(src):
            print("SKIP (no main.c):", src, file=sys.stderr)
            continue
        make(d, n)


if __name__ == "__main__":
    main()
