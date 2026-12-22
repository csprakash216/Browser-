# load.sh - complete start script: mount, environment, GDB with all features.
#
#   cd sample && ./build.sh
#   source ./load.sh [SIZE_MB] [TYPE] [MODE] [application arguments...]
#
#   source ./load.sh                                no memory limit
#   source ./load.sh 300 RLIMIT_AS run crash        crash, 300 MB virtual memory
#   source ./load.sh 300 CGROUP run leak            300 MB physical memory
#   source ./load.sh 300 RLIMIT_AS break crash      breakpoints first, then 'run'
#   source ./load.sh 300 RLIMIT_AS batch crash      write the report, leave GDB
#   source ./load.sh 0 NONE run hang                no limit, with an argument
#
#   SIZE_MB  0 or nothing = no limit
#   TYPE     RLIMIT_AS (default), CGROUP (needs cgroup v2, see README) or NONE
#   MODE     run (default), break, batch
#
# It works with the sample as it is. For your own application change part A.
# This file is sourced: use 'return' for errors. 'exit' would close your shell
# (it is safe only inside the ( ... ) block of part D).

# ---------------------------------------------------------------- A. Settings
# The sample assumes that you are in its directory. On a board use fixed paths:
FW=$PWD/..                      # FW=/opt/gdb-debug-framework
APP_DIR=$PWD                    # APP_DIR=/mnt/app/bin
APP=./target_app                # exact name of the executable
LIB_DIR=$PWD/lib                # LIB_DIR=/mnt/app/lib
LOG_DIR=$PWD/logs               # LOG_DIR=/mnt/data/gdb_logs  (not /tmp: lost on reboot)
PART_DEV=                       # PART_DEV=/dev/mmcblk0p5  (empty = nothing to mount)
PART_DIR=/mnt/app               # mount point of PART_DEV

# ------------------------------------------------------------------- B. Mount
# Checked first, so sourcing this file twice does not mount twice.
if [ -n "$PART_DEV" ] && ! grep -q " $PART_DIR " /proc/mounts; then
    mkdir -p "$PART_DIR"
    mount "$PART_DEV" "$PART_DIR" || { echo "load.sh: cannot mount $PART_DEV"; return 1; }
fi

# ------------------------------------------------------------- C. Environment
# Inherited by GDB and by the application.
case ":$LD_LIBRARY_PATH:" in
    *":$LIB_DIR:"*) ;;                                          # already there
    *) export LD_LIBRARY_PATH="$LIB_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;;
esac
export MY_VARIABLE="set by load.sh"  # your own variables

# --------------------------------------------------------------- D. Start GDB
# The brackets start a subshell: 'cd', 'shift' and 'exit' in here do not affect
# your login shell.
(
    size=${1:-0} type=${2:-RLIMIT_AS} mode=${3:-run}
    [ "$size" != 0 ] || type=NONE
    # What is left after the first three are the application's arguments.
    if [ $# -gt 3 ]; then shift 3; else set --; fi
    cd "$APP_DIR" || exit 1

    # CGROUP only: prepare a parent directory when all processes are in the
    # root cgroup, as on most boards without systemd. The first echo changes a
    # system-wide switch (it sets no limit), so it is off until you enable it.
    PREPARE_CGROUP=0
    cg_parent=''
    if [ "$type" = CGROUP ] && [ "$PREPARE_CGROUP" = 1 ]; then
        cg_parent=/sys/fs/cgroup/gdbfw
        echo +memory > /sys/fs/cgroup/cgroup.subtree_control
        mkdir -p "$cg_parent"
        echo +memory > "$cg_parent/cgroup.subtree_control"
        # Remove what an earlier, killed session may have left behind.
        "$FW/scripts/cleanup.sh" stale "$cg_parent"
    fi

    # Every setting of debug_config.sh. Delete a line to use the file's value.
    # The application's arguments ("$@") stay at the end, behind --.
    set -- \
        --set APPLICATION="$APP" \
        --set GDB_PATH=gdb \
        --set MEMORY_LIMIT_TYPE="$type" \
        --set MEMORY_LIMIT_MB="$size" \
        --set MEMORY_SWAP_LIMIT_MB="" \
        --set CGROUP_PARENT="$cg_parent" \
        --set ENABLE_MEMORY_LIMIT=1 \
        --set ENABLE_MEMORY_STATS=1 \
        --set ENABLE_CRASH_LOG=1 \
        --set ENABLE_CORE_DUMP=0 \
        --set ENABLE_THREAD_EVENTS=0 \
        --set LOG_DIRECTORY="$LOG_DIR" \
        -- "$@"

    case $mode in
        run)   ;;
        break) set -- --no-run "$@" ;;
        batch) set -- --batch "$@" ;;
        *)     echo "load.sh: mode must be run, break or batch, not '$mode'"; exit 1 ;;
    esac
    "$FW/debug.sh" "$@"
)
