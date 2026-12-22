# GDB Debug Framework: Tanglish Guide

Idhu chinna practical guide. Full details `README.md`-la irukku.

## 1. Idhu enna pannum?

- Unga exe-a GDB kulla run pannum. Source code maatha thevai illa.
- Crash aana udane full report edukkum: caller stack, local variables, ella
  threads, registers, memory.
- Crash aana idathulaye `(gdb)` prompt-la nikkum. Thaana restart aagadhu.
- Memory limit unga app-ku mattum podum. GDB-kum matha process-kum podaadhu.

## 2. Sample try pannunga (5 nimisham)

```sh
tar xzf gdb-debug-framework.tar.gz
cd gdb-debug-framework/sample
./build.sh                                  # ARM-ku: CC=arm-linux-gnueabihf-gcc ./build.sh
source ./load.sh 300 RLIMIT_AS run crash
```

`(gdb)` prompt vandha `bt`, `info threads` try pannunga. Veliya vara `quit`.

| Command | Enna paakalam |
|---|---|
| `source ./load.sh` | Normal run, crash illa |
| `source ./load.sh 300 RLIMIT_AS run crash` | `.so` kulla SIGSEGV |
| `source ./load.sh 0 NONE run abort` | assert fail, SIGABRT |
| `source ./load.sh 300 RLIMIT_AS run leak` | Memory limit-la `malloc` NULL, apram crash |
| `source ./load.sh 0 NONE run hang` | Deadlock. `decoder: 50 frames` vandha apram Ctrl+C, `gdbfw_collect` |

## 3. load.sh arguments

```
source ./load.sh [SIZE_MB] [TYPE] [MODE] [app arguments...]
```

| Argument | Values |
|---|---|
| SIZE_MB | `500` madhiri number. `0` or empty = limit illa |
| TYPE | `RLIMIT_AS` (default), `CGROUP`, `NONE` |
| MODE | `run` (default), `break` = first breakpoint vekka, `batch` = report eduthu exit |

## 4. Unga app-ku maathanum

`sample/load.sh`-la Part A mattum:

```sh
FW=/opt/gdb-debug-framework
APP_DIR=/mnt/app/bin
APP=./target_app
LIB_DIR=/mnt/app/lib
LOG_DIR=/mnt/data/gdb_logs      # /tmp venaam, reboot aana poidum
PART_DEV=/dev/mmcblk0p5
PART_DIR=/mnt/app
```

Part C-la unga environment variables podunga.

Erkanave unga kitta `load.sh` irundha, last gdb line-a mattum maathunga
(`sample/load_minimal.sh` paarunga):

```sh
/opt/gdb-debug-framework/run_target.sh "$1" "$2" ./target*
```

Build flags: `-g -funwind-tables -fno-omit-frame-pointer`. `strip` pannaadheenga.

## 5. RLIMIT_AS or CGROUP?

| | RLIMIT_AS | CGROUP |
|---|---|---|
| Edha limit pannum | Virtual address space | Unmaiyana physical memory |
| Limit thaandina | `malloc` NULL return pannum | Kernel app-a kill pannum |
| Caller stack | App crash aana varum | Varaadhu (SIGKILL) |
| Setup | Thevai illa | cgroup v2, README paarunga |

Memory enga mudiyudhu nu kandupidikka `RLIMIT_AS` try pannunga. Idhu heap limit
illa: thread stack, `.so` files ellam count aagum. So konjam periya size kudunga.

## 6. Report-a eppadi padikkanum

1. **Section 1:** endha signal, fault address. Address `0x0` pakkathula irundha
   NULL pointer.
2. **Section 4, 5:** crash aana thread. `#0` crash aana idam, `#1`, `#2` caller
   functions.
3. **SIGABRT-na** first sila frames libc-oda dhaan. Unga file name vara first
   frame-a paarunga.
4. **Section 6, 7:** matha threads. Deadlock-na `pthread_mutex_lock`-la
   nikkura threads-a paarunga.

`?? ()` vandha symbols illa. `<optimized out>` vandha `-O0` or `-Og`-la build
pannunga.

## 7. Useful commands

| Command | Use |
|---|---|
| `gdbfw_collect` | Endha stop-layum full report (terminal-la) |
| `break function_name` | Breakpoint |
| `run > /tmp/app.log 2>&1` | `printf`-a thani file-ku anuppa |
| `generate-core-file /path/app.core` | Core dump manual-ah |
| `continue` | Crash signal-a app-ku kudukka |

Automatic core dump venumna `load.sh`-la `ENABLE_CORE_DUMP=1`. Core file romba
perusaa irukkalam (use panra memory-a vida adhigam). Space pathaadhu-na warning
kuduthu skip aagum.

## 8. Problem vandha

| Message | Enna pannanum |
|---|---|
| `no delegated cgroup ...` / `cgroup v2 is ...` | `RLIMIT_AS` use pannunga, or README "Cgroup v2" |
| `application not found` | `APP_DIR`, `APP` check pannunga |
| `cannot write to LOG_DIRECTORY` | `LOG_DIR`-a write panna mudiyura idathuku maathunga |
| `application is not an ELF executable` | Script-a illa, real exe-a kudunga |
| `error while loading shared libraries` | `LIB_DIR` thappu, or `RLIMIT_AS` size romba chinnadhu |

## 9. Innum test pannaadhadhu

ARM32/ARM64 board, GDB 15.1 thavira matha versions, romba periya applications.
Unga board-la first sample-a run panni paarunga.
