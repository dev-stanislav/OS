/* PC clocks: the PIT gives the 250 Hz tick, the TSC (calibrated against the
 * PIT) the monotonic time, the CMOS clock the date. */
#define LOG_CHANNEL "time"
#include <arch/io.h>
#include <arch/x86.h>
#include <kernel/init.h>
#include <kernel/internal.h>
#include <kernel/log.h>
#include <kernel/string.h>
#include <kernel/time.h>

#define PIT_HZ 1193182u
#define PIT_RELOAD ((PIT_HZ + HZ / 2) / HZ)
#define TICK_NS ((u64)PIT_RELOAD * NSEC_PER_SEC / PIT_HZ)

static void (*tick_fn)(void);
static u64 ticks;
static bool use_tsc;
static u64 tsc_base, tsc_mult;          /* ns = (tsc - base) * mult >> 32 */
static u64 last_ns;

/* (a * m) >> 32 without 128-bit arithmetic; the result fits in 64 bits. */
static u64 mul_shr32(u64 a, u64 m)
{
    u64 ah = a >> 32, al = (u32)a, mh = m >> 32, ml = (u32)m;
    return ((al * ml) >> 32) + al * mh + ah * ml + ((ah * mh) << 32);
}

static u16 pit_counter(void)
{
    outb(0x43, 0x00);                   /* latch channel 0 */
    u8 lo = inb(0x40);
    return (u16)(lo | (inb(0x40) << 8));
}

/* TSC cycles during `count` PIT periods, measured with channel 2 (its gate
 * and output are reachable through port 0x61); 0 when the PIT is stuck. */
static u64 tsc_measure(u16 count)
{
    outb(0x61, (inb(0x61) & 0xFC) | 1); /* gate on, speaker off */
    outb(0x43, 0xB0);                   /* channel 2, mode 0: one shot */
    outb(0x42, (u8)count);
    outb(0x42, (u8)(count >> 8));
    u64 start = rdtsc(), end = start;
    for (u32 spin = 0; spin < 50000000; spin++) {
        if (inb(0x61) & 0x20) {
            end = rdtsc();
            break;
        }
    }
    outb(0x61, inb(0x61) & 0xFC);
    return end - start;
}

static bool tsc_calibrate(void)
{
    char option[8];
    if (cmdline_value("clock", option, sizeof(option)) && !strcmp(option, "pit")) return false;
    if (!cpu_has(CPU_TSC)) return false;
    const u16 count = PIT_HZ / 50;      /* 20 ms */
    u64 best = 0;
    for (int i = 0; i < 3; i++) {       /* the shortest run was disturbed least */
        u64 cycles = tsc_measure(count);
        if (cycles && (!best || cycles < best)) best = cycles;
    }
    u64 hz = best * PIT_HZ / count;
    if (hz < 1000000) return false;     /* stopped or nonsensical counter */
    cpu_info.mhz = (u32)((hz + 500000) / 1000000);
    tsc_mult = (NSEC_PER_SEC << 32) / hz;
    tsc_base = rdtsc();
    return true;
}

u64 clock_ns(void)
{
    irqflags_t flags = irq_save();
    u64 ns;
    if (use_tsc) {
        ns = mul_shr32(rdtsc() - tsc_base, tsc_mult);
    } else if (tick_fn) {
        /* Ticks plus the progress of the current period.  A tick that is
         * pending but not yet counted would make time step back; the clamp
         * below hides that. */
        u32 elapsed = PIT_RELOAD - MIN((u32)pit_counter(), PIT_RELOAD);
        ns = ticks * TICK_NS + (u64)elapsed * NSEC_PER_SEC / PIT_HZ;
    } else {
        ns = 0;                         /* before clock_init() */
    }
    if (ns < last_ns) ns = last_ns;
    last_ns = ns;
    irq_restore(flags);
    return ns;
}

void clock_delay(u32 us)
{
    if (use_tsc) {
        u64 end = clock_ns() + (u64)us * 1000;
        while (clock_ns() < end) cpu_relax();
        return;
    }
    /* Count PIT steps directly: works with interrupts off as well. */
    u64 remaining = (u64)us * PIT_HZ / 1000000 + 1;
    u16 previous = pit_counter();
    while (remaining) {
        u16 now = pit_counter();
        u32 step = previous >= now ? (u32)(previous - now) : (u32)previous + PIT_RELOAD - now;
        previous = now;
        remaining -= MIN((u64)step, remaining);
        cpu_relax();
    }
}

const char *clock_name(void) { return use_tsc ? "tsc" : "pit"; }

static bool timer_irq(int irq, void *ctx)
{
    (void)irq, (void)ctx;
    ticks++;
    tick_fn();
    return true;
}

void clock_init(void (*tick)(void))
{
    use_tsc = tsc_calibrate();
    outb(0x43, 0x34);                   /* channel 0, mode 2: periodic */
    outb(0x40, (u8)PIT_RELOAD);
    outb(0x40, (u8)(PIT_RELOAD >> 8));
    tick_fn = tick;
    if (irq_request(0, timer_irq, NULL, "timer")) panic("cannot claim the timer interrupt");
    if (use_tsc) kinfo("TSC %u MHz, tick %u Hz", cpu_info.mhz, HZ);
    else kinfo("no usable TSC, using the PIT as clock, tick %u Hz", HZ);
}

/* --- CMOS real-time clock ------------------------------------------------------ */
static u8 cmos_read(u8 reg)
{
    outb(0x70, reg);                    /* bit 7 clear: NMI stays enabled */
    return inb(0x71);
}
static void cmos_write(u8 reg, u8 value)
{
    outb(0x70, reg);
    outb(0x71, value);
}
static u8 from_bcd(u8 v) { return (u8)((v >> 4) * 10 + (v & 15)); }
static u8 to_bcd(unsigned v) { return (u8)(((v / 10) << 4) | (v % 10)); }

static void rtc_sample(u8 raw[7])
{
    static const u8 regs[7] = {0x00, 0x02, 0x04, 0x07, 0x08, 0x09, 0x32};
    for (u32 spin = 0; spin < 1000000 && (cmos_read(0x0A) & 0x80); spin++) cpu_relax();
    for (unsigned i = 0; i < 7; i++) raw[i] = cmos_read(regs[i]);
}

bool rtc_read(struct ktm *tm)
{
    u8 a[7], b[7];
    /* Two equal samples: no update happened in between. */
    rtc_sample(a);
    for (int tries = 0; tries < 5; tries++) {
        memcpy(b, a, sizeof(b));
        rtc_sample(a);
        if (!memcmp(a, b, sizeof(a))) break;
    }
    u8 status_b = cmos_read(0x0B);
    bool pm = a[2] & 0x80;
    a[2] &= 0x7F;
    if (!(status_b & 0x04))
        for (unsigned i = 0; i < 7; i++) a[i] = from_bcd(a[i]);
    if (!(status_b & 0x02)) a[2] = (u8)(a[2] % 12 + (pm ? 12 : 0));     /* 12-hour clock */
    unsigned century = a[6] >= 19 && a[6] <= 22 ? a[6] : 20;
    *tm = (struct ktm){.second = a[0], .minute = a[1], .hour = a[2], .day = a[3],
                       .month = a[4], .year = (int)(century * 100 + a[5])};
    return tm->second < 60 && tm->minute < 60 && tm->hour < 24 && tm->day >= 1 &&
           tm->day <= 31 && tm->month >= 1 && tm->month <= 12;
}

void rtc_write(const struct ktm *tm)
{
    u8 status_b = cmos_read(0x0B);
    bool binary = status_b & 0x04, h24 = status_b & 0x02;
    unsigned hour = (unsigned)tm->hour;
    u8 pm = 0;
    if (!h24) {
        pm = hour >= 12 ? 0x80 : 0;
        hour = hour % 12 ? hour % 12 : 12;
    }
    u8 values[7] = {(u8)tm->second, (u8)tm->minute, (u8)hour, (u8)tm->day, (u8)tm->month,
                    (u8)(tm->year % 100), (u8)(tm->year / 100)};
    static const u8 regs[7] = {0x00, 0x02, 0x04, 0x07, 0x08, 0x09, 0x32};
    irqflags_t flags = irq_save();
    cmos_write(0x0B, status_b | 0x80);  /* hold updates while writing */
    for (unsigned i = 0; i < 7; i++) {
        u8 v = binary ? values[i] : to_bcd(values[i]);
        cmos_write(regs[i], i == 2 ? (u8)(v | pm) : v);
    }
    cmos_write(0x0B, status_b);
    irq_restore(flags);
}
