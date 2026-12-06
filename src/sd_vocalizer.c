/* sd_vocalizer.c - modulo do Speech Dispatcher para o Nuance Vocalizer Expressive 2.x, rodando nativo no Linux.

   ARQUITETURA (versao 3): dois processos, um binario so.
     * MODULO ("front"): fala o protocolo do Speech Dispatcher, cuida do audio (ALSA), dos eventos, da regra de
       adocao de falas repetidas e VIGIA o processo do motor. Nunca carrega a DLL.
     * MOTOR ("host", executado com --host): carrega as DLLs proprietarias, sintetiza e devolve PCM. Roda isolado
       (Landlock, seccomp). Se cair ou travar, o modulo o reinicia e, enquanto isso, fala com a voz de reserva
       (espeak-ng). O usuario nunca fica mudo.

   Compilar: gcc -O2 -o sd_vocalizer sd_vocalizer.c -lpthread -lasound */
#include "vzcommon.h"
#include <alsa/asoundlib.h>
#include "vzwire.h"
#include "vzhost.h"
enum { SPD_MSGTYPE_CHAR = 0, SPD_MSGTYPE_KEY, SPD_MSGTYPE_TEXT, SPD_MSGTYPE_SOUND_ICON };

/* ------------------------------------------------------------------ */
/* saida de audio: ALSA (real) ou "sim" (relogio virtual, para testes) */
/* ------------------------------------------------------------------ */
typedef struct {
    int (*open)(void);
    long (*write)(const int16_t *, long);   /* frames aceitos; 0 = cheio; <0 = erro fatal */
    long (*queued)(void);                   /* frames ainda nao tocados */
    void (*drop)(void);
    void (*start)(void);
    long (*delay)(void);                    /* atraso total ate a placa em frames (inclui plugin); <0 = desconhecido */
    long (*rewind)(long);                   /* devolve o fim da fila: frames realmente recuados; 0 = nada/nao suportado; <0 = erro */
} Audio;
static const Audio *audio;
static FILE *g_dump;

/* --- ALSA --- */
static snd_pcm_t *pcm; static snd_pcm_uframes_t a_buf_frames; static unsigned a_channels = 1;
static int16_t *a_stereo; static long a_stereo_cap;
static int alsa_open(void) {
    if (cfg_pwlat[0]) { setenv("PIPEWIRE_LATENCY", cfg_pwlat, 1); LOG("PIPEWIRE_LATENCY=%s (pedido ao PipeWire para este fluxo)", cfg_pwlat); }
    int e = snd_pcm_open(&pcm, cfg_device, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
    if (e < 0) { LOG("snd_pcm_open(%s): %s", cfg_device, snd_strerror(e)); return -1; }
    snd_pcm_hw_params_t *hw; snd_pcm_hw_params_alloca(&hw); snd_pcm_hw_params_any(pcm, hw);
    snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE);
    if (snd_pcm_hw_params_set_channels(pcm, hw, 1) < 0) { a_channels = 2; snd_pcm_hw_params_set_channels(pcm, hw, 2); }
    unsigned r = RATE_HZ; snd_pcm_hw_params_set_rate_resample(pcm, hw, 1); snd_pcm_hw_params_set_rate_near(pcm, hw, &r, 0);
    unsigned bt = (unsigned)cfg_buffer_ms * 1000, pt;
    snd_pcm_hw_params_set_buffer_time_near(pcm, hw, &bt, 0); pt = bt / 4; snd_pcm_hw_params_set_period_time_near(pcm, hw, &pt, 0);
    if ((e = snd_pcm_hw_params(pcm, hw)) < 0) { LOG("hw_params: %s", snd_strerror(e)); return -1; }
    snd_pcm_uframes_t per; snd_pcm_hw_params_get_buffer_size(hw, &a_buf_frames); snd_pcm_hw_params_get_period_size(hw, &per, 0);
    snd_pcm_sw_params_t *sw; snd_pcm_sw_params_alloca(&sw); snd_pcm_sw_params_current(pcm, sw);
    snd_pcm_sw_params_set_start_threshold(pcm, sw, 256); snd_pcm_sw_params_set_avail_min(pcm, sw, per ? per : 1);
    snd_pcm_sw_params(pcm, sw);
    LOG("ALSA aberto: dispositivo=%s taxa=%u canais=%u buffer=%lu quadros (%.0f ms) periodo=%lu", cfg_device, r, a_channels,
        (unsigned long)a_buf_frames, a_buf_frames * 1000.0 / r, (unsigned long)per);
    if (r != RATE_HZ) LOG("AVISO: o dispositivo nao aceitou %d Hz (usando %u); a voz tocara com altura errada. Use um dispositivo 'plug'/'default'.", RATE_HZ, r);
    return 0;
}
static long alsa_write(const int16_t *buf, long frames) {
    const void *src = buf;
    if (a_channels == 2) {
        if (frames > a_stereo_cap) { a_stereo_cap = frames; a_stereo = xrealloc(a_stereo, a_stereo_cap * 4); }
        for (long i = 0; i < frames; i++) a_stereo[2*i] = a_stereo[2*i+1] = buf[i];
        src = a_stereo;
    }
    snd_pcm_sframes_t n = snd_pcm_writei(pcm, src, frames);
    if (n >= 0) return n;
    if (n == -EAGAIN) return 0;
    if (n == -EPIPE || n == -EBADFD) { snd_pcm_prepare(pcm); return 0; }
    if (n == -ESTRPIPE) { snd_pcm_recover(pcm, (int)n, 1); return 0; }
    LOG("writei: %s", snd_strerror((int)n)); snd_pcm_recover(pcm, (int)n, 1); return 0;
}
/* Quadros ainda no nosso buffer, ou seja, escritos e ainda nao consumidos. Usa o espaco livre (avail), e NAO o
   snd_pcm_delay: em plugins PulseAudio/PipeWire o delay inclui a latencia fixa do dispositivo e nunca chega a zero. */
static long alsa_queued(void) {
    snd_pcm_sframes_t av = snd_pcm_avail(pcm);
    if (av < 0) return 0;                       /* XRUN ou SETUP: nada pendente */
    long q = (long)a_buf_frames - (long)av;
    return q < 0 ? 0 : q;
}
static void alsa_drop(void) { snd_pcm_drop(pcm); snd_pcm_prepare(pcm); }
static void alsa_start(void) { if (snd_pcm_state(pcm) == SND_PCM_STATE_PREPARED && alsa_queued() > 0) snd_pcm_start(pcm); }
static long alsa_rewind(long want) {
    if (snd_pcm_state(pcm) != SND_PCM_STATE_RUNNING) return 0;
    snd_pcm_sframes_t rw = snd_pcm_rewindable(pcm);
    if (rw < 0) return -1;
    if (rw > want) rw = want;
    if (rw <= 0) return 0;
    snd_pcm_sframes_t r = snd_pcm_rewind(pcm, (snd_pcm_uframes_t)rw);
    return r < 0 ? -1 : (long)r;
}
static long alsa_delay(void) { snd_pcm_sframes_t d = 0; return snd_pcm_delay(pcm, &d) < 0 ? -1 : (long)d; }
static const Audio audio_alsa = { alsa_open, alsa_write, alsa_queued, alsa_drop, alsa_start, alsa_delay, alsa_rewind };

/* --- simulado: consome em tempo real, para testar marcas/parada sem placa de som --- */
static double s_t0; static long s_queued;
static void sim_update(void) {
    double now = now_ms();
    if (s_queued > 0) {
        long pl = (long)((now - s_t0) * RATE_HZ / 1000.0);
        if (pl >= s_queued) { s_queued = 0; s_t0 = now; } else { s_queued -= pl; s_t0 += pl * 1000.0 / RATE_HZ; }
    } else s_t0 = now;
}
static int sim_open(void) { s_t0 = now_ms(); LOG("audio SIMULADO (buffer %d ms)", cfg_buffer_ms); return 0; }
static long sim_write(const int16_t *buf, long frames) {
    sim_update(); long cap = (long)cfg_buffer_ms * RATE_HZ / 1000, room = cap - s_queued;
    if (room <= 0) return 0;
    long n = frames < room ? frames : room;
    if (s_queued == 0) s_t0 = now_ms();
    s_queued += n; if (g_dump) fwrite(buf, 2, n, g_dump);
    return n;
}
static long sim_queued(void) { sim_update(); return (getenv("VZ_SIM_STUCK") && s_queued == 0 && s_t0 > 0) ? 441 : s_queued; }   /* VZ_SIM_STUCK simula plugin cuja contagem nunca zera */
static void sim_drop(void) { s_queued = 0; }
static void sim_start(void) { }
static long sim_rewind(long want) {
    sim_update(); if (want > s_queued) want = s_queued; if (want <= 0) return 0;
    if (getenv("VZ_SIM_NOREWIND")) return 0;                    /* simula plugin sem suporte */
    s_queued -= want;
    if (g_dump) { fflush(g_dump); long pos = ftell(g_dump); if (pos >= want * 2) { fseek(g_dump, pos - want * 2, SEEK_SET); if (ftruncate(fileno(g_dump), pos - want * 2)) {} } }
    return want;
}
static long sim_delay(void) { sim_update(); return s_queued; }
static const Audio audio_sim = { sim_open, sim_write, sim_queued, sim_drop, sim_start, sim_delay, sim_rewind };

/* ------------------------------------------------------------------ */
/* saida do protocolo                                                  */
/* ------------------------------------------------------------------ */
static pthread_mutex_t out_mtx = PTHREAD_MUTEX_INITIALIZER;
static void emit(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    pthread_mutex_lock(&out_mtx); vprintf(fmt, ap); fflush(stdout); pthread_mutex_unlock(&out_mtx);
    va_end(ap);
}
/* Cada SPEAK aceito precisa de exatamente um evento final (END ou STOP). g_live_id guarda o job
   cujo evento final ainda esta pendente; quem emite o evento final (a thread principal no STOP,
   ou o worker no fim natural) o faz sob st_mtx, entao nunca sai duplicado nem fora de ordem. */
static pthread_mutex_t st_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_live_id, g_next_id = 1;
static int emit_live(uint64_t id, int terminal, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    pthread_mutex_lock(&st_mtx);
    int ok = (g_live_id == id);
    if (ok) {
        pthread_mutex_lock(&out_mtx); vprintf(fmt, ap); fflush(stdout); pthread_mutex_unlock(&out_mtx);
        if (terminal) g_live_id = 0;
    }
    pthread_mutex_unlock(&st_mtx);
    va_end(ap); return ok;
}

/* ------------------------------------------------------------------ */
/* configuracoes vindas do Speech Dispatcher                           */
/* ------------------------------------------------------------------ */
typedef struct { int rate, pitch, volume; char punct[16]; char lang[16]; char voice[64]; } Settings;
static Settings g_set = { 0, 0, 0, "none", "pt", "" };
static pthread_mutex_t set_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_voice_name[128], g_voice_lang[16], g_engine_lang[128];

typedef struct { char *text; int msgtype; uint64_t gen, id; Settings set; } Job;
/* ---- "adocao" de falas repetidas ----------------------------------------------------------------
   O Orca manda varias mensagens curtas (enter, espaco, backspace, nomes de teclas) DUAS vezes, com um
   cancelamento no meio: SPEAK("enter") ... STOP ... SPEAK("enter"), a 50-150 ms uma da outra. Cortar e recomecar
   faz tocar um pedaco ("en") e depois "enter" inteiro. Aqui, ao receber o STOP de uma fala curta, o servidor e
   avisado na hora (evento STOP), mas o audio NAO e cortado de imediato: ha uma carencia (GraceMs). Se chegar
   a MESMA mensagem dentro dela, a fala em andamento continua e passa a valer como a nova (sem recomecar).
   Se chegar outra coisa, ou a carencia vencer, o audio e cortado com a descida suave de sempre. ------------ */
static atomic_ullong g_cur_id_a;                 /* job que o worker esta tocando (muda quando uma fala e adotada) */
#define CUR_ID() ((uint64_t)atomic_load(&g_cur_id_a))
static uint64_t g_alive_id;                      /* job aceito e ainda nao concluido pelo worker (sob st_mtx) */
static int g_begin_emitted;                      /* o evento BEGIN do job vivo ja saiu (sob st_mtx) */
static char g_live_text[512]; static int g_live_type, g_live_short; static Settings g_live_set;   /* ultimo SPEAK aceito */
static struct { int active; double deadline; } g_grace;                                           /* sob st_mtx */
static pthread_cond_t grace_cv = PTHREAD_COND_INITIALIZER;
static Job *g_deferred;                          /* fala nova aguardando o minimo de reproducao da tecla curta (sob st_mtx) */
static int same_settings(const Settings *a, const Settings *b) {
    return a->rate == b->rate && a->pitch == b->pitch && a->volume == b->volume && !strcmp(a->punct, b->punct) && !strcmp(a->lang, b->lang) && !strcmp(a->voice, b->voice);
}

static pthread_mutex_t q_mtx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t q_cv = PTHREAD_COND_INITIALIZER;
static Job *q_job; static int q_quit;
static atomic_ullong g_stop_gen;
static uint64_t g_cur_gen;
static int aborted(void) { return atomic_load(&g_stop_gen) != g_cur_gen; }

/* ------------------------------------------------------------------ */
/* SSML -> texto do motor                                              */
/* ------------------------------------------------------------------ */
typedef struct { char *b; size_t n, cap; } Buf;
static void bput(Buf *B, const char *s, size_t n) {
    if (B->n + n + 1 > B->cap) { B->cap = (B->n + n + 1) * 2; B->b = xrealloc(B->b, B->cap); }
    memcpy(B->b + B->n, s, n); B->n += n; B->b[B->n] = 0;
}
static void bputs(Buf *B, const char *s) { bput(B, s, strlen(s)); }
static const char *attr(const char *tag, const char *name, char *out, size_t cap) {
    char pat[40]; snprintf(pat, sizeof pat, "%s=", name);
    const char *p = strstr(tag, pat); if (!p) return NULL;
    p += strlen(pat); char q = *p; if (q != '"' && q != '\'') return NULL; p++;
    const char *e = strchr(p, q); if (!e) return NULL;
    size_t n = (size_t)(e - p); if (n >= cap) n = cap - 1; memcpy(out, p, n); out[n] = 0; return out;
}
static void put_cp(Buf *B, uint32_t c) {
    char u[4]; int n;
    if (c < 0x80) { u[0] = c; n = 1; } else if (c < 0x800) { u[0] = 0xC0 | (c >> 6); u[1] = 0x80 | (c & 63); n = 2; }
    else if (c < 0x10000) { u[0] = 0xE0 | (c >> 12); u[1] = 0x80 | ((c >> 6) & 63); u[2] = 0x80 | (c & 63); n = 3; }
    else { return; }
    bput(B, u, n);
}
#include "vztext.h"

/* ------------------------------------------------------------------ */
/* estado da fala em reproducao (so a thread worker mexe nisto)        */
/* ------------------------------------------------------------------ */
typedef struct { long pos; int id; } Mk;
static Mk g_mks[2048]; static int g_mk_n, g_mk_next;
static long g_job_frames; static char **g_names; static int g_nnames;
static int g_dflt_rate = 100, g_dflt_pitch = 100, g_dflt_volume = 80;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int map_up(int v, int dflt, int lo, int hi) {   /* v em -100..100, 0 = padrao do motor */
    return v <= 0 ? dflt + (int)((long)v * (dflt - lo) / 100) : dflt + (int)((long)v * (hi - dflt) / 100);
}
static pthread_mutex_t audio_mtx = PTHREAD_MUTEX_INITIALIZER;
static double g_t_first_audio;
static atomic_llong g_play_start_us;                /* copia atomica de g_t_first_audio (em us) para outras threads lerem */

/* ================================================================================================
   Modo "stream": o fluxo de audio fica SEMPRE aberto e e alimentado por uma thread propria, que le de um
   anel (ring buffer) onde o motor deposita o audio. Entre as falas entra silencio, entao o dispositivo
   nunca para nem reinicia (sem estalo de partida/parada e sem o custo de reabrir o fluxo a cada fala).
   Ao cancelar, o anel e descartado na hora, mas os proximos 6 ms de audio sao mantidos com uma descida
   suave ate zero (sem corte seco da onda). Depois de IdleMs sem fala o fluxo e fechado.
   ================================================================================================ */
#define RING_FRAMES 44100
#define FADE_FRAMES 132
#define FADEIN_FRAMES 66
static int16_t g_ring[RING_FRAMES]; static long rb_r, rb_count;
static uint64_t seq_pushed, seq_consumed_v;                 /* contadores de quadros de fala (sob rb_mtx) */
static atomic_ullong a_seq_consumed, a_dev_written;
static pthread_mutex_t rb_mtx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t rb_cv = PTHREAD_COND_INITIALIZER;
static int16_t g_fade[FADE_FRAMES]; static long g_fade_n, g_fade_pos;
typedef struct { uint64_t seq, dev; long n; } Seg;
static Seg g_seg[512]; static unsigned long g_seg_head;
static uint64_t g_job_seq0;

static atomic_int g_cut_req, g_m_pend, g_m_cache; static double g_m_recv, g_m_begin, g_m_send, g_m_pcm1, g_m_stop, g_m_cut;
#define HIST 8192
static int16_t a_hist[HIST];                               /* ultimos quadros escritos no dispositivo, indexados pela posicao absoluta */
static void hist_put(const int16_t *b, long n, unsigned long long dev) { for (long i = 0; i < n; i++) a_hist[(dev + (unsigned long long)i) % HIST] = b[i]; }
static void pump_stream_fwd(void);
static int rb_push(const int16_t *s, long frames) {
    pthread_mutex_lock(&rb_mtx);
    while (frames > 0) {
        if (aborted()) { pthread_mutex_unlock(&rb_mtx); return -1; }     /* conferido SOB o mutex: ver rb_cancel_fade */
        long space = RING_FRAMES - rb_count;
        if (space <= 0) {                                          /* anel cheio: o motor esta bem a frente da reproducao */
            pthread_mutex_unlock(&rb_mtx);
            pump_stream_fwd(); usleep(2000);                      /* enquanto espera, continua disparando as marcas no tempo certo */
            pthread_mutex_lock(&rb_mtx); continue;
        }
        long n = frames < space ? frames : space, w = (rb_r + rb_count) % RING_FRAMES;
        for (long i = 0; i < n; i++) g_ring[(w + i) % RING_FRAMES] = s[i];
        rb_count += n; seq_pushed += n; s += n; frames -= n;
        pthread_cond_broadcast(&rb_cv);
    }
    pthread_mutex_unlock(&rb_mtx); return 0;
}
static void rb_cancel_fade(void) {       /* chamar DEPOIS de incrementar g_stop_gen */
    pthread_mutex_lock(&rb_mtx);
    long n = rb_count < FADE_FRAMES ? rb_count : FADE_FRAMES;
    if (g_fade_pos >= g_fade_n && n > 0) {
        for (long i = 0; i < n; i++) g_fade[i] = (int16_t)(g_ring[(rb_r + i) % RING_FRAMES] * (double)(n - 1 - i) / (double)n);
        g_fade_n = n; g_fade_pos = 0;
    }
    seq_consumed_v = seq_pushed; atomic_store(&a_seq_consumed, seq_consumed_v);
    rb_r = 0; rb_count = 0; g_m_cut = now_ms(); atomic_store(&g_cut_req, 1);     /* a thread de audio recua o fim da fila do dispositivo */
    pthread_cond_broadcast(&rb_cv);
    pthread_mutex_unlock(&rb_mtx);
}
static int g_quit_audio, g_rewind_dead;
static void cv_wait_ms(long ms) {                           /* espera no rb_cv: acorda na hora quando chega fala */
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += (ms % 1000) * 1000000L; ts.tv_sec += ms / 1000; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&rb_mtx); pthread_cond_timedwait(&rb_cv, &rb_mtx, &ts); pthread_mutex_unlock(&rb_mtx);
}
/* recua o fim da fila do dispositivo (so a thread de audio chama). Detecta em tempo de execucao se o plugin suporta. */
static long dev_rewind(long want) {
    static int zeros, okc;
    if (!cfg_rewind || g_rewind_dead || want <= 0) return 0;
    pthread_mutex_lock(&audio_mtx); long r = audio->rewind(want); pthread_mutex_unlock(&audio_mtx);
    if (r > 0) { atomic_fetch_sub(&a_dev_written, (unsigned long long)r); zeros = 0; if (!okc++) LOG("rewind do dispositivo: FUNCIONA (recuou %ld quadros)", r); return r; }
    if (want >= 100 && ++zeros >= 6) { g_rewind_dead = 1; LOG("rewind do dispositivo: NAO suportado por este plugin/dispositivo; usando o modo classico (sem perda)"); }
    else if (r < 0 && ++zeros >= 6) { g_rewind_dead = 1; LOG("rewind do dispositivo: erros repetidos; desligado"); }
    return 0;
}
/* sem permissao direta, pede ao RTKit (o mesmo servico que o PipeWire usa) por D-Bus, via busctl */
static int try_rtkit(int prio) {
    struct rlimit rl = { 200000, 200000 }; setrlimit(RLIMIT_RTTIME, &rl);       /* o RTKit exige um limite de CPU continua em tempo real */
    long tid = (long)syscall(SYS_gettid); char ts[32], ps[16]; snprintf(ts, sizeof ts, "%ld", tid); snprintf(ps, sizeof ps, "%d", prio);
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR); if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); }    /* stdout e o protocolo: nunca herdar */
        execl("/usr/bin/busctl", "busctl", "--system", "call", "org.freedesktop.RealtimeKit1", "/org/freedesktop/RealtimeKit1",
               "org.freedesktop.RealtimeKit1", "MakeThreadRealtime", "tu", ts, ps, (char *)NULL);
        _exit(127);
    }
    int st = 0; waitpid(pid, &st, 0);
    int pol = sched_getscheduler((pid_t)tid) & ~SCHED_RESET_ON_FORK;
    return (pol == SCHED_FIFO || pol == SCHED_RR) ? 0 : -1;
}
/* estado local da thread de audio */
typedef struct {
    int16_t pend[4096]; long pend_n, pend_pos, silence, sil_tail, gap_sil;
    int running, pend_sil, had_speech;
    long chunk, target, idle_frames, keep;
} AT;
static int g_dly_pending = 0;
static void audio_rt_setup(void) {
    if (cfg_rtprio <= 0) return;
    struct sched_param sp; memset(&sp, 0, sizeof sp); sp.sched_priority = cfg_rtprio;
    int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (e) {
        int rk = try_rtkit(cfg_rtprio);
        LOG("thread de audio em tempo real: SCHED_FIFO direto recusado (%s); via RTKit: %s", strerror(e), rk == 0 ? "ATIVO" : "indisponivel (segue em prioridade normal)");
    } else LOG("thread de audio em tempo real (SCHED_FIFO %d): ATIVO", cfg_rtprio);
}
/* barge-in: tira da fila do dispositivo o que ainda nao tocou e prepara a descida suave */
static void at_handle_cut(AT *s) {
    pthread_mutex_lock(&audio_mtx); long q = audio->queued(); pthread_mutex_unlock(&audio_mtx);
    long r = q > s->keep + 22 ? dev_rewind(q - s->keep) : 0;
    if (r <= 0) { LOG("CORTE: sem recuo; a fila do dispositivo ainda tem %.1f ms a tocar (+ descida)", q * 1000.0 / RATE_HZ); return; }
    unsigned long long W = atomic_load(&a_dev_written); long n = r < FADE_FRAMES ? r : FADE_FRAMES;
    pthread_mutex_lock(&rb_mtx);
    for (long i = 0; i < n; i++) g_fade[i] = (int16_t)(a_hist[(W + (unsigned long long)i) % HIST] * (double)(n - 1 - i) / (double)n);
    g_fade_n = n; g_fade_pos = 0; pthread_mutex_unlock(&rb_mtx);
    s->pend_pos = s->pend_n = 0; s->sil_tail = 0; s->pend_sil = 0;
    LOG("CORTE: audio parado em %.1f ms apos o STOP (recuou %.1f ms da fila; restam %.1f ms + descida de %.1f ms; pedido de corte ha %.1f ms)",
        g_m_stop ? now_ms() - g_m_stop : -1.0, r * 1000.0 / RATE_HZ, s->keep * 1000.0 / RATE_HZ, n * 1000.0 / RATE_HZ, now_ms() - g_m_cut);
}
/* escreve no dispositivo o que sobrou da rodada anterior */
static void at_write_pending(AT *s) {
    pthread_mutex_lock(&audio_mtx); long w = audio->write(s->pend + s->pend_pos, s->pend_n - s->pend_pos); if (w > 0) audio->start(); pthread_mutex_unlock(&audio_mtx);
    if (w <= 0) { usleep(1500); return; }
    if (g_dly_pending && !s->pend_sil) {
        g_dly_pending = 0; pthread_mutex_lock(&audio_mtx); long dq = audio->queued(), dd = audio->delay(); pthread_mutex_unlock(&audio_mtx);
        if (dd >= 0) LOG("DISPOSITIVO: atraso ate a placa %.1f ms (fila nossa %.1f ms; plugin/placa %.1f ms)", dd * 1000.0 / RATE_HZ, dq * 1000.0 / RATE_HZ, (dd - dq) * 1000.0 / RATE_HZ);
    }
    hist_put(s->pend + s->pend_pos, w, atomic_load(&a_dev_written));
    s->pend_pos += w; atomic_fetch_add(&a_dev_written, (unsigned long long)w);
    if (s->pend_sil) { s->sil_tail += w; s->gap_sil += w; } else s->sil_tail = 0;
}
/* fala chegou sobre silencio ja enfileirado: recua o silencio. Devolve a fila (q) atualizada */
static long at_rewind_silence(AT *s, long q) {
    pthread_mutex_lock(&rb_mtx); int urgent = rb_count > 0 || g_fade_pos < g_fade_n; pthread_mutex_unlock(&rb_mtx);
    if (urgent && s->sil_tail > 0 && q > s->keep + 22) {
        long r = s->sil_tail < q - s->keep ? s->sil_tail : q - s->keep;
        if (r >= 44 && (r = dev_rewind(r)) > 0) { s->sil_tail -= r; s->gap_sil = s->gap_sil > r ? s->gap_sil - r : 0; q -= r; }
    }
    return q;
}
/* tira ate "want" quadros da descida suave ou do anel para s->pend. Devolve -1 se um corte chegou agora */
static long at_take(AT *s, long want, int *is_speech) {
    long n = 0; *is_speech = 0;
    pthread_mutex_lock(&rb_mtx);
    if (atomic_load(&g_cut_req)) { pthread_mutex_unlock(&rb_mtx); return -1; }   /* corte chegou agora: trata antes de consumir */
    if (g_fade_pos < g_fade_n) {
        n = g_fade_n - g_fade_pos; if (n > want) n = want;
        memcpy(s->pend, g_fade + g_fade_pos, (size_t)n * 2); g_fade_pos += n;
    } else if (rb_count > 0) {
        n = rb_count < want ? rb_count : want; *is_speech = 1;
        for (long i = 0; i < n; i++) s->pend[i] = g_ring[(rb_r + i) % RING_FRAMES];
        Seg *sg = &g_seg[g_seg_head % 512]; g_seg_head++; sg->seq = seq_consumed_v; sg->dev = atomic_load(&a_dev_written); sg->n = n;
        rb_r = (rb_r + n) % RING_FRAMES; rb_count -= n; seq_consumed_v += (uint64_t)n; atomic_store(&a_seq_consumed, seq_consumed_v);
        pthread_cond_broadcast(&rb_cv);
    }
    pthread_mutex_unlock(&rb_mtx);
    return n;
}
/* acabou de entrar fala no pend: registra intervalo/lacuna e a latencia da primeira fala */
static void at_note_speech(AT *s, long q) {
    if (s->had_speech && s->gap_sil > 0 && s->gap_sil < RATE_HZ / 2) {
        if (atomic_load(&g_m_pend)) LOG("INTERVALO: %.1f ms entre o fim da fala anterior e esta (inclui as suas pausas)", s->gap_sil * 1000.0 / RATE_HZ);
        else LOG("LACUNA: %.1f ms de silencio no MEIO da fala (faltou dado do motor)", s->gap_sil * 1000.0 / RATE_HZ);
    }
    s->had_speech = 1; s->gap_sil = 0;
    if (atomic_exchange(&g_m_pend, 0)) {
        double t = now_ms(); g_dly_pending = 1;
        LOG("LAT total=%.1f ms | recv->inicio=%.1f inicio->envio=%.1f envio->1oPCM=%.1f 1oPCM->fila=%.1f | fila_antes=%.1f ms%s",
            t - g_m_recv, g_m_begin - g_m_recv, g_m_send - g_m_begin, g_m_pcm1 - g_m_send, t - g_m_pcm1, q * 1000.0 / RATE_HZ, atomic_load(&g_m_cache) ? " | CACHE" : "");
    }
}
static void *audio_thread(void *arg) {
    (void)arg; audio_rt_setup();
    static AT st; AT *s = &st; memset(s, 0, sizeof *s);
    s->chunk = (long)RATE_HZ * 15 / 1000; s->target = (long)RATE_HZ * cfg_queue_ms / 1000;
    s->idle_frames = (long)RATE_HZ * cfg_idle_ms / 1000; s->keep = (long)RATE_HZ * 3 / 1000;
    for (;;) {
        pthread_mutex_lock(&rb_mtx);
        while (!s->running && s->pend_pos >= s->pend_n && rb_count == 0 && g_fade_pos >= g_fade_n && !g_quit_audio && !atomic_load(&g_cut_req)) pthread_cond_wait(&rb_cv, &rb_mtx);
        int quit = g_quit_audio; int cut = atomic_exchange(&g_cut_req, 0); pthread_mutex_unlock(&rb_mtx);
        if (quit) break;
        if (!s->running) { s->running = 1; s->silence = 0; s->sil_tail = s->gap_sil = 0; s->had_speech = 0; LOG("fluxo de audio ligado"); }
        if (cut) at_handle_cut(s);
        if (s->pend_pos < s->pend_n) { at_write_pending(s); continue; }
        pthread_mutex_lock(&audio_mtx); long q = audio->queued(); pthread_mutex_unlock(&audio_mtx);
        q = at_rewind_silence(s, q);
        long want = s->target - q;
        if (want < s->chunk) { cv_wait_ms((s->chunk - want) * 1000 / RATE_HZ + 1); continue; }
        if (want > 4096) want = 4096;
        int is_speech; long n = at_take(s, want, &is_speech);
        if (n < 0) continue;
        if (n > 0) { s->silence = 0; s->pend_sil = 0; if (is_speech) at_note_speech(s, q); }
        else {
            if (s->silence + want > s->idle_frames) {                 /* ocioso: fecha o fluxo ate a proxima fala */
                pthread_mutex_lock(&audio_mtx); audio->drop(); pthread_mutex_unlock(&audio_mtx);
                s->running = 0; s->silence = 0; LOG("fluxo de audio desligado (ocioso)"); continue;
            }
            memset(s->pend, 0, (size_t)want * 2); n = want; s->silence += n; s->pend_sil = 1;
        }
        s->pend_n = n; s->pend_pos = 0;
    }
    return NULL;
}
static uint64_t dev_played(void) {
    pthread_mutex_lock(&audio_mtx); long q = audio->queued(); pthread_mutex_unlock(&audio_mtx);
    unsigned long long w = atomic_load(&a_dev_written); return w > (unsigned long long)q ? w - (unsigned long long)q : 0;
}
static int dev_pos_of(uint64_t seq, uint64_t *dev) {    /* posicao no dispositivo do quadro de fala 'seq'; 0 se ainda nao consumido */
    int found = 0;
    pthread_mutex_lock(&rb_mtx);
    unsigned long total = g_seg_head < 512 ? g_seg_head : 512;
    for (unsigned long k = 0; k < total; k++) {
        Seg *sg = &g_seg[(g_seg_head - 1 - k) % 512];
        if (seq >= sg->seq && seq < sg->seq + (uint64_t)sg->n) { *dev = sg->dev + (seq - sg->seq); found = 1; break; }
        if (sg->seq + (uint64_t)sg->n <= seq) break;
    }
    pthread_mutex_unlock(&rb_mtx); return found;
}
/* PAUSE (protocolo do Speech Dispatcher, igual ao RHVoice/ibmtts): continua ate a proxima marca de indice, para ali e avisa
   "704 PAUSE"; o servidor retoma refalando a partir da ultima marca. Sem mais marcas, a fala termina normalmente (702). */
static atomic_int g_pause_req;
static void do_cut(void);
static void pause_at_mark(void) {
    pthread_mutex_lock(&st_mtx);
    if (atomic_exchange(&g_pause_req, 0) && g_live_id && g_live_id == CUR_ID()) {
        g_grace.active = 0;
        if (g_deferred) { free(g_deferred->text); free(g_deferred); g_deferred = NULL; }
        do_cut();
        emit("704 PAUSE\n"); g_live_id = 0;
        LOG("PAUSE: fala parada na marca de indice");
    }
    pthread_mutex_unlock(&st_mtx);
}
static void pump_stream(void) {
    if (g_mk_next >= g_mk_n) return;
    uint64_t played = dev_played();
    while (g_mk_next < g_mk_n) {
        uint64_t mseq = g_job_seq0 + (uint64_t)g_mks[g_mk_next].pos, dp;
        if (mseq >= atomic_load(&a_seq_consumed)) break;
        if (dev_pos_of(mseq, &dp) && played < dp) break;
        int id = g_mks[g_mk_next++].id;
        if (id >= 1 && id <= g_nnames) { LOG("marca '%s'", g_names[id-1]); emit_live(CUR_ID(), 0, "700-%s\n700 INDEX MARK\n", g_names[id-1]); if (atomic_load(&g_pause_req)) { pause_at_mark(); return; } }
    }
}
static int write_pcm_stream(const uint8_t *buf, size_t bytes) {
    long frames = (long)(bytes / 2); static int16_t tmp[4096];
    const int16_t *s = (const int16_t *)buf;
    if (frames > 4096) frames = 4096;
    if (g_job_frames < FADEIN_FRAMES) {                       /* entrada suave nos primeiros 3 ms da fala */
        for (long i = 0; i < frames; i++) { long k = g_job_frames + i; tmp[i] = k < FADEIN_FRAMES ? (int16_t)(s[i] * (double)k / FADEIN_FRAMES) : s[i]; }
        s = tmp;
    }
    if (rb_push(s, frames) < 0) return -1;
    if (g_job_frames == 0) { g_t_first_audio = now_ms(); atomic_store(&g_play_start_us, (long long)(g_t_first_audio * 1000.0)); }
    g_job_frames += frames;
    pump_stream();
    return 0;
}
static void wait_end_stream(void) {
    uint64_t end_seq = g_job_seq0 + (uint64_t)g_job_frames; double deadline = 0;
    if (g_job_frames == 0) return;
    while (!aborted()) {
        pump_stream();
        if (atomic_load(&a_seq_consumed) >= end_seq) {
            uint64_t dp, played = dev_played();
            int f = dev_pos_of(end_seq - 1, &dp); dp += 1;
            if (!f || played + (uint64_t)((long)RATE_HZ * cfg_end_lead_ms / 1000) >= dp) break;   /* EndLeadMs: avisa o fim um pouco antes do ultimo quadro tocar */
            if (deadline == 0) deadline = now_ms() + (double)(dp - played) * 1000.0 / RATE_HZ + 250.0;
            else if (now_ms() > deadline) { LOG("AVISO: o dispositivo nao confirmou o fim do audio; encerrando pelo prazo de seguranca"); break; }
        }
        usleep(3000);
    }
}
static void pump_stream_fwd(void) { pump_stream(); }
static void flush_marks_stream(void) {
    while (g_mk_next < g_mk_n) {
        int id = g_mks[g_mk_next++].id;
        if (id >= 1 && id <= g_nnames) emit_live(CUR_ID(), 0, "700-%s\n700 INDEX MARK\n", g_names[id-1]);
    }
}
static int visible_len(const char *s) {     /* conta caracteres fora de <tags>, entidades contam 1 */
    int n = 0, in = 0;
    for (; *s; s++) { if (*s == '<') in = 1; else if (*s == '>') in = 0; else if (!in && ((unsigned char)*s & 0xC0) != 0x80) n++; }
    return n;
}


/* ================================================================================================
   Ponte com o processo do motor + supervisor.
   Estados: STARTING (subindo), UP (pronto), DOWN (caiu; reiniciando), DEAD (caiu vezes demais; so voz de reserva).
   Regras de ouro: o modulo nunca bloqueia no motor sem prazo; se o motor falhar, o modulo o mata, registra um
   relatorio, avisa o usuario por voz e o reinicia, falando com a voz de reserva nesse intervalo.
   ================================================================================================ */
enum { HS_STARTING = 0, HS_UP, HS_DOWN, HS_DEAD };
static struct { pid_t pid; int fd; int state; WReader rd; } H = { -1, -1, HS_STARTING, { 0 } };
static pthread_mutex_t host_mtx = PTHREAD_MUTEX_INITIALIZER, host_send_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sup_cv = PTHREAD_COND_INITIALIZER;
static char g_notice[256];                          /* aviso falado pendente (sob host_mtx) */
static WReady g_ready; static int g_have_ready;
static const char *g_argv0, *g_cfg_path;
static int g_host_starts;
static double g_ping_at, g_pong_deadline;           /* so a thread worker */

static pthread_mutex_t init_mtx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t init_cv = PTHREAD_COND_INITIALIZER;
static int init_audio, init_host; static char init_msg[512];
static void init_audio_done(int st, const char *msg) {
    pthread_mutex_lock(&init_mtx); init_audio = st; if (st < 0) snprintf(init_msg, sizeof init_msg, "%s", msg); pthread_cond_broadcast(&init_cv); pthread_mutex_unlock(&init_mtx);
}
static void init_host_done(int st, const char *msg) {
    pthread_mutex_lock(&init_mtx); init_host = st; if (init_audio >= 0) snprintf(init_msg, sizeof init_msg, "%s", msg); pthread_cond_broadcast(&init_cv); pthread_mutex_unlock(&init_mtx);
}

static int host_is_up(void) { pthread_mutex_lock(&host_mtx); int u = H.state == HS_UP; pthread_mutex_unlock(&host_mtx); return u; }
static void set_notice(const char *s) {
    if (!cfg_announce) return;
    pthread_mutex_lock(&host_mtx); snprintf(g_notice, sizeof g_notice, "%s", s); pthread_mutex_unlock(&host_mtx);
}
static int take_notice(char *out, size_t cap) {
    pthread_mutex_lock(&host_mtx); int has = g_notice[0] != 0;
    if (has) { snprintf(out, cap, "%s", g_notice); g_notice[0] = 0; }
    pthread_mutex_unlock(&host_mtx); return has;
}

/* envia ao motor; devolve <0 se nao ha motor ou o envio falhou. Seguro entre threads. */
static int host_send(uint32_t type, uint64_t id, const void *a, size_t na, const void *b, size_t nb) {
    int r = -1;
    pthread_mutex_lock(&host_send_mtx);
    pthread_mutex_lock(&host_mtx); int fd = (H.state == HS_UP) ? H.fd : -1; pthread_mutex_unlock(&host_mtx);
    if (fd >= 0) r = wire_send(fd, type, id, a, na, b, nb, 500);
    pthread_mutex_unlock(&host_send_mtx);
    return r;
}

static int host_spawn(pid_t *pid_out, int *fd_out) {
    int sv[2]; if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0) return -1;
    int hi = fcntl(sv[1], F_DUPFD_CLOEXEC, 10); if (hi < 0) { close(sv[0]); close(sv[1]); return -1; }     /* nunca cai em 0..3 */
    close(sv[1]); sv[1] = hi;
    char exe[4096]; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) exe[n] = 0; else snprintf(exe, sizeof exe, "%s", g_argv0);
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);          /* o stdout do modulo e o protocolo do servidor */
    posix_spawn_file_actions_adddup2(&fa, sv[1], 3);
    char *argv[] = { exe, (char *)"--host", (char *)"3", (char *)(g_cfg_path ? g_cfg_path : "-"), NULL };
    pid_t pid; int rc = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa); close(sv[1]);
    if (rc != 0) { close(sv[0]); errno = rc; return -1; }
    fcntl(sv[0], F_SETFL, O_NONBLOCK);
    *pid_out = pid; *fd_out = sv[0]; return 0;
}

/* 0 ok | -1 socket fechou | -2 o motor relatou erro | -3 tempo esgotado */
static int host_wait_ready(int fd, WReader *rd, int timeout_ms, WReady *out) {
    double t0 = now_ms();
    for (;;) {
        WHdr h; const uint8_t *p; int rc;
        while ((rc = wr_next(rd, &h, &p)) == 1) {
            if (h.type == W_READY && h.len >= sizeof(WReady)) { memcpy(out, p, sizeof *out); wr_consume(rd, &h); return out->ok ? 0 : -2; }
            wr_consume(rd, &h);
        }
        if (rc < 0) return -1;
        double rem = timeout_ms - (now_ms() - t0); if (rem <= 0) return -3;
        if (wr_fill(rd, fd, rem > 100 ? 100 : (int)rem) < 0) return -1;
    }
}

static void describe_status(int st, char *out, size_t cap) {
    if (WIFSIGNALED(st)) snprintf(out, cap, "morto pelo sinal %d (%s)", WTERMSIG(st), strsignal(WTERMSIG(st)));
    else if (WIFEXITED(st)) snprintf(out, cap, "saiu com codigo %d", WEXITSTATUS(st));
    else snprintf(out, cap, "estado desconhecido");
}

/* relatorio de falha: motivo, estado do processo, relatorio do host (se houver) e o gravador de voo do modulo */
static void prune_reports(void) {
    DIR *d = opendir(cfg_crashdir); if (!d) return;
    char names[64][260]; int n = 0; struct dirent *e;
    while ((e = readdir(d)) && n < 64) if (!strncmp(e->d_name, "crash-", 6)) snprintf(names[n++], 260, "%s", e->d_name);
    closedir(d);
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (strcmp(names[i], names[j]) > 0) { char t[260]; memcpy(t, names[i], 260); memcpy(names[i], names[j], 260); memcpy(names[j], t, 260); }
    for (int i = 0; i < n - 5; i++) { char p[4400]; snprintf(p, sizeof p, "%s/%.255s", cfg_crashdir, names[i]); unlink(p); }
}
static void write_crash_report(const char *reason, const char *status) {
    mkdir(cfg_crashdir, 0700);
    char path[4400]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    snprintf(path, sizeof path, "%s/crash-%04d%02d%02d-%02d%02d%02d.txt", cfg_crashdir, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd < 0) return;
    dprintf(fd, "Relatorio de falha do Vocalizer (versao %s)\nmotivo: %s\nestado do processo do motor: %s\n\n", VZ_VERSION, reason, status);
    char hp[4400]; snprintf(hp, sizeof hp, "%s/host-last-crash.txt", cfg_crashdir);
    int hf = open(hp, O_RDONLY);
    if (hf >= 0) {
        char buf[4096]; ssize_t n, total = 0; dprintf(fd, "--- relatorio escrito pelo processo do motor ---\n");
        while ((n = read(hf, buf, sizeof buf)) > 0) { ssize_t w = write(fd, buf, (size_t)n); (void)w; total += n; }
        if (!total) dprintf(fd, "(vazio: o motor foi encerrado sem chance de escrever, por exemplo travou e foi morto pelo vigia)\n");
        close(hf);
    }
    dprintf(fd, "\n--- gravador de voo do modulo (ultimos eventos) ---\n"); fr_dump_fd(fd);
    close(fd); prune_reports(); LOG("relatorio de falha gravado em %s", path);
}

/* o motor falhou: mata, recolhe o estado, grava o relatorio, avisa e acorda o supervisor. Idempotente. */
static void host_mark_failed(const char *why) {
    pthread_mutex_lock(&host_send_mtx); pthread_mutex_lock(&host_mtx);
    if (H.state != HS_UP) { pthread_mutex_unlock(&host_mtx); pthread_mutex_unlock(&host_send_mtx); return; }
    pid_t pid = H.pid; int fd = H.fd; H.state = HS_DOWN; H.pid = -1; H.fd = -1; wr_free(&H.rd);
    pthread_mutex_unlock(&host_mtx); pthread_mutex_unlock(&host_send_mtx);
    kill(pid, SIGKILL); int st = 0; waitpid(pid, &st, 0); close(fd);
    g_pong_deadline = 0;                         /* prazo de PING do motor que morreu nao vale para o proximo */
    char sb[96]; describe_status(st, sb, sizeof sb);
    LOG("PROCESSO DO MOTOR FALHOU: %s | %s", why, sb);
    write_crash_report(why, sb);
    set_notice("A voz Vocalizer parou de responder. Usando a voz de reserva.");
    pthread_mutex_lock(&host_mtx); pthread_cond_broadcast(&sup_cv); pthread_mutex_unlock(&host_mtx);
}

static void *supervisor_thread(void *arg) {
    (void)arg; double fails[32]; unsigned nf = 0; int first = 1;
    for (;;) {
        pid_t pid = -1; int fd = -1; WReader rd; memset(&rd, 0, sizeof rd); WReady rdy; memset(&rdy, 0, sizeof rdy);
        pthread_mutex_lock(&host_mtx); H.state = HS_STARTING; pthread_mutex_unlock(&host_mtx);
        int rc = -9; char why[400] = "";
        if (host_spawn(&pid, &fd) == 0) {
            rc = host_wait_ready(fd, &rd, cfg_start_ms, &rdy);
            if (rc == 0) {
                pthread_mutex_lock(&host_mtx);
                H.pid = pid; H.fd = fd; H.rd = rd; g_ready = rdy; g_have_ready = 1;
                g_dflt_rate = rdy.d_rate; g_dflt_pitch = rdy.d_pitch; g_dflt_volume = rdy.d_vol;
                snprintf(g_voice_name, sizeof g_voice_name, "%s", rdy.voice); snprintf(g_voice_lang, sizeof g_voice_lang, "%s", rdy.lang);
                H.state = HS_UP; g_host_starts++; pthread_mutex_unlock(&host_mtx);
                LOG("processo do motor pronto (pid %d): voz %s (%s) | %s", (int)pid, rdy.voice, rdy.lang, rdy.msg);
                if (first) { char m[300]; snprintf(m, sizeof m, "Vocalizer pronto: voz %s (%s)", rdy.voice, rdy.lang); init_host_done(1, m); first = 0; }
                else set_notice("Voz Vocalizer restaurada.");
                pthread_mutex_lock(&host_mtx); while (H.state == HS_UP) pthread_cond_wait(&sup_cv, &host_mtx); pthread_mutex_unlock(&host_mtx);
            } else {
                snprintf(why, sizeof why, "%s", rc == -2 ? rdy.msg : rc == -3 ? "o motor nao ficou pronto a tempo" : "o motor encerrou durante a inicializacao");
                kill(pid, SIGKILL); int st = 0; waitpid(pid, &st, 0); close(fd); wr_free(&rd);
                char sb[96]; describe_status(st, sb, sizeof sb); LOG("o motor nao iniciou: %s | %s", why, sb);
                write_crash_report(why, sb);
            }
        } else { snprintf(why, sizeof why, "nao consegui iniciar o processo do motor (%s)", strerror(errno)); LOG("%s", why); }
        if (first && rc != 0) {
            char m[500]; snprintf(m, sizeof m, "Vocalizer indisponivel (voz de reserva ativa): %.300s", why); init_host_done(1, m); first = 0;
            set_notice("A voz Vocalizer não iniciou. Usando a voz de reserva. Veja o relatório de falha.");
        }
        double now = now_ms(); fails[nf++ % 32] = now; int recent = 0;
        for (int i = 0; i < 32 && (unsigned)i < nf; i++) if (now - fails[i] < cfg_restart_window_s * 1000.0) recent++;
        if (recent > cfg_restart_max) {
            pthread_mutex_lock(&host_mtx); H.state = HS_DEAD; pthread_mutex_unlock(&host_mtx);
            set_notice("A voz Vocalizer falhou várias vezes. Usando a voz de reserva até reiniciar o leitor de telas.");
            LOG("DISJUNTOR: %d falhas em %d s; o motor nao sera mais reiniciado nesta sessao", recent, cfg_restart_window_s);
            return NULL;
        }
        pthread_mutex_lock(&host_mtx); H.state = HS_DOWN; pthread_mutex_unlock(&host_mtx);
        int wait_ms = recent <= 1 ? 200 : recent == 2 ? 1500 : 5000;
        LOG("reiniciando o motor em %d ms (falha %d de %d permitidas na janela)", wait_ms, recent, cfg_restart_max);
        usleep((unsigned)wait_ms * 1000u);
    }
}

/* ---- escolha da voz: nome (synthesis_voice) > idioma pedido > voz padrao ---------------------------- */
static int g_job_vidx = -1;
static int lang_matches(const char *want, const char *bcp) {          /* want: "pt", "pt-BR", "es_ES"... ; bcp: "pt-BR" */
    char w[32]; size_t i = 0; for (; want[i] && i < 31; i++) w[i] = want[i] == '_' ? '-' : want[i]; w[i] = 0;
    if (!strcasecmp(w, bcp)) return 2;
    size_t ll = strcspn(w, "-"), bl = strcspn(bcp, "-");
    return ll && ll == bl && !strncasecmp(w, bcp, ll) ? 1 : 0;
}
static int pick_voice(const char *name, const char *lang) {
    int n = (int)g_ready.nvoices; if (!g_have_ready || n <= 0) return -1;
    if (n > W_MAXVOICES) n = W_MAXVOICES;
    int def = 0; for (int i = 0; i < n; i++) if (!strcmp(g_ready.vl[i].name, g_ready.voice)) def = i;
    if (name && name[0] && strcasecmp(name, "none")) {
        for (int i = 0; i < n; i++) if (!strcasecmp(g_ready.vl[i].name, name)) return i;
        size_t nl = strlen(name);
        for (int i = 0; i < n; i++) if (!strncasecmp(g_ready.vl[i].name, name, nl)) return i;
    }
    if (lang && lang[0]) {
        int best = -1, bs = 0;
        for (int i = 0; i < n; i++) { int s = lang_matches(lang, g_ready.vl[i].lang) * 2 + (i == def); if (lang_matches(lang, g_ready.vl[i].lang) && s > bs) { bs = s; best = i; } }
        if (best >= 0) return best;
    }
    return def;
}

/* ---- sintese pelo motor ---------------------------------------------------------------------------- */
enum { SY_OK, SY_ABORTED, SY_FAIL };
/* ---- cache de falas curtas (teclas/letras): guarda o PCM bruto do motor; acerto = zero sintese ---------- */
typedef struct { uint64_t h; char *text; int rate, pitch, vol, vidx; uint8_t *pcm; size_t n; uint64_t used; } CEnt;
static CEnt g_cache[1024]; static size_t g_cache_bytes; static uint64_t g_cache_tick, g_cache_hits, g_cache_miss;
static uint8_t g_cap[98304]; static size_t g_cap_n; static int g_cap_on, g_cap_bad;
static uint64_t cache_hash(const char *t, int r, int p, int v, int vi) {
    uint64_t h = 1469598103934665603ULL; for (; *t; t++) { h ^= (uint8_t)*t; h *= 1099511628211ULL; }
    h ^= (uint64_t)(r * 7 + p * 131 + v * 8191 + (vi + 2) * 65537); h *= 1099511628211ULL; return h;
}
static CEnt *cache_find(const char *t, int r, int p, int v, int vi) {
    uint64_t h = cache_hash(t, r, p, v, vi);
    for (int i = 0; i < cfg_pcm_cache; i++) { CEnt *e = &g_cache[i]; if (e->pcm && e->h == h && e->rate == r && e->pitch == p && e->vol == v && e->vidx == vi && !strcmp(e->text, t)) return e; }
    return NULL;
}
static void cache_store(const char *t, int r, int p, int v, int vi, const uint8_t *data, size_t n) {
    if (cache_find(t, r, p, v, vi)) return;
    CEnt *slot = NULL; for (int i = 0; i < cfg_pcm_cache; i++) { if (!g_cache[i].pcm) { slot = &g_cache[i]; break; } if (!slot || g_cache[i].used < slot->used) slot = &g_cache[i]; }
    if (!slot) return;
    if (slot->pcm) { g_cache_bytes -= slot->n; free(slot->pcm); free(slot->text); }
    slot->pcm = xmalloc(n); memcpy(slot->pcm, data, n); slot->text = xstrdup(t); slot->n = n; g_cache_bytes += n;
    slot->h = cache_hash(t, r, p, v, vi); slot->rate = r; slot->pitch = p; slot->vol = v; slot->vidx = vi; slot->used = ++g_cache_tick;
}
static int handle_pcm(const uint8_t *p, uint32_t len, long mark_base) {
    WPcm ph; if (len < sizeof ph) return -1; memcpy(&ph, p, sizeof ph);
    size_t need = sizeof ph + (size_t)ph.nmarks * sizeof(WMark) + ph.nbytes; if (need > len) return -1;
    const uint8_t *mk = p + sizeof ph;
    for (uint32_t i = 0; i < ph.nmarks && g_mk_n < 2048; i++) { WMark m; memcpy(&m, mk + i * sizeof m, sizeof m); g_mks[g_mk_n].pos = mark_base + (long)m.pos; g_mks[g_mk_n].id = (int)m.id; g_mk_n++; }
    if (!g_m_pcm1) g_m_pcm1 = now_ms();
    if (g_cap_on && !g_cap_bad) { if (ph.nmarks || g_cap_n + ph.nbytes > sizeof g_cap) g_cap_bad = 1; else { memcpy(g_cap + g_cap_n, mk + (size_t)ph.nmarks * sizeof(WMark), ph.nbytes); g_cap_n += ph.nbytes; } }
    if (ph.nbytes) return write_pcm_stream(mk + (size_t)ph.nmarks * sizeof(WMark), ph.nbytes);
    return 0;
}
static int host_synth(uint64_t jid, int rate, int pitch, int vol, const char *text, long mark_base, char *why, size_t wc) {
    pthread_mutex_lock(&host_mtx); int fd = H.state == HS_UP ? H.fd : -1; pthread_mutex_unlock(&host_mtx);
    if (fd < 0) { snprintf(why, wc, "processo do motor indisponivel"); return SY_FAIL; }
    WSpeak sp = { rate, pitch, vol, (uint32_t)strlen(text), g_job_vidx };
    int cacheable = cfg_pcm_cache > 0 && sp.textlen <= 48 && !strstr(text, "mrk=");
    if (cacheable) {
        CEnt *e = cache_find(text, rate, pitch, vol, g_job_vidx);
        if (e) {
            e->used = ++g_cache_tick; g_cache_hits++; atomic_store(&g_m_cache, 1);
            g_m_send = now_ms(); if (!g_m_pcm1) g_m_pcm1 = g_m_send;
            for (size_t o = 0; o < e->n; o += 2048) {
                if (aborted()) return SY_ABORTED;
                size_t c = e->n - o < 2048 ? e->n - o : 2048;
                if (write_pcm_stream(e->pcm + o, c) < 0) return SY_ABORTED;
            }
            if (!(g_cache_hits & 31)) LOG("cache de falas curtas: %llu acertos, %llu faltas, %zu KB", (unsigned long long)g_cache_hits, (unsigned long long)g_cache_miss, g_cache_bytes / 1024);
            return aborted() ? SY_ABORTED : SY_OK;
        }
        g_cache_miss++; g_cap_on = 1; g_cap_n = 0; g_cap_bad = 0;
    }
    g_m_send = now_ms();
    if (host_send(W_SPEAK, jid, &sp, sizeof sp, text, sp.textlen) < 0) { g_cap_on = 0; snprintf(why, wc, "nao consegui enviar o texto ao motor"); return SY_FAIL; }
    double waited = 0, t_abort = 0;
    for (;;) {
        WHdr h; const uint8_t *p; int rc;
        while ((rc = wr_next(&H.rd, &h, &p)) == 1) {
            waited = 0;
            if (h.type == W_PCM && h.id == jid) { if (!aborted()) handle_pcm(p, h.len, mark_base); }
            else if (h.type == W_DONE && h.id == jid && h.len >= sizeof(WDone)) {
                WDone d; memcpy(&d, p, sizeof d); wr_consume(&H.rd, &h);
                if (t_abort) LOG("o motor confirmou a parada em %.1f ms", now_ms() - t_abort);
                if (cacheable) { g_cap_on = 0; if (d.status == 0 && !g_cap_bad && g_cap_n > 0 && !aborted()) cache_store(text, rate, pitch, vol, g_job_vidx, g_cap, g_cap_n); }
                if (d.status == 2) LOG("o motor devolveu o erro 0x%x para esta fala (o motor continua vivo)", d.rc);
                return aborted() ? SY_ABORTED : SY_OK;
            } else if (h.type == W_PONG) g_pong_deadline = 0;
            wr_consume(&H.rd, &h);
        }
        if (rc < 0) { snprintf(why, wc, "mensagem invalida vinda do motor"); return SY_FAIL; }
        if (aborted()) { if (!t_abort) t_abort = now_ms(); else if (now_ms() - t_abort > 1500) { snprintf(why, wc, "o motor nao parou 1,5 s depois do STOP (travado)"); return SY_FAIL; } }
        int r = wr_fill(&H.rd, fd, 20);
        if (r < 0) { snprintf(why, wc, "o processo do motor encerrou durante a fala"); return SY_FAIL; }
        if (r == 0) { waited += 20; if (waited >= cfg_stall_ms) { snprintf(why, wc, "o motor ficou %d ms sem responder durante a fala (travado)", cfg_stall_ms); return SY_FAIL; } }
    }
}

/* com o motor ocioso: detecta morte e travamento antes da proxima fala (chamada pela thread worker) */
static void host_idle_check(void) {
    pthread_mutex_lock(&host_mtx); int up = H.state == HS_UP; pid_t pid = H.pid; int fd = H.fd; pthread_mutex_unlock(&host_mtx);
    if (!up) return;
    static pid_t ping_pid;                       /* o PING pendente pertence a este motor; motor novo comeca limpo */
    if (pid != ping_pid) { ping_pid = pid; g_ping_at = 0; g_pong_deadline = 0; }
    siginfo_t si; memset(&si, 0, sizeof si);
    if (waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid) { host_mark_failed("o processo do motor morreu enquanto ocioso"); return; }
    if (wr_fill(&H.rd, fd, 0) < 0) { host_mark_failed("o socket do motor fechou enquanto ocioso"); return; }
    WHdr h; const uint8_t *p;
    while (wr_next(&H.rd, &h, &p) == 1) { if (h.type == W_PONG) g_pong_deadline = 0; wr_consume(&H.rd, &h); }
    double now = now_ms();
    if (g_pong_deadline && now > g_pong_deadline) { g_pong_deadline = 0; host_mark_failed("o motor nao respondeu a verificacao de vida (travado)"); return; }
    if (!g_pong_deadline && now - g_ping_at > 2000) {
        static uint64_t seq; WPong pg; memset(&pg, 0, sizeof pg); pg.seq = ++seq;
        if (host_send(W_PING, 0, &pg, sizeof pg, NULL, 0) == 0) { g_ping_at = now; g_pong_deadline = now + 1500; }
    }
}

/* ================================================================================================
   Voz de reserva. Se o motor do Vocalizer estiver fora do ar, o modulo fala com o espeak-ng (processo separado
   que escreve um WAV de 22,05 kHz na saida padrao). Sem espeak-ng, toca dois bipes. Nunca fica mudo.
   ================================================================================================ */
static int g_fb_ok = -1;
static int fb_available(void) {
    if (g_fb_ok >= 0) return g_fb_ok;
    g_fb_ok = 0; if (!cfg_fallback) return 0;
    const char *path = getenv("PATH"); if (!path || !*path) path = "/usr/local/bin:/usr/bin:/bin";
    char *cp = xstrdup(path), *save = NULL;
    for (char *d = strtok_r(cp, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        char full[4400]; snprintf(full, sizeof full, "%s/%s", d, cfg_fb_cmd);
        if (access(full, X_OK) == 0) { g_fb_ok = 1; break; }
    }
    free(cp); return g_fb_ok;
}
/* remove as sequencias de controle do motor (ESC \ ... \) deixando so o texto */
static char *engine_to_plain(const char *t) {
    char *o = xmalloc(strlen(t) + 1); size_t n = 0;
    for (const char *p = t; *p; p++) {
        if (*p == 0x1b) { p++; if (*p == '\\') { p++; while (*p && *p != '\\') p++; } if (!*p) break; continue; }
        o[n++] = *p;
    }
    o[n] = 0; return o;
}
static int tone_synth(void) {                                  /* dois bipes (880 Hz e 660 Hz), oscilador recursivo: sem libm */
    static const struct { double c2, s1; int ms; } seq[] = { { 1.937449466, 0.248137848, 110 }, { 0, 0, 60 }, { 1.964734506, 0.186961441, 160 } };
    for (size_t k = 0; k < sizeof seq / sizeof seq[0]; k++) {
        long n = (long)RATE_HZ * seq[k].ms / 1000; int16_t buf[4096]; if (n > 4096) n = 4096;
        double y0 = 0, y1 = seq[k].s1; long edge = RATE_HZ * 6 / 1000;
        for (long i = 0; i < n; i++) {
            double env = i < edge ? (double)i / edge : (n - i < edge ? (double)(n - i) / edge : 1.0);
            buf[i] = seq[k].c2 ? (int16_t)(6000.0 * env * y0) : 0;
            double y2 = seq[k].c2 * y1 - y0; y0 = y1; y1 = y2;
        }
        if (write_pcm_stream((const uint8_t *)buf, (size_t)n * 2) < 0) return -1;
    }
    return 0;
}
/* reamostragem linear simples para 22,05 kHz mono, com estado entre blocos */
static struct { double pos; int16_t last; int have; } g_rs;
static int fb_push(const int16_t *in, long n, int rate, int ch) {
    int16_t out[2048]; long no = 0;
    if (rate == RATE_HZ && ch == 1) { return n > 0 ? write_pcm_stream((const uint8_t *)in, (size_t)n * 2) : 0; }
    double step = (double)rate / RATE_HZ;
    for (;;) {
        long i0 = (long)g_rs.pos; if (i0 + 1 >= n) break;
        double fr = g_rs.pos - (double)i0; int16_t a = in[i0 * ch], b = in[(i0 + 1) * ch];
        out[no++] = (int16_t)(a + (b - a) * fr); g_rs.pos += step;
        if (no == 2048) { if (write_pcm_stream((const uint8_t *)out, (size_t)no * 2) < 0) return -1; no = 0; }
    }
    g_rs.pos -= (double)(n - 1 > 0 ? n - 1 : 0); if (g_rs.pos < 0) g_rs.pos = 0;
    return no ? write_pcm_stream((const uint8_t *)out, (size_t)no * 2) : 0;
}
/* fala 'engine_text' (ja com os comandos do motor) com o espeak-ng; 'prefix' = aviso falado antes. 0 ok, -1 abortado. */
static int fallback_synth(const char *engine_text, int rate_sd, int pitch_sd, const char *prefix) {
    char *plain = engine_to_plain(engine_text);
    size_t tl = strlen(plain) + (prefix ? strlen(prefix) + 2 : 0) + 1; char *full = xmalloc(tl);
    snprintf(full, tl, "%s%s%s", prefix ? prefix : "", prefix ? ". " : "", plain); free(plain);
    if (!fb_available()) { free(full); LOG("voz de reserva indisponivel (%s nao encontrado): tocando bipes", cfg_fb_cmd); return tone_synth(); }
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0) { free(full); return tone_synth(); }
    if (pipe2(out, O_CLOEXEC) < 0) { close(in[0]); close(in[1]); free(full); return tone_synth(); }
    int wpm = rate_sd >= 0 ? 175 + rate_sd * 125 / 100 : 175 + rate_sd * 75 / 100, pit = clampi(50 + pitch_sd * 45 / 100, 5, 95);
    char sw[16], sp[16]; snprintf(sw, sizeof sw, "%d", wpm); snprintf(sp, sizeof sp, "%d", pit);
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0); posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    char *argv[] = { cfg_fb_cmd, (char *)"--stdin", (char *)"--stdout", (char *)"-v", cfg_fb_voice, (char *)"-s", sw, (char *)"-p", sp, NULL };
    pid_t pid; int rc = posix_spawnp(&pid, cfg_fb_cmd, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa); close(in[0]); close(out[1]);
    if (rc != 0) { close(in[1]); close(out[0]); free(full); LOG("nao consegui iniciar %s: %s", cfg_fb_cmd, strerror(rc)); return tone_synth(); }
    fcntl(in[1], F_SETFL, O_NONBLOCK); fcntl(out[0], F_SETFL, O_NONBLOCK);
    size_t off = 0; int wr_open = 1, aborted_f = 0, got_any = 0; double t0 = now_ms();
    uint8_t hdr[512]; size_t hl = 0; int parsed = 0, rate = RATE_HZ, ch = 1; uint8_t carry[4] = {0}; size_t cl = 0;
    memset(&g_rs, 0, sizeof g_rs);
    for (;;) {
        if (aborted()) { aborted_f = 1; break; }
        struct pollfd pf[2] = { { out[0], POLLIN, 0 }, { wr_open ? in[1] : -1, POLLOUT, 0 } };
        int pr = poll(pf, 2, 20); if (pr < 0 && errno != EINTR) break;
        if (wr_open && (pf[1].revents & POLLOUT)) {
            size_t tl2 = strlen(full); ssize_t w = write(in[1], full + off, tl2 - off);
            if (w > 0) off += (size_t)w;
            if (off >= tl2 || (w < 0 && errno != EAGAIN && errno != EINTR)) { close(in[1]); wr_open = 0; }
        }
        if (pf[0].revents & (POLLIN | POLLHUP)) {
            uint8_t buf[8192]; ssize_t n = read(out[0], buf, sizeof buf);
            if (n == 0) break;
            if (n > 0) {
                got_any = 1; const uint8_t *d = buf; size_t dn = (size_t)n;
                if (!parsed) {                                  /* acha o cabecalho WAV: RIFF, fmt, data */
                    size_t take = dn < sizeof hdr - hl ? dn : sizeof hdr - hl; memcpy(hdr + hl, d, take); hl += take;
                    size_t pos = 12, data_at = 0;
                    if (hl >= 12 && !memcmp(hdr, "RIFF", 4)) {
                        while (pos + 8 <= hl) {
                            uint32_t csz; memcpy(&csz, hdr + pos + 4, 4);
                            if (!memcmp(hdr + pos, "fmt ", 4) && pos + 8 + 16 <= hl) { uint16_t c; uint32_t r; memcpy(&c, hdr + pos + 10, 2); memcpy(&r, hdr + pos + 12, 4); ch = c ? c : 1; rate = (int)r; }
                            if (!memcmp(hdr + pos, "data", 4)) { data_at = pos + 8; break; }
                            pos += 8 + csz + (csz & 1);
                        }
                    }
                    if (!data_at) { if (hl >= sizeof hdr) break; continue; }
                    parsed = 1; d = hdr + data_at; dn = hl - data_at;
                }
                /* blocos de quadros inteiros (2 bytes * canais) */
                uint8_t *tmp = xmalloc(cl + dn); memcpy(tmp, carry, cl); memcpy(tmp + cl, d, dn); size_t tot = cl + dn, fb = 2 * (size_t)ch, use = tot - tot % fb;
                cl = tot - use; if (cl) memcpy(carry, tmp + use, cl);
                if (use && fb_push((const int16_t *)tmp, (long)(use / fb), rate, ch) < 0) { free(tmp); aborted_f = 1; break; }
                free(tmp);
            }
        }
        if (!got_any && now_ms() - t0 > 4000) { LOG("voz de reserva nao produziu audio em 4 s"); break; }
    }
    if (wr_open) close(in[1]);
    close(out[0]); kill(pid, SIGKILL); waitpid(pid, NULL, 0); free(full);
    if (!aborted_f && g_job_frames == 0) return tone_synth();
    return aborted_f ? -1 : 0;
}

/* ================================================================================================
   Uma fala: BEGIN, sintese (motor ou voz de reserva), espera pelo fim da reproducao. Devolve 1 se terminou
   naturalmente (o evento END sai em run_job).
   ================================================================================================ */
/* Fala longa: o 1o PCM do motor demora ~ 2 + 0.06 ms por byte. Entao a 1a oracao (ate uma virgula/ponto) vai sozinha ao motor
   e o resto logo depois, enquanto a 1a ja toca. Devolve o indice do fim da 1a parte, ou 0 se nao vale dividir.
   Nunca corta dentro de uma sequencia de controle "\x1b\chave=valor\". */
static size_t chunk_split_point(const char *t) {
    size_t n = strlen(t);
    if (cfg_chunk_min <= 0 || n < (size_t)cfg_chunk_min) return 0;
    size_t vis = 0, word = 0;
    for (size_t i = 0; i < n; i++) {
        if (t[i] == 0x1b) { size_t k = i + 2; while (k < n && t[k] != '\\') k++; i = k; continue; }   /* \x1b \ chave=valor \ */
        vis++;
        if (vis >= (size_t)cfg_chunk_first && (t[i] == ',' || t[i] == '.' || t[i] == ';' || t[i] == ':' || t[i] == '!' || t[i] == '?') && i + 1 < n && t[i + 1] == ' ') {
            return n - i - 1 >= 16 ? i + 1 : 0;                       /* o resto precisa valer a pena */
        }
        if (!word && vis >= (size_t)cfg_chunk_first + 16 && t[i] == ' ' && n - i - 1 >= 16) word = i + 1;   /* sem pontuacao: corta numa palavra */
    }
    return word;
}
/* controles de taxa/tom/volume do inicio do texto (sem as marcas), para repetir na 2a parte */
static size_t leading_controls(const char *t, char *out, size_t cap) {
    size_t o = 0, i = 0, n = strlen(t);
    while (i < n && t[i] == 0x1b) {
        size_t k = i + 2; while (k < n && t[k] != '\\') k++;
        if (k >= n) break;
        k++;
        if (strncmp(t + i, "\x1b\\mrk=", 6) && o + (k - i) < cap) { memcpy(out + o, t + i, k - i); o += k - i; }
        i = k;
    }
    out[o] = 0; return o;
}
static int run_job_inner(Job *j) {
    if (aborted()) return 0;
    if (cfg_hold_ms > 0 && j->text && (j->msgtype == SPD_MSGTYPE_CHAR || j->msgtype == SPD_MSGTYPE_KEY || visible_len(j->text) <= cfg_hold_chars)) {
        /* espera opcional antes de falar mensagens curtas (normalmente 0: a regra de adocao ja resolve as repeticoes) */
        double th = now_ms(); while (now_ms() - th < cfg_hold_ms && !aborted()) usleep(1000);
        if (aborted()) { LOG("fala curta cancelada durante a espera de %d ms: nada foi tocado", cfg_hold_ms); return 0; }
    }
    int began = 0;
    pthread_mutex_lock(&st_mtx);
    if (g_live_id == CUR_ID()) { emit("701 BEGIN\n"); g_begin_emitted = 1; began = 1; }
    pthread_mutex_unlock(&st_mtx);
    if (!began) return 0;
    LOG("BEGIN (tipo %d)", j->msgtype);
    g_m_begin = now_ms(); g_m_send = g_m_pcm1 = 0; atomic_store(&g_m_cache, 0); atomic_store(&g_m_pend, 1);
    double t0 = now_ms();
    if (j->msgtype == SPD_MSGTYPE_SOUND_ICON || !j->text) return 1;

    dict_reload_if_changed(cfg_dictfile_v);
    pthread_mutex_lock(&host_mtx); g_job_vidx = pick_voice(j->set.voice, j->set.lang); int def_vidx = pick_voice(NULL, NULL);
    const char *vname = (g_job_vidx >= 0 && g_have_ready) ? g_ready.vl[g_job_vidx].name : ""; int b_rate = g_dflt_rate, b_pitch = g_dflt_pitch, b_vol = g_dflt_volume;
    for (int i = 0; i < cfg_ntune; i++) if (!strcasecmp(cfg_tune[i].name, vname)) { if (cfg_tune[i].rate) b_rate = cfg_tune[i].rate; if (cfg_tune[i].pitch) b_pitch = cfg_tune[i].pitch; if (cfg_tune[i].vol) b_vol = cfg_tune[i].vol; }
    pthread_mutex_unlock(&host_mtx);
    int rate = clampi(map_up(j->set.rate, b_rate, 50, 400), 50, 400);
    int pitch = clampi(map_up(j->set.pitch, b_pitch, 50, 200), 50, 200);
    int vol = clampi(b_vol * (j->set.volume + 100) / 200, 0, 100);   /* SD 100 = volume padrao do motor (acima disso satura) */
    if (cfg_log_text) LOG("texto recebido: %s", j->text);
    g_names = NULL; g_nnames = 0;
    g_txt_rate = rate; g_txt_pitch = pitch; g_txt_vol = vol;
    { int li = lang_index(j->set.lang); if (g_job_vidx >= 0 && g_have_ready && strcmp(g_ready.vl[g_job_vidx].lang, "none")) li = lang_index(g_ready.vl[g_job_vidx].lang); g_txt_lang = li; }
    char *text = to_engine_text(j->text, j->msgtype, j->set.punct, &g_names, &g_nnames);
    g_mk_n = g_mk_next = 0; g_job_frames = 0; g_t_first_audio = now_ms();
    atomic_store(&g_play_start_us, 0);
    pthread_mutex_lock(&rb_mtx); g_job_seq0 = seq_pushed; pthread_mutex_unlock(&rb_mtx);
    LOG("fala (rate=%d pitch=%d vol=%d, %zu bytes, %d marcas)", rate, pitch, vol, strlen(text), g_nnames);

    char notice[256] = "", why[300] = ""; int has_notice = take_notice(notice, sizeof notice);
    int used_host = 0, failed = 0; long mark_base = 0;
    if (host_is_up()) {
        used_host = 1;
        if (has_notice) {                                      /* aviso pendente (ex.: "restaurada"): o proprio Vocalizer o fala */
            int keep = g_job_vidx; g_job_vidx = def_vidx;
            int st = host_synth(j->id, rate, pitch, vol, notice, 0, why, sizeof why); g_job_vidx = keep;
            if (st == SY_FAIL) failed = 1; else { mark_base = g_job_frames; has_notice = 0; }
        }
        if (!failed && text[0]) {
            size_t sp = chunk_split_point(text);
            if (sp) {
                char *a = xstrdup(text); a[sp] = 0;
                char ctl[160]; leading_controls(text, ctl, sizeof ctl);
                size_t rl = strlen(text + sp), cl = strlen(ctl);
                char *b = xcalloc(1, cl + rl + 1); memcpy(b, ctl, cl); memcpy(b + cl, text + sp, rl);
                LOG("fala dividida: 1a parte %zu bytes, 2a parte %zu bytes", sp, rl);
                if (host_synth(j->id, rate, pitch, vol, a, mark_base, why, sizeof why) == SY_FAIL) failed = 1;
                else if (!aborted() && host_synth(j->id, rate, pitch, vol, b, g_job_frames, why, sizeof why) == SY_FAIL) failed = 1;
                free(a); free(b);
            } else if (host_synth(j->id, rate, pitch, vol, text, mark_base, why, sizeof why) == SY_FAIL) failed = 1;
        }
        if (failed) { host_mark_failed(why); if (!has_notice) has_notice = take_notice(notice, sizeof notice); }
    }
    if ((!used_host || failed) && !aborted()) {
        if (g_job_frames == 0) {
            LOG("%s: falando com a voz de reserva", failed ? "o motor falhou durante esta fala" : "o motor esta fora do ar");
            if (fallback_synth(text, j->set.rate, j->set.pitch, has_notice ? notice : NULL) == 0) {
                for (int k = 0; k < g_nnames && g_mk_n < 2048; k++) { g_mks[g_mk_n].pos = 2000000000L; g_mks[g_mk_n].id = k + 1; g_mk_n++; }   /* marcas disparam no fim */
            }
        } else LOG("o motor falhou no meio da fala; o resto desta fala foi perdido (o aviso sera falado na proxima)");
    }
    LOG("sintese concluida em %.1f ms (%ld quadros = %.0f ms de audio)", now_ms() - t0, g_job_frames, g_job_frames * 1000.0 / RATE_HZ);

    int natural = 0;
    wait_end_stream();
    if (g_job_frames > 0) LOG("fim da reproducao: duracao do audio %.0f ms, decorrido desde o 1o audio %.0f ms", g_job_frames * 1000.0 / RATE_HZ, now_ms() - g_t_first_audio);
    if (!aborted()) { flush_marks_stream(); natural = 1; } else LOG("fala interrompida");
    for (int i = 0; i < g_nnames; i++) free(g_names[i]);
    free(g_names); g_names = NULL; g_nnames = 0; free(text);
    return natural;
}
/* Evento final e "baixa" do job, de forma atomica em relacao a adocao e ao STOP (tudo sob st_mtx). */
static void run_job(Job *j) {
    g_cur_gen = j->gen; atomic_store(&g_cur_id_a, j->id);
    int natural = run_job_inner(j);
    pthread_mutex_lock(&st_mtx);
    uint64_t id = CUR_ID();
    if (natural && g_live_id == id) { emit("702 END\n"); g_live_id = 0; }
    if (g_alive_id == id) g_alive_id = 0;
    pthread_mutex_unlock(&st_mtx);
}


static void *worker(void *arg) {
    (void)arg;
    audio = !strcmp(cfg_backend, "sim") ? &audio_sim : &audio_alsa;
    if (audio->open() < 0) { init_audio_done(-1, "nao foi possivel abrir o dispositivo de audio (veja o LogFile)"); return NULL; }
    if (cfg_mlock) {
        struct rlimit rl; if (!getrlimit(RLIMIT_MEMLOCK, &rl) && rl.rlim_cur < rl.rlim_max) { rl.rlim_cur = rl.rlim_max; setrlimit(RLIMIT_MEMLOCK, &rl); }
        if (mlockall(MCL_CURRENT) == 0) LOG("memoria travada (mlockall): ATIVO");
        else {
            int e = errno;
            int ok = !mlock(g_ring, sizeof g_ring) && !mlock(a_hist, sizeof a_hist) && !mlock(g_fade, sizeof g_fade) && !mlock(g_seg, sizeof g_seg);
            LOG("mlockall recusado (%s); travando so os buffers criticos do audio: %s", strerror(e), ok ? "ATIVO" : "tambem recusado (aumente memlock, veja o LEIA-ME)");
        }
    }
    pthread_t ath; pthread_create(&ath, NULL, audio_thread, NULL); pthread_detach(ath);
    init_audio_done(1, "");
    LOG("modulo pronto: audio %s (fila %d ms, ocioso apos %d ms)", cfg_backend, cfg_queue_ms, cfg_idle_ms);
    for (;;) {
        pthread_mutex_lock(&q_mtx);
        while (!q_job && !q_quit) {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 250000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            if (pthread_cond_timedwait(&q_cv, &q_mtx, &ts) == ETIMEDOUT) { pthread_mutex_unlock(&q_mtx); host_idle_check(); pthread_mutex_lock(&q_mtx); }
        }
        if (q_quit) { pthread_mutex_unlock(&q_mtx); break; }
        Job *j = q_job; q_job = NULL; pthread_mutex_unlock(&q_mtx);
        run_job(j); free(j->text); free(j);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* protocolo (thread principal)                                        */
/* ------------------------------------------------------------------ */
static char *rl(void) {   /* le uma linha incluindo '\n'; NULL em EOF */
    char *line = NULL; size_t cap = 0; ssize_t n = getline(&line, &cap, stdin);
    if (n < 0) { free(line); return NULL; }
    return line;
}
static int read_params(const char *ack_fmt_ok, int is_set) {
    emit("%s\n", ack_fmt_ok); int bad = 0;
    for (;;) {
        char *l = rl(); if (!l) return -1;
        if (!strcmp(l, ".\n")) { free(l); break; }
        char *eq = strchr(l, '='); if (!eq) { bad = 1; free(l); continue; }
        *eq = 0; char *val = eq + 1; size_t n = strlen(val); while (n && (val[n-1] == '\n' || val[n-1] == '\r')) val[--n] = 0;
        if (getenv("VZ_VERBOSE")) LOG("%s: %s=%s", is_set ? "SET" : "outro", l, val);
        if (is_set) {
            pthread_mutex_lock(&set_mtx);
            if (!strcmp(l, "rate")) g_set.rate = cfg_int(val, -100, 100, 0);
            else if (!strcmp(l, "pitch")) g_set.pitch = cfg_int(val, -100, 100, 0);
            else if (!strcmp(l, "volume")) g_set.volume = cfg_int(val, -100, 100, 0);
            else if (!strcmp(l, "language")) snprintf(g_set.lang, sizeof g_set.lang, "%.15s", val);
            else if (!strcmp(l, "synthesis_voice")) snprintf(g_set.voice, sizeof g_set.voice, "%.63s", val);
            else if (!strcmp(l, "punctuation_mode") && cfg_module_punct) snprintf(g_set.punct, sizeof g_set.punct, "%s", val);   /* o servidor ja trata a pontuacao */
            pthread_mutex_unlock(&set_mtx);
        }
        free(l);
    }
    return bad ? 1 : 0;
}

static void do_cut(void);
/* Nome de tecla falado pelo Orca ("tab", "enter", "espaço", "control da esquerda"...)? Ignora as marcas SSML.
   Lista embutida + arquivo do usuario (KeyFile, um nome por linha, recarregado sozinho): nao precisa recompilar para acrescentar. */
static char g_keyn[256][48]; static int g_nkeyn; static time_t g_key_mtime; static double g_key_check;
static void plain_of(const char *t, char *b, size_t cap) {
    size_t n = 0; int in = 0;
    for (; *t && n < cap - 1; t++) {
        if (*t == '<') { in = 1; continue; } if (*t == '>') { in = 0; continue; } if (in) continue;
        if (n == 0 && (*t == ' ' || *t == '\t')) continue;
        b[n++] = *t;
    }
    while (n && (b[n-1] == ' ' || b[n-1] == '.' || b[n-1] == '\t')) n--;
    b[n] = 0;
}
static void keyfile_reload(void) {
    if (!cfg_keyfile_v[0]) return;
    double now = now_ms(); if (now - g_key_check < 1000.0) return; g_key_check = now;
    struct stat st; if (stat(cfg_keyfile_v, &st) < 0 || st.st_mtime == g_key_mtime) return;
    FILE *f = fopen(cfg_keyfile_v, "r"); if (!f) return;
    g_nkeyn = 0; char l[160];
    while (fgets(l, sizeof l, f) && g_nkeyn < 256) {
        char *h = strchr(l, '#'); if (h) *h = 0;
        size_t n = strlen(l); while (n && (l[n-1] == '\n' || l[n-1] == '\r' || l[n-1] == ' ' || l[n-1] == '\t')) l[--n] = 0;
        char *p = l; while (*p == ' ' || *p == '\t') p++;
        if (!*p || strlen(p) >= sizeof g_keyn[0]) continue;
        for (char *q = p; *q; q++) if ((unsigned char)*q < 32) *q = ' ';       /* nunca deixa caractere de controle chegar ao motor */
        snprintf(g_keyn[g_nkeyn++], sizeof g_keyn[0], "%s", p);
    }
    fclose(f); g_key_mtime = st.st_mtime; LOG("lista de teclas recarregada: %d nomes (%s)", g_nkeyn, cfg_keyfile_v);
}
/* nomes de teclas EXATAMENTE como o Orca os fala (keynames.py + traducoes pt_BR, pt, es, ca, en), gerado por tools/gen_keynames.py */
#include "vzkeynames.h"
static int in_list(const char *const *lst, const char *b) {
    for (int i = 0; lst[i]; i++) if (!strcasecmp(b, lst[i])) return 1;
    return 0;
}
static int is_modifier_name(const char *t) {            /* shift, control, alt, super...: o Orca fala e, logo depois, fala a tecla combinada */
    char b[64]; plain_of(t, b, sizeof b);
    if (in_list(orca_modifier_names, b)) return 1;
    static const char *pre[] = { "control", "ctrl", "shift", "alt", "super", "maiús", "mayús", "windows", "tecla windows", NULL };
    for (int i = 0; pre[i]; i++) if (!strncasecmp(b, pre[i], strlen(pre[i]))) return 1;
    return 0;
}
static int is_key_name(const char *t) {
    char b[64]; plain_of(t, b, sizeof b);
    keyfile_reload();
    for (int i = 0; i < g_nkeyn; i++) if (!strcasecmp(b, g_keyn[i])) return 1;
    if (in_list(orca_key_names, b)) return 1;
    static const char *exact[] = { "return", "space", "espacio", "suprimir", "supr", "retroceso", "borrar", "tabulador", "tabulação", "apagar", "início", "fim", NULL };
    if (in_list(exact, b)) return 1;
    return is_modifier_name(t);
}
/* le as linhas do SPEAK ate "." sozinho; NULL se a conexao caiu; devolve o texto sem o \n final */
static char *read_speak_text(size_t *plen, int *pnlines) {
    char *text = NULL; size_t len = 0; int nlines = 0;
    for (;;) {
        char *l = rl(); if (!l) { free(text); return NULL; }
        if (!strcmp(l, ".\n")) { free(l); break; }
        char *p = l; if (p[0] == '.') p++;
        size_t n = strlen(p); text = xrealloc(text, len + n + 1); memcpy(text + len, p, n); len += n; text[len] = 0; nlines++;
        free(l);
    }
    if (len) text[--len] = 0;      /* remove o \n final */
    *plen = len; *pnlines = nlines;
    return text ? text : xstrdup("");
}
/* registra a mensagem como a "viva" (st_mtx preso) */
static void register_live(Job *j, const char *text, int msgtype, const Settings *set, int is_short) {
    g_live_id = j->id; g_alive_id = j->id; g_begin_emitted = 0;
    snprintf(g_live_text, sizeof g_live_text, "%s", text); g_live_type = msgtype; g_live_set = *set; g_live_short = is_short;
}
/* a mesma mensagem voltou logo apos o cancelamento? (st_mtx preso) */
static int grace_matches(const char *text, int msgtype, const Settings *set) {
    return g_alive_id && !g_deferred && msgtype == g_live_type && !strcmp(text, g_live_text) && same_settings(set, &g_live_set);
}
/* tecla curta (ex.: "tab") ainda no comeco e chegou texto longo (o nome do campo)? Devolve os ms que faltam
   para a tecla tocar o minimo, ou 0 se nao deve adiar. O Orca cancela a tecla uns 40-80 ms depois de falar. (st_mtx preso) */
static double defer_need_ms(const char *text, int msgtype, int is_short) {
    long long ps = atomic_load(&g_play_start_us);
    double played = ps ? now_ms() - ps / 1000.0 : 0.0, need = cfg_min_play_ms - played;
    int live_is_key = !is_short || is_key_name(g_live_text);
    int new_is_plain = !is_key_name(text) || is_modifier_name(g_live_text);
    if (ps && live_is_key && new_is_plain && msgtype == SPD_MSGTYPE_TEXT && need > 1.0 && g_alive_id) return need;
    return 0;
}
static void log_speak(size_t len, int msgtype, const char *what, double ms, const char *dbg) {
    if (what && ms > 0) LOG("SPEAK recebido (%zu bytes, tipo %d): %s %.0f ms para a tecla curta terminar de falar", len, msgtype, what, ms);
    else if (what) LOG("SPEAK recebido (%zu bytes, tipo %d): %s", len, msgtype, what);
    else LOG("SPEAK recebido (%zu bytes, tipo %d)", len, msgtype);
    if (cfg_log_text) LOG("  texto: %s", dbg);
}
static void cmd_speak(int msgtype) {
    g_m_recv = now_ms();
    emit("202 OK RECEIVING MESSAGE\n");
    size_t len; int nlines; char *text = read_speak_text(&len, &nlines);
    if (!text) return;
    if (!len) { free(text); emit("301 ERROR CANT SPEAK\n"); return; }
    if (msgtype != SPD_MSGTYPE_TEXT && nlines > 1) { free(text); emit("305 DATA MORE THAN ONE LINE\n"); return; }
    if ((msgtype == SPD_MSGTYPE_KEY || msgtype == SPD_MSGTYPE_CHAR) && !strcmp(text, "space")) { free(text); text = xstrdup(" "); }
    atomic_store(&g_pause_req, 0);
    Settings set; pthread_mutex_lock(&set_mtx); set = g_set; pthread_mutex_unlock(&set_mtx);
    int is_short = (msgtype == SPD_MSGTYPE_CHAR || msgtype == SPD_MSGTYPE_KEY || visible_len(text) <= cfg_adopt_chars);
    char dbg[104]; snprintf(dbg, sizeof dbg, "%.100s", text);   /* copia local: depois de enfileirar, o worker pode liberar o job */
    pthread_mutex_lock(&st_mtx);
    if (g_grace.active) {
        if (grace_matches(text, msgtype, &set)) {
            /* a mesma mensagem voltou logo apos o cancelamento: a fala em andamento continua e passa a valer como esta */
            uint64_t nid = g_next_id++;
            g_grace.active = 0; g_live_id = nid; g_alive_id = nid; atomic_store(&g_cur_id_a, nid);
            emit("200 OK SPEAKING\n");
            if (g_begin_emitted) emit("701 BEGIN\n");
            pthread_mutex_unlock(&st_mtx);
            log_speak(len, msgtype, "ADOTADA, a fala em andamento continua sem recomecar", 0, dbg);
            free(text); return;
        }
        if (g_deferred) { free(g_deferred->text); free(g_deferred); g_deferred = NULL; }
        double need = defer_need_ms(text, msgtype, is_short);
        if (need > 0) {
            Job *j = xcalloc(1, sizeof *j); j->text = text; j->msgtype = msgtype; j->set = set; j->id = g_next_id++;
            register_live(j, text, msgtype, &set, is_short);
            g_deferred = j; g_grace.deadline = now_ms() + need; pthread_cond_broadcast(&grace_cv);
            emit("200 OK SPEAKING\n");
            pthread_mutex_unlock(&st_mtx);
            log_speak(len, msgtype, "ADIADA", need, dbg);
            return;
        }
        g_grace.active = 0; do_cut();                          /* outra mensagem: corta o que sobrou, ANTES de ler o gen */
        LOG("outra mensagem chegou durante a carencia: fala anterior cortada");
    }
    Job *j = xcalloc(1, sizeof *j); j->text = text; j->msgtype = msgtype; j->gen = atomic_load(&g_stop_gen); j->set = set;
    j->id = g_next_id++; register_live(j, text, msgtype, &set, is_short);
    emit("200 OK SPEAKING\n");      /* antes de enfileirar, para os eventos 70x virem depois */
    pthread_mutex_unlock(&st_mtx);
    pthread_mutex_lock(&q_mtx);
    if (q_job) { /* nao deveria ocorrer: o servidor so envia SPEAK depois do evento final */ Job *old = q_job; free(old->text); free(old); }
    q_job = j; pthread_cond_signal(&q_cv); pthread_mutex_unlock(&q_mtx);
    log_speak(len, msgtype, NULL, 0, dbg);
}

static void do_cut(void) {                                /* corte real do audio, com descida suave */
    atomic_fetch_add(&g_stop_gen, 1);                         /* 1) o worker passa a ver "parado" */
    host_send(W_STOP, 0, NULL, 0, NULL, 0);                   /* 2) o motor para de sintetizar */
    rb_cancel_fade();                                         /* 3) descarta o anel; mantem so 6 ms de descida suave */
}
static void *grace_thread(void *arg) {                    /* corta quando a carencia vence sem repeticao */
    (void)arg;
    pthread_mutex_lock(&st_mtx);
    for (;;) {
        while (!g_grace.active) pthread_cond_wait(&grace_cv, &st_mtx);
        double rem = g_grace.deadline - now_ms();
        if (rem > 0) {
            struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
            long ns = (long)(rem * 1e6); ts.tv_sec += ns / 1000000000L; ts.tv_nsec += ns % 1000000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            pthread_cond_timedwait(&grace_cv, &st_mtx, &ts);
            continue;
        }
        g_grace.active = 0; do_cut();                        /* sob st_mtx: nenhum SPEAK novo pega o gen antigo */
        if (g_deferred) {
            Job *dj = g_deferred; g_deferred = NULL; dj->gen = atomic_load(&g_stop_gen);
            pthread_mutex_lock(&q_mtx);
            if (q_job) { Job *old = q_job; free(old->text); free(old); }
            q_job = dj; pthread_cond_signal(&q_cv); pthread_mutex_unlock(&q_mtx);
            LOG("tecla curta tocou o minimo; fala adiada liberada");
        } else
        LOG("carencia de %d ms venceu sem repeticao: fala cortada", cfg_grace_ms);
    }
    return NULL;
}
static void cmd_stop(const char *quem) {
    g_m_stop = now_ms();
    pthread_mutex_lock(&st_mtx);
    long long ps = atomic_load(&g_play_start_us);
    LOG("%s: fala viva=%s, tocando ha %.0f ms", quem, g_live_id ? "sim" : "nao", (g_live_id && ps) ? now_ms() - ps / 1000.0 : 0.0);
    if (g_live_id && ps && g_live_short && g_live_type == SPD_MSGTYPE_TEXT && now_ms() - ps / 1000.0 < cfg_min_play_ms && !is_key_name(g_live_text)) {
        char pl[64]; plain_of(g_live_text, pl, sizeof pl);
        if (pl[0]) LOG("TECLA? '%s' foi cortada cedo (%.0f ms); se for nome de tecla, acrescente ao KeyFile", pl, now_ms() - ps / 1000.0);
    }
    if (g_live_id && g_alive_id == g_live_id && g_live_short && cfg_grace_ms > 0) {
        /* fala curta: avisa o servidor ja, mas adia o corte do audio para ver se a mesma mensagem volta */
        pthread_mutex_lock(&out_mtx); printf("703 STOP\n"); fflush(stdout); pthread_mutex_unlock(&out_mtx);
        g_live_id = 0; g_grace.active = 1; g_grace.deadline = now_ms() + cfg_grace_ms;
        /* "shift da esquerda", "control da esquerda"...: o Orca corta o modificador assim que a proxima tecla e apertada e,
           em combinacoes (shift+tab, ctrl+shift+c), nao fala mais nada. Sem fala nova, deixa o nome terminar (ate ModHoldMs). */
        if (cfg_mod_hold_ms > 0 && ps && g_live_type == SPD_MSGTYPE_TEXT && is_modifier_name(g_live_text)) {
            double fim = ps / 1000.0 + cfg_mod_hold_ms;
            if (fim > g_grace.deadline) { g_grace.deadline = fim; LOG("MODIFICADOR: corte adiado ate %.0f ms de fala (ModHoldMs)", (double)cfg_mod_hold_ms); }
        }
        pthread_cond_broadcast(&grace_cv);
        pthread_mutex_unlock(&st_mtx);
        return;
    }
    g_grace.active = 0;
    if (g_deferred) { free(g_deferred->text); free(g_deferred); g_deferred = NULL; }   /* o servidor cancelou a fala adiada */
    do_cut();                                                 /* cortes imediatos tambem sob st_mtx (ordem com SPEAK) */
    if (g_live_id) { pthread_mutex_lock(&out_mtx); printf("703 STOP\n"); fflush(stdout); pthread_mutex_unlock(&out_mtx); g_live_id = 0; }
    pthread_mutex_unlock(&st_mtx);
    pthread_mutex_lock(&q_mtx);
    if (q_job) { pthread_cond_signal(&q_cv); }               /* trabalho ainda nao iniciado: o worker ve o gen antigo e descarta */
    pthread_mutex_unlock(&q_mtx);
}

static void cmd_pause(void) {
    pthread_mutex_lock(&st_mtx);
    int live = g_live_id != 0 && g_alive_id == g_live_id;
    if (live) atomic_store(&g_pause_req, 1);
    pthread_mutex_unlock(&st_mtx);
    LOG("PAUSE: %s", live ? "vai parar na proxima marca de indice" : "nada falando");
}
static void cmd_list_voices(char *line) {
    char *save = NULL, *tok = strtok_r(line, " \n", &save); (void)tok; strtok_r(NULL, " \n", &save);
    char *req = strtok_r(NULL, " \n", &save);
    char buf[W_MAXVOICES * 120 + 64]; size_t o = 0; int cnt = 0;
    pthread_mutex_lock(&host_mtx);
    int n = g_have_ready ? (int)g_ready.nvoices : 0; if (n > W_MAXVOICES) n = W_MAXVOICES;
    if (n <= 0) {                                              /* motor ainda sem voz listada: devolve a voz padrao conhecida */
        if (!req || lang_matches(req, g_voice_lang)) { o += (size_t)snprintf(buf + o, sizeof buf - o, "200-%s\t%s\tnone\n", g_voice_name, g_voice_lang); cnt++; }
    } else for (int i = 0; i < n; i++) {
        if (req && !lang_matches(req, g_ready.vl[i].lang)) continue;
        o += (size_t)snprintf(buf + o, sizeof buf - o, "200-%s\t%s\tnone\n", g_ready.vl[i].name, g_ready.vl[i].lang); cnt++;
    }
    pthread_mutex_unlock(&host_mtx);
    if (cnt) emit("%s200 OK VOICE LIST SENT\n", buf);
    else emit("304 CANT LIST VOICES\n");
}


/* ---- falhas do proprio modulo + sinais ------------------------------------------------------------- */
static char g_front_crash_path[4400], g_fr_dump_path[4400];
static void front_crash(int sig, siginfo_t *si, void *uc) {
    (void)uc; int fd = open(g_front_crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd < 0) fd = 2;
    sig_puts(fd, "=== queda do MODULO (front) ===\nsinal: "); sig_putx(fd, (uint64_t)sig);
    sig_puts(fd, "\nendereco da falha: "); sig_putx(fd, (uint64_t)(uintptr_t)si->si_addr);
    sig_puts(fd, "\n--- gravador de voo ---\n"); fr_dump_fd(fd);
    signal(sig, SIG_DFL); raise(sig);
}
static void on_usr1(int sig) {                            /* kill -USR1 <pid>: despeja o gravador de voo em um arquivo */
    (void)sig; int fd = open(g_fr_dump_path, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd < 0) return;
    sig_puts(fd, "--- gravador de voo (SIGUSR1) ---\n"); fr_dump_fd(fd); close(fd);
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "--host")) return host_main(atoi(argv[2]), argv[3]);
    g_t_start = now_ms(); g_argv0 = argv[0]; g_cfg_path = argc > 1 ? argv[1] : NULL;
    snprintf(g_voice_name, sizeof g_voice_name, "Vocalizer"); snprintf(g_voice_lang, sizeof g_voice_lang, "pt-BR");
    signal(SIGPIPE, SIG_IGN);
    parse_config(g_cfg_path); config_env_overrides();
    if (cfg_log[0]) g_log = open_log_private(cfg_log);
    if (cfg_dump[0]) g_dump = fopen(cfg_dump, "wb");
    dict_load(cfg_dictfile_v);
    mkdir(cfg_crashdir, 0700);
    snprintf(g_front_crash_path, sizeof g_front_crash_path, "%s/crash-front-%d.txt", cfg_crashdir, (int)getpid());
    snprintf(g_fr_dump_path, sizeof g_fr_dump_path, "%s/flight-recorder-%d.txt", cfg_crashdir, (int)getpid());
    { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = front_crash; sa.sa_flags = SA_SIGINFO | SA_RESETHAND; sigemptyset(&sa.sa_mask);
      int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT }; for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
      signal(SIGUSR1, on_usr1); }
    LOG("iniciando modulo (versao %s, config=%s, audio=%s)", VZ_VERSION, g_cfg_path ? g_cfg_path : "(nenhum)", cfg_backend);

    char *l = rl();
    if (!l || strcmp(l, "INIT\n")) { fprintf(stderr, "ERROR: o servidor nao comecou com INIT\n"); return 3; }
    free(l);
    pthread_t th;
    pthread_create(&th, NULL, worker, NULL); pthread_detach(th);
    pthread_create(&th, NULL, supervisor_thread, NULL); pthread_detach(th);
    { pthread_t gth; pthread_create(&gth, NULL, grace_thread, NULL); pthread_detach(gth); }
    pthread_mutex_lock(&init_mtx);
    { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 60;
      while (!(init_audio && init_host) && !(init_audio < 0)) if (pthread_cond_timedwait(&init_cv, &init_mtx, &ts) == ETIMEDOUT) break; }
    int ia = init_audio, ih = init_host; char msg[512]; snprintf(msg, sizeof msg, "%s", init_msg);
    pthread_mutex_unlock(&init_mtx);
    if (ia < 0) { LOG("falha na inicializacao: %s", msg); emit("399-%s\n399 ERR CANT INIT MODULE\n", msg); return 1; }
    if (!ih) snprintf(msg, sizeof msg, "Vocalizer iniciando (voz de reserva enquanto isso)");
    emit("299-%s\n299 OK LOADED SUCCESSFULLY\n", msg);

    for (;;) {
        l = rl(); if (!l) break;
        if (!strcmp(l, "SPEAK\n")) cmd_speak(SPD_MSGTYPE_TEXT);
        else if (!strcmp(l, "SOUND_ICON\n")) cmd_speak(SPD_MSGTYPE_SOUND_ICON);
        else if (!strcmp(l, "CHAR\n")) cmd_speak(SPD_MSGTYPE_CHAR);
        else if (!strcmp(l, "KEY\n")) cmd_speak(SPD_MSGTYPE_KEY);
        else if (!strcmp(l, "STOP\n")) cmd_stop("STOP");
        else if (!strcmp(l, "PAUSE\n")) cmd_pause();
        else if (!strncmp(l, "LIST VOICES", 11)) cmd_list_voices(l);
        else if (!strcmp(l, "SET\n")) { int r = read_params("203 OK RECEIVING SETTINGS", 1); if (r == 0) emit("203 OK SETTINGS RECEIVED\n"); else if (r > 0) emit("302 ERROR BAD SYNTAX\n"); }
        else if (!strcmp(l, "AUDIO\n")) { if (read_params("207 OK RECEIVING AUDIO SETTINGS", 0) >= 0) emit("203 OK AUDIO INITIALIZED\n"); }
        else if (!strcmp(l, "LOGLEVEL\n")) { if (read_params("207 OK RECEIVING LOGLEVEL SETTINGS", 0) >= 0) emit("203 OK LOGLEVEL SET\n"); }
        else if (!strncmp(l, "DEBUG", 5)) emit("200 OK DEBUGGING OFF\n");
        else if (!strcmp(l, "QUIT\n")) { emit("210 OK QUIT\n"); free(l); break; }
        else emit("300 ERR UNKNOWN COMMAND\n");
        free(l);
    }
    atomic_fetch_add(&g_stop_gen, 1);
    host_send(W_QUIT, 0, NULL, 0, NULL, 0);
    pthread_mutex_lock(&q_mtx); q_quit = 1; pthread_cond_signal(&q_cv); pthread_mutex_unlock(&q_mtx);
    usleep(50000);
    LOG("encerrando");
    _exit(0);
}
