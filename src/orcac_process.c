/* One ORCA run as a child process in its own process group, with a wall
 * clock limit. Only async-signal-safe calls run between fork and exec, so a
 * threaded host is safe. */
#if !defined(_GNU_SOURCE) && !defined(__APPLE__)
#define _GNU_SOURCE
#endif

#include "orcac_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

/* After the timeout, SIGTERM goes to the process group. Ranks that can still
 * exit get this long before SIGKILL. */
static const double k_term_grace_s = 2.0;
/* A process stuck in uninterruptible sleep can outlive SIGKILL; the wait
 * stops here instead of blocking the caller. */
static const double k_reap_grace_s = 5.0;

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + 1.0e-9 * (double)ts.tv_nsec;
}

static void sleep_s(double s) {
  if (!(s > 0.0))
    return;
  struct timespec req;
  req.tv_sec = (time_t)s;
  req.tv_nsec = (long)((s - (double)req.tv_sec) * 1.0e9);
  if (req.tv_nsec < 0)
    req.tv_nsec = 0;
  if (req.tv_nsec > 999999999L)
    req.tv_nsec = 999999999L;
  while (nanosleep(&req, &req) != 0 && errno == EINTR) {
  }
}

/* Short polls first so a fast child is not held up, longer ones later. */
static double next_pause(double pause) {
  pause *= 2.0;
  return pause > 0.05 ? 0.05 : pause;
}

/* strerror() races when two sessions fail on different threads. */
static void errno_text(int err, char *dst, size_t n) {
  if (n == 0)
    return;
  dst[0] = '\0';
#if defined(__GLIBC__)
  const char *msg = strerror_r(err, dst, n);
  if (msg != NULL && msg != dst)
    snprintf(dst, n, "%s", msg);
#else
  if (strerror_r(err, dst, n) != 0 && dst[0] == '\0')
    snprintf(dst, n, "errno %d", err);
#endif
  if (dst[0] == '\0')
    snprintf(dst, n, "errno %d", err);
}

static int open_above(int fd) {
  if (fd < 0 || fd > 2)
    return fd;
  const int moved = fcntl(fd, F_DUPFD_CLOEXEC, 3);
  if (moved < 0) {
    const int saved = errno;
    close(fd);
    errno = saved;
    return -1;
  }
  close(fd);
  return moved;
}

static void signal_group(pid_t pid, int signo) {
  if (pid <= 1)
    return;
  int rc;
  do {
    rc = kill(-pid, signo);
  } while (rc != 0 && errno == EINTR);
  if (rc == 0 || errno != ESRCH)
    return;
  do {
    rc = kill(pid, signo);
  } while (rc != 0 && errno == EINTR);
}

static int group_alive(pid_t pgid) {
  if (pgid <= 1)
    return 0;
  int rc;
  do {
    rc = kill(-pgid, 0);
  } while (rc != 0 && errno == EINTR);
  return rc == 0 || errno != ESRCH;
}

/* 1 reaped, 0 timeout, -1 waitpid failed, -2 the leader is gone and its
 * status was not observed. budget < 0 waits without a limit. */
static int wait_leader(pid_t pid, int *wait_status, double budget) {
  const double deadline = budget < 0.0 ? 0.0 : now_s() + budget;
  double pause = 0.001;
  for (;;) {
    pid_t got;
    do {
      got = waitpid(pid, wait_status, WNOHANG);
    } while (got < 0 && errno == EINTR);
    if (got == pid)
      return 1;
    if (got < 0 && errno == ECHILD) {
      int alive;
      do {
        alive = kill(pid, 0);
      } while (alive != 0 && errno == EINTR);
      /* Still exists, but this process is not its parent. */
      if (alive == 0 || errno == EPERM)
        return -1;
      return -2;
    }
    if (got < 0)
      return -1;
    if (budget >= 0.0) {
      const double left = deadline - now_s();
      if (left <= 1.0e-4)
        return 0;
      sleep_s(pause < left ? pause : left);
    } else {
      sleep_s(pause);
    }
    pause = next_pause(pause);
  }
}

/* 1 done, 0 timeout, -1 waitpid failed. */
static int wait_group(pid_t pid, int *wait_status, double budget,
                      int *leader_reaped) {
  const double deadline = now_s() + budget;
  double pause = 0.001;
  for (;;) {
    if (!*leader_reaped) {
      pid_t got;
      do {
        got = waitpid(pid, wait_status, WNOHANG);
      } while (got < 0 && errno == EINTR);
      if (got == pid || (got < 0 && errno == ECHILD))
        *leader_reaped = 1;
      else if (got < 0)
        return -1;
    }
    if (*leader_reaped && !group_alive(pid))
      return 1;
    const double left = deadline - now_s();
    if (left <= 1.0e-4)
      return 0;
    sleep_s(pause < left ? pause : left);
    pause = next_pause(pause);
  }
}

/* 1 full word, 0 EOF, -1 error, -2 timeout. budget < 0 blocks in read. */
static int read_full(int fd, void *buf, size_t n, double budget) {
  unsigned char *p = (unsigned char *)buf;
  size_t gotn = 0;
  const double deadline = budget < 0.0 ? 0.0 : now_s() + budget;
  while (gotn < n) {
    if (budget >= 0.0) {
      const double left = deadline - now_s();
      if (left <= 0.0)
        return -2;
      int ms = 2000000000;
      if (left < 2.0e6) {
        ms = (int)(left * 1000.0);
        if (ms < 1)
          ms = 1;
      }
      struct pollfd pfd;
      int pr;
      pfd.fd = fd;
      pfd.events = POLLIN;
      do {
        pr = poll(&pfd, 1, ms);
      } while (pr < 0 && errno == EINTR);
      if (pr < 0)
        return -1;
      if (pr == 0)
        continue;
    }
    ssize_t got;
    do {
      got = read(fd, p + gotn, n - gotn);
    } while (got < 0 && errno == EINTR);
    if (got < 0)
      return -1;
    if (got == 0)
      return gotn == 0 ? 0 : -1;
    gotn += (size_t)got;
  }
  return 1;
}

/* Kill any helper the leader left behind and give the group time to go. A
 * clean exit leaves the group empty, so this is one probe. A member that
 * stays in the process table after SIGKILL is a zombie without a parent that
 * reaps it, as in a container without an init process. It runs no code, so
 * the outcome of the leader stands. */
static void reap_leftovers(pid_t pid) {
  if (pid <= 1 || !group_alive(pid))
    return;
  signal_group(pid, SIGKILL);
  int reaped = 1;
  int ws = 0;
  (void)wait_group(pid, &ws, k_reap_grace_s, &reaped);
}

/* Ignored signals and the blocked mask survive exec. ORCA starts its modules
 * with system(), which loses their status while SIGCHLD is ignored, and an
 * ignored or blocked SIGTERM would outlast the timeout until SIGKILL. */
static void default_signals(void) {
  static const int restored[] = {SIGCHLD, SIGPIPE, SIGTERM};
  struct sigaction dfl;
  memset(&dfl, 0, sizeof(dfl));
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  for (size_t i = 0; i < sizeof(restored) / sizeof(restored[0]); ++i)
    (void)sigaction(restored[i], &dfl, NULL);
  (void)sigprocmask(SIG_SETMASK, &dfl.sa_mask, NULL);
}

void orcac_run_child(const char *executable, const char *input_name,
                     const char *cwd, const char *out_path,
                     const char *err_path, double timeout_s,
                     orcac_child_status *status) {
  memset(status, 0, sizeof(*status));
  const int in_fd = open_above(open("/dev/null", O_RDONLY | O_CLOEXEC));
  const int out_fd = open_above(
      open(out_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
  const int err_fd = open_above(
      open(err_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
  if (in_fd < 0 || out_fd < 0 || err_fd < 0) {
    char em[96];
    errno_text(errno, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem),
             "could not open the standard streams of orca: %s", em);
    if (in_fd >= 0)
      close(in_fd);
    if (out_fd >= 0)
      close(out_fd);
    if (err_fd >= 0)
      close(err_fd);
    return;
  }

  /* exec failures are reported through a close-on-exec pipe. */
  int report[2];
  if (pipe(report) != 0) {
    char em[96];
    errno_text(errno, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem), "pipe failed: %s", em);
    close(in_fd);
    close(out_fd);
    close(err_fd);
    return;
  }
  if (fcntl(report[0], F_SETFD, FD_CLOEXEC) != 0 ||
      fcntl(report[1], F_SETFD, FD_CLOEXEC) != 0) {
    const int saved = errno;
    close(report[0]);
    close(report[1]);
    close(in_fd);
    close(out_fd);
    close(err_fd);
    char em[96];
    errno_text(saved, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem), "pipe failed: %s", em);
    return;
  }
  const int report_w = open_above(report[1]);
  const int report_r = report[0];
  if (report_w < 0) {
    const int saved = errno;
    close(report_r);
    close(in_fd);
    close(out_fd);
    close(err_fd);
    char em[96];
    errno_text(saved, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem),
             "could not move the exec report pipe: %s", em);
    return;
  }

  const long max_fd = sysconf(_SC_OPEN_MAX);
  char *argv[3];
  argv[0] = (char *)executable;
  argv[1] = (char *)input_name;
  argv[2] = NULL;

  const pid_t pid = fork();
  if (pid == 0) {
    int err = 0;
    if (setpgid(0, 0) != 0 || dup2(in_fd, 0) < 0 || dup2(out_fd, 1) < 0 ||
        dup2(err_fd, 2) < 0 || chdir(cwd) != 0) {
      err = errno;
      ssize_t n = write(report_w, &err, sizeof(err));
      (void)n;
      _exit(126);
    }
    /* dup2 clears close-on-exec. fd 3 must close on a successful exec so
     * the parent observes EOF, and the original descriptor must not keep
     * the pipe open. */
    if (report_w != 3) {
      if (dup2(report_w, 3) < 0) {
        err = errno;
        ssize_t n = write(report_w, &err, sizeof(err));
        (void)n;
        _exit(126);
      }
      close(report_w);
    }
    if (fcntl(3, F_SETFD, FD_CLOEXEC) != 0) {
      err = errno;
      ssize_t n = write(3, &err, sizeof(err));
      (void)n;
      _exit(126);
    }
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, 4U, ~0U, 0U) != 0) {
      long limit = max_fd > 0 ? max_fd : 1024;
      if (limit > 65536)
        limit = 65536;
      for (int fd = 4; fd < (int)limit; ++fd)
        close(fd);
    }
#else
    {
      long limit = max_fd > 0 ? max_fd : 1024;
      if (limit > 65536)
        limit = 65536;
      for (int fd = 4; fd < (int)limit; ++fd)
        close(fd);
    }
#endif
    default_signals();
    execv(executable, argv);
    err = errno;
    ssize_t n = write(3, &err, sizeof(err));
    (void)n;
    _exit(127);
  }
  close(in_fd);
  close(out_fd);
  close(err_fd);
  close(report_w);
  if (pid < 0) {
    char em[96];
    errno_text(errno, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem), "fork failed: %s", em);
    close(report_r);
    return;
  }
  /* Both sides call setpgid so the group exists before any signal. EACCES
   * (already exec'd) and ESRCH (already gone) need no repair. */
  (void)setpgid(pid, pid);

  const double t0 = timeout_s > 0.0 ? now_s() : 0.0;
  int child_errno = 0;
  const int reported =
      read_full(report_r, &child_errno, sizeof(child_errno),
                timeout_s > 0.0 ? timeout_s : -1.0);
  close(report_r);
  if (reported < 0) {
    int reaped = 0;
    int ws = 0;
    status->timed_out = reported == -2;
    signal_group(pid, SIGKILL);
    (void)wait_group(pid, &ws, k_reap_grace_s, &reaped);
    if (reported == -2)
      snprintf(status->problem, sizeof(status->problem),
               "orca timed out after %g s before exec finished", timeout_s);
    else
      snprintf(status->problem, sizeof(status->problem),
               "could not read the exec status pipe");
    return;
  }
  if (reported == 1) {
    int ws = 0;
    (void)wait_leader(pid, &ws, -1.0);
    char em[96];
    errno_text(child_errno, em, sizeof(em));
    snprintf(status->problem, sizeof(status->problem),
             "could not start %s: %s", executable, em);
    reap_leftovers(pid);
    return;
  }
  status->started = 1;

  int wait_status = 0;
  double budget = -1.0;
  if (timeout_s > 0.0) {
    const double left = timeout_s - (now_s() - t0);
    budget = left > 0.0 ? left : 0.0;
  }
  const int first = wait_leader(pid, &wait_status, budget);
  if (first == -2) {
    reap_leftovers(pid);
    status->status_unknown = 1;
    return;
  }
  if (first < 0) {
    signal_group(pid, SIGKILL);
    int reaped = 0;
    (void)wait_group(pid, &wait_status, k_reap_grace_s, &reaped);
    snprintf(status->problem, sizeof(status->problem), "waitpid failed");
    return;
  }
  if (first == 0) {
    status->timed_out = 1;
    signal_group(pid, SIGTERM);
    int reaped = 0;
    if (wait_group(pid, &wait_status, k_term_grace_s, &reaped) == 1) {
      snprintf(status->problem, sizeof(status->problem),
               "orca timed out after %g s; the process group was sent SIGTERM",
               timeout_s);
      return;
    }
    if (reaped) {
      int rc;
      do {
        rc = kill(-pid, SIGKILL);
      } while (rc != 0 && errno == EINTR);
    } else {
      signal_group(pid, SIGKILL);
    }
    const int dead = wait_group(pid, &wait_status, k_reap_grace_s, &reaped);
    snprintf(status->problem, sizeof(status->problem),
             "orca timed out after %g s; the process group was sent SIGTERM "
             "and then SIGKILL%s",
             timeout_s, dead == 1 ? "" : "; the process could not be reaped");
    return;
  }
  if (WIFEXITED(wait_status)) {
    status->exited = 1;
    status->exit_code = WEXITSTATUS(wait_status);
  } else if (WIFSIGNALED(wait_status)) {
    status->signal = WTERMSIG(wait_status);
  } else {
    snprintf(status->problem, sizeof(status->problem),
             "waitpid returned an unexpected status");
  }
  reap_leftovers(pid);
}
