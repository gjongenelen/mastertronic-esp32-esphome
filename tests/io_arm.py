"""Exercise the actual Cortex-M0 binary with a deliberately small peripheral model."""
from pathlib import Path
from struct import pack, unpack, unpack_from
from binascii import crc_hqx
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_CPU_ARM_CORTEX_M0

base = 0x08000000
image = (Path(__file__).resolve().parents[1] / "build/mt-io.bin").read_bytes()
v = unpack_from("<48I", image)
u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
for start, size in [(base, 65536), (0x20000000, 8192), (0x40000000, 0x23000),
                    (0x48000000, 0x2000), (0xe000e000, 4096)]:
    u.mem_map(start, size)
u.mem_write(base, image)
u.mem_write(base+0xfc00, pack("<4i", -10, 0, 0, 160))
u.reg_write(UC_ARM_REG_SP, v[0])
u.reg_write(UC_ARM_REG_PC, v[1])
rcc, tim, uart, adc, i2c = 0x40021000, 0x40000400, 0x40013800, 0x40012400, 0x40005400
gpio = [0]*6
tx, rx = bytearray(), bytearray()
adc_ready, conversions = True, []


def load(addr):
    return unpack("<I", u.mem_read(addr, 4))[0]


def save(addr, val):
    u.mem_write(addr, pack("<I", val))


def read(uc, access, addr, size, val, arg):
    if addr == rcc:
        save(addr, load(addr) | (1 << 25))
    elif addr == rcc+4:
        save(addr, load(addr) | 8)
    elif addr == adc+8:
        save(addr, load(addr) & ~0x80000004)  # calibration and ADSTART self-clear
    elif addr == uart+0x1c:
        save(addr, 0x80 | (0x20 if rx else 0))
    elif addr == uart+0x24:
        save(addr, rx.pop(0))


def write(uc, access, addr, size, val, arg):
    if addr == uart+0x28:
        tx.append(val & 255)
    elif addr == adc+8 and val & 4:
        conversions.append(load(adc+0x40))
        save(adc, 5 if adc_ready else 1)
    elif 0x48000000 <= addr < 0x48001800 and addr % 1024 == 0x18:
        i = (addr-0x48000000)//1024
        gpio[i] = (gpio[i] | (val & 65535)) & ~(val >> 16)


save(adc, 5)
save(adc+0x40, 912)
save(i2c+0x18, 16)  # absent sensor
u.hook_add(UC_HOOK_MEM_READ, read, begin=0x40000000, end=0x40022fff)
u.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x40000000, end=0x480017ff)


def run():
    u.emu_start(u.reg_read(UC_ARM_REG_PC) | 1, 0, count=20000)


def irq(idx):
    ctx = u.context_save()
    sentinel = base + 0xff00
    u.reg_write(UC_ARM_REG_LR, sentinel | 1)
    u.emu_start(v[idx], sentinel, count=1000)
    assert u.reg_read(UC_ARM_REG_PC) == sentinel
    u.context_restore(ctx)


def request(seq, op, ch=0, a=0, b=0, c=0, d=0, e=0, expected=0):
    frame = pack("<4B7IH", 165, 90, op, ch, 123, seq, a, b, c, d, e, 0)
    rx.extend(frame + pack("<H", crc_hqx(frame, 65535)))
    tx.clear()
    run()
    if not tx and op in (5, 12) and ch == 9:
        before = len(conversions)
        for t in range(10):
            assert not tx and gpio == [0, 2, 0, 0, 0, 0]
            irq(15)
            run()
            assert len(conversions) - before == (t+1)//2
    assert len(tx) == 36 and tx[:4] == bytes((165, 90, op | 128, ch)), (len(rx),tx.hex(),hex(u.reg_read(UC_ARM_REG_PC)))
    sid, number, state, inputs, count, value, uptime, code, crc = unpack_from("<7I2H", tx, 4)
    assert code == expected and sid == 123 and number == seq and crc_hqx(tx[:34], 65535) == crc, (seq, op, ch, code, expected, hex(inputs), hex(value))
    return state, count


run()
assert not tx and gpio == [0, 2, 0, 0, 0, 0] and load(uart+12) == 417
assert not load(adc+12) & (1 << 13)  # CONT disabled
assert load(rcc+4) & 0x3c0003 == 0x280002 and load(0xe000e014) == 47999
assert request(1, 1, a=0x324f494d) == (0, 0)
assert request(2, 3) == (0x8000, 0)
# All four channels, shared tick. A=10 ms, B=20 ms, C=30 ms, sample=40 ms.
assert request(3, 11, 15, (5000 << 16) | 40, 10, 20, 30) == (0x800f, 0)
assert gpio == [0, 32, 4096, 4, 0, 0] and load(tim+0x2c) == 47999
for expected in [33, 32, 33, 32, 33, 32]:
    save(tim+0x10, 1)
    irq(32)
    assert gpio[1] == expected and load(tim+0x2c) == 2399
assert load(tim)  # timer-only mode does not finish at a zero count
for seq, bits, pins in [(4, 13, [32,4096,0]), (5, 9, [32,0,0]),
                        (6, 1, [0,0,0]), (7, 0, [2,0,0])]:
    for _ in range(10):
        irq(15)
    assert request(seq, 2) == (0x8000 | bits, 3) and gpio[1:4] == pins
assert not load(tim)
assert request(8, 5, 0, 1000, 1, 3, 5000) == (0x8001, 0)
for expected in [1, 0, 1, 0, 1, 2]:
    save(tim+0x10, 1)
    irq(32)
    assert gpio[1] == expected
assert request(9, 2) == (0x8000, 3)
assert request(10, 11, 15, (5000 << 16) | 100, 100, 100, 100) == (0x800f, 0)
save(0x48000010, 2)
irq(15)
run()
assert gpio == [0, 2, 0, 0, 0, 0] and request(11, 2) == (1 << 16, 0)
save(0x48000010, 0)
assert request(12, 4) == (0, 0)
assert request(13, 3) == (0x8000, 0)
# Y direction 2 runs on PC10, with a latched stop on the PB13 edge.
save(0x48000410, 1 << 13)
assert request(14, 5, 7, 500, 2) == (0x8080, 0) and gpio[2] == 1024
save(0x48000410, 0)
irq(15)
run()
assert request(15, 2) == (32 << 16, 0) and gpio == [0, 2, 0, 0, 0, 0]
detail = unpack_from("<I", tx, 24)[0]
assert ((detail >> 28) & 7) == 2 and ((detail >> 12) & 30) == 4
assert request(16, 4) == (0, 0)
assert request(17, 3) == (0x8000, 0)
# Carrousel direction 1 drives PB8 for exactly the requested half second.
assert request(18, 5, 8, 500, 1) == (0x8100, 0)
for _ in range(499):
    irq(15)
run()
assert gpio[1] == 258
irq(15)
run()
assert request(19, 2) == (0x8000, 0) and gpio[1] == 2

def adc_tick(value):
    save(adc+0x40, value)
    irq(15)
    u.emu_start(u.reg_read(UC_ARM_REG_PC) | 1, 0, count=2000 if adc_ready else 10000)


# The previous HELLO used no extensions. Negotiate the filtered position reports.
assert unpack_from("<I", tx, 16)[0] & 0xffff == 0
assert request(1, 1, a=0x324f494d, b=0x8000) == (0, 0)
def idle_sample(value):
    before = len(conversions)
    for _ in range(50):
        adc_tick(value)
    assert len(conversions) - before == 1


for _ in range(420):
    adc_tick(2338)
for value in [2342, 2356, 2476, 2494, 2454]:
    idle_sample(value)
assert request(2, 2) == (0, 0)
assert unpack_from("<I", tx, 16)[0] == (2454 << 16) | 0x8000
for _ in range(450):
    adc_tick(2338)
assert request(3, 3) == (0x8000, 0)
assert unpack_from("<I", tx, 16)[0] == (2338 << 16) | 0xc000
seq = 3
for sample in [0, 0, 2338, 2338, 2338, 4095, 4095, 2338, 2338, 2338]:
    idle_sample(sample)
    seq += 1
    assert request(seq, 2) == (0x8000, 0)
    assert unpack_from("<I", tx, 16)[0] == (2338 << 16) | 0xc000
for values in ([100, 103, 0, 101, 110], [3700, 3710, 4095, 3750, 3703]):
    for sample in values:
        idle_sample(sample)
    seq += 1
    assert request(seq, 2) == (0x8000, 0)
    assert unpack_from("<I", tx, 16)[0] >> 16 == sorted(values)[2]
for op, ch, duration, level, mask in [(5, 4, 70, 20, 16), (5, 2, 70, 1, 4), (5, 8, 70, 1, 256)]:
    seq += 1
    assert request(seq, op, ch, duration, level)[0] == 0x8000 | mask
    before = len(conversions)
    for _ in range(70):
        adc_tick(0)
    seq += 1
    assert request(seq, 2)[0] == 0x8000 and len(conversions) == before
    assert unpack_from("<I", tx, 16)[0] >> 16 == 3710
print("Cortex-M0 syringe filter OK: 50 ms idle, exact median of five, two spikes, mixer, pump and tray paused")
assert request(1, 1, a=0x324f494d, b=0x8000) == (0, 0)
for _ in range(450):
    adc_tick(2338)
assert request(2, 2) == (0, 0)
assert request(3, 3) == (0x8000, 0)
assert request(4, 5, 9, 500, 1, 2100, 1000, 3000) == (0x8200, 0)
assert gpio[2] == 512 and gpio[0] == 0
for value in [2338]*5 + [2481] + [2338]*5:
    adc_tick(value)
assert request(5, 2) == (0x8200, 0) and unpack_from("<I", tx, 16)[0] >> 16 == 2338
for _ in range(8):  # Fifth 2 ms sample confirms the median crossing three times.
    adc_tick(2100)
assert gpio[2] == 512
adc_tick(2100)
assert request(6, 2) == (0x8000, 0) and gpio[2] == 0
detail=unpack_from("<I", tx, 24)[0]
assert (detail >> 28) & 7 == 5 and detail & 8191 == 2100
assert request(7, 5, 9, 300, 2) == (0x8200, 0) and gpio[0] == 256
adc_ready = False  # No conversion ready.
adc_tick(2100)
adc_tick(2100)
assert request(8, 2) == (32 << 16, 0) and gpio[0] == 0

# v2.3. Reproduce the measured endpoints and one count of drift at rest.
def report():
    flags, _, detail = unpack_from("<3I", tx, 16)
    assert flags & 0xa000 == 0xa000
    elapsed = ((detail >> 17) & 511) | ((flags & 0xfe0) << 4)
    return (detail >> 28) & 7, elapsed, detail & 8191


adc_ready = True
assert request(1, 1, a=0x324f494d, b=0xa000) == (32 << 16, 0)
assert request(2, 4) == (0, 0)
for _ in range(480):
    adc_tick(2441)
assert request(3, 3) == (0x8000, 0)
assert request(4, 5, 9, 10000, 1, 238, 146, 2440) == (0x8200, 0)
assert gpio[2] == 512
seq = 4
for ms in range(1, 2209):
    adc_tick(2441-ms)
    if ms % 100 == 0:
        seq += 1
        assert request(seq, 2) == (0x8200, 0)
    if ms < 2208:
        assert gpio[2] == 512
assert gpio[2] == 0
seq += 1
assert request(seq, 2) == (0x8000, 0)
assert report() == (5, 2208, 237)
print("ADC 2441 -> 238, calibration 146..2440, filtered target stop at 2208 ms")

# Lower endpoint, single-count inward move, no minimum displacement.
for _ in range(270):
    adc_tick(145)
seq += 1
assert request(seq, 5, 9, 60000, 2, 146, 146, 2440) == (0x8200, 0)
assert gpio[0] == 256
for _ in range(6):
    adc_tick(146)
assert gpio[0] == 0
seq += 1
assert request(seq, 2) == (0x8000, 0)
assert report() == (5, 6, 146)
for _ in range(270):
    adc_tick(146)
for ms, direction, target, code, detail in [
    (0, 2, 2440, 4, 1), (60001, 2, 2440, 4, 1),
    (5000, 2, 2441, 4, 3), (5000, 1, 240, 4, 5), (5000, 1, 146, 1, 7)
]:
    seq += 1
    assert request(seq, 5, 9, ms, direction, target, 146, 2440, expected=code) == (0x8000, 0)
    assert unpack_from("<I", tx, 24)[0] == detail
    assert not gpio[0] and not gpio[2]

# Keep sending heartbeats while the ADC progresses, but miss the requested target.
seq += 1
assert request(seq, 5, 9, 1301, 2, 2440, 146, 2440) == (0x8200, 0)
for ms in range(1, 1302):
    adc_tick(146+ms)
    if ms % 100 == 0:
        seq += 1
        assert request(seq, 2) == (0x8200, 0)
assert gpio[0] == 0
seq += 1
assert request(seq, 2) == (32 << 16, 0)
assert report() == (1, 1301, 1442)
print("Cortex-M0 OK: pumps, leak stop, Y, tray, ADC loss, legacy targets, long targets and timeout")

# Target mode must be negotiated. The original jog session cannot start it.
cookie = 0x31564f4d
assert request(1, 1, a=0x324f494d, b=0x9000) == (32 << 16, 0)
assert request(2, 4) == (0, 0)
assert request(3, 3) == (0x8000, 0)
assert request(4, 12, 6, 2, cookie, expected=1) == (0x8000, 0)
assert request(1, 1, a=0x324f494d, b=0x9000, c=cookie) == (0, cookie)
assert request(2, 3) == (0x8000, 0)
save(0x48000410, (1 << 14) | (1 << 13))
assert request(3, 12, 6, 2, cookie) == (0x8000, 0)
assert unpack_from("<I", tx, 24)[0] == 0x8e660002
paused = len(conversions)
assert request(4, 12, 7, 0, cookie) == (0x8080, 0)
assert gpio[2] == 1024
save(0x48000410, 1 << 14)
adc_tick(140)
assert gpio[2] == 1024 and gpio[0] == 32768
for _ in range(400):
    adc_tick(140)
assert len(conversions) == paused
assert request(5, 2) == (0x8000, 0) and gpio[2] == gpio[0] == 0
assert unpack_from("<I", tx, 24)[0] == 0x8e710000
assert request(6, 12, 6, 2, cookie) == (0x8040, 0)
assert gpio[1] == (1 << 12) | 2
save(0x48000410, 0)
adc_tick(140)
assert gpio[1] == 0x9002
for _ in range(405):
    adc_tick(140)
assert gpio[1] == 0x1002
# Five encoder cycles between ticks, no ESP round trip.
for i in range(5):
    save(0x48000010, 1 << 12)
    run()
    assert gpio[1] == 0x1002
    save(0x48000010, 0)
    run()
assert gpio[1] == 0x9002
assert request(7, 2) == (0x8040, 0)
for _ in range(400):
    adc_tick(140)
assert request(8, 2) == (0x8000, 0) and gpio[1] == 2
assert unpack_from("<I", tx, 24)[0] == 0x8e610002
assert len(conversions) == paused
for _ in range(260):
    adc_tick(140)
assert request(9, 12, 9, 2735, cookie) == (0x8200, 0)
assert gpio[0] == 256
# A loaded syringe can still be taking up slack at the second STATUS.
before = len(conversions)
for _ in range(250):
    adc_tick(140)
    assert gpio[0] == 256 and not gpio[2]
assert len(conversions) - before == 125
assert request(10, 2) == (0x8200, 0)
for _ in range(40):
    adc_tick(2450)
    assert gpio[0] == 256 and not gpio[2]
for distance in (200, 80, 40, 20):
    levels = []
    for _ in range(40):
        adc_tick(2735-distance)
        assert gpio[0] == 256
        levels.append(gpio[2])
    assert 0 in levels and 512 in levels
for _ in range(6):
    adc_tick(2735)
assert gpio[0] == 256 and gpio[2] == 512
before = len(conversions)
for _ in range(405):
    adc_tick(2735)
assert len(conversions) - before == 40
assert not gpio[0] and not gpio[2]
assert request(11, 2) == (0x8000, 0)
assert unpack_from("<I", tx, 24)[0] == 0x8e910aaf
assert request(12, 12, 8, 5, cookie) == (0x8100, 0)
assert gpio[1] == 514
assert request(13, 7) == (0, 0) and gpio == [0, 2, 0, 0, 0, 0]
print("Cortex-M0 targets OK: handshake, Y clearance, brake, fast X pulses, syringe and carousel KILL")

# Exercise the compiled PB8/PB9 bridge, including re-indexing after KILL.
assert request(1, 1, a=0x324f494d, b=0x9000, c=cookie) == (0, cookie)
assert request(2, 3) == (0x8000, 0)
seq = 2
ticks = 0


def tray_command(target, running=True):
    global seq
    seq += 1
    assert request(seq, 12, 8, target, cookie) == (0x8100 if running else 0x8000, 0)


def tray_ticks(count, high):
    global seq, ticks
    save(0x48000010, 16 if high else 0)
    for _ in range(count):
        adc_tick(2735)
        ticks += 1
        if ticks % 100 == 0:
            seq += 1
            assert request(seq, 2)[0] in (0x8100, 0x8000)


def tray_done(target):
    global seq
    seq += 1
    assert request(seq, 2) == (0x8000, 0)
    assert unpack_from("<I", tx, 24)[0] == 0x8e810000 | target
    assert gpio[1] == 2


def tray_trim():
    tray_ticks(815, True)
    assert gpio[1] == 258
    tray_ticks(170, False)
    assert gpio[1] == 770
    tray_ticks(410, False)


tray_command(0)
assert gpio[1] == 514
save(0x48001410, 32)
tray_ticks(480, True)
tray_ticks(50, False)
tray_ticks(10, True)
assert gpio[1] == 770
tray_trim()
tray_done(0)
tray_command(1, False)
tray_done(1)
# Keep PF5 high throughout. A new search for Home would never complete.
for vial in (12, 11, 10):
    tray_command(vial)
    assert gpio[1] == 258
    tray_ticks(50, True)
    tray_ticks(10, False)
    assert gpio[1] == 770
    tray_ticks(410, False)
    assert gpio[1] == 258
    tray_ticks(300, False)
    assert gpio[1] == 770
    tray_ticks(410, False)
    assert gpio[1] == 514
    tray_ticks(10, True)
    tray_trim()
    tray_done(vial)
tray_command(10, False)
tray_done(10)
tray_command(11)
assert gpio[1] == 514
tray_ticks(50, True)
tray_ticks(50, False)
tray_ticks(10, True)
tray_trim()
tray_done(11)
print("Cortex-M0 carousel OK: Home=1, 1 to 12 to 11 to 10, idle at 10, 10 to 11 and trim")

# Dispense from above the goal. The motor can only drive PC9 or brake.
seq += 1
assert request(seq, 12, 9, 2690, cookie) == (0x8200, 0)
states = []
for _ in range(65):
    adc_tick(2735)
    assert gpio[2] == 512
    states.append(gpio[0])
assert 0 in states and 256 in states
for _ in range(10):
    adc_tick(2690)
assert gpio[0] == 256 and gpio[2] == 512
seq += 1
assert request(seq, 10) == (0, 0) and not gpio[0] and not gpio[2]
for _ in range(500):
    adc_tick(2690)
    assert not gpio[0] and not gpio[2]
print("Cortex-M0 syringe OK: drive, brake, release and DISARM without reversal")

# Exercise raw frames without any ESP or dashboard checks.
def send(*args, **kwargs):
    global seq
    seq += 1
    return request(seq, *args, **kwargs)


assert send(3) == (0x8000, 0)
assert send(12, 7, 1, cookie) == (0x8000, 0)
assert unpack_from("<I", tx, 24)[0] == 0x8e7b0001  # station unknown
save(0x48000410, 1 << 14)
assert send(12, 6, 2, cookie) == (0x8040, 0)
save(0x48000410, 0)
for _ in range(405):
    adc_tick(2690)
for _ in range(5):
    for level in (1, 0):
        save(0x48000010, level << 12)
        run()
assert send(2) == (0x8040, 0)
for _ in range(405):
    adc_tick(2690)
assert send(2) == (0x8000, 0) and gpio[1] == 2
assert unpack_from("<I", tx, 24)[0] == 0x8e610002
assert send(12, 7, 1, cookie) == (0x8080, 0)
assert gpio[0] == 32768 and gpio[2] == 0
save(0x48000410, 1 << 13)
for i in range(1650):
    assert gpio[0] == 32768 and gpio[2] == 0
    for level in (1, 0):
        save(0x48000010, level << 7)
        u.emu_start(u.reg_read(UC_ARM_REG_PC) | 1, 0, count=400)
    if i % 4 == 0:
        adc_tick(2690)
    if i % 400 == 0:
        assert send(2) == (0x8080, 0)
assert gpio[0] == 32768 and gpio[2] == 1024
for _ in range(405):
    adc_tick(2690)
assert send(2) == (0x8000, 0) and gpio[0] == gpio[2] == 0
assert unpack_from("<I", tx, 24)[0] == 0x8e710001
assert unpack_from("<I", tx, 16)[0] & 0x464 == 0x464
assert send(10) == (0, 0)
assert request(1, 1, a=0x324f494d, b=0x9000, c=cookie) == (0, cookie)
seq = 1
assert send(3) == (0x8000, 0)
assert unpack_from("<I", tx, 16)[0] & 0x464 == 0x64  # locked even without the old position
for y in (1 << 13, 0):  # even a false raised input must not release X
    save(0x48000410, y)
    for channel in (6, 8):
        assert send(12, channel, 0, cookie) == (0x8000, 0)
        assert unpack_from("<I", tx, 24)[0] == 0x8e060000 | (channel << 20)
        for direction in (1, 2):
            assert send(5, channel, 30, direction, expected=1) == (0x8000, 0)
            assert gpio == [0, 2, 0, 0, 0, 0]
save(0x48000410, 1 << 13)
assert send(12, 7, 0, cookie) == (0x8080, 0) and gpio[2] == 1024
save(0x48000410, 0)
for _ in range(405):
    adc_tick(2690)
assert send(5, 6, 30, 1) == (0x8040, 0) and gpio[1] == 0x1002
save(0x48000410, 1 << 13)
adc_tick(2690)
assert gpio[1] == 2 and send(2) == (32 << 16, 0)
print("Cortex-M0 needle OK: 1650 PA7 edges, Y brake, blocked direct X/tray START and MOVE until Home")

# Negotiate depth feedback. Use real GPIO edges faster than the 1 ms tick.
save(0x48000410, 1 << 14)
save(0x48000010, 0)
draw, push, rinse = 0x31525953, 0x32525953, 0x324e4952
assert request(1, 1, a=0x324f494d, b=0x9000, c=cookie, d=0x31504544) == (32 << 16, cookie)
assert request(1, 1, a=0x324f494d, b=0x9000, c=cookie, d=0x31504544, e=rinse) == (32 << 16, rinse)
assert request(1, 1, a=0x324f494d, b=0x9400, c=cookie, d=0x31504544, e=rinse) == (32 << 16, draw)
titrate = 0x33525953
assert request(1, 1, a=0x324f494d, b=0x9600, c=cookie, d=0x31504544, e=rinse) == (32 << 16, titrate)
assert unpack_from("<I", tx, 16)[0] & 0x800
seq = 1
assert send(4) == (0, 0)
assert send(3) == (0x8000, 0)
assert send(12, 6, 2, cookie) == (0x8040, 0)
save(0x48000410, 0)
for _ in range(405):
    adc_tick(2690)
for _ in range(5):
    for level in (1, 0):
        save(0x48000010, level << 12)
        run()
assert send(2) == (0x8040, 0)
for _ in range(405):
    adc_tick(2690)
assert send(2) == (0x8000, 0)
for depth, station in [(123, 1), (4095, 2), (0, 2), (123, 0)]:
    assert send(12, 7, 1, cookie, 0, depth, station, expected=4) == (0x8000, 0)
    assert not gpio[0] and not gpio[2]


def y_pulses(count):
    for _ in range(count):
        for level in (1, 0):
            save(0x48000010, level << 7)
            u.emu_start(u.reg_read(UC_ARM_REG_PC) | 1, 0, count=450)


assert send(5, 7, 30, 1)[0] == 0x8080
y_pulses(8)
save(0x48000410, 1 << 13)
adc_tick(2690)
assert not gpio[0] and not gpio[2]
y_pulses(2)
for _ in range(110):
    adc_tick(2690)
assert send(2) == (0x8000, 10 << 20)
assert send(5, 7, 30, 1)[0] == 0x8080
y_pulses(123)
for _ in range(140):
    adc_tick(2690)
assert send(10) == (0, 133 << 20)
assert send(3) == (0x8000, 133 << 20)
assert send(12, 7, 0, cookie)[0] == 0x8080
save(0x48000410, 0)
for _ in range(405):
    adc_tick(2690)
assert send(2) == (0x8000, 0)
assert send(12, 7, 1, cookie, 0, 133, 2)[0] == 0x8080
save(0x48000410, 1 << 13)
y_pulses(132)
assert gpio[0] == 32768 and gpio[2] == 0
y_pulses(1)
assert gpio[0] == 32768 and gpio[2] == 1024
for _ in range(405):
    adc_tick(2690)
assert send(2) == (0x8000, 133 << 20)
assert unpack_from("<I", tx, 24)[0] == 0x8e710001
assert send(10) == (0, 133 << 20)
print("Cortex-M0 taught Y OK: station binding, manual PA7 count, coast, disarm, recall and brake at 133")

# One 0.220 mL draw, with isolated spikes followed by sustained saturation.
for _ in range(450):
    adc_tick(198)
assert send(3)[0] == 0x8000
# Titration requires Chamber. Reject the same command at Rinse.
assert send(12, 9, 150, titrate, expected=1)[0] == 0x8000
assert not gpio[0] and not gpio[2]
assert send(12, 9, 1102, cookie)[0] == 0x8200
for _ in range(30):
    adc_tick(420)
assert gpio[0] == 256 and not gpio[2]
for value in (4095, 420, 0, 420, 420, 420, 420, 420):
    adc_tick(value)
    assert gpio[0] == 256 and not gpio[2]
    assert send(2)[0] == 0x8200 and unpack_from("<I", tx, 16)[0] >> 16 == 420
for ms in range(500):
    adc_tick(4095)
    if ms < 5:
        assert gpio[0] == 256 and not gpio[2]
    else:
        assert (gpio[0], gpio[2]) in ((256, 512), (0, 0))
    if ms % 100 == 99:
        assert send(2)[0] == 0x8200
        assert unpack_from("<I", tx, 24)[0] == 0x8e900000 | 1102
for _ in range(9):
    adc_tick(430)
    assert not gpio[0] and not gpio[2]
adc_tick(430)
assert gpio[0] == 256 and not gpio[2]
for ms in range(500):
    adc_tick(1102)
    if ms % 100 == 99:
        send(2)
assert unpack_from("<I", tx, 24)[0] == 0x8e910000 | 1102
assert not gpio[0] and not gpio[2] and send(10)[0] == 0
print("Cortex-M0 syringe gap OK: same draw and target after 500 ms without feedback")

# Y remains down at Rinse. A missing ADC cannot start either the
# syringe or B/C. Five new samples are enough even without STABLE.
assert send(3)[0] == 0x8000
adc_tick(65535)
for c_ms in (0, 90):
    assert send(12, 9, 100, push, 1, 100, c_ms)[0] == 0x8000
    assert unpack_from("<I", tx, 24)[0] == 0x8e980064
for _ in range(5):
    adc_tick(1102)
assert send(12, 9, 100, cookie, 1)[0] == 0x8000
assert unpack_from("<I", tx, 24)[0] == 0x8e980064
assert send(12, 9, 100, push, 1, 100)[0] == 0x8204
assert not (unpack_from("<I", tx, 16)[0] & 0x4000)
# Hold each level long enough to cross the five-sample median at 10 ms.
before = len(conversions)
for ms in range(450):
    adc_tick(90 if ms < 20 else 97 + (ms // 35 % 2) * 17)
    if ms == 5:
        assert len(conversions) - before == 3 and gpio[0] == 256 and gpio[2] == (512 | 4096)
assert send(2)[0] == 0x8000
assert unpack_from("<I", tx, 24)[0] == 0x8e910064
assert not (unpack_from("<I", tx, 16)[0] & 0x4000)
assert send(12, 9, 900, draw)[0] == 0x8200
assert send(10)[0] == 0
print("Cortex-M0 recipe OK: no pump on refusal, Empty+B and draw without STABLE")

# Cancel halfway through the five samples. Neither the stroke nor its
# two pumps may start, even after the original request would be complete.
for stop in (6, 10, 7):
    assert send(3)[0] == 0x8000
    seq += 1
    frame = pack("<4B7IH", 165, 90, 12, 9, 123, seq, 100, push, 1, 100, 90, 0)
    rx.extend(frame + pack("<H", crc_hqx(frame, 65535)))
    tx.clear()
    run()
    for _ in range(5):
        adc_tick(1102)
        assert not tx and gpio == [0, 2, 0, 0, 0, 0]
    assert send(stop, 9 if stop == 6 else 0)[0] == (0x8000 if stop == 6 else 0)
    for _ in range(15):
        adc_tick(1102)
        assert len(tx) == 36 and gpio == [0, 2, 0, 0, 0, 0]
    if stop == 6:
        assert send(10)[0] == 0
print("Cortex-M0 preflight OK: STOP, DISARM and KILL cancel syringe and both drains")

# Run the real STM32 I2C register transactions against a TSL2591 model.
# The peripheral is live at address 0x29, even after losing its settings.
regs = {0xa0: 0, 0xa1: 0, 0xb2: 0x50, 0xb3: 0, 0xb4: 0, 0xb5: 0}
register = None
writes, samples = [], []


def sensor_write(uc, access, addr, size, val, arg):
    global register
    if addr == i2c+4:
        assert val & 0x3ff == 0x29 << 1
        if not val & (1 << 10):
            register = None
        elif register == 0xb4:
            samples.append(regs[0xb4] | regs[0xb5] << 8)
    if addr == i2c+0x28:
        if register is None:
            register = val
        else:
            writes.append((register, val))
            regs[register] = val
            if register == 0xa0:
                regs[0xb3] = 0


def sensor_read(uc, access, addr, size, val, arg):
    global register
    save(addr, regs[register])
    register += 1


u.hook_add(UC_HOOK_MEM_WRITE, sensor_write, begin=i2c+4, end=i2c+0x28)
u.hook_add(UC_HOOK_MEM_READ, sensor_read, begin=i2c+0x24, end=i2c+0x24)
save(i2c+0x18, 2 | 4 | 32 | 64)  # TXIS, RXNE, STOPF, TC
u.reg_write(UC_ARM_REG_SP, v[0])
u.reg_write(UC_ARM_REG_PC, v[1])
run()
assert regs[0xa0] == 3 and regs[0xa1] == 16
assert request(1, 1, a=0x324f494d) == (0, 0)
seq = 1
diag = 0x31544c4d
for _ in range(500):
    irq(15)
run()  # Finish the idle loop before delivering the next UART byte.
writes.clear()
regs[0xb3] = 1
assert send(8, a=diag) == (0, 0)  # Zero in darkness is normal.
assert not writes and samples == [0] and unpack_from("<I", tx, 24)[0] == 0x29500000
assert send(3)[0] == 0x8000
assert send(5, 5, 30000, 1)[0] == 0x8020
regs[0xb4] = 123
assert send(8, a=diag)[0] == 0x8020 and not writes
assert unpack_from("<I", tx, 24)[0] == 0x2950007b


def begin_zero(enable=3, control=16, valid=1, cookie=diag):
    global seq
    writes.clear()
    samples.clear()
    regs.update({0xa0: enable, 0xa1: control, 0xb3: valid, 0xb4: 0, 0xb5: 0})
    seq += 1
    frame = pack("<4B7IH", 165, 90, 8, 0, 123, seq, cookie, 0, 0, 0, 0, 0)
    rx.extend(frame + pack("<H", crc_hqx(frame, 65535)))
    tx.clear()
    run()
    assert not tx and samples == [0]
    assert writes == [(0xa0, 0), (0xa1, 16), (0xa0, 3)]


def finish_zero(value, reason, delay=120):
    # A stale word before AVALID must never become the new measurement.
    regs[0xb4] = 99
    for _ in range(delay-1):
        adc_tick(1102)
    assert not tx and samples == [0]
    if value is not None:
        regs.update({0xb3: 1, 0xb4: value & 255, 0xb5: value >> 8})
    adc_tick(1102)
    run()
    assert len(tx) == 36 and tx[:4] == bytes((165, 90, 136, 0))
    sid, number, state, inputs, count, data, uptime, code, crc = unpack_from("<7I2H", tx, 4)
    assert sid == 123 and number == seq and not code and crc_hqx(tx[:34], 65535) == crc, (seq, op, ch, code, expected, hex(inputs), hex(value))
    assert state == 0x8020 | (reason << 10) and data == 0x29500000 | (value or 0)
    assert samples == ([0] if value is None else [0, value])
    assert len(writes) == 3 and gpio[5] == 64
    assert send(2)[0] == 0x8020


begin_zero(0, 0, 0)
finish_zero(2409, 8)
begin_zero(enable=1)
finish_zero(2409, 2)
begin_zero(control=0)
finish_zero(2059, 3)
begin_zero(valid=0)
finish_zero(1617, 4, 150)
begin_zero()
finish_zero(0, 1)
begin_zero()
finish_zero(None, 7, 200)
begin_zero(cookie=0)
finish_zero(123, 0)
begin_zero()
save(i2c+0x18, 16)  # NACK on the second attempt: return the original zero.
for _ in range(120):
    adc_tick(1102)
run()
save(i2c+0x18, 2 | 4 | 32 | 64)
assert len(tx) == 36 and samples == [0] and crc_hqx(tx[:34], 65535) == unpack_from("<H",tx,34)[0]
assert unpack_from("<I", tx, 24)[0] == 0x29500000 and unpack_from("<H", tx, 32)[0] == 0
assert unpack_from("<I", tx, 12)[0] == 0x8020 | (7 << 10)
begin_zero()
assert send(7)[0] == 0 and not gpio[5]
for _ in range(210):
    adc_tick(1102)
assert len(tx) == 36 and samples == [0]  # No delayed light reply after KILL.
assert request(1, 1, a=0x324f494d) == (0, 0)
seq = 1
assert send(3)[0] == 0x8000
assert send(5, 5, 3000, 1)[0] == 0x8020
begin_zero()
save(0x48000010, 2)
adc_tick(1102)
run()
assert not gpio[5] and samples == [0] and len(tx) == 36
assert unpack_from("<I", tx, 12)[0] >> 16 == 1
print("Cortex-M0 light OK: dark, normal, reset, settings, AVALID, zero, timeout, legacy, KILL and leak")
