# SCHED_FIFO Threads: Learning Notes

## 1. Real-time means predictable, not fast

`SCHED_FIFO` bounds worst-case latency. A throughput-optimised system can be
faster on average and still useless for RT, because its worst case is unbounded.

## 2. pthreads is an API, not a language

| API | Policy at thread creation? |
|---|---|
| POSIX `pthread_create` + `pthread_attr_t` | **Yes** |
| `boost::thread::attributes` | Yes, but only via `native_handle()` - same POSIX calls |
| `std::thread` / `std::jthread` | **No** - `native_handle()` only after the thread exists |
| C11 `<threads.h>` `thrd_create` | **No** - no scheduling API at all |

`std::thread` omits scheduling because Windows has no `SCHED_FIFO` equivalent.
`native_handle()` is the deliberate escape hatch.

## 3. The two approaches differ in *where failure surfaces*

- **`jthread` + self-elevation**: thread exists briefly at the inherited policy.
  On failure, a thread is already running, non-RT, and `main` doesn't know.
- **`pthread_create` + attr**: never scheduled at the wrong policy.
  On failure, `pthread_create` itself throws and no thread exists.

The second point matters more than the latency window: it makes "I cannot get
real-time guarantees" impossible to miss.

Good division of labour: **`jthread` for lifetime, pthreads for scheduling.**
`stop_token` works with raw pthreads too - pass a `std::stop_source` token by hand.

## 4. pthreads report errors by return value, not `errno`

POSIX pthread functions report errors by returning an error number directly
rather than setting `errno`. The right mapping is `std::generic_category()`,
not `system_category()`:

```cpp
if (rc != 0) throw std::system_error{rc, std::generic_category(), what};
```

## 5. Watch for silent or plausible failure

A common hazard in POSIX thread code is that mistakes can **compile, return
success, and still leave the program behaving differently from intended.**

> compiled under `-Wall -Wextra -Wpedantic -Wconversion -Wshadow`
> can still have errors

This is particularly easy with thread attributes and scheduling:

- **Do not assume constants are unique.** Different POSIX constants can have
  the same value, so passing the wrong constant may still return success.
- **Check getters vs. setters carefully.** Calling `pthread_getschedparam`
  instead of `pthread_setschedparam` is valid and can return 0, while doing
  nothing to apply the intended configuration.
- **Make important defaults explicit.** Omitting attributes such as
  `PTHREAD_EXPLICIT_SCHED` can cause scheduling parameters to be inherited
  rather than explicitly applied.

The general lesson is: **a successful POSIX call does not necessarily mean the
intended state was achieved.**  

Two useful defences:

1. Keep error checks close to the call they describe. A correct error message
   does not prove that the correct API was called.
1. **Verify important configuration by read-back.** After setting thread
   attributes, use the corresponding getter to confirm the actual state.

For critical thread configuration, treat **“set, then verify”** as a useful default pattern.

## 6. Inspecting the scheduling priority of a thread

`chrt -p` takes a **TID**, not a PID. A process's main thread has `TID == PID`,
so passing a PID silently reports on the main thread — which is usually
`SCHED_OTHER` even when the worker threads are not.

```bash
ps -Lo pid,tid,cls,rtprio,comm -p $(pgrep -n rt_demo)
```

The `-L` flag is what expands the output to one row per thread; without it you
see only the main thread.

### The `CLS` column

`CLS` is the scheduling class (policy). `cls`, `class`, and `policy` are all
aliases for the same field.

| Code  | Policy                                          |
| :---- | :---------------------------------------------- |
| `TS`  | `SCHED_OTHER` (a.k.a. `SCHED_NORMAL`; CFS/EEVDF) |
| `FF`  | `SCHED_FIFO`                                     |
| `RR`  | `SCHED_RR`                                       |
| `B`   | `SCHED_BATCH`                                    |
| `IDL` | `SCHED_IDLE`                                     |
| `DLN` | `SCHED_DEADLINE`                                 |
| `ISO` | `SCHED_ISO` — in the header, never implemented in mainline |
| `-`   | not reported                                     |
| `?`   | unknown value                                    |

> **Note:** `RTPRIO` shows `-` for `TS`, `B`, and `IDL` threads — they have no RT
> priority at all, rather than a priority of zero. `DLN` threads also show `-`,
> since deadline scheduling is parameterised by runtime/deadline/period; use
> `chrt -p <tid>` to read those.

## 7. Periodic loops need absolute deadlines

`sleep_for` drifts by however long each iteration took. Advancing a fixed
deadline holds the phase:

```cpp
next += kPeriod;
std::this_thread::sleep_until(next);
```

## 8. Still not RT-safe

`printf` and `fmt::print` take the stdio lock and can allocate - a classic
priority-inversion source. Fine for a demo. Real RT wants `format_to_n` into a
stack buffer plus `write(2)`, or a lock-free ring drained by a normal thread.

The kernel's throttle (`sched_rt_runtime_us` = 950000 of 1000000) reserves 5%
for non-RT tasks - the safety valve that keeps a runaway `SCHED_FIFO` loop from
locking the machine. Don't disable it while learning.

## 9. Keep both alternatives compiled

A plain `if` on a `constexpr bool` folds away at compile time but still
type-checks both branches. `#if` or commented-out code lets the unused path
rot silently.
