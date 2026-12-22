# gdb_crash_debug.gdb - GDB settings and automatic crash diagnostics.
#
# Normally loaded by debug.sh. It also works alone (diagnostics on the terminal,
# no memory limit, no log):   gdb -q -x gdb_crash_debug.gdb --args ./app arg1
#
# Only plain GDB commands are used. Python is not needed, because GDB builds for
# embedded targets often lack it.
#
# debug.sh sets these before loading the file; the defaults are the safe choice:
#   $gdbfw_modern  1 = 'frame apply ... -c' exists (GDB 8.3+)
#   $gdbfw_newlog  1 = 'set logging enabled on' replaces 'set logging on' (12+)
#   $gdbfw_log     1 = write a crash report file

init-if-undefined $gdbfw_modern = 0
init-if-undefined $gdbfw_newlog = 0
init-if-undefined $gdbfw_log = 0
init-if-undefined $gdbfw_loaded = 0
init-if-undefined $gdbfw_count = 0

# ---------------------------------------------------------------------------
# Output settings: remove noise, keep everything that carries information.
# Application output, signals, breakpoints and errors are not affected.
# ---------------------------------------------------------------------------
set pagination off
set verbose off
set print thread-events off
set print pretty on
set print frame-arguments all
set confirm off

# If the application forks, GDB stays with the original process. Children run
# free of GDB, but stay inside the application's cgroup. To debug a child
# instead, type: set follow-fork-mode child
set follow-fork-mode parent
set detach-on-fork on

# ---------------------------------------------------------------------------
# gdbfw_try COMMAND... : run one command so that its failure is harmless
# ---------------------------------------------------------------------------
# GDB aborts a whole command sequence at the first error, e.g. when 'list'
# finds no symbols. That would lose every later section of the report.
# 'frame apply ... -c' prints the error and carries on, so it is used here as a
# try/catch: "for frame 0 only, without a header (-q), run COMMAND".
# Older GDBs have no equivalent, so they run the command directly.
# (GDB passes arguments as separate words, hence one case per word count.)
define gdbfw_try
  if $gdbfw_modern
    if $argc == 1
      frame apply level 0 -q -c $arg0
    end
    if $argc == 2
      frame apply level 0 -q -c $arg0 $arg1
    end
    if $argc == 3
      frame apply level 0 -q -c $arg0 $arg1 $arg2
    end
    if $argc == 4
      frame apply level 0 -q -c $arg0 $arg1 $arg2 $arg3
    end
    if $argc == 5
      frame apply level 0 -q -c $arg0 $arg1 $arg2 $arg3 $arg4
    end
  else
    if $argc == 1
      $arg0
    end
    if $argc == 2
      $arg0 $arg1
    end
    if $argc == 3
      $arg0 $arg1 $arg2
    end
    if $argc == 4
      $arg0 $arg1 $arg2 $arg3
    end
    if $argc == 5
      $arg0 $arg1 $arg2 $arg3 $arg4
    end
  end
end
document gdbfw_try
Run a command; if it fails, print the error and continue.
end

# Commands that are LIKELY to fail (no symbols, bad program counter). On an old
# GDB they are skipped with a note, because a failure there could not be
# contained and would cost the backtrace.
define gdbfw_try_risky
  if $gdbfw_modern
    if $argc == 1
      gdbfw_try $arg0
    end
    if $argc == 2
      gdbfw_try $arg0 $arg1
    end
    if $argc == 3
      gdbfw_try $arg0 $arg1 $arg2
    end
  else
    echo (skipped: this GDB cannot contain errors; type the command by hand)\n
  end
end
document gdbfw_try_risky
Like gdbfw_try, but skipped on GDB versions that cannot contain errors.
end

# ---------------------------------------------------------------------------
# Diagnostic sections
# ---------------------------------------------------------------------------
# Each heading is printed with 'echo', which also makes GDB flush its output.
# So the report file is up to date section by section, and lines appended by
# the helper script land in the right place.

define gdbfw_collect
  echo \n===== [2] THREADS =====\n
  echo --- crashing thread ---\n
  gdbfw_try thread
  echo --- all threads (* marks the crashing thread) ---\n
  gdbfw_try info threads

  echo \n===== [3] CRASH LOCATION =====\n
  gdbfw_try frame
  echo --- pc, sp, fp ---\n
  # $pc, $sp and $fp are GDB's architecture-neutral register names. 'output'
  # prints like 'print', but does not use up $1, $2... of the user's history.
  printf "pc = "
  gdbfw_try_risky output $pc
  printf "\nsp = "
  gdbfw_try_risky output $sp
  printf "\nfp = "
  gdbfw_try_risky output $fp
  echo \n
  echo --- current instruction ---\n
  gdbfw_try_risky x/i $pc
  echo --- frame details ---\n
  gdbfw_try info frame
  echo --- source line ---\n
  gdbfw_try_risky info line *$pc
  echo --- source code (empty without debug symbols or source file) ---\n
  gdbfw_try_risky list *$pc

  # The most valuable part comes before anything that might fail or take long.
  echo \n===== [4] BACKTRACE OF THE CRASHING THREAD =====\n
  gdbfw_try bt
  echo \n===== [5] FULL BACKTRACE OF THE CRASHING THREAD (local variables) =====\n
  gdbfw_try bt full
  echo \n===== [6] BACKTRACE OF ALL THREADS =====\n
  gdbfw_try thread apply all bt
  echo \n===== [7] FULL BACKTRACE OF ALL THREADS =====\n
  gdbfw_try thread apply all bt full

  # 'info registers' lists whatever the current architecture has.
  echo \n===== [8] CPU REGISTERS =====\n
  gdbfw_try info registers

  echo \n===== [9] SHARED LIBRARIES AND EXECUTABLE =====\n
  gdbfw_try info sharedlibrary
  gdbfw_try info files

  # Last, because support depends most on the GDB build and on /proc.
  echo \n===== [10] PROCESS INFORMATION =====\n
  gdbfw_try info program
  gdbfw_try info proc
  gdbfw_try info proc status
  gdbfw_try info proc mappings
end
document gdbfw_collect
Print all diagnostic sections for the current stop (terminal only).
Can be typed by hand at any time while the program is stopped.
end

# The old spelling goes through 'eval', because newer GDBs already print a
# deprecation warning when they merely read it inside a definition.
define gdbfw_log_on
  if $gdbfw_newlog
    set logging enabled on
  else
    eval "set logging on"
  end
end
define gdbfw_log_off
  if $gdbfw_newlog
    set logging enabled off
  else
    eval "set logging off"
  end
end

# gdbfw_crash SIGNUM SIGNAME : the automatic sequence behind the catchpoints.
# Nothing in it resumes the application. When it ends, GDB is still stopped at
# the faulting instruction and the (gdb) prompt is available.
#
# $gdbfw_busy stops the sequence from being entered a second time while it is
# active. It is cleared by the next run/continue (see the hooks below), so an
# error in the middle cannot disable the diagnostics for good.
define gdbfw_crash
  if $gdbfw_busy
    echo [gdbfw] diagnostics already active for this stop, not repeated\n
  else
    set $gdbfw_busy = 1
    set $gdbfw_count = $gdbfw_count + 1
    # The helper opens the report: crash time, PID, uptime, signal. It runs as
    # a separate process, so the application stays completely untouched. It
    # needs GDBFW_* from debug.sh and is silent when they are missing.
    shell [ -z "$GDBFW_HELPER" ] || "$GDBFW_HELPER" begin $arg0 $arg1
    set $gdbfw_logging = 0
    if $gdbfw_log
      # If the helper could not write the file, GDB could not either, and its
      # error would end the diagnostics. Keep going on the terminal instead.
      set $gdbfw_logging = 1
      if !$_isvoid($_shell_exitcode)
        if $_shell_exitcode != 0
          set $gdbfw_logging = 0
        end
      end
    end
    if $gdbfw_logging
      gdbfw_log_on
    end
    echo --- signal details ---\n
    printf "si_code (above 0: fault raised by the kernel, otherwise sent by a process): "
    gdbfw_try_risky output $_siginfo.si_code
    if $arg0 == 6
      printf "\nsender PID: "
      gdbfw_try_risky output $_siginfo._sifields._kill.si_pid
    else
      printf "\nfault address: "
      gdbfw_try_risky output $_siginfo._sifields._sigfault.si_addr
    end
    echo \n
    gdbfw_collect
    echo \n===== [11] MEMORY STATISTICS =====\n
    shell [ -z "$GDBFW_HELPER" ] || "$GDBFW_HELPER" live
    if $gdbfw_logging
      gdbfw_log_off
    end
    shell [ -z "$GDBFW_HELPER" ] || "$GDBFW_HELPER" end
    echo [gdbfw] Stopped at the crash. bt, frame, print, info threads etc. work as usual.\n
  end
end
document gdbfw_crash
Internal: automatic crash sequence. For a manual report use gdbfw_collect.
end

# ---------------------------------------------------------------------------
# Session result
# ---------------------------------------------------------------------------
# GDB itself exits with 0 whatever happened to the application, so the result
# is written to the session directory for debug.sh. $_exitcode/$_exitsignal are
# void until the application ends; $_thread is 0 when no process exists.
define gdbfw_record
  if $_thread != 0
    set $gdbfw_signo = 0
    if $gdbfw_modern
      set $gdbfw_signo = $_siginfo.si_signo
    end
    # SIGTRAP (5) is a breakpoint or step, not something worth reporting.
    if $gdbfw_signo == 5
      set $gdbfw_signo = 0
    end
    eval "shell [ -z \"$GDBFW_SESSION_DIR\" ] || echo stopped %d >\"$GDBFW_SESSION_DIR/result\"", $gdbfw_signo
  else
    if !$_isvoid($_exitcode)
      eval "shell [ -z \"$GDBFW_SESSION_DIR\" ] || echo exited %d >\"$GDBFW_SESSION_DIR/result\"", $_exitcode
    else
      if !$_isvoid($_exitsignal)
        eval "shell [ -z \"$GDBFW_SESSION_DIR\" ] || echo signalled %d >\"$GDBFW_SESSION_DIR/result\"", $_exitsignal
      end
    end
  end
end
document gdbfw_record
Internal: save how the application ended for debug.sh.
end

# Runs once after the automatic 'run'. debug.sh queues it as a separate -ex
# command, so it is executed even if 'run' failed.
define gdbfw_after_run
  gdbfw_record
  if $_thread == 0
    if !$_isvoid($_exitcode)
      printf "[gdbfw] Application exited normally, status %d. No crash report.\n", $_exitcode
    else
      if !$_isvoid($_exitsignal)
        # SIGKILL ends here: it cannot be intercepted, so the process is gone
        # and there is nothing left to take a backtrace from.
        printf "[gdbfw] Application was terminated by signal %d. The process is gone, no backtrace is possible.\n", $_exitsignal
      end
    end
  end
end
document gdbfw_after_run
Internal: report the outcome of the automatic run.
end

# The user may continue, rerun or debug for a while before leaving, so the
# result is saved again on quit. Resuming ends any diagnostics in progress.
define hook-quit
  gdbfw_record
end
define hook-run
  set $gdbfw_busy = 0
end
define hook-continue
  set $gdbfw_busy = 0
end
set $gdbfw_busy = 0

# ---------------------------------------------------------------------------
# Crash catchpoints
# ---------------------------------------------------------------------------
# 'catch signal' creates a breakpoint-like object that can carry commands.
# 'handle SIGxxx stop print' only sets the stop/print/pass policy and cannot run
# anything; that policy is left at GDB's default here.
#
# A catchpoint triggers when the signal is about to be DELIVERED. The
# application has not seen it yet. If it has its own SIGSEGV handler, type
# 'continue' and the handler runs as usual; the report says whether one exists.
#
# SIGKILL is missing because no debugger can intercept it.
#
# There is one catchpoint per signal, so each knows its own number and name.
# The numbers are the Linux ones for ARM and x86 (MIPS has SIGBUS = 10).
# $gdbfw_loaded prevents a second set if the file is sourced again.
if $gdbfw_loaded == 0
  catch signal SIGSEGV
  commands
    gdbfw_crash 11 SIGSEGV
  end
  catch signal SIGABRT
  commands
    gdbfw_crash 6 SIGABRT
  end
  catch signal SIGBUS
  commands
    gdbfw_crash 7 SIGBUS
  end
  catch signal SIGILL
  commands
    gdbfw_crash 4 SIGILL
  end
  catch signal SIGFPE
  commands
    gdbfw_crash 8 SIGFPE
  end
  set $gdbfw_loaded = 1
end
