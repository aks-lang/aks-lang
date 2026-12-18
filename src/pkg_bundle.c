// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "pkg_internal.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static void PkgSha256Hex(const uint8_t *data, size_t len, char *out_hex) {
    PKGSHA256CTX ctx;
    PkgSha256Init(&ctx);
    if (len > 0) PkgSha256Update(&ctx, data, len);
    uint8_t digest[32];
    PkgSha256Final(&ctx, digest);
    for (int i = 0; i < 32; i++) sprintf(out_hex + i * 2, "%02x", digest[i]);
    out_hex[64] = '\0';
}

static int PkgIsSafeRelPath(const char *rel) {
    if (!rel || !rel[0]) return 0;
    size_t len = strlen(rel);
    if (len == 0 || len >= 512) return 0;
    if (rel[0] == '/' || rel[0] == '\\') return 0;
    if (((rel[0] >= 'A' && rel[0] <= 'Z') || (rel[0] >= 'a' && rel[0] <= 'z')) && rel[1] == ':') {
        return 0;
    }
    size_t seg_start = 0;
    int seg_count = 0;
    for (size_t i = 0; i <= len; i++) {
        char ch = rel[i];
        if (ch != '\0' && (unsigned char)ch < 32) return 0;
        if (ch == '/' || ch == '\\' || ch == '\0') {
            size_t seg_len = i - seg_start;
            if (seg_len == 0) return 0;
            if (seg_len == 1 && rel[seg_start] == '.') return 0;
            if (seg_len == 2 && rel[seg_start] == '.' && rel[seg_start + 1] == '.') return 0;
            if (++seg_count > 64) return 0;
            seg_start = i + 1;
        }
    }
    return 1;
}

static int PkgSplitRelSegs(const char *rel, char *rel_copy, size_t copy_cap, char *segs[64]) {
    if (!rel || !rel[0] || !rel_copy || copy_cap == 0) return 0;
    size_t rlen = strlen(rel);
    if (rlen >= copy_cap) return 0;
    memcpy(rel_copy, rel, rlen + 1);
    for (char *q = rel_copy; *q; q++) {
        if (*q == '\\') *q = '/';
    }
    int seg_count = 0;
    char *tok = rel_copy;
    while (tok && *tok) {
        if (seg_count >= 64) return 0;
        char *slash = strchr(tok, '/');
        if (slash) {
            *slash = '\0';
            if (tok[0] == '\0') return 0;
            segs[seg_count++] = tok;
            tok = slash + 1;
            if (*tok == '\0') return 0;
        } else {
            segs[seg_count++] = tok;
            break;
        }
    }
    return seg_count;
}

#ifdef _WIN32
typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} AksUnicodeStr;

typedef struct {
    ULONG          Length;
    HANDLE         RootDirectory;
    AksUnicodeStr *ObjectName;
    ULONG          Attributes;
    PVOID          SecurityDescriptor;
    PVOID          SecurityQualityOfService;
} AksObjectAttr;

typedef struct {
    union {
        LONG  Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} AksIoStatus;

typedef LONG (NTAPI *PfnNtCreateFile)(
    PHANDLE, ACCESS_MASK, AksObjectAttr *, AksIoStatus *,
    PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);

#define AKS_OBJ_CASE_INSENSITIVE         0x00000040UL
#define AKS_FILE_OPEN                    0x00000001UL
#define AKS_FILE_CREATE                  0x00000002UL
#define AKS_FILE_DIRECTORY_FILE          0x00000001UL
#define AKS_FILE_SYNCHRONOUS_IO_NONALERT 0x00000020UL
#define AKS_FILE_NON_DIRECTORY_FILE      0x00000040UL
#define AKS_FILE_OPEN_REPARSE_POINT      0x00200000UL
#define AKS_STATUS_OBJECT_NAME_NOT_FOUND ((LONG)0xC0000034L)
#define AKS_STATUS_OBJECT_NAME_COLLISION ((LONG)0xC0000035L)
#define AKS_STATUS_OBJECT_PATH_NOT_FOUND ((LONG)0xC000003AL)

static PfnNtCreateFile PkgGetNtCreateFile(void) {
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    if (!nt) return NULL;
    return (PfnNtCreateFile)(uintptr_t)GetProcAddress(nt, "NtCreateFile");
}

/* Returns 1 on success, 0 on NAME_COLLISION, -2 on NOT_FOUND, -1 on other error */
static int PkgWinOpenRel(PfnNtCreateFile nt_create, HANDLE parent_h, const char *seg,
                         ACCESS_MASK access, ULONG file_attr, ULONG share,
                         ULONG disp, ULONG opts, HANDLE *out_h) {
    WCHAR wseg[260];
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, seg, -1, wseg, 260);
    if (n <= 1) n = MultiByteToWideChar(CP_ACP, 0, seg, -1, wseg, 260);
    if (n <= 1 || n > 260) return -1;
    AksUnicodeStr ustr;
    ustr.Length = (USHORT)((n - 1) * sizeof(WCHAR));
    ustr.MaximumLength = (USHORT)(n * sizeof(WCHAR));
    ustr.Buffer = wseg;
    AksObjectAttr oa;
    oa.Length = sizeof(oa);
    oa.RootDirectory = parent_h;
    oa.ObjectName = &ustr;
    oa.Attributes = AKS_OBJ_CASE_INSENSITIVE;
    oa.SecurityDescriptor = NULL;
    oa.SecurityQualityOfService = NULL;
    AksIoStatus iosb;
    memset(&iosb, 0, sizeof(iosb));
    LONG st = nt_create(out_h, access, &oa, &iosb, NULL, file_attr, share, disp, opts, NULL, 0);
    if (st >= 0) return 1;
    if (st == AKS_STATUS_OBJECT_NAME_COLLISION) return 0;
    if (st == AKS_STATUS_OBJECT_NAME_NOT_FOUND || st == AKS_STATUS_OBJECT_PATH_NOT_FOUND) return -2;
    return -1;
}

static int PkgWinReadAllHandle(HANDLE hf, uint8_t **out_buf, size_t *out_len) {
    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 0 ||
        (uint64_t)fsz.QuadPart > (uint64_t)(256ULL * 1024ULL * 1024ULL)) {
        return 0;
    }
    size_t sz = (size_t)fsz.QuadPart;
    uint8_t *buf = sz > 0 ? (uint8_t *)malloc(sz) : NULL;
    if (sz > 0 && !buf) return 0;
    LARGE_INTEGER zero;
    zero.QuadPart = 0;
    if (!SetFilePointerEx(hf, zero, NULL, FILE_BEGIN)) {
        free(buf);
        return 0;
    }
    size_t got = 0;
    while (got < sz) {
        DWORD chunk = (sz - got > 0x10000000UL) ? (DWORD)0x10000000UL : (DWORD)(sz - got);
        DWORD nr = 0;
        if (!ReadFile(hf, buf + got, chunk, &nr, NULL) || nr == 0) {
            free(buf);
            return 0;
        }
        got += (size_t)nr;
    }
    *out_buf = buf;
    *out_len = got;
    return 1;
}

static int PkgWinWriteAllHandle(HANDLE hf, const uint8_t *buf, size_t len) {
    size_t written = 0;
    while (written < len) {
        DWORD chunk = (len - written > 0x10000000UL) ? (DWORD)0x10000000UL : (DWORD)(len - written);
        DWORD dw = 0;
        if (!WriteFile(hf, buf + written, chunk, &dw, NULL) || dw != chunk) {
            return 0;
        }
        written += (size_t)dw;
    }
    return 1;
}

typedef HANDLE PkgRootHandle;
#define PKG_INVALID_ROOT INVALID_HANDLE_VALUE
#else
static int PkgPosixReadAllFd(int fd, uint8_t **out_buf, size_t *out_len) {
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)(256ULL * 1024ULL * 1024ULL)) {
        return 0;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = sz > 0 ? (uint8_t *)malloc(sz) : NULL;
    if (sz > 0 && !buf) return 0;
    if (lseek(fd, 0, SEEK_SET) < 0) {
        free(buf);
        return 0;
    }
    size_t got = 0;
    while (got < sz) {
        ssize_t r = read(fd, buf + got, sz - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            return 0;
        }
        if (r == 0) {
            free(buf);
            return 0;
        }
        got += (size_t)r;
    }
    *out_buf = buf;
    *out_len = got;
    return 1;
}

static int PkgPosixWriteAllFd(int fd, const uint8_t *buf, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t w = write(fd, buf + written, len - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        if (w == 0) return 0;
        written += (size_t)w;
    }
    return 1;
}

typedef int PkgRootHandle;
#define PKG_INVALID_ROOT (-1)
#endif

static int PkgWriteBundleEntryBytes(FILE *out, PKGSHA256CTX *sha, const char *relpath,
                                    const uint8_t *buf, size_t nr) {
    char hdr[600];
    int hlen = snprintf(hdr, sizeof(hdr), "FILE %s\n%zu\n", relpath, nr);
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) return 0;
    if (fwrite(hdr, 1, (size_t)hlen, out) != (size_t)hlen) return 0;
    PkgSha256Update(sha, (const uint8_t *)hdr, (size_t)hlen);
    if (nr > 0) {
        if (fwrite(buf, 1, nr, out) != nr) return 0;
        PkgSha256Update(sha, buf, nr);
    }
    if (fputc('\n', out) != '\n') return 0;
    uint8_t nl = '\n';
    PkgSha256Update(sha, &nl, 1);
    return 1;
}

static int PkgPackWriteRelEntry(FILE *out, PKGSHA256CTX *sha, PkgRootHandle root_h,
                                const char *relpath) {
    if (!PkgIsSafeRelPath(relpath)) return 0;
    char rel_copy[512];
    char *segs[64];
    int seg_count = PkgSplitRelSegs(relpath, rel_copy, sizeof(rel_copy), segs);
    if (seg_count <= 0) return 0;

#ifdef _WIN32
    PfnNtCreateFile nt_create = PkgGetNtCreateFile();
    if (!nt_create || root_h == INVALID_HANDLE_VALUE) return 0;
    HANDLE cur_h = root_h;
    for (int s = 0; s < seg_count - 1; s++) {
        HANDLE next_h = INVALID_HANDLE_VALUE;
        int rc = PkgWinOpenRel(
            nt_create, cur_h, segs[s],
            FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            AKS_FILE_OPEN,
            AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
            &next_h);
        if (cur_h != root_h) CloseHandle(cur_h);
        if (rc != 1 || next_h == INVALID_HANDLE_VALUE) return 0;
        BY_HANDLE_FILE_INFORMATION dbfi;
        if (!GetFileInformationByHandle(next_h, &dbfi) ||
            (dbfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (dbfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            CloseHandle(next_h);
            return 0;
        }
        cur_h = next_h;
    }
    HANDLE in_h = INVALID_HANDLE_VALUE;
    int lrc = PkgWinOpenRel(
        nt_create, cur_h, segs[seg_count - 1],
        GENERIC_READ | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        AKS_FILE_OPEN,
        AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
        &in_h);
    if (cur_h != root_h) CloseHandle(cur_h);
    if (lrc != 1 || in_h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION fbfi;
    if (!GetFileInformationByHandle(in_h, &fbfi) ||
        (fbfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        CloseHandle(in_h);
        return 0;
    }
    uint8_t *buf = NULL;
    size_t nr = 0;
    int ok = PkgWinReadAllHandle(in_h, &buf, &nr);
    CloseHandle(in_h);
    if (!ok) return 0;
    ok = PkgWriteBundleEntryBytes(out, sha, relpath, buf, nr);
    free(buf);
    return ok;
#else
    int cur_fd = dup(root_h);
    if (cur_fd < 0) return 0;
    for (int s = 0; s < seg_count - 1; s++) {
        struct stat dst;
        if (fstatat(cur_fd, segs[s], &dst, AT_SYMLINK_NOFOLLOW) != 0 ||
            S_ISLNK(dst.st_mode) || !S_ISDIR(dst.st_mode)) {
            close(cur_fd);
            return 0;
        }
        int next_fd = openat(cur_fd, segs[s], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(cur_fd);
        if (next_fd < 0) return 0;
        cur_fd = next_fd;
    }
    const char *leaf = segs[seg_count - 1];
    struct stat lst;
    if (fstatat(cur_fd, leaf, &lst, AT_SYMLINK_NOFOLLOW) != 0 ||
        S_ISLNK(lst.st_mode) || !S_ISREG(lst.st_mode)) {
        close(cur_fd);
        return 0;
    }
    int in_fd = openat(cur_fd, leaf, O_RDONLY | O_NOFOLLOW);
    close(cur_fd);
    if (in_fd < 0) return 0;
    uint8_t *buf = NULL;
    size_t nr = 0;
    int ok = PkgPosixReadAllFd(in_fd, &buf, &nr);
    close(in_fd);
    if (!ok) return 0;
    ok = PkgWriteBundleEntryBytes(out, sha, relpath, buf, nr);
    free(buf);
    return ok;
#endif
}

#ifdef _WIN32
static int PkgPackDirHandleWin(FILE *out, PKGSHA256CTX *sha, PfnNtCreateFile nt_create,
                               HANDLE dir_h, const char *rel_prefix) {
    WCHAR wpath[1024];
    DWORD plen = GetFinalPathNameByHandleW(dir_h, wpath, 1020, VOLUME_NAME_DOS);
    if (plen == 0 || plen >= 1018) return 0;
    wpath[plen++] = L'\\';
    wpath[plen++] = L'*';
    wpath[plen] = L'\0';

    WIN32_FIND_DATAW ffd;
    HANDLE fh = FindFirstFileW(wpath, &ffd);
    if (fh == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 1 : 0;
    }
    int ok = 1;
    do {
        char name[512];
        int n = WideCharToMultiByte(CP_UTF8, 0, ffd.cFileName, -1, name, (int)sizeof(name), NULL, NULL);
        if (n <= 1) { ok = 0; break; }
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (strcmp(name, ".git") == 0 || strcmp(name, ".akspackages") == 0) continue;
        if (!PkgIsSafeRelPath(name)) { ok = 0; break; }
        if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) { ok = 0; break; }

        char rpath[512];
        int rlen = snprintf(rpath, sizeof(rpath), "%s/%s", rel_prefix, name);
        if (rlen <= 0 || (size_t)rlen >= sizeof(rpath)) { ok = 0; break; }

        HANDLE child_h = INVALID_HANDLE_VALUE;
        int rc = PkgWinOpenRel(
            nt_create, dir_h, name,
            GENERIC_READ | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            AKS_FILE_OPEN,
            AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
            &child_h);
        if (rc != 1 || child_h == INVALID_HANDLE_VALUE) { ok = 0; break; }

        BY_HANDLE_FILE_INFORMATION cbfi;
        if (!GetFileInformationByHandle(child_h, &cbfi) ||
            (cbfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            CloseHandle(child_h);
            ok = 0;
            break;
        }
        if ((cbfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            ok = PkgPackDirHandleWin(out, sha, nt_create, child_h, rpath);
            CloseHandle(child_h);
        } else {
            uint8_t *buf = NULL;
            size_t nr = 0;
            ok = PkgWinReadAllHandle(child_h, &buf, &nr);
            CloseHandle(child_h);
            if (ok) {
                ok = PkgWriteBundleEntryBytes(out, sha, rpath, buf, nr);
                free(buf);
            }
        }
        if (!ok) break;
    } while (FindNextFileW(fh, &ffd));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
    FindClose(fh);
    return ok;
}
#else
static int PkgPackDirFdPosix(FILE *out, PKGSHA256CTX *sha, int dir_fd, const char *rel_prefix) {
    DIR *d = fdopendir(dir_fd);
    if (!d) {
        close(dir_fd);
        return 0;
    }
    int ok = 1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *name = de->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (strcmp(name, ".git") == 0 || strcmp(name, ".akspackages") == 0) continue;
        if (!PkgIsSafeRelPath(name)) { ok = 0; break; }

        char rpath[512];
        int rlen = snprintf(rpath, sizeof(rpath), "%s/%s", rel_prefix, name);
        if (rlen <= 0 || (size_t)rlen >= sizeof(rpath)) { ok = 0; break; }

        struct stat st;
        if (fstatat(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW) != 0 || S_ISLNK(st.st_mode)) {
            ok = 0;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            int sub_fd = openat(dirfd(d), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            if (sub_fd < 0) { ok = 0; break; }
            ok = PkgPackDirFdPosix(out, sha, sub_fd, rpath);
            if (!ok) break;
        } else if (S_ISREG(st.st_mode)) {
            int in_fd = openat(dirfd(d), name, O_RDONLY | O_NOFOLLOW);
            if (in_fd < 0) { ok = 0; break; }
            uint8_t *buf = NULL;
            size_t nr = 0;
            ok = PkgPosixReadAllFd(in_fd, &buf, &nr);
            close(in_fd);
            if (!ok) break;
            ok = PkgWriteBundleEntryBytes(out, sha, rpath, buf, nr);
            free(buf);
            if (!ok) break;
        } else {
            ok = 0;
            break;
        }
    }
    closedir(d);
    return ok;
}
#endif

static int PkgPackSrcDirRel(FILE *out, PKGSHA256CTX *sha, PkgRootHandle root_h) {
#ifdef _WIN32
    PfnNtCreateFile nt_create = PkgGetNtCreateFile();
    if (!nt_create || root_h == INVALID_HANDLE_VALUE) return 0;
    HANDLE src_h = INVALID_HANDLE_VALUE;
    int rc = PkgWinOpenRel(
        nt_create, root_h, "src",
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        AKS_FILE_OPEN,
        AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
        &src_h);
    if (rc == -2) return 1; /* src/ directory optional if entrypoint specified elsewhere */
    if (rc != 1 || src_h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION bfi;
    if (!GetFileInformationByHandle(src_h, &bfi) ||
        (bfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (bfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(src_h);
        return 0;
    }
    int ok = PkgPackDirHandleWin(out, sha, nt_create, src_h, "src");
    CloseHandle(src_h);
    return ok;
#else
    struct stat st;
    if (fstatat(root_h, "src", &st, AT_SYMLINK_NOFOLLOW) != 0) {
        return errno == ENOENT ? 1 : 0;
    }
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) return 0;
    int src_fd = openat(root_h, "src", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (src_fd < 0) return 0;
    return PkgPackDirFdPosix(out, sha, src_fd, "src");
#endif
}

int PkgCreateBundle(const char *base_dir, const char *entrypoint, const char *out_akspkg, char *out_sha256) {
    if (out_sha256) out_sha256[0] = '\0';
    if (!base_dir || !base_dir[0] || !out_akspkg || !out_akspkg[0]) return 0;

    PkgRootHandle root_h = PKG_INVALID_ROOT;
#ifdef _WIN32
    if (!PkgGetNtCreateFile()) return 0;
    root_h = CreateFileA(
        base_dir,
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (root_h == INVALID_HANDLE_VALUE) return 0;
    BY_HANDLE_FILE_INFORMATION rbfi;
    if (!GetFileInformationByHandle(root_h, &rbfi) ||
        (rbfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (rbfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(root_h);
        return 0;
    }
#else
    struct stat rst;
    if (lstat(base_dir, &rst) != 0 || S_ISLNK(rst.st_mode) || !S_ISDIR(rst.st_mode)) return 0;
    root_h = open(base_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root_h < 0) return 0;
#endif

    FILE *out = fopen(out_akspkg, "wb");
    if (!out) {
#ifdef _WIN32
        CloseHandle(root_h);
#else
        close(root_h);
#endif
        return 0;
    }

    PKGSHA256CTX sha;
    PkgSha256Init(&sha);
    const char *magic = "AKSPKG1\n";
    int ok = (fwrite(magic, 1, 8, out) == 8);
    if (ok) PkgSha256Update(&sha, (const uint8_t *)magic, 8);

    if (ok) ok = PkgPackWriteRelEntry(out, &sha, root_h, "aks.json");

    if (ok && entrypoint && entrypoint[0]) {
        char norm_entry[256];
        snprintf(norm_entry, sizeof(norm_entry), "%s", entrypoint);
        for (char *p = norm_entry; *p; p++) if (*p == '\\') *p = '/';
        if (!PkgIsSafeRelPath(norm_entry)) {
            ok = 0;
        } else if (strncmp(norm_entry, "src/", 4) != 0 && strcmp(norm_entry, "aks.json") != 0) {
            ok = PkgPackWriteRelEntry(out, &sha, root_h, norm_entry);
        }
    }

    if (ok) ok = PkgPackSrcDirRel(out, &sha, root_h);

    if (ok && PkgGetTestFaultKindForTest() == PKG_TEST_FAULT_BUNDLE_FAIL) {
        ok = 0;
    }

#ifdef _WIN32
    CloseHandle(root_h);
#else
    close(root_h);
#endif

    char hex[65];
    if (ok) {
        uint8_t digest[32];
        PkgSha256Final(&sha, digest);
        for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", digest[i]);
        hex[64] = '\0';
        ok = (fprintf(out, "SHA256 %s\n", hex) == 72) && (fflush(out) == 0) && !ferror(out);
    }
    if (fclose(out) != 0) ok = 0;

    if (!ok) {
        remove(out_akspkg);
        return 0;
    }
    if (out_sha256) strcpy(out_sha256, hex);
    return 1;
}

typedef struct {
    char *path;
    int had_backup;
    uint8_t *backup_data;
    size_t backup_len;
} PkgExtractFileRec;

typedef struct {
    PkgExtractFileRec *files;
    size_t file_count;
    size_t file_cap;
    char **dirs;
    size_t dir_count;
    size_t dir_cap;
} PkgExtractTrack;

static int PkgTrackPushDir(PkgExtractTrack *tr, const char *path) {
    if (!tr || !path || !path[0]) return 0;
    char *copy = strdup(path);
    if (!copy) return 0;
    if (tr->dir_count >= tr->dir_cap) {
        size_t ncap = tr->dir_cap ? (tr->dir_cap * 2) : 16;
        if (ncap < tr->dir_cap || ncap > ((size_t)-1) / sizeof(char *)) {
            free(copy);
            return 0;
        }
        char **na = (char **)realloc(tr->dirs, ncap * sizeof(char *));
        if (!na) {
            free(copy);
            return 0;
        }
        tr->dirs = na;
        tr->dir_cap = ncap;
    }
    tr->dirs[tr->dir_count++] = copy;
    return 1;
}

static int PkgTrackPushFile(PkgExtractTrack *tr, const char *path, int had_backup,
                            uint8_t *backup_data, size_t backup_len) {
    if (!tr || !path || !path[0]) return 0;
    char *copy = strdup(path);
    if (!copy) return 0;
    if (tr->file_count >= tr->file_cap) {
        size_t ncap = tr->file_cap ? (tr->file_cap * 2) : 16;
        if (ncap < tr->file_cap || ncap > ((size_t)-1) / sizeof(PkgExtractFileRec)) {
            free(copy);
            return 0;
        }
        PkgExtractFileRec *na = (PkgExtractFileRec *)realloc(
            tr->files, ncap * sizeof(PkgExtractFileRec));
        if (!na) {
            free(copy);
            return 0;
        }
        tr->files = na;
        tr->file_cap = ncap;
    }
    PkgExtractFileRec *rec = &tr->files[tr->file_count++];
    rec->path = copy;
    rec->had_backup = had_backup;
    rec->backup_data = backup_data;
    rec->backup_len = backup_len;
    return 1;
}

static void PkgRestoreBackedUpFile(const char *path, const uint8_t *data, size_t len) {
    if (!path) return;
#ifdef _WIN32
    HANDLE hf = CreateFileA(path, GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    BY_HANDLE_FILE_INFORMATION bfi;
    if (GetFileInformationByHandle(hf, &bfi) &&
        (bfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0) {
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        if (SetFilePointerEx(hf, zero, NULL, FILE_BEGIN) && SetEndOfFile(hf) && len > 0) {
            (void)PkgWinWriteAllHandle(hf, data, len);
        }
    }
    CloseHandle(hf);
#else
    int fd = open(path, O_WRONLY | O_TRUNC | O_NOFOLLOW);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && len > 0) {
        (void)PkgPosixWriteAllFd(fd, data, len);
    }
    close(fd);
#endif
}

static void PkgRollbackExtract(PkgExtractTrack *tr) {
    if (!tr) return;
    for (size_t i = tr->file_count; i > 0; i--) {
        PkgExtractFileRec *rec = &tr->files[i - 1];
        if (rec->path) {
            if (rec->had_backup) {
                PkgRestoreBackedUpFile(rec->path, rec->backup_data, rec->backup_len);
            } else {
                remove(rec->path);
            }
            free(rec->path);
        }
        free(rec->backup_data);
    }
    free(tr->files);
    for (size_t i = tr->dir_count; i > 0; i--) {
        if (tr->dirs[i - 1]) {
#ifdef _WIN32
            _rmdir(tr->dirs[i - 1]);
#else
            rmdir(tr->dirs[i - 1]);
#endif
            free(tr->dirs[i - 1]);
        }
    }
    free(tr->dirs);
    memset(tr, 0, sizeof(*tr));
}

static void PkgFreeTrack(PkgExtractTrack *tr) {
    if (!tr) return;
    for (size_t i = 0; i < tr->file_count; i++) {
        free(tr->files[i].path);
        free(tr->files[i].backup_data);
    }
    free(tr->files);
    for (size_t i = 0; i < tr->dir_count; i++) free(tr->dirs[i]);
    free(tr->dirs);
    memset(tr, 0, sizeof(*tr));
}

static int PkgEnsureSafeDestRoot(const char *dest_dir, char *clean_out, size_t clean_cap,
                                   PkgExtractTrack *tr, PkgRootHandle *out_root) {
    if (!dest_dir || !dest_dir[0] || !clean_out || clean_cap < 4 || !out_root) return 0;
    *out_root = PKG_INVALID_ROOT;
    snprintf(clean_out, clean_cap, "%s", dest_dir);
    size_t clen = strlen(clean_out);
    while (clen > 1 && (clean_out[clen - 1] == '/' || clean_out[clen - 1] == '\\')) {
#ifdef _WIN32
        if (clen == 3 && clean_out[1] == ':') break;
#endif
        clean_out[--clen] = '\0';
    }
#ifdef _WIN32
    if (!PkgGetNtCreateFile()) return 0;
    int created_root = 0;
    HANDLE rh = CreateFileA(
        clean_out,
        FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (rh == INVALID_HANDLE_VALUE) {
        if (CreateDirectoryA(clean_out, NULL)) {
            created_root = 1;
        } else if (GetLastError() == ERROR_PATH_NOT_FOUND) {
            if (!PkgMkDirp(clean_out)) return 0;
            created_root = 1;
        }
        rh = CreateFileA(
            clean_out,
            FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (rh == INVALID_HANDLE_VALUE) {
            if (created_root) _rmdir(clean_out);
            return 0;
        }
    }
    BY_HANDLE_FILE_INFORMATION bfi;
    if (!GetFileInformationByHandle(rh, &bfi) ||
        (bfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (bfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(rh);
        return 0;
    }
    if (created_root && !PkgTrackPushDir(tr, clean_out)) {
        CloseHandle(rh);
        _rmdir(clean_out);
        return 0;
    }
    *out_root = rh;
    return 1;
#else
    struct stat st;
    int created_root = 0;
    if (lstat(clean_out, &st) == 0) {
        if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) return 0;
    } else {
        if (!PkgMkDirp(clean_out)) return 0;
        if (lstat(clean_out, &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
            return 0;
        }
        created_root = 1;
    }
    int rfd = open(clean_out, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (rfd < 0) {
        if (created_root) rmdir(clean_out);
        return 0;
    }
    if (created_root && !PkgTrackPushDir(tr, clean_out)) {
        close(rfd);
        rmdir(clean_out);
        return 0;
    }
    *out_root = rfd;
    return 1;
#endif
}

static int PkgExtractWriteConfined(const char *dest_clean, PkgRootHandle root_h, const char *rel,
                                   const uint8_t *buf, size_t flen, PkgExtractTrack *tr) {
    char rel_copy[512];
    char *segs[64] = {0};
    int seg_count = PkgSplitRelSegs(rel, rel_copy, sizeof(rel_copy), segs);
    if (seg_count <= 0 || seg_count > 64) return 0;

    char cur_path[1024];
    snprintf(cur_path, sizeof(cur_path), "%s", dest_clean);

#ifdef _WIN32
    PfnNtCreateFile nt_create = PkgGetNtCreateFile();
    if (!nt_create || root_h == INVALID_HANDLE_VALUE) return 0;
    HANDLE cur_h = root_h;
    for (int s = 0; s < seg_count - 1; s++) {
        size_t clen = strlen(cur_path);
        if (clen + 1 + strlen(segs[s]) + 1 >= sizeof(cur_path)) {
            if (cur_h != root_h) CloseHandle(cur_h);
            return 0;
        }
        snprintf(cur_path + clen, sizeof(cur_path) - clen, "\\%s", segs[s]);
        HANDLE next_h = INVALID_HANDLE_VALUE;
        int created_dir = 0;
        int rc = PkgWinOpenRel(
            nt_create, cur_h, segs[s],
            FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_ATTRIBUTE_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            AKS_FILE_CREATE,
            AKS_FILE_DIRECTORY_FILE | AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
            &next_h);
        if (rc == 1) {
            created_dir = 1;
        } else if (rc == 0) {
            rc = PkgWinOpenRel(
                nt_create, cur_h, segs[s],
                FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                FILE_ATTRIBUTE_NORMAL,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                AKS_FILE_OPEN,
                AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
                &next_h);
        }
        if (rc != 1 || next_h == INVALID_HANDLE_VALUE) {
            if (cur_h != root_h) CloseHandle(cur_h);
            return 0;
        }
        BY_HANDLE_FILE_INFORMATION dbfi;
        if (!GetFileInformationByHandle(next_h, &dbfi) ||
            (dbfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (dbfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            CloseHandle(next_h);
            if (cur_h != root_h) CloseHandle(cur_h);
            return 0;
        }
        if (created_dir && !PkgTrackPushDir(tr, cur_path)) {
            CloseHandle(next_h);
            _rmdir(cur_path);
            if (cur_h != root_h) CloseHandle(cur_h);
            return 0;
        }
        if (cur_h != root_h) CloseHandle(cur_h);
        cur_h = next_h;
    }

    const char *leaf = segs[seg_count - 1];
    size_t flen_path = strlen(cur_path);
    if (flen_path + 1 + strlen(leaf) + 1 >= sizeof(cur_path)) {
        if (cur_h != root_h) CloseHandle(cur_h);
        return 0;
    }
    snprintf(cur_path + flen_path, sizeof(cur_path) - flen_path, "\\%s", leaf);

    HANDLE hf = INVALID_HANDLE_VALUE;
    int created_file = 0;
    int lrc = PkgWinOpenRel(
        nt_create, cur_h, leaf,
        GENERIC_WRITE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
        FILE_ATTRIBUTE_NORMAL, 0,
        AKS_FILE_CREATE,
        AKS_FILE_NON_DIRECTORY_FILE | AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
        &hf);
    if (lrc == 1) {
        created_file = 1;
    } else if (lrc == 0) {
        lrc = PkgWinOpenRel(
            nt_create, cur_h, leaf,
            GENERIC_READ | GENERIC_WRITE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_ATTRIBUTE_NORMAL, 0,
            AKS_FILE_OPEN,
            AKS_FILE_OPEN_REPARSE_POINT | AKS_FILE_SYNCHRONOUS_IO_NONALERT,
            &hf);
    }
    if (cur_h != root_h) CloseHandle(cur_h);
    if (lrc != 1 || hf == INVALID_HANDLE_VALUE) return 0;

    BY_HANDLE_FILE_INFORMATION bfi;
    if (!GetFileInformationByHandle(hf, &bfi) ||
        (bfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        CloseHandle(hf);
        return 0;
    }
    uint8_t *bak = NULL;
    size_t bak_len = 0;
    if (!created_file) {
        if (!PkgWinReadAllHandle(hf, &bak, &bak_len)) {
            CloseHandle(hf);
            return 0;
        }
    }
    if (!PkgTrackPushFile(tr, cur_path, !created_file, bak, bak_len)) {
        free(bak);
        CloseHandle(hf);
        if (created_file) remove(cur_path);
        return 0;
    }
    if (!created_file) {
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        if (!SetFilePointerEx(hf, zero, NULL, FILE_BEGIN) || !SetEndOfFile(hf)) {
            CloseHandle(hf);
            return 0;
        }
    }
    int write_ok = PkgWinWriteAllHandle(hf, buf, flen);
    if (!CloseHandle(hf)) return 0;
    return write_ok;
#else
    int cur_fd = dup(root_h);
    if (cur_fd < 0) return 0;
    for (int s = 0; s < seg_count - 1; s++) {
        size_t clen = strlen(cur_path);
        if (clen + 1 + strlen(segs[s]) + 1 >= sizeof(cur_path)) {
            close(cur_fd);
            return 0;
        }
        snprintf(cur_path + clen, sizeof(cur_path) - clen, "/%s", segs[s]);
        struct stat st;
        int created_dir = 0;
        if (fstatat(cur_fd, segs[s], &st, AT_SYMLINK_NOFOLLOW) == 0) {
            if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
                close(cur_fd);
                return 0;
            }
        } else {
            if (mkdirat(cur_fd, segs[s], 0755) != 0 && errno != EEXIST) {
                close(cur_fd);
                return 0;
            }
            created_dir = 1;
        }
        int next_fd = openat(cur_fd, segs[s], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (next_fd < 0) {
            if (created_dir) unlinkat(cur_fd, segs[s], AT_REMOVEDIR);
            close(cur_fd);
            return 0;
        }
        if (created_dir && !PkgTrackPushDir(tr, cur_path)) {
            close(next_fd);
            unlinkat(cur_fd, segs[s], AT_REMOVEDIR);
            close(cur_fd);
            return 0;
        }
        close(cur_fd);
        cur_fd = next_fd;
    }

    const char *leaf = segs[seg_count - 1];
    if (!leaf || !leaf[0]) {
        close(cur_fd);
        return 0;
    }
    size_t plen = strlen(cur_path);
    if (plen + 1 + strlen(leaf) + 1 >= sizeof(cur_path)) {
        close(cur_fd);
        return 0;
    }
    snprintf(cur_path + plen, sizeof(cur_path) - plen, "/%s", leaf);

    int created_file = 0;
    int out_fd = openat(cur_fd, leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (out_fd >= 0) {
        created_file = 1;
    } else if (errno == EEXIST) {
        out_fd = openat(cur_fd, leaf, O_RDWR | O_NOFOLLOW);
    }
    if (out_fd < 0) {
        close(cur_fd);
        return 0;
    }
    struct stat lst;
    if (fstat(out_fd, &lst) != 0 || !S_ISREG(lst.st_mode)) {
        close(out_fd);
        close(cur_fd);
        return 0;
    }
    uint8_t *bak = NULL;
    size_t bak_len = 0;
    if (!created_file) {
        if (!PkgPosixReadAllFd(out_fd, &bak, &bak_len)) {
            close(out_fd);
            close(cur_fd);
            return 0;
        }
    }
    if (!PkgTrackPushFile(tr, cur_path, !created_file, bak, bak_len)) {
        free(bak);
        close(out_fd);
        if (created_file) unlinkat(cur_fd, leaf, 0);
        close(cur_fd);
        return 0;
    }
    close(cur_fd);
    if (!created_file) {
        if (ftruncate(out_fd, 0) != 0 || lseek(out_fd, 0, SEEK_SET) < 0) {
            close(out_fd);
            return 0;
        }
    }
    int write_ok = PkgPosixWriteAllFd(out_fd, buf, flen);
    if (close(out_fd) != 0) return 0;
    return write_ok;
#endif
}

int PkgExtractBundle(const char *bundle_path, const char *dest_dir, char *out_sha256) {
    FILE *f = fopen(bundle_path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 80 || (uint64_t)sz > 256ULL * 1024ULL * 1024ULL) { fclose(f); return 0; }
    uint8_t *data = (uint8_t *)malloc((size_t)sz + 1);
    if (!data) { fclose(f); return 0; }
    size_t nr = fread(data, 1, (size_t)sz, f);
    fclose(f);
    data[nr] = '\0';
    if (nr < 80 || memcmp(data, "AKSPKG1\n", 8) != 0) {
        free(data);
        return 0;
    }
    size_t pos = 8;
    while (pos < nr) {
        if (pos + 7 <= nr && memcmp(data + pos, "SHA256 ", 7) == 0) break;
        if (pos + 5 > nr || memcmp(data + pos, "FILE ", 5) != 0) {
            free(data); return 0;
        }
        const char *nl1 = (const char *)memchr(data + pos + 5, '\n', nr - (pos + 5));
        if (!nl1) { free(data); return 0; }
        size_t next_pos = (size_t)(nl1 - (const char *)data) + 1;
        const char *nl2 = (const char *)memchr(data + next_pos, '\n', nr - next_pos);
        if (!nl2) { free(data); return 0; }
        size_t len_chars = (size_t)(nl2 - (const char *)(data + next_pos));
        if (len_chars == 0 || len_chars > 20) { free(data); return 0; }
        for (size_t li = 0; li < len_chars; li++) {
            unsigned char dc = data[next_pos + li];
            if (dc < '0' || dc > '9') { free(data); return 0; }
        }
        size_t flen = (size_t)strtoull((const char *)(data + next_pos), NULL, 10);
        size_t data_start = (size_t)(nl2 - (const char *)data) + 1;
        if (flen > 256ULL * 1024ULL * 1024ULL || flen > nr - data_start || data_start + flen + 1 > nr) { free(data); return 0; }
        pos = data_start + flen + 1;
    }
    if (pos + 7 + 64 > nr || memcmp(data + pos, "SHA256 ", 7) != 0) {
        free(data);
        return 0;
    }
    char expected_hex[65];
    memcpy(expected_hex, data + pos + 7, 64);
    expected_hex[64] = '\0';
    char actual_hex[65];
    PkgSha256Hex(data, pos, actual_hex);
    if (strcmp(expected_hex, actual_hex) != 0) {
        fprintf(stderr, "Security Alert: .akspkg SHA-256 verification failed! Expected %s, got %s\n",
                expected_hex, actual_hex);
        free(data);
        return 0;
    }
    if (out_sha256) strcpy(out_sha256, actual_hex);
    if (!dest_dir) {
        free(data);
        return 1;
    }

    PkgExtractTrack tr;
    memset(&tr, 0, sizeof(tr));
    char dest_clean[1024];
    PkgRootHandle root_h = PKG_INVALID_ROOT;
    if (!PkgEnsureSafeDestRoot(dest_dir, dest_clean, sizeof(dest_clean), &tr, &root_h)) {
        PkgRollbackExtract(&tr);
        free(data);
        return 0;
    }

    int extract_ok = 1;
    pos = 8;
    while (pos < nr) {
        if (pos + 7 <= nr && memcmp(data + pos, "SHA256 ", 7) == 0) break;
        const char *nl1 = (const char *)memchr(data + pos + 5, '\n', nr - (pos + 5));
        size_t rlen = (size_t)(nl1 - (const char *)(data + pos + 5));
        size_t next_pos = (size_t)(nl1 - (const char *)data) + 1;
        const char *nl2 = (const char *)memchr(data + next_pos, '\n', nr - next_pos);
        size_t flen = (size_t)strtoull((const char *)(data + next_pos), NULL, 10);
        size_t data_start = (size_t)(nl2 - (const char *)data) + 1;

        if (rlen == 0 || rlen >= 512) {
            extract_ok = 0;
            break;
        }
        char rel[512];
        memcpy(rel, data + pos + 5, rlen);
        rel[rlen] = '\0';
        if (!PkgIsSafeRelPath(rel) ||
            !PkgExtractWriteConfined(dest_clean, root_h, rel, data + data_start, flen, &tr)) {
            extract_ok = 0;
            break;
        }
        pos = data_start + flen + 1;
    }
#ifdef _WIN32
    if (root_h != INVALID_HANDLE_VALUE) CloseHandle(root_h);
#else
    if (root_h >= 0) close(root_h);
#endif
    free(data);
    if (!extract_ok) {
        PkgRollbackExtract(&tr);
        return 0;
    }
    PkgFreeTrack(&tr);
    return 1;
}
