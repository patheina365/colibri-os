# One system layer for every kind of program

Colibri should run its own apps, Linux programs (Java, later Bun/claude) and,
one day, Windows programs (.exe). They all need the same things from the
system: threads, memory, waiting, errors, files, network.

**Rule:** each of those things is built ONCE, in the kernel core. The kinds of
program only get a thin translator on top. There are never two system calls
that do the same job in two ways.

```
   Colibri app        Linux program (Java)      Windows program (later)
        |                     |                          |
   Colibri calls 500+   Linux translator           Windows translator
   (sdk/abi.h)          kernel/linux.c             PE loader + DLLs in the
        |               (Linux numbers < 500,      program's own memory
        |                Linux structs)            (like Wine), calling the
        |                     |                    Colibri calls
        +---------------------+--------------------------+
                              |
                    the core (one of each)
   kernel/vm.c      memory: reserve, commit on first touch, protect, map a file
   kernel/thread.c  threads, thread-local base, wait/wake on an address
   kernel/signal.c  errors in a program (memory, divide by 0): hand them to
                    the program's own handler instead of ending it
   kernel/loader.c  starting a program: ELF (+ its loader, e.g. ld-linux),
                    later PE
   kernel/files.c, net.c, pipe.c  (already there)
```

## How the pieces map

| Core service | Linux translator | Windows translator (later) |
|---|---|---|
| vm_reserve / vm_commit / vm_protect / vm_free | mmap, mprotect, munmap, madvise | VirtualAlloc, VirtualProtect, VirtualFree |
| vm_map_file | mmap of a file | MapViewOfFile |
| thread_create / thread_exit | clone, exit | CreateThread, ExitThread |
| thread TLS base | arch_prctl(ARCH_SET_FS) | the TEB (GS base) |
| wait_on_address / wake_address | futex | WaitOnAddress, WakeByAddress* |
| fault delivery (a saved register picture + a jump to the handler) | signal frame, rt_sigreturn | exception record, NtContinue |
| loader | ELF + PT_INTERP | PE + its DLLs |
| chardev (kernel/chardev.c): a driver's device under /dev | open, read, write, ioctl, mmap, poll | CreateFile, ReadFile, DeviceIoControl, MapViewOfFile |
| sound (kernel/sound.c): one mixer, a stream per program; the card's driver (hda.c) only plays what it mixes | /dev/snd/pcmC0D0p + controlC0 as ALSA (kernel/alsa.c); libasound and apulse's libpulse on top (runtime "sound") | (later) WASAPI / waveOut on the same streams |

The core works with Colibri's own words (a region, a thread, a fault). Only the
translators know about Linux or Windows numbers and struct layouts.

## Rules
- Our own code. No Linux (or Wine) code is copied; we only follow how the
  calls are documented to behave.
- Real, unmodified programs: Java is the official build, not a changed one.
- Colibri apps keep using their own calls (sdk/abi.h). New core services get a
  Colibri call too when an app needs one, never a second implementation.

## Devices (kernel/chardev.c)

A driver registers a `CharDev`: a name (`/dev/<name>`), a device number
(major, minor) for Linux programs, and the functions it answers: open, close,
read, write, ioctl, mmap_page, poll. Any of them may be 0.

- Each open gets the driver's own `ctx`. dup and starting a program copy the
  open file and count the copies, so the driver hears close only once.
- ioctl gets the program's pointer as it is: the driver checks it (user_ok)
  before it reads or writes.
- mmap asks `mmap_page` page by page: which physical page lies at this offset,
  and with which memory type (CD_CACHE_WB, WC for graphics memory, UC for
  registers). The pages are mapped at once, are not owned by the program, and
  are never freed by munmap or at the program's end.
- Careful: a driver must not free a page while a program still has it mapped.
  There is no "unmapped" callback yet. Keep such pages until the device closes,
  or longer.
- `/dev/example` is the sample device. It shows each part and is tested by
  `tests/chardev_test.c`.
- The graphics card (Nvidia: `/dev/nvidiactl`, `/dev/nvidia0`, `/dev/nvidia-uvm`)
  plugs in here.
