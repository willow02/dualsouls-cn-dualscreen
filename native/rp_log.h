#pragma once
// Small append-only diagnostics for the unsupported RP Duo port. Kept in the
// app's own external files directory so a user can retrieve it with a file
// manager or adb; every message also goes to the ordinary Android log.
#include <android/log.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef RPDUO_LOG_PATH
#define RPDUO_LOG_PATH "/storage/emulated/0/Android/data/igawa6.dualsouls/files/rpduo.log"
#endif

__attribute__((unused))
static void rp_log(const char *tag, const char *fmt, ...) {
  char body[1200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(body, sizeof(body), fmt, ap);
  va_end(ap);
  __android_log_print(ANDROID_LOG_INFO, tag, "%s", body);

  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  struct tm tm;
  localtime_r(&ts.tv_sec, &tm);
  char line[1400];
  int n = snprintf(line, sizeof(line), "%02d:%02d:%02d.%03ld [%s] %s\n",
                   tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000, tag, body);
  if (n <= 0) return;
  if ((size_t)n >= sizeof(line)) n = (int)sizeof(line) - 1;
  int fd = open(RPDUO_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (fd >= 0) {
    // adb shell (uid 2000) is a different uid from the app.  The log contains
    // only our own diagnostics (no save data), so make it readable for
    // on-device support without requiring a rooted build.  This also chmods
    // the file created by an earlier release the first time it is appended.
    fchmod(fd, 0644);
    ssize_t ignored = write(fd, line, (size_t)n);
    (void)ignored;
    close(fd);
  }
}
