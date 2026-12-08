#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef DELTA_TEL_ZSTD
#include <pthread.h>
#include <zstd.h>
#endif
#ifndef DELTA_TEL_RUNTIME_ID
#error Runtime payload digest is required
#endif
static const char key[] = "v2-" DELTA_TEL_RUNTIME_ID;
static volatile sig_atomic_t child_pid;
static void forward(int signal) { if (child_pid > 0) kill(child_pid, signal); }
static void fail(const char *message) { perror(message); exit(1); }
static void path(char *out, size_t size, const char *parent, const char *name) {
    if (snprintf(out, size, "%s/%s", parent, name) >= (int)size) {
        errno = ENAMETOOLONG; fail("runtime path");
    }
}
static void directories(const char *name) {
    char copy[4096];
    if (strlen(name) >= sizeof copy) { errno = ENAMETOOLONG; fail("cache path"); }
    strcpy(copy, name);
    for (char *p = copy + 1; ; ++p) {
        if (*p != '/' && *p) continue;
        char saved = *p; *p = 0;
        if (mkdir(copy, 0700) && errno != EEXIST) fail("create cache directory");
        *p = saved; if (!saved) break;
    }
}
static void private_directory(const char *name) {
    directories(name);
    struct stat st;
    if (lstat(name, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) {
        errno = EACCES; fail("unsafe runtime cache directory");
    }
    if (chmod(name, 0700)) fail("protect runtime cache");
}
static int remove_entry(const char *name, const struct stat *st, int type, struct FTW *walk) {
    (void)st; (void)type; (void)walk; return remove(name);
}
static void remove_tree(const char *name) {
    nftw(name, remove_entry, 32, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
}
static int ready(const char *root) {
    char name[4096], digest[sizeof key]; struct stat st;
    if (lstat(root, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) return 0;
    path(name, sizeof name, root, ".runtime-ready");
    int fd = open(name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    int valid = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid()
        && st.st_size == sizeof key - 1
        && read(fd, digest, sizeof key) == sizeof key - 1
        && !memcmp(digest, key, sizeof key - 1);
    close(fd);
    path(name, sizeof name, root, "AppRun");
    return valid && !lstat(name, &st) && S_ISREG(st.st_mode)
        && st.st_uid == getuid() && !access(name, X_OK);
}
static int cache_lock(const char *root, const char *id) {
    char name[4096], leaf[96]; struct stat st;
    snprintf(leaf, sizeof leaf, ".%s.lock", id);
    path(name, sizeof name, root, leaf);
    int fd = open(name, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid())
        fail("runtime cache lock");
    return fd;
}
static int wait_child(void) {
    int status;
    while (waitpid(child_pid, &status, 0) < 0) if (errno != EINTR) fail("wait");
    child_pid = 0;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
static void prune(const char *root) {
    DIR *dir = opendir(root); if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *id = entry->d_name;
        if (strlen(id) != sizeof key - 1 || strncmp(id, "v2-", 3) || !strcmp(id, key)) continue;
        if (strspn(id + 3, "0123456789abcdef") != 64) continue;
        int lock = cache_lock(root, id);
        if (!flock(lock, LOCK_EX | LOCK_NB)) {
            char name[4096]; path(name, sizeof name, root, id);
            remove_tree(name);
        }
        close(lock);
    }
    closedir(dir);
}

#ifdef DELTA_TEL_ZSTD
static int pread_all(int fd, void *buf, size_t len, off_t off) {
    unsigned char *p = (unsigned char *)buf;
    while (len > 0) {
        ssize_t n = pread(fd, p, len, off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n; off += n; len -= (size_t)n;
    }
    return 0;
}
static int pwrite_all(int fd, const void *buf, size_t len, off_t off) {
    const unsigned char *p = (const unsigned char *)buf;
    while (len > 0) {
        ssize_t n = pwrite(fd, p, len, off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n; off += n; len -= (size_t)n;
    }
    return 0;
}
static int safe_relpath(const char *s, size_t len) {
    if (!len || s[0] == '/') return 0;
    for (size_t i = 0; i < len; ) {
        size_t j = i;
        while (j < len && s[j] != '/') ++j;
        if (j == i || (j - i == 2 && s[i] == '.' && s[i + 1] == '.')) return 0;
        i = j + 1;
    }
    return 1;
}
static uint16_t rd_u16(const unsigned char **p, const unsigned char *end, int *err) {
    if ((size_t)(end - *p) < 2) { *err = 1; return 0; }
    uint16_t v = (uint16_t)(*p)[0] | ((uint16_t)(*p)[1] << 8);
    *p += 2; return v;
}
static uint32_t rd_u32(const unsigned char **p, const unsigned char *end, int *err) {
    if ((size_t)(end - *p) < 4) { *err = 1; return 0; }
    uint32_t v = (uint32_t)(*p)[0] | ((uint32_t)(*p)[1] << 8)
        | ((uint32_t)(*p)[2] << 16) | ((uint32_t)(*p)[3] << 24);
    *p += 4; return v;
}
static uint64_t rd_u64(const unsigned char **p, const unsigned char *end, int *err) {
    uint64_t lo = rd_u32(p, end, err);
    uint64_t hi = rd_u32(p, end, err);
    return lo | (hi << 32);
}

struct dgz_file {
    char *full_path;
    uint32_t mode;
    uint64_t total_size;
};
struct dgz_chunk {
    uint32_t file_idx;
    uint64_t file_offset;
    uint64_t raw_size;
    uint64_t comp_offset;
    uint64_t comp_size;
};
struct dgz_job {
    int source_fd;
    off_t payload_offset;
    uint64_t payload_length;
    struct dgz_file *files;
    uint32_t num_files;
    struct dgz_chunk *chunks;
    uint32_t num_chunks;
    uint32_t next_chunk;
    int failed;
};

static void *dgz_worker(void *arg) {
    struct dgz_job *job = (struct dgz_job *)arg;
    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    if (!dctx) {
        __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
        return NULL;
    }
    unsigned char *cbuf = NULL; size_t ccap = 0;
    unsigned char *rbuf = NULL; size_t rcap = 0;
    for (;;) {
        if (__atomic_load_n(&job->failed, __ATOMIC_RELAXED)) break;
        uint32_t idx = __atomic_fetch_add(&job->next_chunk, 1, __ATOMIC_RELAXED);
        if (idx >= job->num_chunks) break;
        const struct dgz_chunk *ch = &job->chunks[idx];
        if (ch->file_idx >= job->num_files
            || ch->comp_offset > job->payload_length
            || ch->comp_size > job->payload_length - ch->comp_offset) {
            __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
            break;
        }
        if (ch->comp_size > ccap) {
            unsigned char *nb = (unsigned char *)realloc(cbuf, (size_t)ch->comp_size);
            if (!nb) { __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED); break; }
            cbuf = nb; ccap = (size_t)ch->comp_size;
        }
        if (ch->raw_size > rcap) {
            unsigned char *nb = (unsigned char *)realloc(rbuf, (size_t)ch->raw_size);
            if (!nb) { __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED); break; }
            rbuf = nb; rcap = (size_t)ch->raw_size;
        }
        if (pread_all(job->source_fd, cbuf, (size_t)ch->comp_size,
                      job->payload_offset + (off_t)ch->comp_offset) != 0) {
            __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
            break;
        }
        size_t got = ZSTD_decompressDCtx(dctx, rbuf, (size_t)ch->raw_size,
                                         cbuf, (size_t)ch->comp_size);
        if (ZSTD_isError(got) || got != (size_t)ch->raw_size) {
            __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
            break;
        }
        int fd = open(job->files[ch->file_idx].full_path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) {
            __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
            break;
        }
        int werr = pwrite_all(fd, rbuf, (size_t)ch->raw_size, (off_t)ch->file_offset);
        close(fd);
        if (werr != 0) {
            __atomic_store_n(&job->failed, 1, __ATOMIC_RELAXED);
            break;
        }
    }
    free(cbuf);
    free(rbuf);
    ZSTD_freeDCtx(dctx);
    return NULL;
}

static int extract_dgz1(int source, off_t payload_offset, uint64_t length, const char *extracted) {
    if (length < 8) return -1;
    unsigned char hdr_info[8];
    if (pread_all(source, hdr_info, 8, payload_offset) != 0) return -1;
    if (memcmp(hdr_info, "DGZ1", 4) != 0) return -1;
    uint32_t hdr_size = (uint32_t)hdr_info[4] | ((uint32_t)hdr_info[5] << 8)
        | ((uint32_t)hdr_info[6] << 16) | ((uint32_t)hdr_info[7] << 24);
    if (hdr_size == 0 || (uint64_t)hdr_size + 8 > length) return -1;

    unsigned char *hdr = (unsigned char *)malloc(hdr_size);
    if (!hdr) return -1;
    if (pread_all(source, hdr, hdr_size, payload_offset + 8) != 0) {
        free(hdr); return -1;
    }
    if (mkdir(extracted, 0700) && errno != EEXIST) { free(hdr); return -1; }

    const unsigned char *p = hdr;
    const unsigned char *end = hdr + hdr_size;
    int err = 0;

    /* 1. Directories */
    uint32_t num_dirs = rd_u32(&p, end, &err);
    char full[4096];
    for (uint32_t i = 0; !err && i < num_dirs; ++i) {
        uint16_t dlen = rd_u16(&p, end, &err);
        if (err || (size_t)(end - p) < dlen || !safe_relpath((const char *)p, dlen)) { err = 1; break; }
        char rel[4096];
        if (dlen >= sizeof rel) { err = 1; break; }
        memcpy(rel, p, dlen); rel[dlen] = 0; p += dlen;
        if (snprintf(full, sizeof full, "%s/%s", extracted, rel) >= (int)sizeof full) { err = 1; break; }
        if (mkdir(full, 0755) && errno != EEXIST) { err = 1; break; }
    }

    /* 2. Symlinks (record now, create after files) */
    uint32_t num_links = rd_u32(&p, end, &err);
    char **link_paths = num_links ? (char **)calloc(num_links, sizeof(char *)) : NULL;
    char **link_targets = num_links ? (char **)calloc(num_links, sizeof(char *)) : NULL;
    if (num_links && (!link_paths || !link_targets)) err = 1;
    for (uint32_t i = 0; !err && i < num_links; ++i) {
        uint16_t llen = rd_u16(&p, end, &err);
        if (err || (size_t)(end - p) < llen || !safe_relpath((const char *)p, llen)) { err = 1; break; }
        char rel[4096];
        if (llen >= sizeof rel) { err = 1; break; }
        memcpy(rel, p, llen); rel[llen] = 0; p += llen;
        uint16_t tlen = rd_u16(&p, end, &err);
        if (err || (size_t)(end - p) < tlen || tlen == 0) { err = 1; break; }
        if (snprintf(full, sizeof full, "%s/%s", extracted, rel) >= (int)sizeof full) { err = 1; break; }
        link_paths[i] = strdup(full);
        link_targets[i] = (char *)malloc((size_t)tlen + 1);
        if (!link_paths[i] || !link_targets[i]) { err = 1; break; }
        memcpy(link_targets[i], p, tlen); link_targets[i][tlen] = 0; p += tlen;
    }

    /* 3. Files */
    uint32_t num_files = rd_u32(&p, end, &err);
    struct dgz_file *files = num_files ? (struct dgz_file *)calloc(num_files, sizeof(struct dgz_file)) : NULL;
    if (num_files && !files) err = 1;
    for (uint32_t i = 0; !err && i < num_files; ++i) {
        uint16_t flen = rd_u16(&p, end, &err);
        if (err || (size_t)(end - p) < flen || !safe_relpath((const char *)p, flen)) { err = 1; break; }
        char rel[4096];
        if (flen >= sizeof rel) { err = 1; break; }
        memcpy(rel, p, flen); rel[flen] = 0; p += flen;
        uint32_t mode = rd_u32(&p, end, &err);
        uint64_t fsz = rd_u64(&p, end, &err);
        if (err || snprintf(full, sizeof full, "%s/%s", extracted, rel) >= (int)sizeof full) { err = 1; break; }
        files[i].full_path = strdup(full);
        files[i].mode = mode & 0777;
        files[i].total_size = fsz;
        if (!files[i].full_path) { err = 1; break; }
        int fd = open(full, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, files[i].mode);
        if (fd < 0) { err = 1; break; }
        close(fd);
    }

    /* 4. Chunks */
    uint32_t num_chunks = rd_u32(&p, end, &err);
    struct dgz_chunk *chunks = num_chunks ? (struct dgz_chunk *)calloc(num_chunks, sizeof(struct dgz_chunk)) : NULL;
    if (num_chunks && !chunks) err = 1;
    for (uint32_t i = 0; !err && i < num_chunks; ++i) {
        chunks[i].file_idx = rd_u32(&p, end, &err);
        chunks[i].file_offset = rd_u64(&p, end, &err);
        chunks[i].raw_size = rd_u64(&p, end, &err);
        chunks[i].comp_offset = rd_u64(&p, end, &err);
        chunks[i].comp_size = rd_u64(&p, end, &err);
    }

    /* 5. Parallel decompression */
    if (!err && num_chunks > 0) {
        posix_fadvise(source, payload_offset, (off_t)length, POSIX_FADV_WILLNEED);
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);
        int nthreads = (cpus > 1) ? (int)cpus : 1;
        if (nthreads > 8) nthreads = 8;
        if ((uint32_t)nthreads > num_chunks) nthreads = (int)num_chunks;

        struct dgz_job job = {
            .source_fd = source,
            .payload_offset = payload_offset,
            .payload_length = length,
            .files = files,
            .num_files = num_files,
            .chunks = chunks,
            .num_chunks = num_chunks,
            .next_chunk = 0,
            .failed = 0,
        };
        pthread_t threads[8];
        int spawned = 0;
        for (int t = 0; t < nthreads - 1; ++t) {
            if (pthread_create(&threads[spawned], NULL, dgz_worker, &job) == 0) {
                ++spawned;
            }
        }
        dgz_worker(&job);
        for (int t = 0; t < spawned; ++t) {
            pthread_join(threads[t], NULL);
        }
        if (job.failed) err = 1;
    }

    /* 6. Symlinks */
    for (uint32_t i = 0; !err && i < num_links; ++i) {
        if (symlink(link_targets[i], link_paths[i]) != 0) err = 1;
    }

    for (uint32_t i = 0; i < num_files; ++i) free(files[i].full_path);
    free(files);
    free(chunks);
    for (uint32_t i = 0; i < num_links; ++i) {
        free(link_paths[i]);
        free(link_targets[i]);
    }
    free(link_paths);
    free(link_targets);
    free(hdr);
    return err ? -1 : 0;
}
#endif

static void extract(int source, off_t size, uint64_t length, const char *root, const char *final) {
    char temporary[4096], image[4096], extracted[4096], marker[4096];
    char prefix[96]; snprintf(prefix, sizeof prefix, ".%s.extract-", key);
    DIR *stale = opendir(root);
    if (stale) {
        struct dirent *entry;
        while ((entry = readdir(stale))) if (!strncmp(entry->d_name, prefix, strlen(prefix))) {
            char name[4096]; path(name, sizeof name, root, entry->d_name); remove_tree(name);
        }
        closedir(stale);
    }
    char pattern[104]; snprintf(pattern, sizeof pattern, "%sXXXXXX", prefix);
    path(temporary, sizeof temporary, root, pattern);
    if (!mkdtemp(temporary)) fail("temporary runtime directory");
    off_t payload_offset = size - 8 - (off_t)length;
    path(extracted, sizeof extracted, temporary, "squashfs-root");
    int status = -1;
    int used_dgz1 = 0;
#ifdef DELTA_TEL_ZSTD
    unsigned char magic[4];
    if (length >= 8 && pread_all(source, magic, 4, payload_offset) == 0
        && memcmp(magic, "DGZ1", 4) == 0) {
        used_dgz1 = 1;
        status = extract_dgz1(source, payload_offset, length, extracted);
    }
#endif
    if (!used_dgz1) {
        path(image, sizeof image, temporary, "runtime.AppImage");
        int target = open(image, O_WRONLY | O_CREAT | O_EXCL, 0700);
        if (target < 0) fail("create runtime");
        if (lseek(source, payload_offset, SEEK_SET) < 0) fail("seek payload");
        posix_fadvise(source, payload_offset, (off_t)length, POSIX_FADV_SEQUENTIAL);
        posix_fadvise(source, payload_offset, (off_t)length, POSIX_FADV_WILLNEED);
        int use_cfr = 1;
        off_t in_off = payload_offset;
        static char buffer[1048576];
        uint64_t remaining = length;
        while (remaining) {
            if (use_cfr) {
                size_t chunk = remaining < (16ULL << 20) ? (size_t)remaining : (16ULL << 20);
#ifdef SYS_copy_file_range
                ssize_t copied = syscall(SYS_copy_file_range, source, &in_off, target, NULL, chunk, 0);
#else
                ssize_t copied = -1;
                errno = ENOSYS;
#endif
                if (copied > 0) {
                    remaining -= (uint64_t)copied;
                    continue;
                }
                if (copied < 0 && errno == EINTR) continue;
                use_cfr = 0;
                if (lseek(source, in_off, SEEK_SET) < 0) fail("seek payload");
            }
            size_t amount = remaining < sizeof buffer ? (size_t)remaining : sizeof buffer;
            ssize_t got = read(source, buffer, amount);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) fail("read runtime");
            for (ssize_t written = 0; written < got;) {
                ssize_t count = write(target, buffer + written, got - written);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) fail("write runtime");
                written += count;
            }
            remaining -= (uint64_t)got;
        }
        close(target);
        pid_t parent = getpid();
        child_pid = fork(); if (child_pid < 0) fail("fork extractor");
        if (!child_pid) {
            if (prctl(PR_SET_PDEATHSIG, SIGTERM) || getppid() != parent) _exit(1);
            if (chdir(temporary)) fail("extract directory");
            int quiet = open("/dev/null", O_WRONLY);
            if (quiet < 0 || dup2(quiet, STDOUT_FILENO) < 0) fail("extract output");
            close(quiet);
            unsetenv("APPIMAGE_EXTRACT_AND_RUN");
            execl(image, image, "--appimage-extract", (char *)NULL); fail("extract runtime");
        }
        status = wait_child();
        unlink(image);
    }
    path(marker, sizeof marker, extracted, ".runtime-ready");
    int target = status ? -1 : open(marker, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (target < 0 || write(target, key, sizeof key - 1) != sizeof key - 1) {
        if (target >= 0) close(target);
        remove_tree(temporary);
        fprintf(stderr, "Could not extract the portable runtime.\n"); exit(1);
    }
    close(target);
    if (!ready(extracted)) {
        remove_tree(temporary); fprintf(stderr, "Incomplete portable runtime.\n"); exit(1);
    }
    if (rename(extracted, final)) fail("publish runtime cache");
    rmdir(temporary);
}
int main(int argc, char **argv) {
    (void)argc;
    char self[4096], base[4096], app[4096], root[4096], final[4096], executable[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n < 0 || n >= (ssize_t)sizeof self - 1) fail("executable path");
    self[n] = 0;
    int source = open(self, O_RDONLY | O_CLOEXEC); if (source < 0) fail("open executable");
    off_t size = lseek(source, 0, SEEK_END); unsigned char trailer[8];
    if (size < 16 || pread(source, trailer, 8, size - 8) != 8) fail("read payload");
    uint64_t length = 0;
    for (int i = 7; i >= 0; --i) length = (length << 8) | trailer[i];
    if (!length || length > (uint64_t)size - 8) { fprintf(stderr, "Invalid payload\n"); return 1; }
    const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (cache && cache[0] == '/') snprintf(base, sizeof base, "%s", cache);
    else if (home && home[0] == '/') path(base, sizeof base, home, ".cache");
    else snprintf(base, sizeof base, "/tmp/deltagram-%lu", (unsigned long)getuid());
    path(app, sizeof app, base, "deltagram"); private_directory(app);
    path(root, sizeof root, app, "runtime"); private_directory(root);
    path(final, sizeof final, root, key);
    int lock = cache_lock(root, key);
    signal(SIGINT, forward); signal(SIGTERM, forward); signal(SIGHUP, forward);
    for (;;) {
        if (flock(lock, LOCK_SH)) fail("lock cached runtime");
        if (ready(final)) break;
        if (flock(lock, LOCK_UN)) fail("unlock runtime cache");
        if (!flock(lock, LOCK_EX | LOCK_NB)) {
            if (!ready(final)) { remove_tree(final); extract(source, size, length, root, final); }
            if (flock(lock, LOCK_SH)) fail("retain runtime cache");
            break;
        }
        if (errno != EWOULDBLOCK && errno != EAGAIN) fail("lock runtime extraction");
        usleep(10000);
    }
    close(source); prune(root);
    path(executable, sizeof executable, final, "AppRun");
    setenv("DELTA_TEL_EXECUTABLE", self, 1);
    child_pid = fork(); if (child_pid < 0) fail("fork application");
    if (!child_pid) { argv[0] = executable; execv(executable, argv); fail("start application"); }
    int status = wait_child(); close(lock); return status;
}
