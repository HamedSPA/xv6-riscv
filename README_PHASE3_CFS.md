# مستند فاز سوم: پیاده‌سازی زمان‌بند Completely Fair Scheduler (CFS) در xv6-riscv

این مستند شامل دو بخش است: **خلاصه نیازمندی‌های خواسته‌شده در صورت پروژه (فاز ۳ / بخش پنجم)** و **شرح کامل پیاده‌سازی، فایل‌های تغییر یافته و نتایج آزمایش‌ها در QEMU**.

---

## ۱. نیازمندی‌های خواسته‌شده در صورت پروژه

مطابق بخش ۵ (صفحات ۱۴ تا ۱۶) صورت پروژه، موارد زیر برای فاز سوم (امتیازی) تعریف شده‌اند:

1. **افزودن فیلدهای CFS به `struct proc`**:
   - فیلدهای `nice` (بازه `20-` تا `19`، مقدار پیش‌فرض `0`)، `weight` (مقدار پیش‌فرض `1024`) و `vruntime` با مقداردهی اولیه هنگام ساخت فرآیند.
2. **نگاشت مقدار `nice` به وزن (`weight`)**:
   - کاهش حدود ۲۰ درصدی وزن به ازای هر واحد افزایش `nice` (نسبت تقریبی `1.25` بین هر مقدار و مقدار بعدی)، با وزن `1024` برای `nice = 0` (مانند مقادیر `3121` برای `-5`، `1024` برای `0`، `335` برای `5` و `110` برای `10`).
3. **فرمول‌های محاسبه `vruntime` و برش زمانی (`slice`)**:
   - به‌روزرسانی `vruntime` در هر تیک اجرای فرآیند با وزن `w`:
     $$\text{vruntime} \leftarrow \text{vruntime} + \Delta t \times \frac{1024}{w}$$
   - استفاده از ضریب مقیاس صحیح (مانند `1000`) پیش از تقسیم بر `w` برای جلوگیری از خطای گرد کردن تقسیم صحیح در xv6 (که اعداد اعشاری ندارد).
   - محاسبه برش زمانی متناسب با وزن:
     $$\text{slice}_i = \max\left(\text{min\_gran},\; L \times \frac{w_i}{\sum_j w_j}\right)$$
     با مقادیر پیشنهادی `L = 12` تیک و `min_gran = 2` تیک.
4. **جلوگیری از قبضه پردازنده توسط فرآیندهای تازه یا بیدار‌شده**:
   - هنگام ساخت فرآیند جدید یا بیدار شدن از خواب (`wakeup`)، قرار دادن `vruntime` برابر با `max(vruntime_فعلی, min_vruntime)` که `min_vruntime` کمترین `vruntime` بین فرآیندهای `RUNNABLE` و `RUNNING` است.
5. **انتخاب فرآیند در `scheduler()` و قطعیت (Determinism)**:
   - پیمایش خطی جدول `proc[NPROC]` و انتخاب فرآیند `RUNNABLE` با کمترین `vruntime`.
   - در صورت برابر بودن `vruntime`، انتخاب فرآیند با PID کوچک‌تر.
6. **پیش‌دستی (Preemption) در وقفه ساعت**:
   - به‌روزرسانی `vruntime` فرآیند در حال اجرا در وقفه ساعت و آزاد کردن پردازنده با `yield()` پس از اتمام برش زمانی (`slice`).
7. **فراخوان سیستمی `int setnice(int pid, int nice)`**:
   - تغییر `nice` (و وزن متناظر) فرآیند با `pid` داده‌شده و بازگرداندن `0` در صورت موفقیت، یا `-1` در صورت نامعتبر بودن `pid` یا `nice`.
8. **انتخاب در زمان کامپایل و دیباگ**:
   - پشتیبانی از `SCHEDULER=CFS` در `Makefile` و نمایش `nice` و `vruntime` در `procdump` (`Ctrl+P`).
9. **برنامه آزمون (`cfstest.c`) و مقایسه با Round Robin**:
   - اجرای چند فرزند محاسباتی با `nice` متفاوت برای مدت یکسان (با `uptime`) و بررسی نسبت شمارنده‌ها (مثلاً نسبت حدود `3` بین `nice = 0` و `nice = 5` چون `1024 / 335 ≈ 3.06`) و مقایسه با نتایج زمان‌بند `RR`.

---

## ۲. کارهای انجام‌شده و جزئیات پیاده‌سازی

### ۲-۱. تعریف ثابت‌ها و فیلدهای فرآیند (`kernel/proc.h` و `kernel/pinfo.h`)
- در `kernel/proc.h` ثابت‌های CFS تعریف شدند:
  - `CFS_NICE_MIN = -20`، `CFS_NICE_MAX = 19`
  - `CFS_DEFAULT_NICE = 0`، `CFS_DEFAULT_WEIGHT = 1024`
  - `CFS_PERIOD = 12` (`L`)، `CFS_MIN_GRAN = 2` (`min_gran`)
  - `CFS_VRUNTIME_SCALE = 1000ULL`
- به `struct proc` در `kernel/proc.h` فیلدهای زیر اضافه شدند (محافظت‌شده با `p->lock`):
  - `int nice`
  - `int weight`
  - `uint64 vruntime`
  - `int cfs_slice`
  (فیلد `quantum_ticks` نیز برای شمارش تیک‌های مصرف‌شده در برش زمانی فعلی استفاده می‌شود.)
- در `kernel/pinfo.h` فیلدهای `nice`، `weight` و `vruntime` به `struct pinfo` اضافه شدند تا علاوه بر `procdump`، ابزارهای سطح کاربر مانند `ps` و `cfstest` نیز بتوانند وضعیت CFS را بخوانند.

### ۲-۲. نگاشت کامل `nice` به وزن و محاسبه `vruntime` (`kernel/proc.c`)
- جدول ۴۰ تایی کامل استاندارد لینوکس (`cfs_prio_to_weight[40]`) برای کل بازه `[-20, 19]` پیاده‌سازی شد که مقادیر آن دقیقاً با جدول صورت پروژه منطبق است (`-5 -> 3121`، `0 -> 1024`، `5 -> 335`، `10 -> 110`، `-20 -> 88761`، `19 -> 15`).
- در `allocproc()` و `freeproc()` مقادیر پیش‌فرض (`nice = 0`، `weight = 1024`، `vruntime = 0`، `cfs_slice = CFS_MIN_GRAN`) تنظیم/بازنشانی می‌شوند.
- در `scheduler_tick()` تحت `#elif defined(SCHEDULER_CFS)`:
  - در هر وقفه ساعت، اگر `p->state == RUNNING` باشد، مقدار زیر به `vruntime` اضافه می‌شود:
    ```c
    p->vruntime += (1024ULL * CFS_VRUNTIME_SCALE) / (uint64)p->weight;
    p->quantum_ticks++;
    if (p->quantum_ticks >= p->cfs_slice)
      should = 1;
    ```
  - در `usertrap()` و `kerneltrap()` (`kernel/trap.c`) با برگرداندن `1` توسط `scheduler_tick()`، تابع `yield()` صدا زده می‌شود.

### ۲-۳. انتخاب فرآیند در `scheduler()` و همگام‌سازی چند‌هسته‌ای (`kernel/proc.c`)
- تابع `cfs_pick_next(&total_weight)` جدول `proc[NPROC]` را به صورت خطی پیمایش می‌کند و برای هر فرآیند با قفل مستقل `p->lock`:
  - مجموع وزن فرآیندهای `RUNNABLE` و `RUNNING` را در `total_weight` جمع می‌زند.
  - فرآیند `RUNNABLE` با کمترین `vruntime` (و در صورت تساوی، کمترین `pid`) را انتخاب می‌کند.
- در `scheduler()` پس از انتخاب `best`:
  - قفل `best->lock` گرفته شده و `best->state == RUNNABLE` دوباره بررسی می‌شود تا در حالت چند‌هسته‌ای (`CPUS >= 2`) دو هسته هم‌زمان یک فرآیند را اجرا نکنند.
  - برش زمانی `slice = max(CFS_MIN_GRAN, (CFS_PERIOD * w) / total_weight)` محاسبه و در `best->cfs_slice` ذخیره می‌شود، `quantum_ticks` صفر و `state` به `RUNNING` تغییر می‌یابد.
  - اگر هسته دیگری قبل از قفل‌گذاری `best` را برداشته باشد (`retry_immediately = 1`)، هسته بدون `wfi` بلافاصله دور بعدی اسکن را انجام می‌دهد تا فرآیند `RUNNABLE` دیگری معطل نماند.

### ۲-۴. تنظیم `min_vruntime` هنگام `fork` و `wakeup` (`kernel/proc.c`)
- تابع `cfs_min_vruntime()` کمترین `vruntime` بین تمام فرآیندهای `RUNNABLE` یا `RUNNING` را بدون نگه داشتن هیچ قفل `p->lock` دیگری محاسبه می‌کند (و اگر فرآیندی در این دو حالت نبود `0` برمی‌گرداند).
- در `kfork()`، `wakeup()` و `kkill()` پیش از گرفتن `p->lock` مقدار `min_vr = cfs_min_vruntime()` خوانده می‌شود تا ترتیب قفل‌ها کاملاً بدون بن‌بست (deadlock-free) بماند، و هنگام قرار دادن فرآیند در حالت `RUNNABLE` مقدار `vruntime` به `max(p->vruntime, min_vr)` به‌روزرسانی می‌شود.

### ۲-۵. فراخوان سیستمی `setnice`
- شماره فراخوان `SYS_setnice = 25` در `kernel/syscall.h` تعریف و در `kernel/syscall.c`، `kernel/sysproc.c` (`sys_setnice`)، `kernel/defs.h` (`ksetnice`)، `kernel/proc.c` (`ksetnice`)، `user/user.h` و `user/usys.pl` ثبت شد.
- تابع `ksetnice(int pid, int nice)` در صورتی که `pid <= 0` یا `nice` خارج از `[-20, 19]` باشد و یا فرآیند فعال (`!= UNUSED && != ZOMBIE`) با آن `pid` پیدا نشود، `-1` برمی‌گرداند؛ در غیر این صورت `p->nice` و `p->weight` را تحت `p->lock` به‌روزرسانی کرده و `0` برمی‌گرداند.

### ۲-۶. خروجی `procdump` و `ps` و `Makefile`
- در `procdump()` (`kernel/proc.c`) هنگام فعال بودن `SCHEDULER_CFS` برای هر فرآیند علاوه بر PID، وضعیت و نام، مقادیر `nice`، `weight` و `vruntime` نیز چاپ می‌شوند.
- در `kgetprocs()` مقادیر `nice`، `weight` و `vruntime` به `struct pinfo` منتقل می‌شوند و برنامه `user/ps.c` در حالت `SCHEDULER_CFS` ستون‌های `NICE`، `WEIGHT` و `VRUNTIME` را نمایش می‌دهد.
- `Makefile` به‌صورت خودکار `-DSCHEDULER_$(SCHEDULER)` را به کامپایلر می‌دهد؛ بنابراین اجرای `make clean && make qemu SCHEDULER=CFS CPUS=1` زمان‌بند CFS را فعال می‌کند. همچنین `$U/_cfstest` به `UPROGS` اضافه شد.

### ۲-۷. برنامه آزمون `user/cfstest.c`
برنامه `cfstest` چهار آزمایش خودکار انجام می‌دهد:
1. **بررسی اعتبارسنجی `setnice` و نگاشت وزن‌ها**: تست مقادیر نامعتبر (`nice = -21, 20` و `pid = -1, 0, 99999`) و بررسی صحت وزن‌های `-20, -5, 0, 5, 10, 19` از طریق `getprocs()`.
2. **آزمایش دو فرزند با `nice = 0` و `nice = 5`**: شروع هم‌زمان و پایان در `end_tick` مشترک (`120` تیک) برای مقایسه مستقیم با نسبت نظری `1024 / 335 ≈ 3.06`.
3. **آزمایش چهار فرزند با `nice = -5, 0, 5, 10`**: ایجاد رقابت چندفرآیندی (حتی در حالت `CPUS=3` با ۴ فرآیند روی ۳ هسته).
4. **آزمایش عدالت `sleep`/`wakeup` (`min_vruntime`)**: یک فرزند پیوسته CPU-bound و یک فرزند که ابتدا `40` تیک `pause` کرده و سپس به رقابت می‌پیوندد، تا اطمینان حاصل شود فرزند بیدارشده پردازنده را قبضه نمی‌کند.

---

## ۳. نحوه کامپایل و اجرا

```sh
# اجرای CFS روی ۱ هسته
make clean
make qemu SCHEDULER=CFS CPUS=1

# اجرای CFS روی ۳ هسته
make clean
make qemu SCHEDULER=CFS CPUS=3

# اجرای Round Robin برای مقایسه
make clean
make qemu SCHEDULER=RR CPUS=1
```

در شل xv6:
```sh
ps
pstest
cfstest 120
```
و با زدن `Ctrl+P` در کنسول، خروجی `procdump` شامل `nice`، `weight` و `vruntime` نمایش داده می‌شود.

---

## ۴. نتایج واقعی اجرای آزمایش‌ها در QEMU و مقایسه CFS با Round Robin

### ۴-۱. خروجی `cfstest 120` روی `SCHEDULER=CFS CPUS=1`
```text
[Test 1] setnice validation & weight mapping
PASS: setnice validation & weight table

[Test 2: nice 0 vs nice 5 (expected ~3.06x)] (2 children, duration=120 ticks)
Mid-run snapshot:
  pid=4 nice=0 weight=1024 vruntime=45000
  pid=5 nice=5 weight=335 vruntime=48896
Results (ratio relative to last child nice=5):
  child 0 (pid=4, nice=0): count=744029  ratio=2.92x
  child 1 (pid=5, nice=5): count=254838  ratio=1.00x

[Test 3: 4 children nice -5, 0, 5, 10] (4 children, duration=120 ticks)
Mid-run snapshot:
  pid=6 nice=-5 weight=3121 vruntime=104800
  pid=7 nice=0 weight=1024 vruntime=105680
  pid=8 nice=5 weight=335 vruntime=103904
  pid=9 nice=10 weight=110 vruntime=110298
Results (ratio relative to last child nice=10):
  child 0 (pid=6, nice=-5): count=678357  ratio=20.00x
  child 1 (pid=7, nice=0): count=221058  ratio=6.52x
  child 2 (pid=8, nice=5): count=84002  ratio=2.48x
  child 3 (pid=9, nice=10): count=33922  ratio=1.00x

[Test 4] Sleep/wakeup min_vruntime fairness
  steady child (pid=10): count=611221
  sleeper child (pid=11): count=238995
PASS: sleep/wakeup fairness
```

### ۴-۲. خروجی `cfstest 120` روی `SCHEDULER=RR CPUS=1`
```text
[Test 2: nice 0 vs nice 5 (expected ~3.06x)] (2 children, duration=120 ticks)
Results (ratio relative to last child nice=5):
  child 0 (pid=4, nice=0): count=503206  ratio=0.98x
  child 1 (pid=5, nice=5): count=515868  ratio=1.00x

[Test 3: 4 children nice -5, 0, 5, 10] (4 children, duration=120 ticks)
Results (ratio relative to last child nice=10):
  child 0 (pid=6, nice=-5): count=259479  ratio=1.00x
  child 1 (pid=7, nice=0): count=258199  ratio=1.00x
  child 2 (pid=8, nice=5): count=258176  ratio=1.00x
  child 3 (pid=9, nice=10): count=258369  ratio=1.00x
```

### ۴-۳. تحلیل مقایسه CFS و Round Robin و رفتار چند‌هسته‌ای (`CPUS=3`)
- **چرا در CFS نسبت حدود ۳ برابر مشاهده می‌شود؟** در CFS فرآیند با `nice = 0` دارای وزن `1024` است (`+1000` واحد `vruntime` در هر تیک) و فرآیند با `nice = 5` دارای وزن `335` (`+3056` واحد `vruntime` در هر تیک). از آنجایی که زمان‌بند همواره کمترین `vruntime` را انتخاب می‌کند، `vruntime` دو فرآیند همگرا می‌ماند (در نیمه اجرا `45000` و `48896`) و در نتیجه سهم کار انجام‌شده متناسب با نسبت وزن‌ها یعنی `2.92x` (بسیار نزدیک به `1024 / 335 ≈ 3.06x` با اختلاف جزئی ناشی از گسسته‌سازی تیک‌ها و حداقل برش `min_gran = 2`) می‌شود. در آزمایش ۴ فرآیند نیز نسبت‌های متوالی به وزن‌ها نزدیک هستند (`678357 / 221058 = 3.07x`، `221058 / 84002 = 2.63x`، `84002 / 33922 = 2.48x`) و مقدار `vruntime` هر ۴ فرآیند در یک بازه نزدیک (`103904` تا `110298`) باقی می‌ماند.
- **چرا در Round Robin نسبت‌ها حدود `1.00x` است؟** زمان‌بند پیش‌فرض xv6 (`RR`) جدول فرآیندها را به صورت چرخشی و با کوانتوم ۱ تیک پیمایش می‌کند و هیچ توجهی به `nice` و `weight` ندارد؛ بنابراین سهم CPU بین تمام فرزندان آماده به صورت مساوی تقسیم می‌شود (`0.98x` در ۲ فرآیند و `1.00x` برای هر ۴ فرآیند).
- **رفتار در حالت چند‌هسته‌ای (`SCHEDULER=CFS CPUS=3`)**: در آزمایش `cfstest 120` روی ۳ هسته، هنگام اجرای ۲ فرزند (`Test 2`) هر فرزند روی یک هسته مجزا اجرا شده و کار برابر (`1.00x`) انجام می‌دهد؛ اما در `Test 3` با ۴ فرزند روی ۳ هسته (رقابت واقعی)، دو فرآیند با وزن بالاتر (`nice = -5` و `nice = 0`) ظرفیت کامل دو هسته را در اختیار می‌گیرند و دو فرآیند با وزن کمتر (`nice = 5` و `nice = 10`) هسته سوم را با نسبت `2.95x` به `1.00x` بین خود تقسیم می‌کنند. همچنین خروجی `Ctrl+P` (`procdump`) و `pstest` روی `CPUS=3` بدون خطا اجرا شدند.

---

## ۵. فهرست فایل‌های تغییریافته و اضافه‌شده در فاز ۳

- [kernel/pinfo.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/pinfo.h) — افزودن `nice`، `weight` و `vruntime` به `struct pinfo`
- [kernel/proc.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/proc.h) — تعریف ثابت‌های CFS و افزودن `nice`، `weight`، `vruntime` و `cfs_slice` به `struct proc`
- [kernel/proc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/proc.c) — جدول وزن `cfs_prio_to_weight`، منطق `scheduler()` و `scheduler_tick()` برای CFS، تنظیم `min_vruntime` در `kfork`/`wakeup`/`kkill`، پیاده‌سازی `ksetnice()`، و به‌روزرسانی `procdump()` و `kgetprocs()`
- [kernel/syscall.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.h) — افزودن `SYS_setnice`
- [kernel/syscall.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/syscall.c) — ثبت `sys_setnice` در جدول فراخوان‌ها
- [kernel/sysproc.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/sysproc.c) — پیاده‌سازی `sys_setnice`
- [kernel/defs.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/kernel/defs.h) — اعلان `ksetnice`
- [user/user.h](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/user.h) — اعلان `setnice(int pid, int nice)`
- [user/usys.pl](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/usys.pl) — افزودن `entry("setnice")`
- [user/ps.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/ps.c) — نمایش ستون‌های `NICE`، `WEIGHT` و `VRUNTIME` در حالت `SCHEDULER_CFS`
- [user/cfstest.c](file:///home/am-o-sh/OS/os_project/xv6-riscv/user/cfstest.c) — برنامه آزمون جامع CFS و `setnice`
- [Makefile](file:///home/am-o-sh/OS/os_project/xv6-riscv/Makefile) — افزودن `$U/_cfstest` به `UPROGS`
- [README_PHASE3_CFS.md](file:///home/am-o-sh/OS/os_project/xv6-riscv/README_PHASE3_CFS.md) — این مستند
