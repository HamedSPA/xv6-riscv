# مستند فاز اول: فراخوان سیستمی `getprocs` و برنامه `ps` در xv6-riscv

این مستند مطابق **بخش اول صورت پروژه (بخش ۳، صفحات ۷ تا ۹)** و با ساختار هماهنگ با مستندات فازهای بعدی تهیه شده است و تمام نیازمندی‌ها، جزئیات پیاده‌سازی، فایل‌های تغییریافته/اضافه‌شده و نتایج آزمایش‌های واقعی در QEMU را شرح می‌دهد.

---

## ۱. نیازمندی‌های خواسته‌شده در صورت پروژه

مطابق صفحات ۷ تا ۹ صورت پروژه، اهداف و الزامات فاز اول عبارت‌اند از:

1. **تعریف ساختار مشترک اطلاعات فرآیند (`struct pinfo`)**:
   - تعریف ساختار `struct pinfo` شامل `pid`، `ppid`، `state`، `uint64 sz` و `char name[16]` در فایل هدری مشترک (مانند `kernel/pinfo.h`) و در دسترس قرار دادن آن برای برنامه‌های کاربر از طریق `#include` در `user/user.h`.
2. **افزودن فراخوان سیستمی `int getprocs(struct pinfo *buf, int max)`**:
   - تعریف شماره فراخوان (`SYS_getprocs`) در `kernel/syscall.h`
   - اعلان `extern` و ثبت نگاشت شماره به تابع در جدول `syscalls` در `kernel/syscall.c`
   - نوشتن تابع `sys_getprocs` در `kernel/sysproc.c`
   - افزودن `entry("getprocs")` به `user/usys.pl` برای تولید stub اسمبلی کاربر
   - افزودن پروتوتایپ `getprocs` به `user/user.h`
   - افزودن برنامه‌های کاربر بخش اول به `UPROGS` در `Makefile`
3. **رفتار و نکات پیاده‌سازی `getprocs`**:
   - نوشتن اطلاعات حداکثر `max` فرآیند غیر از `UNUSED` در `buf` و برگرداندن تعداد فرآیندهای نوشته‌شده؛ در صورت نامعتبر بودن آرگومان‌ها برگرداندن `-1`.
   - دریافت آدرس کاربر (`buf`) با `argaddr` و نوشتن داده تنها از طریق `copyout` (هرگز نوشتن مستقیم روی آدرس کاربر انجام نشود).
   - گرفتن قفل `p->lock` هنگام خواندن فیلدهای فرآیند، و گرفتن قفل `wait_lock` هنگام خواندن `p->parent` با حفظ ترتیب قفل‌های `kwait` در `kernel/proc.c` (ابتدا `wait_lock` و سپس `p->lock`).
   - جمع‌آوری اطلاعات در یک بافر موقت داخل هسته، آزادسازی همه قفل‌ها و سپس فراخوانی `copyout` (زیرا `copyout` ممکن است بلوکه شود یا به page fault بخورد).
   - قرار دادن `ppid = 0` برای فرآیند `init` (که والد ندارد).
4. **برنامه کاربری `user/ps.c`**:
   - فراخوانی `getprocs` و چاپ یک سطر جدول (`PID`, `PPID`, `STATE`, `SIZE`, `NAME`) برای هر فرآیند با نمایش وضعیت به صورت متن (`RUNNING`، `SLEEPING` و ...) نه عدد.
5. **خروجی مورد انتظار و برنامه آزمون کاربر**:
   - تطابق خروجی `ps` در شل با خروجی `Ctrl+P` (`procdump`).
   - نوشتن برنامه آزمون کاربر (اضافه‌شده به `UPROGS` در `Makefile`) که چند فرزند با `fork` بسازد (از جمله فرآیندهای خوابیده)، `PID` و `PPID` درست آن‌ها را با `ps`/`getprocs` بررسی کند و حالت‌های `max` کمتر و بیشتر از تعداد فرآیندها را بیازماید.

---

## ۲. کارهای انجام‌شده و جزئیات پیاده‌سازی

### ۲-۱. ساختار مشترک `struct pinfo` و وضعیت فرآیندها (`kernel/pinfo.h` و `kernel/proc.h`)
- فایل [kernel/pinfo.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/pinfo.h) ایجاد شد و محافظ هدر (`#ifndef PINFO_H ... #endif`) در آن قرار گرفت تا include هم‌زمان در هسته و کاربر باعث تعریف تکراری نشود.
- `enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };` از `kernel/proc.h` به `kernel/pinfo.h` منتقل شد و `kernel/proc.h` نیز `"pinfo.h"` را include می‌کند. به این ترتیب سمت کاربر (`ps.c` و `pstest.c`) و هسته یک تعریف واحد برای مقادیر وضعیت فرآیند دارند.
- در فاز ۱ فیلدهای پایه (`pid`, `ppid`, `state`, `sz`, `name[16]`) تعریف شدند و در فازهای ۲ و ۳ فیلدهای مربوط به MLFQ و CFS نیز در همین ساختار توسعه یافتند تا نیاز به تغییر رابط `getprocs` در فازهای بعد نباشد.

### ۲-۲. مسیر ثبت و اتصال فراخوان سیستمی `getprocs`
1. **[kernel/syscall.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.h)**: شماره `#define SYS_getprocs 23` (بلافاصله پس از `SYS_sync = 22`) تعریف شد.
2. **[kernel/syscall.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.c)**: اعلان `extern uint64 sys_getprocs(void);` اضافه و `[SYS_getprocs] = sys_getprocs` در آرایه `syscalls` ثبت شد.
3. **[user/usys.pl](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/usys.pl)**: خط `entry("getprocs");` اضافه شد تا هنگام ساخت، stub اسمبلی (`li a7, SYS_getprocs` و `ecall`) در `user/usys.S` تولید شود.
4. **[user/user.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/user.h)**: `#include "kernel/pinfo.h"` و امضای `int getprocs(struct pinfo *buf, int max);` اضافه شدند.
5. **[kernel/sysproc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/sysproc.c)** و **[kernel/defs.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/defs.h)**: تابع `sys_getprocs(void)` آدرس بافر کاربر را با `argaddr(0, &addr)` و سقف تعداد را با `argint(1, &max)` از `trapframe` می‌خواند و `kgetprocs(addr, max)` (اعلان شده در `kernel/defs.h`) را صدا می‌زند.

### ۲-۳. پیاده‌سازی هسته‌ای `kgetprocs` (`kernel/proc.c`)
تابع `kgetprocs(uint64 addr, int max)` در [kernel/proc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/proc.c) به عنوان تابع اصلی جمع‌آوری اطلاعات فرآیندها (مشابه ساختار `kfork`/`kwait`/`procdump` در همان فایل) پیاده‌سازی شد:

- **اعتبارسنجی اولیه آرگومان‌ها**:
  - اگر `addr == 0 || max <= 0` باشد، بلافاصله `-1` برمی‌گرداند.
- **جلوگیری از سرریز پشته هسته با `kalloc()` و جلوگیری از نشت حافظه**:
  - پشته هسته هر فرآیند در xv6 تنها یک صفحه (`PGSIZE = 4096` بایت) است. به جای تعریف آرایه `struct pinfo tmp[NPROC]` روی پشته هسته (که با بزرگ‌تر شدن `struct pinfo` در فازهای ۲ و ۳ به حدود `88 * 64 = 5632` بایت رسیده و قطعاً باعث سرریز پشته هسته می‌شد)، یک صفحه موقت با `kalloc()` تخصیص داده و با `memset(tmp, 0, PGSIZE)` صفر می‌شود تا بایت‌های padding بین فیلدها اطلاعات قبلی کرنل را به فضای کاربر نشت ندهند.
  - مقدار سقف `limit` برابر کمینه `max`، `NPROC` و `PGSIZE / sizeof(struct pinfo)` قرار داده می‌شود تا نوشتن در بافر موقت هرگز از مرز صفحه عبور نکند.
- **قفل‌گذاری امن و بدون بن‌بست (Deadlock-Free)**:
  - ابتدا `acquire(&wait_lock)` گرفته می‌شود و در هر تکرار حلقه روی `proc[NPROC]`، قفل `acquire(&p->lock)` اخذ و پس از کپی فیلدها آزاد می‌شود (`release(&p->lock)`). در پایان حلقه `release(&wait_lock)` انجام می‌شود.
  - این ترتیب دقیقاً مطابق `kwait()` است و تضمین می‌کند که هنگام خواندن `p->parent->pid` فرآیند والد توسط پردازنده دیگری آزاد (`freeproc`) نشود.
  - تنها فرآیندهای دارای `p->state != UNUSED` خوانده می‌شوند. برای `init` (و هر فرآیند با `p->parent == 0`) مقدار `ppid = 0` تنظیم می‌شود و نام فرآیند با `safestrcpy` کپی می‌گردد.
- **انتقال امن به فضای کاربر پس از آزادسازی قفل‌ها**:
  - تنها پس از آزاد کردن همه قفل‌ها، در صورت `count > 0` با `copyout(cur->pagetable, cur->sz, addr, (char *)tmp, (uint64)count * sizeof(struct pinfo))` داده‌ها به حافظه کاربر منتقل می‌شوند. اگر آدرس کاربر نامعتبر، فقط‌خواندنی یا خارج از محدوده `cur->sz` باشد، `copyout` مقدار `-1` برمی‌گرداند، بافر موقت با `kfree(tmp)` آزاد شده و `-1` به کاربر برگردانده می‌شود.

### ۲-۴. برنامه کاربری `ps` (`user/ps.c`)
برنامه [user/ps.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/ps.c):
- آرایه `static struct pinfo procs[NPROC];` را به‌صورت `static` در بخش BSS تعریف می‌کند تا پشته ۱ صفحه‌ای برنامه کاربر (`USERSTACK = 1`) در فازهای ۲ و ۳ سرریز نکند.
- تابع `state_name(int state)` عدد `state` را با یک آرایه نگاشت به رشته متنی (`UNUSED`, `USED`, `SLEEPING`, `RUNNABLE`, `RUNNING`, `ZOMBIE` و در صورت نامعتبر بودن `UNKNOWN`) تبدیل می‌کند.
- از آنجا که `printf` در `user/printf.c` از تعیین‌کننده‌های عرض ستون مانند `%-8s` پشتیبانی نمی‌کند، توابع کمکی `print_spaces`، `print_str_col` و `print_u64_col` نوشته شدند تا ستون‌های جدول (`PID`, `PPID`, `STATE`, `SIZE`, `NAME` و ستون‌های زمان‌بندهای بعدی) کاملاً مرتب و هم‌تراز چاپ شوند.

### ۲-۵. برنامه آزمون کاربر `pstest` (`user/pstest.c`)
برنامه [user/pstest.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/pstest.c) موارد زیر را به‌صورت خودکار بررسی می‌کند:
1. **`test_invalid_args`**: بررسی برگرداندن `-1` برای بافر `NULL`، `max == 0`، `max < 0`، آدرس نگاشت‌نشده (`0xdeadbeef`)، صفحه کد فقط‌خواندنی (`0x10`) و بافر متقاطع با انتهای فضای آدرس (`sbrk(0)`).
2. **`test_max_bounds`**: بررسی حالت `max > total` (با `max = NPROC`) و حالت‌های `max < total` (با `max = 2` و `max = 1`) همراه با مقدار نگهبان (sentinel) در خانه بعدی آرایه برای اطمینان از عدم نوشتن خارج از سقف `max`.
3. **`test_children_and_ps`**:
   - ایجاد دو فرزند که روی `read` یک `pipe` مسدود می‌شوند (تا در وضعیت پایدار `SLEEPING` بمانند و با `wakeup(&ticks)` در وقفه ساعت موقتاً به `RUNNABLE` نپرند) و یک فرزند سوم روی `busy_gate` که هنگام اسنپ‌شات زنده است.
   - بررسی اینکه `init` (`pid == 1`) دارای `ppid == 0`، والد (`pstest`) در وضعیت `RUNNING` و هر سه فرزند دارای `ppid` برابر با `PID` والد و نام `"pstest"` باشند.
   - اجرای هم‌زمان `ps` هنگام زنده بودن فرزندان برای مشاهده مستقیم خروجی جدول، و سپس آزادسازی و جمع‌آوری (`wait`) هر سه فرزند.
4. **`test_zombie_state`**: ایجاد یک فرزند که فوراً `exit(0)` می‌دهد و بررسی دیده شدن آن در وضعیت `ZOMBIE` پیش از فراخوانی `wait(0)`.

### ۲-۶. آماده‌سازی `Makefile`
در [Makefile](file:///home/am-o-sh/OS/os_project/xv6-riscv/Makefile):
- متغیر `SCHEDULER` با مقدار پیش‌فرض `RR` و فلگ کامپایل `-DSCHEDULER_$(SCHEDULER)` اضافه شد تا در فازهای بعدی امکان انتخاب زمان‌بند در زمان کامپایل بدون تداخل با کد پایه فراهم باشد.
- `$U/_ps\` و `$U/_pstest\` به `UPROGS` اضافه شدند.

---

## ۳. نحوه کامپایل و اجرا

```sh
# ساخت و اجرا با زمان‌بند پیش‌فرض (RR) و ۳ هسته
make clean
make qemu

# یا اجرا با ۱ هسته
make clean
make qemu CPUS=1
```

در شل xv6:
```sh
ps
pstest
```
همچنین با زدن `Ctrl+P` در کنسول، `procdump()` اطلاعات فرآیندهای هسته را چاپ می‌کند که با خروجی `ps` قابل مقایسه است. برای خروج از QEMU از ترکیب کلید `Ctrl+A` و سپس `X` استفاده می‌شود.

---

## ۴. نتایج واقعی اجرای آزمایش‌ها در QEMU

### ۴-۱. خروجی `ps`، `Ctrl+P` و `pstest` روی `CPUS=3` (`SCHEDULER=RR`)
```text
xv6 kernel is booting

hart 1 starting
hart 2 starting
init: starting sh
$ ps
PID   PPID  STATE     SIZE    QUEUE  WAIT    BURST  CONF  NAME
1     0     SLEEPING  16384   1      0       2      50    init
2     1     SLEEPING  20480   1      0       2      50    sh
3     2     RUNNING   24576   3      0       2      50    ps
$
1 sleep  init
2 sleep  sh
pstest
PASS: invalid arguments
PASS: max < total (2) and max > total (64)
Waiting for sleeping children...
PASS: forked children PID/PPID/state/name

--- ps output with active children ---
PID   PPID  STATE     SIZE    QUEUE  WAIT    BURST  CONF  NAME
1     0     SLEEPING  16384   1      0       2      50    init
2     1     SLEEPING  20480   1      0       2      50    sh
4     2     SLEEPING  24576   3      0       2      50    pstest
5     4     SLEEPING  24576   3      0       2      50    pstest
6     4     SLEEPING  24576   3      0       2      50    pstest
7     4     SLEEPING  24576   3      0       2      50    pstest
8     4     RUNNING   24576   3      0       2      50    ps
--------------------------------------
PASS: child cleanup and wait
PASS: zombie state

ALL PSTEST CHECKS PASSED
$
```

*(توضیح: ستون‌های `QUEUE`, `WAIT`, `BURST`, `CONF` در خروجی فعلی `ps` پس از ادغام فاز ۲ اضافه شده‌اند؛ در حالت خالص فاز ۱ ستون‌های پایه `PID`, `PPID`, `STATE`, `SIZE`, `NAME` نمایش داده می‌شدند.)*

### ۴-۲. بررسی تک‌هسته (`CPUS=1`)
روی `CPUS=1` نیز دستورهای `ps`، `Ctrl+P` و `pstest` بدون خطا اجرا شدند و تمام بررسی‌های `pstest` با نتیجه `ALL PSTEST CHECKS PASSED` به پایان رسیدند (`init` با `ppid = 0`، هر سه فرزند `pstest` با `ppid = 4` و `ps` با `ppid = 4` در حالت `RUNNING`).

---

## ۵. فهرست فایل‌های مربوط به فاز ۱

- [kernel/pinfo.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/pinfo.h) — تعریف مشترک `enum procstate` و `struct pinfo`
- [kernel/proc.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/proc.h) — استفاده از `pinfo.h` برای یکسان‌سازی `enum procstate`
- [kernel/syscall.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.h) — تعریف شماره فراخوان `SYS_getprocs`
- [kernel/syscall.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.c) — ثبت `sys_getprocs` در جدول `syscalls`
- [kernel/sysproc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/sysproc.c) — پیاده‌سازی `sys_getprocs` و خواندن آرگومان‌های کاربر
- [kernel/defs.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/defs.h) — اعلان `kgetprocs`
- [kernel/proc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/proc.c) — پیاده‌سازی امن `kgetprocs` با `kalloc`/`wait_lock`/`p->lock`/`copyout`
- [user/usys.pl](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/usys.pl) — افزودن `entry("getprocs")` برای تولید stub اسمبلی
- [user/user.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/user.h) — شامل‌سازی `kernel/pinfo.h` و اعلان `getprocs`
- [user/ps.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/ps.c) — برنامه کاربری نمایش جدول فرآیندها
- [user/pstest.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/pstest.c) — برنامه آزمون خودکار فاز ۱
- [Makefile](file:///home/am-o-sh/OS/os_project/xv6-riscv/Makefile) — افزودن `_ps` و `_pstest` به `UPROGS` و پشتیبانی از `SCHEDULER`
- [README_PHASE1_GETPROCS.md](file:///home/am-o-sh/OS/os_project/xv6-riscv/README_PHASE1_GETPROCS.md) — این مستند
