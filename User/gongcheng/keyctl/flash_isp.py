"""STM32F103 串口 ISP 烧录（AN3155 + F103 BootLoader 实际命令表）

用法: python flash_isp.py [hex路径] [串口号]

本机 Get 返回的命令表：00 01 02 11 21 31 43 63 73 82
F1 与前些工程踩过的差别（之前失败的真实原因）：
  Erase(0x43) 参数是 **2 字节页数**，0xFFFF 才是全片擦除；只发 1 个 0xFF 会被判无效帧
  Go(0x21) 必须带长度字节 0x04 再接 4 字节地址
  F1 没有 flash 解锁概念，别发 0x73 当解锁（那是读保护解除）
"""
import sys
import time

import serial

ACK = 0x79

DEFAULT_HEX = r"D:/Documents/qwen-agent/0YnwU6HRnv/default/gongcheng/keyctl/Output/KEY_CTL.hex"
DEFAULT_PORT = "COM4"
PAGE = 1024          # F103 HD 页大小
CHUNK = 128          # 每包字节数，4 的倍数且不超过页


def xor(bs):
    x = 0
    for b in bs:
        x ^= b
    return x


def ab(a):
    return bytes([(a >> 24) & 0xFF, (a >> 16) & 0xFF, (a >> 8) & 0xFF, a & 0xFF])


def load_hex(path):
    mem, ext = {}, 0
    for line in open(path, "r", errors="ignore"):
        line = line.strip()
        if not line or line[0] != ":":
            continue
        rec = bytes.fromhex(line[1:])
        n, off, typ = rec[0], (rec[1] << 8) | rec[2], rec[3]
        data = rec[4:4 + n]
        if typ == 0:
            for i, d in enumerate(data):
                mem[ext + off + i] = d
        elif typ == 1:
            break
        elif typ == 2:
            ext = ((data[0] << 8) | data[1]) << 4
        elif typ == 4:
            ext = ((data[0] << 8) | data[1]) << 16
    return mem


class ISP:
    def __init__(self, s):
        self.s = s

    def drain(self, settle=0.15):
        """把串口里已经躺着的字节读干净，保证下一帧从干净状态开始"""
        self.s.timeout = 0.05
        out = b""
        for _ in range(6):
            b = self.s.read(64)
            if not b:
                time.sleep(settle / 6)
                continue
            out += b
        return out

    def cmd(self, c, params=b"", want_reply=False, ack_timeout=6.0):
        """发一帧，等 ACK。返回 (True/False/None, 回复字节)"""
        body = bytes([c, 0xFF]) + params
        frame = body + bytes([xor(body)])

        self.drain()
        self.s.write(frame)
        self.s.flush()

        self.s.timeout = ack_timeout
        b = self.s.read(1)
        if not b:
            return None, b""
        if b[0] != ACK:
            return False, b
        if not want_reply:
            return True, b""

        self.s.timeout = 3.0
        n = self.s.read(1)
        if not n:
            return True, b""
        data = b""
        while len(data) < n[0] + 1:
            chunk = self.s.read(n[0] + 1 - len(data))
            if not chunk:
                break
            data += chunk
        self.drain(0.05)                      # 吃掉结束符 0xFF
        return True, n + data


def handshake(port):
    """进 BootLoader 并同步（同步阶段必须偶校验）"""
    for dtr, rts in [(False, True), (True, True), (True, False), (False, False)]:
        s = serial.Serial(port, 115200, timeout=0.3, parity=serial.PARITY_EVEN,
                          bytesize=8, stopbits=1)
        try:
            tmp = ISP(s)
            tmp.drain(0.2)
            s.dtr, s.rts = dtr, rts
            time.sleep(0.35)
            s.dtr = not dtr
            time.sleep(0.25)
            tmp.drain(0.2)
            for i in range(100):
                s.write(b"\x7f")
                s.flush()
                if s.read(1) == b"\x79":
                    print("握手成功 dtr=%s rts=%s (第%d次)" % (dtr, rts, i + 1), flush=True)
                    # AN3155：同步必须用偶校验，同步完成后立即切到 8N1。
                    # 若继续用偶校验，含奇数个 1 的字节（如 0x43）会被误读成无效帧，
                    # 表现就是 Get 能通、GetID/擦除一律回 NACK。
                    s.parity = serial.PARITY_NONE
                    s.baudrate = 115200
                    s.bytesize = 8
                    s.stopbits = 1
                    return ISP(s), (dtr, rts)
                time.sleep(0.02)
        except Exception as e:
            print("  握手异常:", type(e).__name__, e, flush=True)
        s.close()
    return None, None


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_HEX
    port = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_PORT

    mem = load_hex(path)
    if not mem:
        print("FAILED: HEX 解析为空", path)
        return 1
    start, end = min(mem), max(mem)
    blob = bytearray(mem.get(a, 0xFF) for a in range(start, end + 1))
    while len(blob) % 4:
        blob.append(0xFF)
    print("HEX %s .. %s  共 %d 字节" % (hex(start), hex(end), len(blob)), flush=True)

    isp, pins = handshake(port)
    if isp is None:
        print("FAILED: 芯片无应答（板子没上电 / 串口被占用 / 未进 BootLoader）")
        return 1

    ok, rep = isp.cmd(0x00, want_reply=True)
    cmds = list(rep[2:]) if (ok is True and len(rep) > 2) else []
    print("Get ->", ok, "版本", rep[1:2].hex() if rep and len(rep) > 1 else "?", flush=True)
    print("支持命令:", " ".join("%02X" % c for c in cmds), flush=True)
    if ok is not True:
        print("FAILED: Get 无应答")
        return 1

    # 全片擦除：帧 = 43 FF [N-1=0x00] [页号 0xFFFF=全片] XOR
    # 漏掉 N-1 那个字节，芯片会以为还要等 256 个页号，直接回 NACK
    print("全片擦除 ...", flush=True)
    ok, rep = isp.cmd(0x43, b"\x00\xff\xff", ack_timeout=25)
    print("  Erase ->", ok, rep.hex() if rep else "", flush=True)
    if ok is not True:
        print("FAILED: 擦除被拒绝")
        return 1
    print("擦除完成", flush=True)

    # 写入
    addr, total = start, 0
    print("写入 ...", flush=True)
    while addr <= end:
        limit = min(end + 1, (addr // PAGE + 1) * PAGE)
        n = min(CHUNK, limit - addr)
        blk = bytes(blob[addr - start: addr - start + n])
        ok, rep = isp.cmd(0x31, bytes([n - 1]) + ab(addr) + blk, ack_timeout=10)
        if ok is not True:
            print("FAILED: 写入 @ %s (n=%d) ack=%s %s"
                  % (hex(addr), n, ok, rep.hex() if rep else ""), flush=True)
            return 1
        addr += n
        total += n
        if total % 2048 < CHUNK:
            print("  %d / %d  (%d%%)" % (total, len(blob), total * 100 // len(blob)), flush=True)
    print("写入完成 %d 字节" % total, flush=True)

    # 回读校验
    bad, addr = 0, start
    while addr <= end:
        n = min(CHUNK, end - addr + 1)
        ok, rep = isp.cmd(0x11, bytes([n - 1]) + ab(addr), want_reply=True, ack_timeout=10)
        if ok is not True:
            print("FAILED: 回读 @ %s ack=%s" % (hex(addr), ok), flush=True)
            return 1
        m = rep[0] + 1
        if rep[1:1 + m] != bytes(blob[addr - start: addr - start + m]):
            bad += 1
            print("  校验不符 @ %s" % hex(addr), flush=True)
        addr += m
    if bad:
        print("FAILED: %d 块回读不一致" % bad)
        return 1
    print("回读校验通过：全部一致", flush=True)

    # 运行程序：Go 要带长度字节 0x04
    ok, rep = isp.cmd(0x21, b"\x04" + ab(start), ack_timeout=3)
    print("Go ->", ok, rep.hex() if rep else "", flush=True)

    # 复位并读开机打印
    s = isp.s
    time.sleep(0.8)
    s.rts = False
    for d in (False, True):
        s.dtr = d
        time.sleep(0.25)
        s.dtr = not d
        time.sleep(0.6)
        isp.drain(0.2)
        s.parity = serial.PARITY_NONE
        s.baudrate = 115200
        s.timeout = 1.5
        txt = s.read(800)
        if txt:
            print("复位 dtr=%s 后收到开机打印:" % d, flush=True)
            print(txt.decode("utf-8", "replace"), flush=True)
            s.close()
            print("FLASH DONE", flush=True)
            return 0
    s.close()
    print("FLASH DONE（未读到开机打印，请按板上复位键查看）", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
