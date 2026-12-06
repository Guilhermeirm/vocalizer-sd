/* vzhost.h - processo do motor ("host"). E o UNICO processo que carrega as DLLs proprietarias.
   Recebe pedidos de sintese do modulo por um socketpair, devolve audio PCM e marcas, e roda isolado:
   Landlock (so le as pastas da voz), seccomp (sem rede, sem exec, sem ptrace) e relatorio de queda. */
#ifndef VZHOST_H
#define VZHOST_H
#include "vzcore.h"
#include "vzapi.h"
#include "vzwire.h"
#include <stddef.h>
#include <linux/seccomp.h>
#include <linux/filter.h>
#include <linux/audit.h>

#define VE_MSG_ENDPROCESS 2
#define NUAN_E_TTS_USERSTOP 0x80000807u

/* ---- estado do motor ------------------------------------------------------------------------------ */
static VE_HSAFE g_cls, g_inst; static VE_INSTALL g_install;
static int h_dflt_rate = 100, h_dflt_pitch = 100, h_dflt_volume = 80;
static int h_applied_rate = -1, h_applied_pitch = -1, h_applied_vol = -1;
static int g_sock = -1; static pthread_mutex_t h_send_mtx = PTHREAD_MUTEX_INITIALIZER;
static atomic_ullong h_stop_gen, h_progress; static atomic_int h_busy;
static uint64_t h_cur_id, h_cur_gen;
static uint8_t *h_pcm; static VE_MARKINFO h_mk_buf[100];
static int h_crash_fd = -1;

typedef struct { uint64_t id, gen; int32_t rate, pitch, vol, vidx; char *text; } HJob;
static pthread_mutex_t hj_mtx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t hj_cv = PTHREAD_COND_INITIALIZER;
static HJob *hj_slot;

static int h_send(uint32_t type, uint64_t id, const void *a, size_t na, const void *b, size_t nb) {
    pthread_mutex_lock(&h_send_mtx);
    int r = wire_send(g_sock, type, id, a, na, b, nb, -1);
    pthread_mutex_unlock(&h_send_mtx);
    if (r < 0) _exit(0);                       /* o modulo sumiu: nao ha mais para quem trabalhar */
    return r;
}
static int h_aborted(void) { return atomic_load(&h_stop_gen) != h_cur_gen; }

static void set_param(uint32_t id, int val, const char *str) {
    VE_PARAM p; memset(&p, 0, sizeof p); p.ID = id;
    if (str) strncpy(p.uValue.szStringValue, str, 127); else p.uValue.usValue = (uint16_t)val;
    uint32_t r = ve_ttsSetParamList(g_inst, &p, 1);
    if (r) LOG("SetParam id=%u -> 0x%x", id, r);
}
static int get_param(uint32_t id) {
    VE_PARAM p; memset(&p, 0, sizeof p); p.ID = id;
    return ve_ttsGetParamList(g_inst, &p, 1) == 0 ? p.uValue.usValue : -1;
}

static uint32_t MS host_on_out(VE_HSAFE inst, void *user, VE_CALLBACKMSG *msg) {
    (void)inst; (void)user;
    VE_OUTDATA *od = (VE_OUTDATA *)msg->pParam;
    atomic_fetch_add(&h_progress, 1);
    if (h_aborted() && msg->eMessage != VE_MSG_ENDPROCESS) return NUAN_E_TTS_USERSTOP;
    if (msg->eMessage == MSG_OUTBUFREQ) {
        od->pOutPcmBuf = h_pcm; od->cntPcmBufLen = 2048;
        od->pMrkList = h_mk_buf; od->cntMrkListLen = sizeof h_mk_buf;       /* o motor trata o campo como BYTES (igual ao driver do NVDA) */
    } else if (msg->eMessage == MSG_OUTBUFDONE) {
        static uint8_t head[sizeof(WPcm) + 100 * sizeof(WMark)]; WPcm *ph = (WPcm *)head; WMark *wm = (WMark *)(head + sizeof(WPcm));
        uint32_t nm = 0;
        if (od->cntMrkListLen > 100) {      /* a semantica nao documentada mudou: nao confiar, nao estourar o buffer */
            static int warned; if (!warned) { warned = 1; LOG("AVISO: o motor devolveu %zu marcas (capacidade 100)", od->cntMrkListLen); }
        }
        for (size_t i = 0; i < od->cntMrkListLen && i < 100; i++)
            if (od->pMrkList[i].eMrkType == 8) { wm[nm].pos = od->pMrkList[i].cntDestPos; wm[nm].id = od->pMrkList[i].ulMrkId; wm[nm].pad = 0; nm++; }
        if (od->cntPcmBufLen > 0 || nm > 0) {
            size_t nb = od->cntPcmBufLen > 65536 ? 0 : od->cntPcmBufLen;
            ph->nbytes = (uint32_t)nb; ph->nmarks = nm;
            h_send(W_PCM, h_cur_id, head, sizeof(WPcm) + nm * sizeof(WMark), od->pOutPcmBuf, nb);
        }
    }
    return 0;
}

static const struct { const char *tlw, *bcp; } lang_tab[] = {
    {"ARW", "ar-001"}, {"BGB", "bg-BG"}, {"CAE", "ca-ES"}, {"CSC", "cs-CZ"}, {"DAD", "da-DK"}, {"DEU", "de-DE"}, {"ELG", "el-GR"}, {"ENA", "en-AU"}, {"ENG", "en-GB"}, {"ENI", "en-IN"}, {"ENU", "en-US"}, {"ENZ", "en-ZA"}, {"ENP", "en-PH"}, {"ENS", "en-SG"}, {"EUE", "eu-ES"}, {"FIF", "fi-FI"}, {"FRC", "fr-CA"}, {"FRF", "fr-FR"}, {"GLE", "gl-ES"}, {"HEI", "he-IL"}, {"HIN", "hi-IN"}, {"HUH", "hu-HU"}, {"IDI", "id-ID"}, {"ITI", "it-IT"}, {"JAJ", "ja-JP"}, {"KOK", "ko-KR"}, {"MSM", "ms-MY"}, {"NLB", "nl-BE"}, {"NLN", "nl-NL"}, {"NON", "nb-NO"}, {"PLP", "pl-PL"}, {"PTB", "pt-BR"}, {"PTP", "pt-PT"}, {"PTG", "pt-PT"}, {"ROR", "ro-RO"}, {"RUR", "ru-RU"}, {"SKS", "sk-SK"}, {"SPE", "es-ES"}, {"SPM", "es-MX"}, {"SPU", "es-US"}, {"ESP", "es-ES"}, {"ESM", "es-MX"}, {"ESU", "es-US"}, {"SPA", "es-AR"}, {"SPC", "es-CO"}, {"SPH", "es-CL"}, {"SVS", "sv-SE"}, {"THT", "th-TH"}, {"TRT", "tr-TR"}, {"UKU", "uk-UA"}, {"VIV", "vi-VN"}, {"ZHC", "zh-CN"}, {"ZHH", "zh-HK"}, {"ZHT", "zh-TW"}, {NULL, NULL}
};

/* pede ao kernel para carregar os dados da voz em memoria (evita leituras lentas de disco durante a fala) */
static int warm_cb(const char *path, const struct stat *sb, int typeflag, struct FTW *ftw) {
    (void)sb; (void)ftw;
    if (typeflag == FTW_F) { int fd = open(path, O_RDONLY); if (fd >= 0) { posix_fadvise(fd, 0, 0, POSIX_FADV_WILLNEED); close(fd); } }
    return 0;
}
/* varre as pastas VoiceRoot atras de vocalizer-expressive2-voice-*: adicionar uma voz = copiar a pasta, sem mexer na configuracao */
static int scan_cb(const char *path, const struct stat *sb, int typeflag, struct FTW *ftw) {
    (void)sb;
    if (typeflag != FTW_D) return 0;
    if (strncmp(path + ftw->base, "vocalizer-expressive2-voice-", 28) != 0) return 0;
    for (int i = 0; i < cfg_nvoices; i++) if (!strcmp(cfg_voices[i], path)) return 0;
    if (cfg_nvoices < CFG_MAXDIRS) snprintf(cfg_voices[cfg_nvoices++], sizeof cfg_voices[0], "%s", path);
    return 0;
}
static void scan_voice_roots(void) {
    int n0 = cfg_nvoices;
    for (int i = 0; i < cfg_nroots; i++) nftw(cfg_roots[i], scan_cb, 8, FTW_PHYS);
    for (int i = n0 + 1; i < cfg_nvoices; i++)                     /* ordem estavel (alfabetica) entre as achadas */
        for (int j = i; j > n0 && strcmp(cfg_voices[j - 1], cfg_voices[j]) > 0; j--) { char t[4096]; memcpy(t, cfg_voices[j], sizeof t); memcpy(cfg_voices[j], cfg_voices[j - 1], sizeof t); memcpy(cfg_voices[j - 1], t, sizeof t); }
    for (int i = 0; i < cfg_nvoices; i++) LOG("pasta de voz: %s", cfg_voices[i]);
}
static void warm_cache(void) { for (int i = 0; i < cfg_nvoices; i++) nftw(cfg_voices[i], warm_cb, 8, FTW_PHYS); nftw(cfg_common, warm_cb, 8, FTW_PHYS); }
static WVoice h_voices[W_MAXVOICES]; static int h_nvoices, h_cur_vidx = -1;

/* uma instancia do motor por voz (o motor recusa trocar de idioma numa instancia ja aberta: erro 0x8000000d) */
static VE_HSAFE g_insts[W_MAXVOICES]; static int g_inst_open[W_MAXVOICES]; static double h_last_use[W_MAXVOICES];
/* mantem no maximo MaxOpenVoices instancias abertas: fecha a menos usada recentemente (cada instancia ocupa memoria) */
static void evict_if_needed(void) {
    int n = 0; for (int i = 0; i < h_nvoices; i++) n += g_inst_open[i];
    while (n >= cfg_max_open) {
        int lru = -1; for (int i = 0; i < h_nvoices; i++) if (i != h_cur_vidx && g_inst_open[i] && (lru < 0 || h_last_use[i] < h_last_use[lru])) lru = i;    /* nunca a que esta em uso */
        if (lru < 0) break;
        uint32_t r = ve_ttsClose ? ve_ttsClose(g_insts[lru]) : 0; g_inst_open[lru] = 0; n--;
        LOG("instancia de %s fechada (limite de %d vozes abertas) rc=0x%x", h_voices[lru].name, cfg_max_open, r);
    }
}
static int open_voice(int vidx, char *err, size_t errcap) {
    double t0 = now_ms(); VE_HSAFE h; memset(&h, 0, sizeof h);
    uint32_t r = ve_ttsOpen(g_cls, g_install.hHeap, g_install.hLog, &h); if (r) { snprintf(err, errcap, "ve_ttsOpen falhou: 0x%x", r); return -1; }
    g_inst = h;
    set_param(P_LANGUAGE, 0, h_voices[vidx].engine_lang); set_param(P_VOICE, 0, h_voices[vidx].name); set_param(P_MARKER, 1, NULL); set_param(P_INITMODE, 0xC, NULL);
    set_param(P_TEXTMODE, 1, NULL); set_param(P_CHARTYPE, 2, NULL); set_param(P_READMODE, 1, NULL); set_param(P_FREQ, 22, NULL);
    VE_OUTDEVINFO od; od.userData = NULL; od.pfOutNotify = host_on_out;
    r = ve_ttsSetOutDevice(g_inst, &od); if (r) { snprintf(err, errcap, "ve_ttsSetOutDevice falhou: 0x%x", r); return -1; }
    g_inst_open[vidx] = 1; h_cur_vidx = vidx;
    h_applied_rate = h_applied_pitch = h_applied_vol = -1;
    LOG("instancia aberta para %s em %.0f ms", h_voices[vidx].name, now_ms() - t0);
    return 0;
}

static int host_engine_init(WReady *out, char *err, size_t errcap) {
    h_pcm = xmalloc(65536);
    scan_voice_roots();
    if (cfg_prewarm) warm_cache();
    char p1[4200], p2[4200]; snprintf(p1, sizeof p1, "%s/vplatform.dll", cfg_lib); snprintf(p2, sizeof p2, "%s/ve.dll", cfg_lib);
    if (access(p1, R_OK) || access(p2, R_OK)) { snprintf(err, errcap, "DLLs do Vocalizer nao encontradas em LibDir=%.200s", cfg_lib); return -1; }
    setup_teb();
    Image *plat = load_pe(p1, "vplatform.dll"); Image *ve = load_pe(p2, "ve.dll");
    uint32_t (MS *GetInterfaces)(VE_INSTALL *, VPLATFORM_RESOURCES *) = get_export(plat, "vplatform_GetInterfaces");
    ve_ttsInitialize = get_export(ve, "ve_ttsInitialize"); ve_ttsOpen = get_export(ve, "ve_ttsOpen");
    ve_ttsSetParamList = get_export(ve, "ve_ttsSetParamList"); ve_ttsGetParamList = get_export(ve, "ve_ttsGetParamList");
    ve_ttsSetOutDevice = get_export(ve, "ve_ttsSetOutDevice"); ve_ttsProcessText2Speech = get_export(ve, "ve_ttsProcessText2Speech");
    ve_ttsGetLanguageList = get_export(ve, "ve_ttsGetLanguageList"); ve_ttsGetVoiceList = get_export(ve, "ve_ttsGetVoiceList");
    ve_ttsGetProductVersion = get_export(ve, "ve_ttsGetProductVersion"); ve_ttsClose = get_export(ve, "ve_ttsClose");
    ve_ttsGetProductVersion(out->ver);

    if (!cfg_nvoices && cfg_voice[0]) { snprintf(cfg_voices[0], sizeof cfg_voices[0], "%s", cfg_voice); cfg_nvoices = 1; }
    if (!cfg_nvoices) { snprintf(err, errcap, "nenhuma pasta de voz (use VoiceRoot ou VoiceDir no vocalizer.conf)"); return -1; }
    const char *paths[CFG_MAXDIRS + 1]; int np = 0; paths[np++] = cfg_common; for (int i = 0; i < cfg_nvoices; i++) paths[np++] = cfg_voices[i];
    VPLATFORM_RESOURCES pr; memset(&pr, 0, sizeof pr); pr.fmtVersion = 0x0200; pr.u16NbrOfDataInstall = (uint16_t)np;
    pr.apDataInstall = xcalloc((size_t)np, sizeof(uint16_t *));
    for (int i = 0; i < np; i++) { size_t n = strlen(paths[i]); pr.apDataInstall[i] = xcalloc(n + 2, 2); utf8_to_u16(paths[i], n, pr.apDataInstall[i], n + 1); }
    memset(&g_install, 0, sizeof g_install); g_install.fmtVersion = 0x0520;
    uint32_t r = GetInterfaces(&g_install, &pr); if (r) { snprintf(err, errcap, "vplatform_GetInterfaces falhou: 0x%x", r); return -1; }
    memset(&g_cls, 0, sizeof g_cls);
    r = ve_ttsInitialize(&g_install, &g_cls); if (r) { snprintf(err, errcap, "ve_ttsInitialize falhou: 0x%x", r); return -1; }

    uint16_t nl = 0; ve_ttsGetLanguageList(g_cls, NULL, &nl);
    if (!nl) { snprintf(err, errcap, "nenhum idioma encontrado em VoiceDir=%.200s", cfg_voice); return -1; }
    VE_LANGUAGE *langs = xcalloc(nl, sizeof *langs); ve_ttsGetLanguageList(g_cls, langs, &nl);
    out->voice[0] = 0; h_nvoices = 0;
    for (int i = 0; i < nl; i++) {
        uint16_t nv = 0; ve_ttsGetVoiceList(g_cls, langs[i].szLanguage, NULL, &nv); if (!nv) continue;
        VE_VOICEINFO *vs = xcalloc(nv, sizeof *vs); ve_ttsGetVoiceList(g_cls, langs[i].szLanguage, vs, &nv);
        const char *bcp = "none";
        for (int k = 0; lang_tab[k].tlw; k++) if (!strcasecmp(lang_tab[k].tlw, langs[i].szLanguageTLW)) bcp = lang_tab[k].bcp;
        for (int k = 0; k < cfg_nlangmap; k++) if (!strcasecmp(cfg_langmap[k].tlw, langs[i].szLanguageTLW)) bcp = cfg_langmap[k].bcp;   /* LangMap do usuario vale mais */
        if (!strcmp(bcp, "none")) {                         /* codigo desconhecido: tenta pelo nome do idioma */
            static const struct { const char *kw, *bcp; } nm[] = {
                {"Argentin", "es-AR"}, {"Colombian", "es-CO"}, {"Chilean", "es-CL"}, {"Mexican", "es-MX"}, {"Castilian", "es-ES"}, {"Spanish", "es-ES"}, {"Brazilian", "pt-BR"}, {"Portuguese", "pt-PT"}, {"British", "en-GB"}, {"Australian", "en-AU"}, {"Indian", "en-IN"}, {"South African", "en-ZA"}, {"Irish", "en-IE"}, {"English", "en-US"}, {"Canadian", "fr-CA"}, {"French", "fr-FR"}, {"German", "de-DE"}, {"Italian", "it-IT"}, {"Catalan", "ca-ES"}, {"Galician", "gl-ES"}, {"Basque", "eu-ES"}, {"Belgian", "nl-BE"}, {"Dutch", "nl-NL"}, {"Swedish", "sv-SE"}, {"Danish", "da-DK"}, {"Norwegian", "nb-NO"}, {"Finnish", "fi-FI"}, {"Polish", "pl-PL"}, {"Russian", "ru-RU"}, {"Turkish", "tr-TR"}, {"Czech", "cs-CZ"}, {"Slovak", "sk-SK"}, {"Greek", "el-GR"}, {"Hungarian", "hu-HU"}, {"Romanian", "ro-RO"}, {"Bulgarian", "bg-BG"}, {"Ukrainian", "uk-UA"}, {"Hebrew", "he-IL"}, {"Hindi", "hi-IN"}, {"Indonesian", "id-ID"}, {"Malay", "ms-MY"}, {"Thai", "th-TH"}, {"Vietnamese", "vi-VN"}, {"Japanese", "ja-JP"}, {"Korean", "ko-KR"}, {"Cantonese", "zh-HK"}, {"Taiwan", "zh-TW"}, {"Mandarin", "zh-CN"}, {"Chinese", "zh-CN"}, {"Arabic", "ar-001"}, {NULL, NULL} };
            for (int k = 0; nm[k].kw; k++) if (strcasestr(langs[i].szLanguage, nm[k].kw)) { bcp = nm[k].bcp; break; }
        }
        LOG("idioma do motor: '%s' codigo '%.4s' -> %s", langs[i].szLanguage, langs[i].szLanguageTLW, bcp);
        for (int v = 0; v < nv && h_nvoices < W_MAXVOICES; v++) {
            WVoice *w = &h_voices[h_nvoices++]; memset(w, 0, sizeof *w);
            snprintf(w->name, sizeof w->name, "%s", vs[v].szVoiceName); snprintf(w->lang, sizeof w->lang, "%s", bcp);
            snprintf(w->engine_lang, sizeof w->engine_lang, "%s", langs[i].szLanguage);
        }
        free(vs);
    }
    free(langs);
    if (!h_nvoices) { snprintf(err, errcap, "nenhuma voz encontrada"); return -1; }
    int first = 0;                                         /* voz padrao: DefaultVoice, senao a primeira */
    if (cfg_defvoice[0]) for (int i = 0; i < h_nvoices; i++) if (!strcasecmp(h_voices[i].name, cfg_defvoice)) { first = i; break; }
    snprintf(out->voice, sizeof out->voice, "%s", h_voices[first].name); snprintf(out->engine_lang, sizeof out->engine_lang, "%s", h_voices[first].engine_lang);
    snprintf(out->lang, sizeof out->lang, "%s", h_voices[first].lang);
    out->nvoices = (uint32_t)h_nvoices; memcpy(out->vl, h_voices, sizeof h_voices); h_cur_vidx = first;
    for (int i = 0; i < h_nvoices; i++) LOG("voz disponivel: %s (%s) [%s]", h_voices[i].name, h_voices[i].lang, h_voices[i].engine_lang);

    if (open_voice(first, err, errcap) < 0) return -1;
    g_insts[first] = g_inst;
    int v;
    if ((v = get_param(P_RATE)) > 0) h_dflt_rate = v;
    if ((v = get_param(P_PITCH)) > 0) h_dflt_pitch = v;
    if ((v = get_param(P_VOLUME)) >= 0) h_dflt_volume = v;
    if (cfg_default_rate > 0) h_dflt_rate = cfg_default_rate;
    if (cfg_default_pitch > 0) h_dflt_pitch = cfg_default_pitch;
    if (cfg_default_volume > 0) h_dflt_volume = cfg_default_volume;
    out->d_rate = h_dflt_rate; out->d_pitch = h_dflt_pitch; out->d_vol = h_dflt_volume;
    LOG("motor pronto: voz=%s idioma=%s (%s) padroes: rate=%d pitch=%d volume=%d", out->voice, out->engine_lang, out->lang, h_dflt_rate, h_dflt_pitch, h_dflt_volume);
    return 0;
}

/* ---- relatorio de queda ----------------------------------------------------------------------------- */
static void host_crash(int sig, siginfo_t *si, void *ucv) {
    int fd = h_crash_fd >= 0 ? h_crash_fd : 2;
    sig_puts(fd, "=== queda do processo do motor (host) ===\nsinal: "); sig_putx(fd, (uint64_t)sig);
    sig_puts(fd, "\nendereco da falha: "); sig_putx(fd, (uint64_t)(uintptr_t)si->si_addr);
    uint64_t rip = 0;
#ifdef REG_RIP
    if (ucv) rip = (uint64_t)((ucontext_t *)ucv)->uc_mcontext.gregs[REG_RIP];
#endif
    sig_puts(fd, "\ninstrucao (RIP): "); sig_putx(fd, rip); sig_puts(fd, "\n");
    for (int i = 0; i < g_nimgs; i++) {
        uint64_t b = (uint64_t)(uintptr_t)g_imgs[i].base;
        sig_puts(fd, "modulo "); sig_puts(fd, g_imgs[i].name); sig_puts(fd, " base="); sig_putx(fd, b); sig_puts(fd, " tamanho="); sig_putx(fd, g_imgs[i].size);
        if (rip >= b && rip < b + g_imgs[i].size) { sig_puts(fd, "  <== RIP dentro deste modulo, deslocamento "); sig_putx(fd, rip - b); }
        sig_puts(fd, "\n");
    }
    sig_puts(fd, "--- gravador de voo (ultimos eventos do host) ---\n");
    fr_dump_fd(fd);
    signal(sig, SIG_DFL); raise(sig);
}
static void host_install_crash_handlers(void) {
    static uint8_t altstack[1 << 16];
    stack_t ss; ss.ss_sp = altstack; ss.ss_size = sizeof altstack; ss.ss_flags = 0; sigaltstack(&ss, NULL);
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = host_crash; sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}

/* ---- isolamento (sandbox) ---------------------------------------------------------------------------
   Landlock: depois de iniciado, o motor so le as pastas da voz; nao escreve, nao cria, nao le o resto do disco.
   seccomp: sem sockets novos, sem exec, sem fork, sem ptrace, sem mount, sem namespaces. */
#ifndef __NR_landlock_create_ruleset
#define __NR_landlock_create_ruleset 444
#define __NR_landlock_add_rule 445
#define __NR_landlock_restrict_self 446
#endif
struct vz_ll_attr { uint64_t handled_access_fs; };
struct vz_ll_path { uint64_t allowed_access; int32_t parent_fd; } __attribute__((packed));

static int sandbox_landlock(char *rep, size_t cap) {
    long abi = syscall(__NR_landlock_create_ruleset, NULL, 0, 1U);
    if (abi < 1) { snprintf(rep, cap, "Landlock indisponivel (errno %d)", errno); return -1; }
    uint64_t handled = (1ULL << 13) - 1; if (abi >= 2) handled |= 1ULL << 13; if (abi >= 3) handled |= 1ULL << 14;
    struct vz_ll_attr at = { handled };
    int rs = (int)syscall(__NR_landlock_create_ruleset, &at, sizeof at, 0U);
    if (rs < 0) { snprintf(rep, cap, "Landlock: criar regras falhou (errno %d)", errno); return -1; }
    const char *dirs[CFG_MAXDIRS + 3]; int nd = 0; dirs[nd++] = cfg_lib; dirs[nd++] = cfg_common;
    if (!cfg_nvoices) dirs[nd++] = cfg_voice; else for (int i = 0; i < cfg_nvoices; i++) dirs[nd++] = cfg_voices[i];
    int nrules = 0;
    for (int i = 0; i < nd; i++) {
        if (!dirs[i][0]) continue;
        int dfd = open(dirs[i], O_PATH | O_CLOEXEC); if (dfd < 0) continue;
        struct vz_ll_path pb = { (1ULL << 2) | (1ULL << 3), dfd };                 /* READ_FILE | READ_DIR */
        if (syscall(__NR_landlock_add_rule, rs, 1, &pb, 0U) == 0) nrules++;
        close(dfd);
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) { close(rs); snprintf(rep, cap, "no_new_privs falhou"); return -1; }
    if (syscall(__NR_landlock_restrict_self, rs, 0U) != 0) { int e = errno; close(rs); snprintf(rep, cap, "Landlock: ativar falhou (errno %d)", e); return -1; }
    close(rs); snprintf(rep, cap, "Landlock ativo (ABI %ld, %d pastas de leitura)", abi, nrules); return 0;
}

static int sandbox_seccomp(char *rep, size_t cap) {
    int deny[80]; int nd = 0;
#define DENY(x) do { deny[nd++] = (x); } while (0)
    DENY(SYS_socket); DENY(SYS_connect); DENY(SYS_bind); DENY(SYS_listen); DENY(SYS_accept); DENY(SYS_accept4); DENY(SYS_socketpair);
    DENY(SYS_execve); DENY(SYS_execveat); DENY(SYS_fork); DENY(SYS_vfork); DENY(SYS_ptrace);
    DENY(SYS_process_vm_readv); DENY(SYS_process_vm_writev); DENY(SYS_kcmp);
    DENY(SYS_mount); DENY(SYS_umount2); DENY(SYS_pivot_root); DENY(SYS_chroot); DENY(SYS_setns); DENY(SYS_unshare);
    DENY(SYS_reboot); DENY(SYS_kexec_load); DENY(SYS_init_module); DENY(SYS_finit_module); DENY(SYS_delete_module);
    DENY(SYS_bpf); DENY(SYS_perf_event_open); DENY(SYS_userfaultfd); DENY(SYS_keyctl); DENY(SYS_add_key); DENY(SYS_request_key);
    DENY(SYS_open_by_handle_at); DENY(SYS_name_to_handle_at); DENY(SYS_swapon); DENY(SYS_swapoff); DENY(SYS_iopl); DENY(SYS_ioperm);
    DENY(SYS_fanotify_init); DENY(SYS_acct); DENY(SYS_settimeofday); DENY(SYS_clock_settime); DENY(SYS_sethostname); DENY(SYS_setdomainname);
#ifdef SYS_kexec_file_load
    DENY(SYS_kexec_file_load);
#endif
#ifdef SYS_io_uring_setup
    DENY(SYS_io_uring_setup); DENY(SYS_io_uring_enter); DENY(SYS_io_uring_register);
#endif
#undef DENY
    struct sock_filter f[256]; int n = 0;
#define I(x) f[n++] = (struct sock_filter)x
    I(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)));
    I(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0));
    I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL));
    I(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)));
    I(BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1));                      /* ABI x32: bloqueia */
    I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL));
    for (int i = 0; i < nd; i++) { I(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)deny[i], 0, 1)); I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM)); }
    I(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 0, 1));                      /* clone3 -> ENOSYS: a glibc cai para clone() */
    I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS));
    I(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 4));                       /* clone sem flags de namespace */
    I(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])));
    I(BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x7e020000u, 0, 1));
    I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
    I(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)));
    I(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
#undef I
    struct sock_fprog prog = { (unsigned short)n, f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) { snprintf(rep, cap, "no_new_privs falhou"); return -1; }
    long r = syscall(SYS_seccomp, 1 /* SET_MODE_FILTER */, 1 /* TSYNC */, &prog);
    if (r != 0) r = prctl(PR_SET_SECCOMP, 2 /* FILTER */, &prog);
    if (r != 0) { snprintf(rep, cap, "seccomp indisponivel (errno %d)", errno); return -1; }
    snprintf(rep, cap, "seccomp ativo (%d chamadas bloqueadas)", nd); return 0;
}

static void sandbox_selftest(void) {
    int fd = open("/etc/passwd", O_RDONLY); LOG("selftest: abrir /etc/passwd -> %s", fd >= 0 ? "PERMITIDO" : strerror(errno)); if (fd >= 0) close(fd);
    DIR *d = opendir(cfg_voice); LOG("selftest: listar a pasta da voz -> %s", d ? "permitido" : strerror(errno)); if (d) closedir(d);
    int s = (int)syscall(SYS_socket, AF_INET, SOCK_STREAM, 0); LOG("selftest: criar socket de rede -> %s", s >= 0 ? "PERMITIDO" : strerror(errno)); if (s >= 0) close(s);
    long r = syscall(SYS_execve, "/bin/true", NULL, NULL); LOG("selftest: execve -> %s", r == 0 ? "PERMITIDO" : strerror(errno));
    r = syscall(SYS_fork); if (r == 0) _exit(0); LOG("selftest: fork -> %s", r > 0 ? "PERMITIDO" : strerror(errno));
    r = mkdir("/tmp/vz_selftest_dir", 0700); LOG("selftest: criar pasta em /tmp -> %s", r == 0 ? "PERMITIDO" : strerror(errno)); if (r == 0) rmdir("/tmp/vz_selftest_dir");
}

/* aplica o isolamento conforme a configuracao (off | auto | on); devolve 0 se ok. Em "on", falha = nao inicia. */
static int sandbox_apply(char *rep, size_t cap) {
    if (!strcasecmp(cfg_sandbox, "off")) { snprintf(rep, cap, "sandbox desligado por configuracao"); return 0; }
    char a[160] = "", b[160] = "";
    int ra = sandbox_landlock(a, sizeof a), rb = sandbox_seccomp(b, sizeof b);
    snprintf(rep, cap, "%s; %s", a, b);
    if (getenv("VZ_SANDBOX_SELFTEST")) sandbox_selftest();
    if (!strcasecmp(cfg_sandbox, "on") && (ra || rb)) return -1;
    return 0;
}

/* ---- thread leitora + laco de sintese ----------------------------------------------------------- */
static void *host_reader(void *arg) {
    (void)arg;
    for (;;) {
        WHdr h; uint8_t *p = NULL;
        if (wire_read_blocking(g_sock, &h, &p) < 0) _exit(0);                       /* o modulo fechou o socket */
        if (h.type == W_SPEAK && h.len >= sizeof(WSpeak)) {
            WSpeak sp; memcpy(&sp, p, sizeof sp);
            if (sp.textlen <= h.len - sizeof sp) {
                HJob *j = xcalloc(1, sizeof *j); j->id = h.id; j->gen = atomic_load(&h_stop_gen);
                j->rate = sp.rate; j->pitch = sp.pitch; j->vol = sp.vol; j->vidx = sp.vidx;
                j->text = xmalloc(sp.textlen + 1); memcpy(j->text, p + sizeof sp, sp.textlen); j->text[sp.textlen] = 0;
                pthread_mutex_lock(&hj_mtx);
                if (hj_slot) { free(hj_slot->text); free(hj_slot); }
                hj_slot = j; pthread_cond_signal(&hj_cv); pthread_mutex_unlock(&hj_mtx);
            }
        } else if (h.type == W_STOP) {
            atomic_fetch_add(&h_stop_gen, 1);
        } else if (h.type == W_PING && h.len >= sizeof(WPong)) {
            WPong in, out; memcpy(&in, p, sizeof in); memset(&out, 0, sizeof out);
            out.seq = in.seq; out.progress = atomic_load(&h_progress); out.busy = (uint32_t)atomic_load(&h_busy);
            h_send(W_PONG, 0, &out, sizeof out, NULL, 0);
        } else if (h.type == W_QUIT) _exit(0);
        free(p);
    }
}
static void host_engine_loop(void) {
    for (;;) {
        pthread_mutex_lock(&hj_mtx);
        while (!hj_slot) pthread_cond_wait(&hj_cv, &hj_mtx);
        HJob *j = hj_slot; hj_slot = NULL; pthread_mutex_unlock(&hj_mtx);
        h_cur_id = j->id; h_cur_gen = j->gen;
        WDone d; memset(&d, 0, sizeof d);
        if (h_aborted()) d.status = 1;
        else {
            if (j->vidx >= 0 && j->vidx < h_nvoices && j->vidx != h_cur_vidx) {
                if (g_inst_open[j->vidx]) { g_inst = g_insts[j->vidx]; h_cur_vidx = j->vidx; h_applied_rate = h_applied_pitch = h_applied_vol = -1; }
                else {
                    evict_if_needed();
                    char e2[200]; int keep = h_cur_vidx; VE_HSAFE kinst = g_inst;
                    if (open_voice(j->vidx, e2, sizeof e2) == 0) g_insts[j->vidx] = g_inst;
                    else { LOG("nao consegui abrir a voz %s: %s (ficando em %s)", h_voices[j->vidx].name, e2, h_voices[keep].name); g_inst = kinst; h_cur_vidx = keep; h_applied_rate = h_applied_pitch = h_applied_vol = -1; }
                }
                LOG("voz em uso: %s (%s)", h_voices[h_cur_vidx].name, h_voices[h_cur_vidx].lang);
            }
            if (h_cur_vidx >= 0) h_last_use[h_cur_vidx] = now_ms();
            if (j->rate != h_applied_rate) { set_param(P_RATE, j->rate, NULL); h_applied_rate = j->rate; }
            if (j->pitch != h_applied_pitch) { set_param(P_PITCH, j->pitch, NULL); h_applied_pitch = j->pitch; }
            if (j->vol != h_applied_vol) { set_param(P_VOLUME, j->vol, NULL); h_applied_vol = j->vol; }
            VE_INTEXT in; in.eTextFormat = 0; in.cntTextLength = strlen(j->text); in.szInText = j->text;
            atomic_store(&h_busy, 1);
            uint32_t rc = in.cntTextLength ? ve_ttsProcessText2Speech(g_inst, &in) : 0;
            atomic_store(&h_busy, 0);
            d.rc = rc; d.status = h_aborted() ? 1 : (rc ? 2 : 0);
        }
        h_send(W_DONE, j->id, &d, sizeof d, NULL, 0);
        free(j->text); free(j);
    }
}

static int host_main(int fd, const char *cfgpath) {
    g_role = "host"; g_t_start = now_ms(); g_sock = fd;
    prctl(PR_SET_PDEATHSIG, SIGKILL); if (getppid() == 1) _exit(0);
    for (int i = 3; i < 256; i++) if (i != fd) close(i);
    signal(SIGPIPE, SIG_IGN);
    parse_config(cfgpath && strcmp(cfgpath, "-") ? cfgpath : NULL); config_env_overrides();
    if (cfg_log[0]) g_log = open_log_private(cfg_log);
    mkdir(cfg_crashdir, 0700);
    { char p[4300]; snprintf(p, sizeof p, "%s/host-last-crash.txt", cfg_crashdir); h_crash_fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); }
    host_install_crash_handlers();
    LOG("host iniciado (versao %s, pid %d)", VZ_VERSION, (int)getpid());

    WReady rd; memset(&rd, 0, sizeof rd); char err[256] = "";
    if (host_engine_init(&rd, err, sizeof err) < 0) {
        rd.ok = 0; snprintf(rd.msg, sizeof rd.msg, "%s", err); LOG("falha ao iniciar o motor: %s", err);
        wire_send(fd, W_READY, 0, &rd, sizeof rd, NULL, 0, 2000); return 1;
    }
    char rep[400] = ""; int sr = sandbox_apply(rep, sizeof rep);
    LOG("isolamento: %s", rep);
    if (sr < 0) { rd.ok = 0; snprintf(rd.msg, sizeof rd.msg, "sandbox obrigatorio falhou: %.200s", rep); wire_send(fd, W_READY, 0, &rd, sizeof rd, NULL, 0, 2000); return 1; }
    pthread_t th; pthread_create(&th, NULL, host_reader, NULL); pthread_detach(th);     /* criada DEPOIS do sandbox: herda as restricoes */
    rd.ok = 1; snprintf(rd.msg, sizeof rd.msg, "%.250s", rep);
    h_send(W_READY, 0, &rd, sizeof rd, NULL, 0);
    host_engine_loop();
    return 0;
}
#endif
