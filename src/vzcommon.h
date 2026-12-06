/* vzcommon.h - base comum ao processo do modulo ("front") e ao processo do motor ("host"):
   includes, relogio, log com "gravador de voo" (flight recorder), configuracao e alocacao. */
#ifndef VZCOMMON_H
#define VZCOMMON_H
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <fnmatch.h>
#include <dirent.h>
#include <strings.h>
#include <pthread.h>
#include <sched.h>
#include <ctype.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <spawn.h>
#include <malloc.h>
#include <ucontext.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <asm/prctl.h>

#define MS __attribute__((ms_abi))
#define VZ_VERSION "1.0"
#define RATE_HZ 22050

extern char **environ;

static double now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
static int g_trace = 0;
#define TRACE(...) do { if (g_trace) fprintf(stderr, __VA_ARGS__); } while (0)

/* ---- alocacao: falha de memoria nao pode ser ignorada em silencio ------------------------------ */
static void vz_oom(const char *what) {
    static const char m[] = "[vocalizer] memoria esgotada\n";
    ssize_t r = write(2, m, sizeof m - 1); (void)r; (void)what; _exit(70);
}
static void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) vz_oom("malloc"); return p; }
static void *xcalloc(size_t a, size_t b) { void *p = calloc(a ? a : 1, b ? b : 1); if (!p) vz_oom("calloc"); return p; }
static void *xrealloc(void *q, size_t n) { void *p = realloc(q, n ? n : 1); if (!p) vz_oom("realloc"); return p; }
static char *xstrdup(const char *s) { char *p = strdup(s); if (!p) vz_oom("strdup"); return p; }

/* ---- log + gravador de voo ---------------------------------------------------------------------
   Toda linha de LOG vai para um anel em memoria (os ultimos FR_N eventos), mesmo com o log em arquivo
   desligado. Em caso de falha o anel e despejado no relatorio de queda. */
static FILE *g_log; static double g_t_start; static const char *g_role = "front";
#define FR_N 256
#define FR_LEN 200
static char g_fr[FR_N][FR_LEN]; static atomic_uint g_fr_head;
static void LOG(const char *fmt, ...) {
    char big[1024]; va_list ap; va_start(ap, fmt);
    struct timespec rt; clock_gettime(CLOCK_REALTIME, &rt);
    int n = snprintf(big, sizeof big, "[%9.1f | %lld.%03ld] [%s %d] ", now_ms() - g_t_start, (long long)rt.tv_sec, rt.tv_nsec / 1000000, g_role, (int)getpid());
    if (n > 0 && n < (int)sizeof big) vsnprintf(big + n, sizeof big - (size_t)n, fmt, ap);
    va_end(ap);
    unsigned h = atomic_fetch_add(&g_fr_head, 1) % FR_N;
    memcpy(g_fr[h], big, FR_LEN - 1); g_fr[h][FR_LEN - 1] = 0;
    if (g_log) { fputs(big, g_log); fputc('\n', g_log); fflush(g_log); }
}
/* despeja o gravador de voo num descritor; so usa write() (seguro dentro de handler de sinal) */
static void fr_dump_fd(int fd) {
    unsigned head = atomic_load(&g_fr_head);
    unsigned start = head > FR_N ? head - FR_N : 0;
    for (unsigned i = start; i < head; i++) {
        const char *l = g_fr[i % FR_N]; size_t n = 0; while (n < FR_LEN && l[n]) n++;
        if (!n) continue;
        ssize_t r = write(fd, l, n); r = write(fd, "\n", 1); (void)r;
    }
}

/* ---- escrita segura em handler de sinal ---------------------------------------------------------- */
static void sig_puts(int fd, const char *s) { size_t n = 0; while (s[n]) n++; ssize_t r = write(fd, s, n); (void)r; }
static void sig_putx(int fd, uint64_t v) {
    char b[19]; int i = 18; b[i] = 0; b[0] = '0'; b[1] = 'x';
    if (!v) { sig_puts(fd, "0x0"); return; }
    while (v && i > 2) { b[--i] = "0123456789abcdef"[v & 15]; v >>= 4; }
    b[--i] = 'x'; b[--i] = '0'; sig_puts(fd, b + i);
}

/* ---- configuracao ---------------------------------------------------------------------------------
   Arquivo com linhas "Chave valor" (valor pode ter espacos e aspas opcionais). Lido pelos dois processos. */
static char cfg_lib[4096], cfg_common[4096], cfg_voice[4096], cfg_device[128] = "default", cfg_log[4096], cfg_backend[16] = "alsa", cfg_dump[4096];
static char cfg_crashdir[4096], cfg_fb_cmd[256] = "espeak-ng", cfg_fb_voice[64] = "pt-br", cfg_sandbox[8] = "auto";
#define CFG_MAXDIRS 64
static char cfg_voices[CFG_MAXDIRS][4096]; static int cfg_nvoices; static char cfg_defvoice[64];
static char cfg_roots[8][4096]; static int cfg_nroots; static int cfg_max_open = 4; static char cfg_langdir[4096];
typedef struct { char tlw[8], bcp[16]; } LangMap; static LangMap cfg_langmap[32]; static int cfg_nlangmap;
typedef struct { char name[64]; int rate, pitch, vol; } VoiceTune; static VoiceTune cfg_tune[16]; static int cfg_ntune;
static int cfg_profile_tech_v = 0; static char cfg_dictfile_v[4096], cfg_keyfile_v[4096];
static int cfg_prewarm = 1, cfg_stream = 1, cfg_queue_ms = 60, cfg_idle_ms = 8000, cfg_hold_ms = 0, cfg_hold_chars = 10, cfg_grace_ms = 70, cfg_min_play_ms = 350, cfg_mod_hold_ms = 700, cfg_chunk_min = 0, cfg_chunk_first = 24, cfg_adopt_chars = 24, cfg_log_text = 0;
static char cfg_pwlat[32];
static int cfg_rewind = 1, cfg_end_lead_ms = 15, cfg_rtprio = 5, cfg_mlock = 1, cfg_pcm_cache = 128;
static int cfg_module_punct = 0, cfg_buffer_ms = 120, cfg_default_rate = 0, cfg_default_pitch = 0, cfg_default_volume = 0;
static int cfg_fallback = 1, cfg_announce = 1, cfg_stall_ms = 3000, cfg_restart_max = 3, cfg_restart_window_s = 120, cfg_start_ms = 25000;

static int cfg_yes(const char *v) { return !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcmp(v, "1") || !strcasecmp(v, "true"); }
static int cfg_int(const char *v, int lo, int hi, int dflt) {
    char *e; errno = 0; long x = strtol(v, &e, 10);
    if (e == v || errno) return dflt;
    return x < lo ? lo : x > hi ? hi : (int)x;
}
/* abre o log com modo 0600 (o LogText pode conter o que o usuario digita) */
static FILE *open_log_private(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    (void)fchmod(fd, 0600);
    return fdopen(fd, "a");
}
/* ---- tabela de opcoes simples (nome, tipo, destino, limites, padrao) ------------------------------ */
typedef enum { O_INT, O_YES, O_STR } OptType;
typedef struct { const char *key; OptType type; void *dst; size_t size; int lo, hi, dflt; } Opt;
#define OI(k, v, lo, hi, d) { k, O_INT, &v, 0, lo, hi, d }
#define OY(k, v) { k, O_YES, &v, 0, 0, 0, 0 }
#define OS(k, v) { k, O_STR, v, sizeof v, 0, 0, 0 }
static const Opt cfg_opts[] = {
    OS("LibDir", cfg_lib), OS("CommonDir", cfg_common), OS("LangDir", cfg_langdir), OS("DefaultVoice", cfg_defvoice),
    OS("AudioDevice", cfg_device), OS("AudioBackend", cfg_backend), OS("PwLatency", cfg_pwlat),
    OS("KeyFile", cfg_keyfile_v), OS("DictFile", cfg_dictfile_v), OS("LogFile", cfg_log), OS("DumpPcm", cfg_dump),
    OS("FallbackCmd", cfg_fb_cmd), OS("FallbackVoice", cfg_fb_voice), OS("Sandbox", cfg_sandbox), OS("CrashDir", cfg_crashdir),
    OI("MaxOpenVoices", cfg_max_open, 2, 64, 4), OI("BufferMs", cfg_buffer_ms, 20, 2000, 120), OI("QueueMs", cfg_queue_ms, 20, 1000, 60),
    OI("EndLeadMs", cfg_end_lead_ms, 0, 100, 15), OI("RtPrio", cfg_rtprio, 0, 90, 5), OI("PcmCache", cfg_pcm_cache, 0, 1024, 128),
    OI("IdleMs", cfg_idle_ms, 500, 600000, 8000), OI("StartHoldMs", cfg_hold_ms, 0, 1000, 0), OI("HoldMaxChars", cfg_hold_chars, 0, 200, 10),
    OI("GraceMs", cfg_grace_ms, 0, 1000, 70), OI("MinPlayMs", cfg_min_play_ms, 0, 2000, 350), OI("ModHoldMs", cfg_mod_hold_ms, 0, 3000, 700), OI("ChunkMin", cfg_chunk_min, 0, 4000, 0), OI("ChunkFirst", cfg_chunk_first, 8, 400, 24), OI("AdoptMaxChars", cfg_adopt_chars, 0, 500, 24),
    OI("RateBase", cfg_default_rate, 0, 1000, 0), OI("PitchBase", cfg_default_pitch, 0, 1000, 0), OI("VolumeBase", cfg_default_volume, 0, 100, 0),
    OI("HostStallMs", cfg_stall_ms, 500, 60000, 3000), OI("HostStartMs", cfg_start_ms, 2000, 120000, 25000),
    OI("RestartMax", cfg_restart_max, 1, 100, 3), OI("RestartWindowS", cfg_restart_window_s, 10, 86400, 120),
    OY("Mlock", cfg_mlock), OY("Prewarm", cfg_prewarm), OY("LogText", cfg_log_text), OY("ModulePunctuation", cfg_module_punct),
    OY("Fallback", cfg_fallback), OY("Announce", cfg_announce),
};
static int cfg_apply_table(const char *key, char *val) {
    for (size_t i = 0; i < sizeof cfg_opts / sizeof cfg_opts[0]; i++) {
        const Opt *o = &cfg_opts[i]; if (strcasecmp(key, o->key)) continue;
        if (o->type == O_INT) *(int *)o->dst = cfg_int(val, o->lo, o->hi, o->dflt);
        else if (o->type == O_YES) *(int *)o->dst = cfg_yes(val);
        else snprintf((char *)o->dst, o->size, "%s", val);
        return 1;
    }
    return 0;
}
/* VoiceTune Nome rate=110 pitch=100 volume=70 */
static void cfg_voicetune(char *val) {
    if (cfg_ntune >= 16) return;
    VoiceTune *t = &cfg_tune[cfg_ntune]; memset(t, 0, sizeof *t);
    char *sp = strtok(val, " \t"); if (!sp) return;
    snprintf(t->name, sizeof t->name, "%s", sp);
    for (char *kv; (kv = strtok(NULL, " \t")); ) {
        if (!strncasecmp(kv, "rate=", 5)) t->rate = cfg_int(kv + 5, 0, 1000, 0);
        else if (!strncasecmp(kv, "pitch=", 6)) t->pitch = cfg_int(kv + 6, 0, 1000, 0);
        else if (!strncasecmp(kv, "volume=", 7)) t->vol = cfg_int(kv + 7, 0, 100, 0);
    }
    cfg_ntune++;
}
/* LangMap CAE ca-ES */
static void cfg_langmap_line(char *val) {
    if (cfg_nlangmap >= 32) return;
    char *a = strtok(val, " \t"), *b = a ? strtok(NULL, " \t") : NULL;
    if (!a || !b) return;
    snprintf(cfg_langmap[cfg_nlangmap].tlw, sizeof cfg_langmap[0].tlw, "%s", a);
    snprintf(cfg_langmap[cfg_nlangmap].bcp, sizeof cfg_langmap[0].bcp, "%s", b); cfg_nlangmap++;
}
/* opcoes com tratamento proprio (listas, palavras-chave, negacoes) */
static void cfg_apply_special(const char *key, char *val) {
    if (!strcasecmp(key, "VoiceDir")) {
        if (!cfg_nvoices) snprintf(cfg_voice, sizeof cfg_voice, "%s", val);
        if (cfg_nvoices < CFG_MAXDIRS) snprintf(cfg_voices[cfg_nvoices++], sizeof cfg_voices[0], "%s", val);
    }
    else if (!strcasecmp(key, "VoiceRoot")) { if (cfg_nroots < 8) snprintf(cfg_roots[cfg_nroots++], sizeof cfg_roots[0], "%s", val); }
    else if (!strcasecmp(key, "VoiceTune")) cfg_voicetune(val);
    else if (!strcasecmp(key, "LangMap")) cfg_langmap_line(val);
    else if (!strcasecmp(key, "AudioMode")) cfg_stream = strcasecmp(val, "legacy") != 0;
    else if (!strcasecmp(key, "Rewind")) cfg_rewind = strcasecmp(val, "off") != 0 && strcasecmp(val, "no") != 0 && strcmp(val, "0") != 0;
    else if (!strcasecmp(key, "Profile")) cfg_profile_tech_v = !strcasecmp(val, "technical");
}
static void parse_config(const char *path) {
    FILE *f = path ? fopen(path, "r") : NULL; if (!f) return;
    char line[8192];
    while (fgets(line, sizeof line, f)) {
        char *p = line; while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || !*p) continue;
        char *key = p; while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
        if (*p) *p++ = 0;
        while (*p == ' ' || *p == '\t') p++;
        char *val = p; size_t n = strlen(val);
        while (n && (val[n-1] == '\n' || val[n-1] == '\r' || val[n-1] == ' ' || val[n-1] == '\t')) val[--n] = 0;
        if (n >= 2 && val[0] == '"' && val[n-1] == '"') { val[n-1] = 0; val++; }
        if (!cfg_apply_table(key, val)) cfg_apply_special(key, val);
    }
    fclose(f);
}
static void config_env_overrides(void) {
    if (getenv("VZ_AUDIO")) snprintf(cfg_backend, sizeof cfg_backend, "%s", getenv("VZ_AUDIO"));
    if (getenv("VZ_LOG")) snprintf(cfg_log, sizeof cfg_log, "%s", getenv("VZ_LOG"));
    if (getenv("VZ_DUMP")) snprintf(cfg_dump, sizeof cfg_dump, "%s", getenv("VZ_DUMP"));
    if (getenv("VZ_SANDBOX")) snprintf(cfg_sandbox, sizeof cfg_sandbox, "%s", getenv("VZ_SANDBOX"));   /* testes com sanitizers precisam dele desligado */
    if (!cfg_crashdir[0]) {
        const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
        if (x && *x) snprintf(cfg_crashdir, sizeof cfg_crashdir, "%s/vocalizer-sd", x);
        else if (h && *h) snprintf(cfg_crashdir, sizeof cfg_crashdir, "%s/.cache/vocalizer-sd", h);
        else snprintf(cfg_crashdir, sizeof cfg_crashdir, "/tmp/vocalizer-sd-%d", (int)getuid());
    }
}
#endif
