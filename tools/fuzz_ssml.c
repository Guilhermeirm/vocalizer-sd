/* fuzz_ssml.c - fuzzing por mutacao do que recebe texto de fora: parser de SSML, conversor para texto plano,
   leitor de mensagens do motor (WReader) e arquivo de configuracao.
   Compilar e rodar:  make fuzz    (usa ASan e UBSan; qualquer erro de memoria ou comportamento indefinido aborta) */
#define main vz_unused_main
#include "sd_vocalizer.c"
#undef main

static uint64_t rs = 88172645463325252ULL;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 11); }

static const char *seeds[] = {
    "<speak>Ola mundo</speak>",
    "<speak><mark name=\"__spd_id_1\"/>Primeira parte. <mark name=\"__spd_id_2\"/>Segunda &amp; terceira.</speak>",
    "<speak>texto <break time=\"500ms\"/> mais <break strength=\"strong\"/> fim</speak>",
    "<speak><say-as interpret-as=\"characters\">ABC123</say-as> e <say-as interpret-as=\"cardinal\">42</say-as></speak>",
    "<speak>&lt;tag&gt; &quot;aspas&quot; &apos;simples&apos; &#233; &#x41; &#99999999; &bogus; &</speak>",
    "<speak><mark name=\"0:5\"/>enter</speak>",
    "<speak>192.168.0.1/24 ff:ff:ff:ff:ff:ff 0xDEAD fe80::1 DNS enp3s0 10MB /etc/x_y.conf</speak>",
    "<speak><prosody rate=\"fast\" pitch=\"+3st\" volume=\"-6dB\">a<emphasis level=\"strong\">b</emphasis></prosody></speak>",
    "<speak><sub alias=\"x\">y</sub><prosody rate=\"99999%\">z</speak>", "a", " ", "Control_A", "<", ">", "&", "<speak><", "\x1b\\mrk=9\\ texto \x01\x02",
};
static const char *tokens[] = { "<", ">", "&", "&#", "&#x", ";", "<mark name=\"", "\"/>", "</speak>", "<speak>", "<break time=\"", "ms", "s\"/>",
    "<say-as interpret-as=\"", "characters", "\x1b\\", "\\", "\xc3\xa9", "\xff\xfe", "\xe2\x82", "name=", "<prosody rate=\"", "<emphasis level=\"", "<sub alias=\"", "</prosody>", "</sub>", "192.168.", "::", "0x", "ff:ff:ff:ff:ff:ff", "st\"", "dB\"", "%\"", "/etc/", "enp", "time=\"99999999999999999999\"", "strength=\"" };

static size_t mutate(char *b, size_t n, size_t cap) {
    int ops = 1 + rnd() % 4;
    while (ops--) {
        switch (rnd() % 7) {
        case 0: if (n) b[rnd() % n] ^= (char)(1u << (rnd() % 8)); break;
        case 1: if (n) b[rnd() % n] = (char)(1 + rnd() % 255); break;
        case 2: if (n && n < cap - 2) { size_t p = rnd() % (n + 1); memmove(b + p + 1, b + p, n - p); b[p] = (char)(1 + rnd() % 255); n++; } break;
        case 3: if (n > 1) { size_t p = rnd() % n, l = 1 + rnd() % (n - p); memmove(b + p, b + p + l, n - p - l); n -= l; } break;
        case 4: { const char *t = tokens[rnd() % (sizeof tokens / sizeof *tokens)]; size_t l = strlen(t);
                  if (n + l < cap - 1) { size_t p = rnd() % (n + 1); memmove(b + p + l, b + p, n - p); memcpy(b + p, t, l); n += l; } } break;
        case 5: if (n > 2 && n * 2 < cap - 1) { size_t p = rnd() % n, l = 1 + rnd() % (n - p); memcpy(b + n, b + p, l); n += l; } break;
        case 6: if (n > 1) n = 1 + rnd() % n; break;
        }
    }
    b[n] = 0; return n;
}

int main(int argc, char **argv) {
    snprintf(cfg_langdir, sizeof cfg_langdir, "idiomas");
    long iters = argc > 1 ? atol(argv[1]) : 300000;
    if (argc > 2) rs ^= (uint64_t)atol(argv[2]) * 0x9E3779B97F4A7C15ULL;
    static char buf[1 << 16]; const char *puncts[] = { "none", "some", "most", "all" };
    long total_marks = 0, total_out = 0;
    for (long it = 0; it < iters; it++) {
        const char *sd = seeds[rnd() % (sizeof seeds / sizeof *seeds)]; size_t n = strlen(sd);
        memcpy(buf, sd, n); buf[n] = 0;
        n = mutate(buf, n, sizeof buf);
        if (rnd() % 50 == 0) { while (n < 30000) { size_t add = n < sizeof buf / 2 ? n : 0; if (!add) break; memcpy(buf + n, buf, add); n += add; } buf[n] = 0; }
        int msgtype = (int)(rnd() % 4); char **names = NULL; int nn = 0; { static const char *const lc[] = { "pt", "en", "es", "ca", "fr", "de", "it", "xx", "", "fr-FR" }; g_txt_lang = lang_index(lc[rnd() % 10]); } g_txt_rate = 50 + (int)(rnd() % 350); g_txt_pitch = 50 + (int)(rnd() % 150); g_txt_vol = (int)(rnd() % 101);
        char *out = to_engine_text(buf, msgtype, puncts[rnd() % 4], &names, &nn);
        char *plain = engine_to_plain(out);
        (void)visible_len(buf);
        total_marks += nn; total_out += (long)strlen(out) + (long)strlen(plain);
        for (int i = 0; i < nn; i++) free(names[i]);
        free(names); free(out); free(plain);
        /* leitor de mensagens do motor: bytes aleatorios nao podem estourar nada */
        if (rnd() % 8 == 0) {
            WReader r; memset(&r, 0, sizeof r); size_t take = 1 + rnd() % 300;
            r.buf = xmalloc(take + 64); r.cap = take + 64; r.len = take;
            for (size_t i = 0; i < take; i++) r.buf[i] = (uint8_t)rnd();
            if (rnd() % 2 && take >= sizeof(WHdr)) { WHdr h = { 1 + rnd() % 20, (uint32_t)(rnd() % (take - sizeof(WHdr) + 1)), rnd() }; memcpy(r.buf, &h, sizeof h); }
            WHdr h; const uint8_t *p; int rc;
            while ((rc = wr_next(&r, &h, &p)) == 1) wr_consume(&r, &h);
            wr_free(&r);
        }
        /* configuracao: linhas mutadas */
        if (rnd() % 200 == 0) {
            FILE *f = fopen("/tmp/vz_fuzz.conf", "w");
            if (f) { fprintf(f, "GraceMs %.40s\nQueueMs %.40s\nLibDir %.200s\nUnknown %.50s\n%.100s\n", buf, buf + n / 2, buf, buf, buf + n / 3); fclose(f); parse_config("/tmp/vz_fuzz.conf"); }
        }
    }
    printf("fuzz concluido: %ld iteracoes sem erros (%ld marcas, %ld bytes gerados)\n", iters, total_marks, total_out);
    return 0;
}
