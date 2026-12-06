/* vzcore.h - carregador de DLLs do Windows (PE x64) para Linux, sem Wine.
   Fornece ao motor as ~86 funcoes do Windows (kernel32 e CRT) que ele usa. So o processo do motor ("host") o utiliza. */
#include "vzcommon.h"
#include <fnmatch.h>
static unsigned long g_cnt[10]; static double g_fread_ms;
#define CNT(i) (g_cnt[i]++)

/* UTF-16 (wchar_t do Windows tem 16 bits) */
static size_t u16len(const uint16_t *s) { size_t n = 0; while (s[n]) n++; return n; }
static char *u16_to_utf8(const uint16_t *s) {
    size_t n = u16len(s);
    char *out = xmalloc(n * 3 + 1), *p = out;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i+1] >= 0xDC00 && s[i+1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i+1] - 0xDC00); i++;
        }
        if (c < 0x80) *p++ = c;
        else if (c < 0x800) { *p++ = 0xC0 | (c >> 6); *p++ = 0x80 | (c & 63); }
        else if (c < 0x10000) { *p++ = 0xE0 | (c >> 12); *p++ = 0x80 | ((c >> 6) & 63); *p++ = 0x80 | (c & 63); }
        else { *p++ = 0xF0 | (c >> 18); *p++ = 0x80 | ((c >> 12) & 63); *p++ = 0x80 | ((c >> 6) & 63); *p++ = 0x80 | (c & 63); }
    }
    *p = 0; return out;
}
/* converte utf8 -> utf16; retorna numero de unidades escritas (sem o NUL) */
static size_t utf8_to_u16(const char *s, size_t slen, uint16_t *out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < slen;) {
        uint32_t c = (uint8_t)s[i]; int extra = 0;
        if (c >= 0xF0) { c &= 7; extra = 3; } else if (c >= 0xE0) { c &= 15; extra = 2; }
        else if (c >= 0xC0) { c &= 31; extra = 1; }
        i++;
        while (extra-- > 0 && i < slen) c = (c << 6) | ((uint8_t)s[i++] & 63);
        if (c >= 0x10000) {
            c -= 0x10000;
            if (out && o + 1 < cap) { out[o] = 0xD800 + (c >> 10); out[o+1] = 0xDC00 + (c & 0x3FF); }
            o += 2;
        } else { if (out && o < cap) out[o] = c; o++; }
    }
    return o;
}

/* caminhos: troca '\' por '/' e resolve sem diferenciar maiusculas/minusculas */
static void fix_path(const char *in, char *out, size_t cap) {
    size_t i = 0;
    for (; in[i] && i + 1 < cap; i++) out[i] = (in[i] == '\\') ? '/' : in[i];
    out[i] = 0;
    if (access(out, F_OK) == 0) return;
    /* tenta casar cada componente ignorando caixa */
    char acc[4096]; size_t al = 0; acc[0] = 0;
    char tmp[4096]; strncpy(tmp, out, sizeof tmp - 1); tmp[sizeof tmp - 1] = 0;
    char *save = NULL; int absolute = tmp[0] == '/';
    if (absolute) { acc[0] = '/'; acc[1] = 0; al = 1; }
    for (char *tok = strtok_r(tmp, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        char cand[4096]; snprintf(cand, sizeof cand, "%s%s%s", acc, (al > 1 || (al == 1 && acc[0] != '/')) ? "/" : "", tok);
        if (al == 0) snprintf(cand, sizeof cand, "%s", tok);
        if (access(cand, F_OK) != 0) {
            DIR *d = opendir(al ? acc : ".");
            if (d) {
                struct dirent *e;
                while ((e = readdir(d))) if (strcasecmp(e->d_name, tok) == 0) {
                    snprintf(cand, sizeof cand, "%s%s%s", acc, (al > 1 || (al == 1 && acc[0] != '/')) ? "/" : "", e->d_name);
                    if (al == 0) snprintf(cand, sizeof cand, "%s", e->d_name);
                    break;
                }
                closedir(d);
            }
        }
        snprintf(acc, sizeof acc, "%s", cand); al = strlen(acc);
    }
    if (al && access(acc, F_OK) == 0) { strncpy(out, acc, cap - 1); out[cap-1] = 0; }
}

/* ------------------------------------------------------------------ */
/* formatador estilo MSVC (va_list do Windows x64 = ponteiro p/ slots) */
/* ------------------------------------------------------------------ */
static int ms_format(char *buf, size_t cap, const char *fmt, char *ap) {
    size_t n = 0;
#define PUT(c) do { if (buf && n + 1 < cap) buf[n] = (c); n++; } while (0)
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { PUT(*p); continue; }
        p++;
        if (*p == '%') { PUT('%'); continue; }
        char spec[64]; size_t sl = 0; spec[sl++] = '%';
        while (*p && strchr("-+ #0", *p)) spec[sl++] = *p++;
        int width = -1, prec = -1;
        if (*p == '*') { width = (int)*(int64_t *)ap; ap += 8; p++; sl += snprintf(spec + sl, 16, "%d", width); }
        else while (*p >= '0' && *p <= '9') spec[sl++] = *p++;
        if (*p == '.') {
            spec[sl++] = *p++;
            if (*p == '*') { prec = (int)*(int64_t *)ap; ap += 8; p++; sl += snprintf(spec + sl, 16, "%d", prec); }
            else while (*p >= '0' && *p <= '9') spec[sl++] = *p++;
        }
        int is64 = 0, wide = 0, half = 0;
        for (;;) {
            if (p[0] == 'I' && p[1] == '6' && p[2] == '4') { is64 = 1; p += 3; }
            else if (p[0] == 'I' && p[1] == '3' && p[2] == '2') { p += 3; }
            else if (p[0] == 'l' && p[1] == 'l') { is64 = 1; p += 2; }
            else if (*p == 'l') { wide = 1; p++; }
            else if (*p == 'w') { wide = 1; p++; }
            else if (*p == 'h') { half = 1; p++; }
            else if (*p == 'z' || *p == 'j' || *p == 't' || *p == 'I') { is64 = 1; p++; }
            else if (*p == 'L') { p++; }
            else break;
        }
        char c = *p; if (!c) break;
        char piece[1024]; int w = 0;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'o') {
            uint64_t v = *(uint64_t *)ap; ap += 8;
            spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = c; spec[sl] = 0;
            if (!is64) {
                if (c == 'd' || c == 'i') { int64_t sv = half ? (int16_t)v : (int32_t)v; w = snprintf(piece, sizeof piece, spec, (long long)sv); }
                else { uint64_t uv = half ? (uint16_t)v : (uint32_t)v; w = snprintf(piece, sizeof piece, spec, (unsigned long long)uv); }
            } else w = snprintf(piece, sizeof piece, spec, (unsigned long long)v);
        } else if (c == 'c') {
            int v = (int)*(int64_t *)ap; ap += 8; PUT((char)v); continue;
        } else if (c == 's' || c == 'S') {
            void *sp = *(void **)ap; ap += 8;
            int iswide = (c == 'S') ? !wide : wide;
            char *tmp = NULL; const char *str;
            if (!sp) str = "(null)";
            else if (iswide) { tmp = u16_to_utf8((const uint16_t *)sp); str = tmp; }
            else str = (const char *)sp;
            spec[sl++] = 's'; spec[sl] = 0;
            w = snprintf(piece, sizeof piece, spec, str);
            free(tmp);
        } else if (c == 'p') {
            void *v = *(void **)ap; ap += 8;
            w = snprintf(piece, sizeof piece, "%p", v);
        } else if (strchr("feEgGaA", c)) {
            double v; memcpy(&v, ap, 8); ap += 8;
            spec[sl++] = c; spec[sl] = 0; w = snprintf(piece, sizeof piece, spec, v);
        } else { PUT('%'); PUT(c); continue; }
        if (w > (int)sizeof piece - 1) w = sizeof piece - 1;
        for (int k = 0; k < w; k++) PUT(piece[k]);
    }
    if (buf && cap) buf[n < cap ? n : cap - 1] = 0;
    return (int)n;
#undef PUT
}

/* ------------------------------------------------------------------ */
/* "kernel32" e CRT do Windows, implementados em cima do Linux         */
/* ------------------------------------------------------------------ */
static int64_t g_last_error = 0;

/* ---- kernel32 ---- */
static uint32_t MS k_GetCurrentThreadId(void) { CNT(7); return (uint32_t)syscall(SYS_gettid); }
static uint32_t MS k_GetCurrentProcessId(void) { return (uint32_t)getpid(); }
static void *MS k_DecodePointer(void *p) { return p; }
static void *MS k_EncodePointer(void *p) { return p; }
static int MS k_IsProcessorFeaturePresent(uint32_t f) { return f == 3 || f == 6 || f == 10 || f == 13 || f == 2; }
static int MS k_IsDebuggerPresent(void) { return 0; }
static void MS k_GetSystemTimeAsFileTime(uint64_t *ft) { CNT(1);
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    *ft = (uint64_t)ts.tv_sec * 10000000ULL + ts.tv_nsec / 100 + 116444736000000000ULL;
}
static int MS k_GetThreadTimes(void *h, uint64_t *c, uint64_t *e, uint64_t *k, uint64_t *u) { CNT(2);
    (void)h; struct timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    if (c) *c = 0; if (e) *e = 0; if (k) *k = 0;
    if (u) *u = (uint64_t)ts.tv_sec * 10000000ULL + ts.tv_nsec / 100;
    return 1;
}
static void *MS k_GetCurrentThread(void) { return (void *)(intptr_t)-2; }
static int MS k_QueryPerformanceFrequency(int64_t *f) { *f = 1000000000LL; return 1; }
static int MS k_QueryPerformanceCounter(int64_t *c) { CNT(0);
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); *c = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec; return 1;
}
static int MS k_DisableThreadLibraryCalls(void *h) { (void)h; return 1; }
static uint32_t MS k_GetLastError(void) { return (uint32_t)g_last_error; }
static void MS k_Sleep(uint32_t ms) { CNT(3); TRACE("[Sleep %u ms]\n", ms); usleep(ms * 1000u); }

static int MS k_CreateDirectoryW(const uint16_t *path, void *sa) {
    (void)sa; char *u = u16_to_utf8(path), fixed[4096]; fix_path(u, fixed, sizeof fixed);
    int r = mkdir(fixed, 0755); free(u); return r == 0;
}
static int MS k_DeleteFileW(const uint16_t *path) {
    char *u = u16_to_utf8(path), fixed[4096]; fix_path(u, fixed, sizeof fixed);
    int r = unlink(fixed); free(u); return r == 0;
}
/* secoes criticas: CRITICAL_SECTION (40 bytes) guarda um pthread_mutex_t recursivo */
static void MS k_InitializeCriticalSection(void *cs) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init((pthread_mutex_t *)cs, &a);
}
static void MS k_DeleteCriticalSection(void *cs) { pthread_mutex_destroy((pthread_mutex_t *)cs); }
static void MS k_EnterCriticalSection(void *cs) { pthread_mutex_lock((pthread_mutex_t *)cs); }
static void MS k_LeaveCriticalSection(void *cs) { pthread_mutex_unlock((pthread_mutex_t *)cs); }

typedef struct { DIR *d; char dir[4096]; char pat[256]; } FindCtx;
static int find_fill(FindCtx *f, uint8_t *data) {
    struct dirent *e;
    while ((e = readdir(f->d))) {
        if (fnmatch(f->pat, e->d_name, FNM_CASEFOLD) != 0) continue;
        char full[4400]; snprintf(full, sizeof full, "%s/%s", f->dir, e->d_name);
        struct stat st; if (stat(full, &st) != 0) continue;
        memset(data, 0, 592);
        *(uint32_t *)(data + 0) = S_ISDIR(st.st_mode) ? 0x10 : 0x80;
        *(uint32_t *)(data + 28) = (uint32_t)((uint64_t)st.st_size >> 32);
        *(uint32_t *)(data + 32) = (uint32_t)st.st_size;
        utf8_to_u16(e->d_name, strlen(e->d_name), (uint16_t *)(data + 44), 259);
        return 1;
    }
    return 0;
}
static void *MS k_FindFirstFileW(const uint16_t *pattern, uint8_t *data) {
    char *u = u16_to_utf8(pattern), fixed[4096];
    for (char *q = u; *q; q++) if (*q == '\\') *q = '/';
    char *slash = strrchr(u, '/');
    char dirpart[4096], pat[256];
    if (slash) { *slash = 0; snprintf(dirpart, sizeof dirpart, "%s", u[0] ? u : "/"); snprintf(pat, sizeof pat, "%s", slash + 1); }
    else { snprintf(dirpart, sizeof dirpart, "."); snprintf(pat, sizeof pat, "%s", u); }
    if (strcmp(pat, "*.*") == 0) strcpy(pat, "*");
    fix_path(dirpart, fixed, sizeof fixed); free(u);
    DIR *d = opendir(fixed);
    if (!d) { g_last_error = 3; return (void *)(intptr_t)-1; }
    FindCtx *f = xcalloc(1, sizeof *f); f->d = d; snprintf(f->dir, sizeof f->dir, "%s", fixed); snprintf(f->pat, sizeof f->pat, "%s", pat);
    if (!find_fill(f, data)) { closedir(d); free(f); g_last_error = 2; return (void *)(intptr_t)-1; }
    return f;
}
static int MS k_FindNextFileW(void *h, uint8_t *data) { return find_fill((FindCtx *)h, data); }
static int MS k_FindClose(void *h) { FindCtx *f = h; closedir(f->d); free(f); return 1; }

static int MS k_MultiByteToWideChar(uint32_t cp, uint32_t fl, const char *s, int sl, uint16_t *out, int oc) {
    (void)cp; (void)fl;
    size_t len = sl < 0 ? strlen(s) + 1 : (size_t)sl;
    size_t n = utf8_to_u16(s, len, out, oc > 0 ? (size_t)oc : 0);
    return (int)n;
}
static int MS k_WideCharToMultiByte(uint32_t cp, uint32_t fl, const uint16_t *s, int sl, char *out, int oc, const char *def, int *used) {
    (void)cp; (void)fl; (void)def; if (used) *used = 0;
    size_t len = sl < 0 ? u16len(s) + 1 : (size_t)sl;
    uint16_t *tmp = xmalloc((len + 1) * 2); memcpy(tmp, s, len * 2); tmp[len] = 0;
    char *u = u16_to_utf8(tmp); free(tmp);
    size_t need = strlen(u) + ((sl < 0) ? 1 : 0);
    if (oc > 0) { if ((size_t)oc < need) { free(u); g_last_error = 122; return 0; } memcpy(out, u, need); }
    free(u); return (int)need;
}
static void *MS k_TlsGetValue(uint32_t i) { (void)i; return NULL; }
static int MS k_VirtualProtect(void *addr, size_t size, uint32_t np, uint32_t *old) {
    int prot = 0;
    switch (np & 0xFF) { case 0x02: prot = PROT_READ; break; case 0x04: case 0x08: prot = PROT_READ | PROT_WRITE; break;
        case 0x10: prot = PROT_EXEC; break; case 0x20: prot = PROT_READ | PROT_EXEC; break; case 0x40: case 0x80: prot = PROT_READ | PROT_WRITE | PROT_EXEC; break; }
    uintptr_t a = (uintptr_t)addr & ~4095UL, e = ((uintptr_t)addr + size + 4095) & ~4095UL;
    if (old) *old = 0x04;
    return mprotect((void *)a, e - a, prot) == 0;
}
static size_t MS k_VirtualQuery(void *addr, uint8_t *mbi, size_t len);

/* ---- CRT ---- */
static void *MS c_malloc(size_t n) { CNT(5); return malloc(n); }
static void *MS c_calloc(size_t a, size_t b) { return calloc(a, b); }
static void *MS c_realloc(void *p, size_t n) { return realloc(p, n); }
static void MS c_free(void *p) { free(p); }
static void *MS c_memcpy(void *d, const void *s, size_t n) { CNT(6); return memcpy(d, s, n); }
static void *MS c_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
static void *MS c_memset(void *d, int c, size_t n) { return memset(d, c, n); }
static size_t MS c_strlen(const char *s) { return strlen(s); }
static int MS c_strcmp(const char *a, const char *b) { return strcmp(a, b); }
static int MS c_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
static char *MS c_strchr(const char *s, int c) { return (char *)strchr(s, c); }
static char *MS c_getenv(const char *n) { return getenv(n); }
static size_t MS c_wcslen(const uint16_t *s) { return u16len(s); }
static uint16_t *MS c_wcscpy(uint16_t *d, const uint16_t *s) { size_t n = u16len(s); memcpy(d, s, (n + 1) * 2); return d; }
static uint16_t *MS c_wcscat(uint16_t *d, const uint16_t *s) { size_t n = u16len(d), m = u16len(s); memcpy(d + n, s, (m + 1) * 2); return d; }
static int MS c_wcscmp(const uint16_t *a, const uint16_t *b) { while (*a && *a == *b) { a++; b++; } return (int)*a - (int)*b; }
static uint16_t lw(uint16_t c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int MS c_wcsicmp(const uint16_t *a, const uint16_t *b) { while (*a && lw(*a) == lw(*b)) { a++; b++; } return (int)lw(*a) - (int)lw(*b); }

static FILE *MS c_fopen(const char *p, const char *m) { char f[4096]; fix_path(p, f, sizeof f); return fopen(f, m); }
static FILE *MS c_wfopen(const uint16_t *p, const uint16_t *m) {
    char *u = u16_to_utf8(p), *mm = u16_to_utf8(m), f[4096]; fix_path(u, f, sizeof f);
    FILE *r = fopen(f, mm); TRACE("[wfopen] %s -> %p\n", f, (void *)r); free(u); free(mm); return r;
}
static int MS c_fclose(FILE *f) { return fclose(f); }
static size_t MS c_fread(void *b, size_t s, size_t n, FILE *f) {
    CNT(4); double t = now_ms(); size_t r = fread(b, s, n, f); double d = now_ms() - t; g_fread_ms += d;
    if (d > 25.0) LOG("fread lento: %.1f ms (%zu bytes)", d, s * n);
    return r;
}
static size_t MS c_fwrite(const void *b, size_t s, size_t n, FILE *f) { return fwrite(b, s, n, f); }
static int MS c_fseek(FILE *f, int32_t off, int org) { return fseek(f, off, org); }
static int32_t MS c_ftell(FILE *f) { return (int32_t)ftell(f); }
static int MS c_fflush(FILE *f) { return fflush(f); }
static int MS c_ferror(FILE *f) { return ferror(f); }
static int MS c_setvbuf(FILE *f, char *b, int m, size_t s) { return setvbuf(f, b, m, s); }
static FILE *MS c_iob_func(uint32_t i) { return i == 0 ? stdin : i == 1 ? stdout : stderr; }
static int MS c_stdio_common_vfprintf(uint64_t opt, FILE *f, const char *fmt, void *loc, char *ap) {
    (void)opt; (void)loc; char buf[4096]; int n = ms_format(buf, sizeof buf, fmt, ap); if (g_trace) fputs(buf, f); return n;
}
static int MS c_sprintf(char *b, const char *fmt, ...) {
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = ms_format(b, (size_t)1 << 30, fmt, (char *)ap); __builtin_ms_va_end(ap); return n;
}
static int MS c_snprintf(char *b, size_t cap, const char *fmt, ...) {
    __builtin_ms_va_list ap; __builtin_ms_va_start(ap, fmt);
    int n = ms_format(b, cap, fmt, (char *)ap); __builtin_ms_va_end(ap); return (n >= (int)cap) ? -1 : n;
}
static int MS c_vsnprintf(char *b, size_t cap, const char *fmt, char *ap) {
    int n = ms_format(b, cap, fmt, ap); return (n >= (int)cap) ? -1 : n;
}
static void MS c_initterm(void (MS **s)(void), void (MS **e)(void)) { for (; s < e; s++) if (*s) (*s)(); }
static int MS c_initterm_e(int (MS **s)(void), int (MS **e)(void)) { for (; s < e; s++) if (*s) { int r = (*s)(); if (r) return r; } return 0; }
static int MS c_initialize_onexit_table(void *t) { (void)t; return 0; }
static int MS c_register_onexit_function(void *t, void *f) { (void)t; (void)f; return 0; }
static int MS c_execute_onexit_table(void *t) { (void)t; return 0; }
static void MS c_exit(int c) { _exit(c); }
static void MS c_abort(void) { fprintf(stderr, "[vzload] abort() chamado pela DLL\n"); abort(); }
static void *MS c_dllonexit(void *f, void *a, void *b) { (void)a; (void)b; return f; }
static void *MS c_onexit(void *f) { return f; }
static void MS c_lock(int n) { (void)n; }
static void MS c_unlock(int n) { (void)n; }
static void MS c_noop(void) { }
static int MS c_zero(void) { return 0; }
static int MS c_one(void) { return 1; }
static void MS c_amsg_exit(int n) { fprintf(stderr, "[vzload] _amsg_exit(%d)\n", n); abort(); }
static void MS c_fatal(void) { fprintf(stderr, "[vzload] erro fatal do CRT\n"); abort(); }

typedef struct { const char *name; void *fn; } Sym;
static Sym g_syms[] = {
    {"GetCurrentThreadId", k_GetCurrentThreadId}, {"GetCurrentProcessId", k_GetCurrentProcessId},
    {"DecodePointer", k_DecodePointer}, {"EncodePointer", k_EncodePointer},
    {"IsProcessorFeaturePresent", k_IsProcessorFeaturePresent}, {"IsDebuggerPresent", k_IsDebuggerPresent},
    {"GetSystemTimeAsFileTime", k_GetSystemTimeAsFileTime}, {"GetThreadTimes", k_GetThreadTimes},
    {"GetCurrentThread", k_GetCurrentThread}, {"QueryPerformanceFrequency", k_QueryPerformanceFrequency},
    {"QueryPerformanceCounter", k_QueryPerformanceCounter}, {"DisableThreadLibraryCalls", k_DisableThreadLibraryCalls},
    {"GetLastError", k_GetLastError}, {"Sleep", k_Sleep}, {"CreateDirectoryW", k_CreateDirectoryW}, {"DeleteFileW", k_DeleteFileW},
    {"InitializeCriticalSection", k_InitializeCriticalSection}, {"DeleteCriticalSection", k_DeleteCriticalSection},
    {"EnterCriticalSection", k_EnterCriticalSection}, {"LeaveCriticalSection", k_LeaveCriticalSection},
    {"FindFirstFileW", k_FindFirstFileW}, {"FindNextFileW", k_FindNextFileW}, {"FindClose", k_FindClose},
    {"MultiByteToWideChar", k_MultiByteToWideChar}, {"WideCharToMultiByte", k_WideCharToMultiByte},
    {"TlsGetValue", k_TlsGetValue}, {"VirtualProtect", k_VirtualProtect}, {"VirtualQuery", k_VirtualQuery},
    {"malloc", c_malloc}, {"_malloc_crt", c_malloc}, {"calloc", c_calloc}, {"_calloc_crt", c_calloc}, {"realloc", c_realloc}, {"free", c_free},
    {"memcpy", c_memcpy}, {"memmove", c_memmove}, {"memset", c_memset}, {"strlen", c_strlen}, {"strcmp", c_strcmp},
    {"strncmp", c_strncmp}, {"strchr", c_strchr}, {"getenv", c_getenv},
    {"wcslen", c_wcslen}, {"wcscpy", c_wcscpy}, {"wcscat", c_wcscat}, {"wcscmp", c_wcscmp}, {"_wcsicmp", c_wcsicmp},
    {"fopen", c_fopen}, {"_wfopen", c_wfopen}, {"fclose", c_fclose}, {"fread", c_fread}, {"fwrite", c_fwrite},
    {"fseek", c_fseek}, {"ftell", c_ftell}, {"fflush", c_fflush}, {"ferror", c_ferror}, {"setvbuf", c_setvbuf},
    {"__acrt_iob_func", c_iob_func}, {"__stdio_common_vfprintf", c_stdio_common_vfprintf},
    {"sprintf", c_sprintf}, {"_snprintf", c_snprintf}, {"_vsnprintf", c_vsnprintf},
    {"_initterm", c_initterm}, {"_initterm_e", c_initterm_e},
    {"_initialize_onexit_table", c_initialize_onexit_table}, {"_register_onexit_function", c_register_onexit_function},
    {"_execute_onexit_table", c_execute_onexit_table}, {"_exit", c_exit}, {"abort", c_abort},
    {"__dllonexit", c_dllonexit}, {"_onexit", c_onexit}, {"_lock", c_lock}, {"_unlock", c_unlock},
    {"__clean_type_info_names_internal", c_noop}, {"__crtCapturePreviousContext", c_noop}, {"__crtCaptureCurrentContext", c_noop},
    {"__crt_debugger_hook", c_noop}, {"__CppXcptFilter", c_zero}, {"__C_specific_handler", c_one},
    {"_amsg_exit", c_amsg_exit}, {"__crtTerminateProcess", c_fatal}, {"__crtUnhandledException", c_fatal},
    {NULL, NULL}
};

/* ------------------------------------------------------------------ */
/* carregador PE                                                       */
/* ------------------------------------------------------------------ */
#pragma pack(push, 1)
typedef struct { uint32_t rva, size; } DataDir;
#pragma pack(pop)

typedef struct Image {
    char name[64]; uint8_t *base; size_t size; uint32_t entry;
    uint32_t exp_rva, exp_size;
} Image;
static Image g_imgs[8]; static int g_nimgs = 0;
static void **g_tls_array; static int g_ntls = 0;

static void MS report_unresolved(const char *name) {
    LOG("funcao do Windows NAO implementada chamada pela DLL: %s", name); fprintf(stderr, "[vzload] funcao NAO implementada: %s\n", name); abort();
}
static uint8_t *g_thunk_page; static size_t g_thunk_off;
static void *make_thunk(const char *name) {
    if (!g_thunk_page) g_thunk_page = mmap(NULL, 4096 * 4, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t *t = g_thunk_page + g_thunk_off; g_thunk_off += 32;
    uint64_t a = (uint64_t)(uintptr_t)strdup(name), f = (uint64_t)(uintptr_t)report_unresolved;
    t[0] = 0x48; t[1] = 0xB9; memcpy(t + 2, &a, 8);        /* mov rcx, name */
    t[10] = 0x48; t[11] = 0xB8; memcpy(t + 12, &f, 8);     /* mov rax, fn   */
    t[20] = 0xFF; t[21] = 0xE0;                            /* jmp rax       */
    return t;
}
static void *lookup_sym(const char *name) {
    for (Sym *s = g_syms; s->name; s++) if (strcmp(s->name, name) == 0) return s->fn;
    return NULL;
}

static Image *load_pe(const char *path, const char *shortname) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); long fsz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *raw = xmalloc(fsz); if (fread(raw, 1, fsz, f) != (size_t)fsz) exit(1); fclose(f);
    uint32_t nt = *(uint32_t *)(raw + 0x3C);
    if (memcmp(raw + nt, "PE\0\0", 4)) { fprintf(stderr, "%s: nao e PE\n", path); exit(1); }
    uint8_t *fh = raw + nt + 4; uint16_t machine = *(uint16_t *)fh, nsec = *(uint16_t *)(fh + 2), optsz = *(uint16_t *)(fh + 16);
    if (machine != 0x8664) { fprintf(stderr, "%s: nao e x64\n", path); exit(1); }
    uint8_t *opt = fh + 20;
    uint32_t entry = *(uint32_t *)(opt + 16); uint64_t imgbase = *(uint64_t *)(opt + 24);
    uint32_t imgsize = *(uint32_t *)(opt + 56), hdrsize = *(uint32_t *)(opt + 60);
    DataDir *dd = (DataDir *)(opt + 112);
    uint8_t *sec = opt + optsz;

    uint8_t *base = mmap((void *)(uintptr_t)imgbase, imgsize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base == MAP_FAILED || base != (uint8_t *)(uintptr_t)imgbase) {
        if (base != MAP_FAILED) munmap(base, imgsize);
        base = mmap(NULL, imgsize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED) { perror("mmap"); exit(1); }
    }
    memcpy(base, raw, hdrsize);
    for (int i = 0; i < nsec; i++) {
        uint8_t *s = sec + i * 40;
        uint32_t vsz = *(uint32_t *)(s + 8), va = *(uint32_t *)(s + 12), rsz = *(uint32_t *)(s + 16), roff = *(uint32_t *)(s + 20);
        (void)vsz; if (rsz) memcpy(base + va, raw + roff, rsz);
    }
    int64_t delta = (int64_t)((uintptr_t)base - imgbase);
    /* relocacoes */
    if (delta && dd[5].rva) {
        uint8_t *p = base + dd[5].rva, *end = p + dd[5].size;
        while (p < end) {
            uint32_t page = *(uint32_t *)p, bsz = *(uint32_t *)(p + 4);
            if (bsz < 8) break;
            for (uint32_t k = 0; k < (bsz - 8) / 2; k++) {
                uint16_t e = *(uint16_t *)(p + 8 + k * 2); int type = e >> 12, off = e & 0xFFF;
                if (type == 10) *(uint64_t *)(base + page + off) += delta;
                else if (type != 0) { fprintf(stderr, "reloc tipo %d nao suportado\n", type); exit(1); }
            }
            p += bsz;
        }
    }
    /* imports */
    if (dd[1].rva) {
        for (uint32_t *d = (uint32_t *)(base + dd[1].rva); d[3]; d += 5) {
            const char *dll = (const char *)(base + d[3]);
            uint64_t *oft = (uint64_t *)(base + (d[0] ? d[0] : d[4])), *ft = (uint64_t *)(base + d[4]);
            for (; *oft; oft++, ft++) {
                if (*oft >> 63) { *ft = (uint64_t)(uintptr_t)make_thunk("<ordinal>"); continue; }
                const char *fn = (const char *)(base + (*oft & 0x7FFFFFFF) + 2);
                void *impl = lookup_sym(fn);
                if (!impl) { fprintf(stderr, "[vzload] aviso: import sem implementacao %s!%s\n", dll, fn); impl = make_thunk(fn); }
                *ft = (uint64_t)(uintptr_t)impl;
            }
        }
    }
    Image *im = &g_imgs[g_nimgs++];
    snprintf(im->name, sizeof im->name, "%s", shortname); im->base = base; im->size = imgsize; im->entry = entry;
    im->exp_rva = dd[0].rva; im->exp_size = dd[0].size;
    /* TLS estatico */
    uint8_t *tls_cb = NULL;
    if (dd[9].rva) {
        uint64_t *t = (uint64_t *)(base + dd[9].rva);
        uint64_t start = t[0], end = t[1], idxaddr = t[2], cbs = t[3]; uint32_t zero = *(uint32_t *)(t + 4);
        size_t sz = (end - start) + zero; uint8_t *blk = xcalloc(1, sz ? sz : 8);
        memcpy(blk, (void *)(uintptr_t)start, end - start);
        int idx = g_ntls++; *(uint32_t *)(uintptr_t)idxaddr = idx; g_tls_array[idx] = blk;
        tls_cb = (uint8_t *)(uintptr_t)cbs; TRACE("[tls] %s idx=%d size=%zu\n", shortname, idx, sz);
    }
    /* protecoes por secao */
    mprotect(base, hdrsize, PROT_READ);
    for (int i = 0; i < nsec; i++) {
        uint8_t *s = sec + i * 40; uint32_t vsz = *(uint32_t *)(s + 8), va = *(uint32_t *)(s + 12), ch = *(uint32_t *)(s + 36);
        uint32_t len = (vsz + 4095) & ~4095u; if (!len) continue;
        int prot = 0; if (ch & 0x40000000) prot |= PROT_READ; if (ch & 0x80000000) prot |= PROT_WRITE; if (ch & 0x20000000) prot |= PROT_EXEC | PROT_READ;
        mprotect(base + va, len, prot);
    }
    free(raw);
    typedef int (MS *tls_cb_t)(void *, uint32_t, void *);
    if (tls_cb) for (uint64_t *c = (uint64_t *)tls_cb; *c; c++) ((tls_cb_t)(uintptr_t)*c)(base, 1, NULL);
    typedef int (MS *dllmain_t)(void *, uint32_t, void *);
    if (entry) { int ok = ((dllmain_t)(base + entry))(base, 1, NULL); TRACE("[load] %s DllMain -> %d\n", shortname, ok); if (!ok) { fprintf(stderr, "DllMain de %s falhou\n", shortname); exit(1); } }
    return im;
}
static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static void *get_export(Image *im, const char *name) {
    const uint8_t *e = im->base + im->exp_rva;
    uint32_t nnames = rd32(e + 24);
    const uint8_t *fn = im->base + rd32(e + 28), *names = im->base + rd32(e + 32), *ords = im->base + rd32(e + 36);
    for (uint32_t i = 0; i < nnames; i++)
        if (strcmp((const char *)(im->base + rd32(names + 4 * i)), name) == 0) return im->base + rd32(fn + 4 * (uint32_t)rd16(ords + 2 * i));
    fprintf(stderr, "export %s nao encontrado em %s\n", name, im->name); exit(1);
}
static size_t MS k_VirtualQuery(void *addr, uint8_t *mbi, size_t len) {
    (void)len; memset(mbi, 0, 48);
    for (int i = 0; i < g_nimgs; i++) if ((uint8_t *)addr >= g_imgs[i].base && (uint8_t *)addr < g_imgs[i].base + g_imgs[i].size) {
        uintptr_t pg = (uintptr_t)addr & ~4095UL;
        *(void **)(mbi + 0) = (void *)pg; *(void **)(mbi + 8) = g_imgs[i].base; *(uint32_t *)(mbi + 16) = 0x80;
        *(uint64_t *)(mbi + 24) = 4096; *(uint32_t *)(mbi + 32) = 0x1000; *(uint32_t *)(mbi + 36) = 0x20; *(uint32_t *)(mbi + 40) = 0x1000000;
        return 48;
    }
    *(void **)mbi = (void *)((uintptr_t)addr & ~4095UL); *(uint64_t *)(mbi + 24) = 4096; *(uint32_t *)(mbi + 32) = 0x1000; *(uint32_t *)(mbi + 36) = 4; *(uint32_t *)(mbi + 40) = 0x20000;
    return 48;
}

/* TEB/PEB falsos: codigo Windows x64 le o GS */
static void setup_teb(void) {
    uint8_t *teb = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint8_t *peb = teb + 4096;
    g_tls_array = calloc(64, sizeof(void *));
    *(void **)(teb + 0x30) = teb;               /* NtTib.Self */
    *(void **)(teb + 0x58) = g_tls_array;       /* ThreadLocalStoragePointer */
    *(void **)(teb + 0x60) = peb;               /* PEB */
    pthread_attr_t at; void *sp; size_t ss;
    pthread_getattr_np(pthread_self(), &at); pthread_attr_getstack(&at, &sp, &ss);
    *(void **)(teb + 0x08) = (uint8_t *)sp + ss; *(void **)(teb + 0x10) = sp;
    if (syscall(SYS_arch_prctl, ARCH_SET_GS, teb) != 0) { perror("arch_prctl(SET_GS)"); exit(1); }
}
