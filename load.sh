# load.sh - complete sample. Edit part A, then:
#
#   source ./load.sh                        run, no memory limit
#   source ./load.sh 500 RLIMIT_AS          500 MB virtual address space
#   source ./load.sh 500 CGROUP             500 MB physical memory (cgroup v2)
#   source ./load.sh 500 RLIMIT_AS break    stop at (gdb) first: set breakpoints, type run
#   source ./load.sh 500 RLIMIT_AS batch    run, write the report, leave GDB (automation)
#   source ./load.sh 0 NONE break           no limit, but breakpoints first
#
# This file is sourced: use 'return' for errors. 'exit' would close your shell
# (it is safe only inside the ( ... ) block of part D).

# ---------------------------------------------------------------- A. Settings
FW=/opt/gdb-debug-framework          # where the framework was unpacked
PART_DEV=/dev/mmcblk0p5              # partition with the application
PART_DIR=/mnt/app                    # where to mount it
APP_DIR=$PART_DIR/bin                # directory of the target
APP=./target_app                     # exact name of the executable

# ------------------------------------------------------------------- B. Mount
# Checked first, so sourcing this file twice does not mount twice.
if ! grep -q " $PART_DIR " /proc/mounts; then
    mkdir -p "$PART_DIR"
    mount "$PART_DEV" "$PART_DIR" || { echo "load.sh: cannot mount $PART_DEV"; return 1; }
fi

# ------------------------------------------------------------- C. Environment
# Inherited by GDB and by the application.
case ":$LD_LIBRARY_PATH:" in
    *":$PART_DIR/lib:"*) ;;                                     # already there
    *) export LD_LIBRARY_PATH="$PART_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;;
esac
export MY_VARIABLE="my value"        # your own variables

# --------------------------------------------------------------- D. Start GDB
# The brackets start a subshell: 'cd', 'set --' and 'exit' in here do not
# affect your login shell.
(
    size=${1:-0} type=${2:-RLIMIT_AS} mode=${3:-run}
    [ "$size" != 0 ] || type=NONE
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
        --set ENABLE_THREAD_EVENTS=0 \
        --set LOG_DIRECTORY=/tmp/gdb_logs    # /tmp is usually lost on reboot

    case $mode in
        run)   ;;
        break) set -- "$@" --no-run ;;
        batch) set -- "$@" --batch ;;
        *)     echo "load.sh: mode must be run, break or batch, not '$mode'"; exit 1 ;;
    esac

    # The application's own arguments go after --, for example:
    #   "$FW/debug.sh" "$@" -- --config "/etc/my app.conf" -v
    "$FW/debug.sh" "$@" --
)
