// RP Duo save recovery for HK: Dual Souls.  Pure POSIX, no Android-specific
// dependency so it can also be exercised with the native test harness.
#include "save_recovery.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#define slog(...) __android_log_print(ANDROID_LOG_INFO, "HKSavesRP", __VA_ARGS__)
#else
#define slog(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#endif

#define SLOTS 4
#define MIN_SAVE_BYTES (256LL)
#define MAX_SAVE_BYTES (8LL * 1024 * 1024)
#define P(tmp, cap, ...) do { int n_ = snprintf((tmp), (cap), __VA_ARGS__); \
    if (n_ < 0 || (size_t)n_ >= (size_t)(cap)) return -1; } while (0)

// Copy to a brand-new file.  fsync + exact size verification make a successful
// return stronger than a plain "copy without error".
static int copy_new_file(const char *src, const char *dst) {
  int in = open(src, O_RDONLY | O_CLOEXEC);
  if (in < 0) return -1;
  struct stat st;
  if (fstat(in, &st) || !S_ISREG(st.st_mode)) { close(in); return -1; }
  int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (out < 0) { close(in); return -1; }
  char buf[65536];
  int64_t total = 0;
  for (;;) {
    ssize_t n = read(in, buf, sizeof buf);
    if (n == 0) break;
    if (n < 0) { if (errno == EINTR) continue; close(in); close(out); return -1; }
    ssize_t off = 0;
    while (off < n) {
      ssize_t w = write(out, buf + off, (size_t)(n - off));
      if (w < 0) { if (errno == EINTR) continue; close(in); close(out); return -1; }
      off += w;
    }
    total += n;
  }
  close(in);
  if (total != (int64_t)st.st_size || fsync(out) || close(out)) return -1;
  struct stat chk;
  if (stat(dst, &chk) || chk.st_size != (off_t)total) return -1;
  return 0;
}

// Publish a complete file through a fresh staging file.  rename(2) replaces a
// destination atomically on the same filesystem; if anything fails before that
// point the old primary is untouched and the original .new is still present.
static int publish_atomic(const char *src, const char *dst, const char *tmp,
                          const struct timespec *when) {
  unlink(tmp);
  if (copy_new_file(src, tmp)) { unlink(tmp); return -1; }
  if (rename(tmp, dst)) { unlink(tmp); return -1; }
  struct timespec ts[2] = { *when, *when };
  utimensat(AT_FDCWD, dst, ts, 0);
  struct stat check;
  if (stat(dst, &check) || !S_ISREG(check.st_mode)) return -1;
  return 0;
}

int hkrpduo_recover_saves(const char *dir) {
  int recovered = 0;
  if (!dir || !*dir) return 0;
  struct stat ds;
  if (stat(dir, &ds) || !S_ISDIR(ds.st_mode)) return 0;
  char root[1024];
  P(root, sizeof root, "%s/hkrecovery", dir);
  if (mkdir(root, 0700) && errno != EEXIST) return 0;

  struct timeval tvnow;
  gettimeofday(&tvnow, NULL);
  time_t now = tvnow.tv_sec;
  struct tm utc;
  gmtime_r(&now, &utc);
  for (int slot = 1; slot <= SLOTS; ++slot) {
    char primary[1024], pending[1024], twin[1024];
    P(primary, sizeof primary, "%s/user%d.dat", dir, slot);
    P(pending, sizeof pending, "%s/user%d.dat.new", dir, slot);
    P(twin, sizeof twin, "%s/user%d_1.5.12620.dat", dir, slot);
    struct stat ps, old;
    if (stat(pending, &ps)) continue;
    if (!S_ISREG(ps.st_mode) || ps.st_size < MIN_SAVE_BYTES || ps.st_size > MAX_SAVE_BYTES) {
      slog("slot %d: pending save has implausible size %lld; left untouched", slot,
           (long long)ps.st_size);
      continue;
    }
    int has_primary = (stat(primary, &old) == 0);
    if (has_primary) {
      if (!S_ISREG(old.st_mode)) continue;
      // A later export/import may have produced a newer primary.  Never let a
      // stale leftover roll it back.  Include nanoseconds where available.
      if (ps.st_mtim.tv_sec < old.st_mtim.tv_sec ||
          (ps.st_mtim.tv_sec == old.st_mtim.tv_sec &&
           ps.st_mtim.tv_nsec < old.st_mtim.tv_nsec)) {
        slog("slot %d: .new is older than primary; keeping it untouched", slot);
        continue;
      }
    }
    // Unique archive directory.  The timestamp is only for human readability;
    // the collision suffix guarantees uniqueness even inside one millisecond.
    char base[1200], archive[1250];
    P(base, sizeof base, "%s/%04d%02d%02d-%02d%02d%02d-%03ld-slot%d", root,
      utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min,
      utc.tm_sec, (long)(tvnow.tv_usec / 1000), slot);
    memcpy(archive, base, strlen(base) + 1);
    for (int suffix = 2; mkdir(archive, 0700) == -1; ++suffix) {
      if (errno != EEXIST || suffix > 999) { slog("slot %d: cannot create archive", slot); goto next; }
      P(archive, sizeof archive, "%s-%d", base, suffix);
    }
    {
      char p_archive[1350], n_archive[1350];
      P(p_archive, sizeof p_archive, "%s/user%d.dat", archive, slot);
      P(n_archive, sizeof n_archive, "%s/user%d.dat.new", archive, slot);
      if (has_primary && copy_new_file(primary, p_archive)) {
        slog("slot %d: primary backup failed; nothing replaced", slot); goto next;
      }
      if (copy_new_file(pending, n_archive)) {
        slog("slot %d: pending backup failed; nothing replaced", slot); goto next;
      }
      struct stat ts;
      if (stat(twin, &ts) == 0 && S_ISREG(ts.st_mode)) {
        char tb[128], t_archive[1350];
        P(tb, sizeof tb, "user%d_1.5.12620.dat", slot);
        P(t_archive, sizeof t_archive, "%s/%s", archive, tb);
        if (copy_new_file(twin, t_archive)) {
          slog("slot %d: versioned twin backup failed; nothing replaced", slot); goto next;
        }
      }
    }
    // Date the new files now (or later if .new came from a clock skewed into
    // the future), so a leftover .new is never considered newer next time.
    struct timespec when;
    when.tv_sec = now;
    when.tv_nsec = 0;
    if (ps.st_mtim.tv_sec > now) {
      when = ps.st_mtim;
      if (++when.tv_nsec >= 1000000000L) { when.tv_nsec = 0; ++when.tv_sec; }
    }
    char tmp1[1040], tmp2[1040];
    P(tmp1, sizeof tmp1, "%s/user%d.dat.rpduo-tmp", dir, slot);
    P(tmp2, sizeof tmp2, "%s/user%d_1.5.12620.dat.rpduo-tmp", dir, slot);
    // The twin is a "last good save" copy read by the game at boot.  If the
    // fresh original didn't have a twin yet, publishing one is still correct.
    if (publish_atomic(pending, primary, tmp1, &when) ||
        publish_atomic(pending, twin, tmp2, &when)) {
      slog("slot %d: publish failed; .new and archive remain, old primary archived", slot);
      goto next;
    }
    if (unlink(pending) && errno != ENOENT)
      slog("slot %d: recovered but could not retire .new: %s", slot, strerror(errno));
    else
      slog("slot %d: recovered from %lld-byte .new; originals archived in %s", slot,
           (long long)ps.st_size, archive);
    ++recovered;
  next: ;
  }
  return recovered;
}
