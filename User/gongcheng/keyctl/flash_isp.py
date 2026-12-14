"""STM32 串口 ISP 烧录（AN3155 协议，逐命令清缓冲读应答，避免字节错位）
用法: python flash_isp.py
"""
import time, serial, sys

PATH = r"D:/Documents/qwen-agent/0YnwU6HRnv/default/gongcheng/keyctl/Output/KEY_CTL.hex"
PORT = "COM4"
ACK, NACK = b"\x79", b"\x1f"


def xor(bs):
    x = 0
    for b in bs:
        x ^= b
    return x


def load_hex(p):
    mem, ext = {}, 0
    for line in open(p, "r", errors="ignore"):
        line = line.strip()
        if not line or line[0] != ":":
            continue
        b = bytes.fromhex(line[1:])
        n, off, typ = b[0], (b[1] << 8) | b[2], b[3]
        data = b[4:4 + n]
        if typ == 0:
            for i, d in enumerate(data):
                mem[ext + off + i] = d
        elif typ == 1:
            break
        elif typ == 4:
            ext = ((data[0] << 8) | data[1]) << 16
    return mem


class ISP:
    def __init__(self, s):
        self.s = s

    def drain(self, quiet=0.25):
        self.s.timeout = quiet
        out = b""
        while True:
            b = self.s.read(256)
            if not b:
                return out
            out += b

    def cmd(self, c, params=b"", ack_timeout=5.0, reply=False):
        """返回 (True/False/None, 回复字节)  None=无应答"""
        self.s.reset_input_buffer()
        # AN3155 帧: 命令 0xFF 参数... XOR   (无参数时也要跟 0xFF)
        body = bytes([c, 0xFF]) + params
        pkt = body + bytes([xor(body)])
        self.s.write(pkt)
        self.s.flush()
        self.s.timeout = 0.2
        t0 = time.time()
        while time.time() - t0 < ack_timeout:
            b = self.s.read(1)
            if b == ACK:
                if reply:
                    time.sleep(0.05)
                    return True, self.drain()
                return True, b""
            if b == NACK:
                return False, b""
        return None, b""


mem = load_hex(PATH)
start, end = min(mem), max(mem)
blob = bytearray(mem.get(a, 0xFF) for a in range(start, end + 1))
while len(blob) % 4:
    blob.append(0xFF)
print("HEX", hex(start), "-", hex(end), "bytes", len(blob), flush=True)


def boot():
    for (d, r) in [(False, True), (True, True), (False, False), (True, False)]:
        s = serial.Serial(PORT, 115200, timeout=0.3, parity=serial.PARITY_EVEN,
                          bytesize=8, stopbits=1)
        try:
            s.dtr, s.rts = d, r
            time.sleep(0.3)
            s.dtr = not d
            time.sleep(0.2)
            s.reset_input_buffer()
            for _ in range(50):
                s.write(b"\x7f")
                if s.read(1) == ACK:
                    print("boot dtr=%s rts=%s OK" % (d, r), flush=True)
                    return ISP(s)
                time.sleep(0.02)
        except Exception as e:
            print("boot err", type(e).__name__, e, flush=True)
        s.close()
    return None


isp = boot()
if not isp:
    print("FAILED: 芯片无应答")
    sys.exit(1)

ok, rep = isp.cmd(0x00, reply=True)
print("Get:", ok, rep.hex(), flush=True)
ok, rep = isp.cmd(0x02, reply=True)
print("ID:", ok, rep.hex(), flush=True)

# F1 系列必须连续两次 Unlock(0x73, 参数个数 0x00)，否则编程被拒绝
for i in (1, 2):
    ok, rep = isp.cmd(0x73, b"\x00", ack_timeout=3)
    print("Unlock%d:" % i, ok, flush=True)
    if ok is not True:
        print("FAILED: 解锁失败", flush=True)
        sys.exit(1)

ok, rep = isp.cmd(0x63, reply=True)
print("ProtStatus:", ok, rep.hex(), flush=True)

print("erasing all flash (可能需要数十秒) ...", flush=True)
ok, rep = isp.cmd(0x43, ack_timeout=120)
print("EraseAll:", ok, flush=True)
if ok is not True:
    print("FAILED: 擦除失败", flush=True)
    sys.exit(1)

PAGE = 1024          # F103 高密度页大小
CH = 256             # 每包字节数（必须是 4 的倍数且 <= 页大小）
addr = start
total = 0
while addr <= end:
    limit = min(end + 1, (addr // PAGE + 1) * PAGE)   # 不跨页
    n = min(CH, limit - addr)
    blk = bytes(blob[addr - start: addr - start + n])
    ab = bytes([(addr >> 24) & 0xFF, (addr >> 16) & 0xFF,
                (addr >> 8) & 0xFF, addr & 0xFF])
    ok, rep = isp.cmd(0x31, bytes([n]) + ab + blk, ack_timeout=8)
    if ok is not True:
        print("FAILED: write @", hex(addr), "ack=", ok, rep.hex(), flush=True)
        sys.exit(1)
    addr += n
    total += n
print("write OK", total, "bytes", flush=True)

# 校验
bad = 0
addr = start
while addr <= end:
    n = min(256, end - addr + 1)
    ab = bytes([(addr >> 24) & 0xFF, (addr >> 16) & 0xFF,
                (addr >> 8) & 0xFF, addr & 0xFF])
    ok, rep = isp.cmd(0x11, bytes([n]) + ab, ack_timeout=8, reply=True)
    if ok is not True:
        print("FAILED: read @", hex(addr), ok, flush=True)
        sys.exit(1)
    m = rep[0]
    data = rep[1:1 + m]
    if data != bytes(blob[addr - start: addr - start + m]):
        bad += 1
        print("  mismatch @", hex(addr), flush=True)
    addr += m
print("verify:", "OK all match" if bad == 0 else "MISMATCH=%d" % bad, flush=True)
if bad:
    sys.exit(1)

ab = bytes([(start >> 24) & 0xFF, (start >> 16) & 0xFF,
            (start >> 8) & 0xFF, start & 0xFF])
ok, rep = isp.cmd(0x07, bytes([0x04, 0x00]) + ab, ack_timeout=3)
print("GO:", ok, "->", hex(start), flush=True)
isp.s.close()
print("FLASH DONE", flush=True)
