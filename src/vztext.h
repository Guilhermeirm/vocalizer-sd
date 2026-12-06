/* ================================================================================================
   Texto: idiomas (pontuacao e nomes de tecla), dicionarios de pronuncia, perfil tecnico e SSML/prosodia.
   Tudo aqui transforma o texto que o Speech Dispatcher manda no texto que o motor entende.
   Depende de: Buf/bput/bputs/attr/put_cp (definidos antes, em sd_vocalizer.c).
   ================================================================================================ */

static int clampi(int v, int lo, int hi);
static double exp_approx(double y) {              /* sem libm: serie de Taylor, y limitado */
    if (y > 3) y = 3; if (y < -3) y = -3;
    double t = 1, sum = 1; for (int i = 1; i < 14; i++) { t *= y / i; sum += t; }
    return sum;
}

/* ---- idiomas: o idioma da fala vem de "SET language" (ou da voz em uso) ---------------------------------
   pt, en, es e ca tem tabela interna. Os demais carregam LangDir/<codigo>.txt (ex.: fr.txt); sem arquivo, usam ingles. */
enum { L_PT = 0, L_EN = 1, L_ES = 2, L_CA = 3, L_N = 4, L_EXT = 8 };           /* indices L_N.. sao idiomas carregados de arquivo */
typedef struct { char kind; char key[24]; char val[96]; } ExtEnt;
typedef struct { char code[8]; int tried; ExtEnt *e; int n; } ExtLang;
static ExtLang g_ext[L_EXT]; static int g_next;
static void ext_load(ExtLang *L) {
    L->tried = 1; if (!cfg_langdir[0]) return;
    char path[4200]; snprintf(path, sizeof path, "%s/%s.txt", cfg_langdir, L->code);
    FILE *f = fopen(path, "r"); if (!f) { LOG("idioma %s: sem arquivo %s (usando ingles)", L->code, path); return; }
    ExtEnt *e = xcalloc(512, sizeof *e); int n = 0; char line[400];
    while (n < 512 && fgets(line, sizeof line, f)) {
        char *p = line; while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || !*p) continue;
        char kind = 0; if (!strncmp(p, "punct ", 6)) { kind = 'p'; p += 6; } else if (!strncmp(p, "key ", 4)) { kind = 'k'; p += 4; }
        else if (!strncmp(p, "word ", 5)) { kind = 'w'; p += 5; } else if (!strncmp(p, "unit ", 5)) { kind = 'u'; p += 5; } else continue;
        char *eq = strstr(p, " = "); if (!eq) continue;
        size_t kl = (size_t)(eq - p); while (kl && p[kl - 1] == ' ') kl--;
        char *v = eq + 3; size_t vl = strlen(v); while (vl && (v[vl - 1] == '\n' || v[vl - 1] == '\r' || v[vl - 1] == ' ')) v[--vl] = 0;
        if (!kl || kl >= sizeof e[n].key || !vl || vl >= sizeof e[n].val) continue;
        e[n].kind = kind; memcpy(e[n].key, p, kl); e[n].key[kl] = 0;
        size_t o = 0; for (size_t i = 0; i < vl; i++) if ((unsigned char)v[i] >= 0x20 && v[i] != 0x7f) e[n].val[o++] = v[i];   /* sem controles: nada de ESC do motor */
        e[n].val[o] = 0; if (!o) continue;
        if (kind == 'k') for (char *q = e[n].key; *q; q++) *q = (char)tolower((unsigned char)*q);
        n++;
    }
    fclose(f); L->e = e; L->n = n; LOG("idioma %s: %d entradas de %s", L->code, n, path);
}
static const char *ext_get(int li, char kind, const char *key) {
    if (li < L_N || li - L_N >= g_next) return NULL;
    ExtLang *L = &g_ext[li - L_N];
    for (int i = 0; i < L->n; i++) if (L->e[i].kind == kind && !strcmp(L->e[i].key, key)) return L->e[i].val;
    return NULL;
}
static int lang_index(const char *lang) {
    if (!lang || !lang[0]) return L_PT;
    if (!strncasecmp(lang, "pt", 2)) return L_PT;
    if (!strncasecmp(lang, "en", 2)) return L_EN;
    if (!strncasecmp(lang, "es", 2)) return L_ES;
    if (!strncasecmp(lang, "ca", 2)) return L_CA;
    char code[8]; size_t n = 0; while (lang[n] && lang[n] != '-' && lang[n] != '_' && n < 7) { code[n] = (char)tolower((unsigned char)lang[n]); n++; } code[n] = 0;
    if (n < 2 || !isalpha((unsigned char)code[0]) || !isalpha((unsigned char)code[1])) return L_EN;
    for (int i = 0; i < g_next; i++) if (!strcmp(g_ext[i].code, code)) return g_ext[i].n ? L_N + i : L_EN;
    for (size_t i = 0; i < n; i++) if (!isalpha((unsigned char)code[i])) return L_EN;           /* so letras: o codigo vira nome de arquivo */
    if (g_next >= L_EXT) return L_EN;
    ExtLang *L = &g_ext[g_next]; memset(L, 0, sizeof *L); memcpy(L->code, code, n + 1); ext_load(L); int idx = g_next++;
    return L->n ? L_N + idx : L_EN;
}
typedef struct { const char *ch; const char *name[L_N]; int lvl; } Punct;   /* lvl: 1=some 2=most 3=all */
static const Punct punct_tab[] = {
    {"(", {"abre parênteses", "open paren", "abre paréntesis", "obre parèntesi"}, 1}, {")", {"fecha parênteses", "close paren", "cierra paréntesis", "tanca parèntesi"}, 1},
    {"[", {"abre colchetes", "open bracket", "abre corchete", "obre claudàtor"}, 1}, {"]", {"fecha colchetes", "close bracket", "cierra corchete", "tanca claudàtor"}, 1},
    {"{", {"abre chaves", "open brace", "abre llave", "obre clau"}, 1}, {"}", {"fecha chaves", "close brace", "cierra llave", "tanca clau"}, 1},
    {"<", {"menor que", "less than", "menor que", "menor que"}, 1}, {">", {"maior que", "greater than", "mayor que", "major que"}, 1},
    {"=", {"igual", "equals", "igual", "igual"}, 1}, {"+", {"mais", "plus", "más", "més"}, 1}, {"*", {"asterisco", "star", "asterisco", "asterisc"}, 1},
    {"/", {"barra", "slash", "barra", "barra"}, 1}, {"\\", {"barra invertida", "backslash", "barra invertida", "barra inversa"}, 1},
    {"|", {"barra vertical", "pipe", "barra vertical", "barra vertical"}, 1}, {"@", {"arroba", "at", "arroba", "arrova"}, 1},
    {"#", {"jogo da velha", "hash", "almohadilla", "coixinet"}, 1}, {"$", {"cifrão", "dollar", "dólar", "dòlar"}, 1},
    {"%", {"por cento", "percent", "por ciento", "per cent"}, 1}, {"&", {"e comercial", "and", "ampersand", "i comercial"}, 1},
    {"^", {"circunflexo", "caret", "circunflejo", "circumflex"}, 2}, {"~", {"til", "tilde", "tilde", "titlla"}, 2},
    {"`", {"acento grave", "backtick", "acento grave", "accent greu"}, 2}, {"_", {"sublinhado", "underscore", "guion bajo", "guió baix"}, 2},
    {"-", {"hífen", "dash", "guion", "guionet"}, 2}, {"\"", {"aspas", "quote", "comillas", "cometes"}, 2}, {"'", {"apóstrofo", "apostrophe", "apóstrofo", "apòstrof"}, 2},
    {".", {"ponto", "dot", "punto", "punt"}, 3}, {",", {"vírgula", "comma", "coma", "coma"}, 3}, {";", {"ponto e vírgula", "semicolon", "punto y coma", "punt i coma"}, 3},
    {":", {"dois pontos", "colon", "dos puntos", "dos punts"}, 3}, {"!", {"exclamação", "exclamation", "exclamación", "exclamació"}, 3},
    {"?", {"interrogação", "question", "interrogación", "interrogació"}, 3},
    {NULL, {NULL, NULL, NULL, NULL}, 0}
};
/* palavras soltas que as regras tecnicas precisam, por idioma */
enum { W_DOT, W_SLASH, W_PORT, W_COLON, W_ZEROX, W_SPACE, W_N };
static const char *word_tab[L_N][W_N] = {
    { "ponto", "barra", "porta", "dois pontos", "zero xis", "espaço" },
    { "dot", "slash", "port", "colon", "zero x", "space" },
    { "punto", "barra", "puerto", "dos puntos", "cero equis", "espacio" },
    { "punt", "barra", "port", "dos punts", "zero x", "espai" },
};

static const char *punct_name(const Punct *pt, int li) {
    if (li >= L_N) { const char *v = ext_get(li, 'p', pt->ch); if (v) return v; li = L_EN; }
    return pt->name[pt->name[li] ? li : L_EN];
}
static const char *wtxt(int li, int w) {
    static const char *const nm[W_N] = { "dot", "slash", "port", "colon", "zerox", "space" };
    if (li >= L_N) { const char *v = ext_get(li, 'w', nm[w]); return v ? v : word_tab[L_EN][w]; }
    return word_tab[li][w];
}
static const char *sym_name(int li, char ch) {           /* nome falado de um simbolo (_ - ~ ...), pela tabela de pontuacao */
    char k[2] = { ch, 0 };
    for (const Punct *pt = punct_tab; pt->ch; pt++) if (pt->ch[0] == ch && !pt->ch[1]) return punct_name(pt, li);
    (void)k; return NULL;
}
/* nomes de tecla (nomes do Speech Dispatcher, em minusculas; '_' e '-' separam as partes) */
typedef struct { const char *id; const char *name[L_N]; } KeyName;
static const KeyName key_tab[] = {
    {"space", {"espaço", "space", "espacio", "espai"}}, {"return", {"enter", "enter", "enter", "intro"}}, {"enter", {"enter", "enter", "intro", "intro"}},
    {"backspace", {"backspace", "backspace", "retroceso", "retrocés"}}, {"tab", {"tab", "tab", "tabulador", "tabulador"}},
    {"escape", {"escape", "escape", "escape", "escape"}}, {"delete", {"delete", "delete", "suprimir", "suprimeix"}}, {"insert", {"insert", "insert", "insertar", "insereix"}},
    {"home", {"home", "home", "inicio", "inici"}}, {"end", {"end", "end", "fin", "fi"}},
    {"up", {"seta para cima", "up", "flecha arriba", "fletxa amunt"}}, {"down", {"seta para baixo", "down", "flecha abajo", "fletxa avall"}},
    {"left", {"seta para a esquerda", "left", "flecha izquierda", "fletxa esquerra"}}, {"right", {"seta para a direita", "right", "flecha derecha", "fletxa dreta"}},
    {"page_up", {"page up", "page up", "re página", "re pàg"}}, {"page_down", {"page down", "page down", "av página", "av pàg"}},
    {"prior", {"page up", "page up", "re página", "re pàg"}}, {"next", {"page down", "page down", "av página", "av pàg"}},
    {"control", {"control", "control", "control", "control"}}, {"ctrl", {"control", "control", "control", "control"}},
    {"shift", {"shift", "shift", "mayúsculas", "majúscules"}}, {"alt", {"alt", "alt", "alt", "alt"}}, {"alt_gr", {"alt gr", "alt gr", "alt gr", "alt gr"}},
    {"super", {"super", "super", "súper", "súper"}}, {"meta", {"meta", "meta", "meta", "meta"}}, {"hyper", {"hiper", "hyper", "hiper", "hiper"}},
    {"menu", {"menu", "menu", "menú", "menú"}}, {"caps_lock", {"caps lock", "caps lock", "bloqueo de mayúsculas", "bloqueig de majúscules"}},
    {"num_lock", {"num lock", "num lock", "bloqueo numérico", "bloqueig numèric"}}, {"scroll_lock", {"scroll lock", "scroll lock", "bloqueo de desplazamiento", "bloqueig de desplaçament"}},
    {"pause", {"pause", "pause", "pausa", "pausa"}}, {"print", {"print screen", "print screen", "imprimir pantalla", "imprimeix pantalla"}},
    {"underscore", {"sublinhado", "underscore", "guion bajo", "guió baix"}}, {"double-quote", {"aspas", "double quote", "comillas", "cometes"}},
    {"kp", {"teclado numérico", "keypad", "teclado numérico", "teclat numèric"}}, {"window", {"super", "windows", "windows", "windows"}},
    {NULL, {NULL, NULL, NULL, NULL}}
};
static const char *key_name(const KeyName *k, int li) {
    if (li >= L_N) { const char *v = ext_get(li, 'k', k->id); if (v) return v; li = L_EN; }
    return k->name[k->name[li] ? li : L_EN];
}
/* traduz "Control_A", "alt_f4", "shift-Page_Up", "space"... para o idioma; devolve texto novo (free) */
static char *translate_key(const char *in, int li) {
    Buf B = {0}; size_t n = strlen(in);
    char *low = xmalloc(n + 1); for (size_t i = 0; i <= n; i++) low[i] = (char)tolower((unsigned char)in[i]);
    size_t pos = 0;
    while (pos < n) {
        size_t best = 0; const KeyName *bk = NULL;
        for (const KeyName *k = key_tab; k->id; k++) {
            size_t l = strlen(k->id);
            if (l > best && !strncmp(low + pos, k->id, l) && (low[pos + l] == 0 || low[pos + l] == '_' || low[pos + l] == '-')) { best = l; bk = k; }
        }
        if (bk) { if (B.n) bputs(&B, " "); bputs(&B, key_name(bk, li)); pos += best; }
        else {
            size_t e = pos; while (e < n && low[e] != '_' && low[e] != '-') e++;
            if (e == pos) { pos++; continue; }
            if (B.n) bputs(&B, " ");
            if (low[pos] == 'f' && e - pos <= 3 && isdigit((unsigned char)low[pos + 1])) { bputs(&B, "F "); bput(&B, in + pos + 1, e - pos - 1); }   /* F1..F24 */
            else bput(&B, in + pos, e - pos);
            pos = e;
        }
        while (pos < n && (low[pos] == '_' || low[pos] == '-')) pos++;
    }
    free(low);
    return B.b ? B.b : xstrdup("");
}

/* ---- dicionarios -------------------------------------------------------------------------------------
   Arquivo do usuario (DictFile), uma entrada por linha:  palavra = como falar     (# comeca comentario).
   Vale para palavras inteiras, sem diferenciar maiusculas de minusculas. Sempre ativo. */
typedef struct { char *from, *to; } DictEnt;
static DictEnt *g_dict; static int g_ndict;
static void dict_add(const char *from, const char *to) {
    if (g_ndict >= 5000) return;
    g_dict = xrealloc(g_dict, (size_t)(g_ndict + 1) * sizeof *g_dict);
    g_dict[g_ndict].from = xstrdup(from); g_dict[g_ndict].to = xstrdup(to); g_ndict++;
}
static void dict_load(const char *path);
static void dict_clear(void) { for (int i = 0; i < g_ndict; i++) { free(g_dict[i].from); free(g_dict[i].to); } free(g_dict); g_dict = NULL; g_ndict = 0; }
static void dict_load(const char *path) {
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "r"); if (!f) { LOG("dicionario: nao abri %s", path); return; }
    char line[1024]; int n0 = g_ndict;
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#'); if (h) *h = 0;
        char *eq = strchr(line, '='); if (!eq) continue;
        *eq = 0; char *a = line, *b = eq + 1;
        while (*a && isspace((unsigned char)*a)) a++;
        size_t la = strlen(a); while (la && isspace((unsigned char)a[la - 1])) a[--la] = 0;
        while (*b && isspace((unsigned char)*b)) b++;
        size_t lb = strlen(b); while (lb && isspace((unsigned char)b[lb - 1])) b[--lb] = 0;
        if (la && lb) dict_add(a, b);
    }
    fclose(f); LOG("dicionario: %d entradas de %s", g_ndict - n0, path);
}
/* recarrega o dicionario quando o arquivo muda (checa no maximo a cada 1 s), para a edicao valer sem reiniciar nada */
static void dict_reload_if_changed(const char *path) {
    static double last_check; static time_t mt; static off_t sz = -1; static int inited;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec + ts.tv_nsec / 1e9;
    if (!path || !path[0] || now - last_check < 1.0) return; last_check = now;
    struct stat st; time_t m2 = 0; off_t s2 = -1; if (!stat(path, &st)) { m2 = st.st_mtime; s2 = st.st_size; }
    if (!inited) { inited = 1; mt = m2; sz = s2; return; }   /* a carga inicial ja foi feita no main */
    if (m2 == mt && s2 == sz) return;
    mt = m2; sz = s2;
    dict_clear(); dict_load(path); LOG("dicionario recarregado (%d entradas)", g_ndict);
}
static const char *dict_find(const char *core) {                 /* o usuario vale mais que o dicionario interno */
    for (int i = 0; i < g_ndict; i++) if (!strcasecmp(g_dict[i].from, core)) return g_dict[i].to;
    return NULL;
}
/* dicionario interno do perfil tecnico (portugues) */
static const struct { const char *from, *to; } tech_dict[] = {
    {"sudo", "sudô"}, {"grep", "grép"}, {"inet", "inét"}, {"inet6", "inét seis"}, {"mtu", "ême tê u"}, {"qdisc", "quê disc"},
    {"localhost", "lôcal rôst"}, {"lo", "lô"}, {"brd", "broadcast"}, {"fifo", "fáifo"}, {"noqueue", "nô quiú"},
    {"ifconfig", "ai éfe config"}, {"chmod", "tchê mod"}, {"chown", "tchê ôn"}, {"systemctl", "sistem cê tê éle"},
    {"journalctl", "jornal cê tê éle"}, {"nginx", "êngine ics"}, {"apache", "apátchi"}, {"kernel", "kérnel"},
    {NULL, NULL}
};
static const char *tech_dict_find(const char *core) {
    for (int i = 0; tech_dict[i].from; i++) if (!strcasecmp(tech_dict[i].from, core)) return tech_dict[i].to;
    return NULL;
}
static const char *const tech_acronyms[] = {
    "DNS", "DHCP", "TCP", "UDP", "ICMP", "HTTP", "HTTPS", "SSH", "FTP", "SFTP", "VPN", "LAN", "WAN", "NAT", "MAC", "CPU", "RAM", "GPU",
    "USB", "SSD", "HDD", "URL", "URI", "API", "JSON", "XML", "CLI", "GUI", "TLS", "SSL", "ARP", "VLAN", "SMTP", "IMAP", "POP", "SNMP",
    "NTP", "BGP", "OSPF", "RIP", "MTU", "TTL", "ISP", "SQL", "PDF", "ISO", "BIOS", "UEFI", "LTS", "SO", "IP", "IPv4", "IPv6", NULL
};
static int is_acronym(const char *c) { for (int i = 0; tech_acronyms[i]; i++) if (!strcmp(tech_acronyms[i], c)) return 1; return 0; }
#define cfg_profile_tech cfg_profile_tech_v      /* ligado/desligado por "Profile technical" no arquivo de configuracao */

#define SPELL_ON "\x1b\\tn=spell\\"
#define SPELL_OFF "\x1b\\tn=normal\\"
static void put_spelled(Buf *B, const char *s, size_t n) { bputs(B, SPELL_ON); bput(B, s, n); bputs(B, SPELL_OFF); }
static int is_hex(int c) { return isxdigit((unsigned char)c); }

/* Tenta as regras tecnicas num "miolo" (palavra sem pontuacao nas pontas). Devolve 1 se escreveu em B. */
static int tech_rewrite(Buf *B, const char *c, int li) {
    size_t n = strlen(c); if (!n) return 0;
    /* IPv4 com /mascara ou :porta */
    {
        int g = 0; const char *p = c; int ok = 1;
        for (; g < 4 && ok; g++) {
            int d = 0; while (isdigit((unsigned char)*p) && d < 4) { p++; d++; }
            if (d < 1 || d > 3) { ok = 0; break; }
            if (g < 3) { if (*p == '.') p++; else ok = 0; }
        }
        if (ok && g == 4 && (*p == 0 || ((*p == '/' || *p == ':') && isdigit((unsigned char)p[1])))) {
            const char *q = c;
            for (int i = 0; i < 4; i++) {
                const char *e = q; while (isdigit((unsigned char)*e)) e++;
                bput(B, q, (size_t)(e - q)); if (i < 3) { bputs(B, " "); bputs(B, wtxt(li, W_DOT)); bputs(B, " "); }
                q = e + (*e == '.' ? 1 : 0);
            }
            if (*p == '/') { bputs(B, " "); bputs(B, wtxt(li, W_SLASH)); bputs(B, " "); bputs(B, p + 1); }
            else if (*p == ':') { bputs(B, " "); bputs(B, wtxt(li, W_PORT)); bputs(B, " "); bputs(B, p + 1); }
            return 1;
        }
    }
    /* MAC xx:xx:xx:xx:xx:xx (ou com '-') */
    if (n == 17) {
        int ok = 1; for (size_t i = 0; i < 17 && ok; i++) ok = (i % 3 == 2) ? (c[i] == ':' || c[i] == '-') : is_hex(c[i]);
        if (ok) { for (int i = 0; i < 6; i++) { if (i) bputs(B, ", "); put_spelled(B, c + i * 3, 2); } return 1; }
    }
    /* hexadecimal 0x... */
    if (n > 2 && c[0] == '0' && (c[1] == 'x' || c[1] == 'X')) {
        int ok = 1; for (size_t i = 2; i < n && ok; i++) ok = is_hex(c[i]);
        if (ok) { bputs(B, wtxt(li, W_ZEROX)); bputs(B, " "); put_spelled(B, c + 2, n - 2); return 1; }
    }
    /* IPv6 (com ou sem /prefixo): grupos hexadecimais separados por ':' */
    {
        int colons = 0, hexl = 0, dcol = 0, ok = n >= 3; size_t body = n;
        for (size_t i = 0; i < n && ok; i++) {
            if (c[i] == '/') { body = i; for (size_t k = i + 1; k < n; k++) if (!isdigit((unsigned char)c[k])) ok = 0; break; }
            if (c[i] == ':') { colons++; if (i && c[i - 1] == ':') dcol = 1; }
            else if (is_hex(c[i])) { if (isalpha((unsigned char)c[i])) hexl = 1; }
            else ok = 0;
        }
        if (ok && colons >= 2 && (dcol || hexl || colons >= 5)) {
            size_t i = 0;
            while (i < body) {
                if (c[i] == ':') { bputs(B, " "); bputs(B, wtxt(li, W_COLON)); bputs(B, " "); i++; continue; }
                size_t e = i; while (e < body && c[e] != ':') e++;
                put_spelled(B, c + i, e - i); i = e;
            }
            if (body < n) { bputs(B, " "); bputs(B, wtxt(li, W_SLASH)); bputs(B, " "); bputs(B, c + body + 1); }
            return 1;
        }
    }
    /* siglas conhecidas, em maiusculas */
    if (is_acronym(c)) { put_spelled(B, c, n); return 1; }
    /* nomes de interface de rede: eth0, wlan0, enp3s0, wlp2s0, docker0, br-..., veth... */
    {
        static const char *const pre[] = { "eth", "wlan", "enp", "eno", "ens", "wlp", "wlo", "docker", "veth", "virbr", "tun", "tap", "wg", NULL };
        for (int i = 0; pre[i]; i++) {
            size_t l = strlen(pre[i]);
            if (!strncmp(c, pre[i], l) && n > l && isdigit((unsigned char)c[n - 1])) {
                int ok = 1; for (size_t k = l; k < n && ok; k++) ok = isalnum((unsigned char)c[k]);
                if (ok) { put_spelled(B, c, n); return 1; }
            }
        }
    }
    /* numero + unidade: 10MB, 100Mbps, 5ms */
    {
        const char *p = c; while (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) p++;
        if (p > c && *p) {
            static const struct { const char *u; const char *name[L_N]; } un[] = {
                {"kb", {"quilobytes", "kilobytes", "kilobytes", "quilobytes"}}, {"mb", {"megabytes", "megabytes", "megabytes", "megabytes"}},
                {"gb", {"gigabytes", "gigabytes", "gigabytes", "gigabytes"}}, {"tb", {"terabytes", "terabytes", "terabytes", "terabytes"}},
                {"kib", {"quibibytes", "kibibytes", "kibibytes", "quibibytes"}}, {"mib", {"mebibytes", "mebibytes", "mebibytes", "mebibytes"}},
                {"gib", {"gibibytes", "gibibytes", "gibibytes", "gibibytes"}}, {"kbps", {"quilobits por segundo", "kilobits per second", "kilobits por segundo", "quilobits per segon"}},
                {"mbps", {"megabits por segundo", "megabits per second", "megabits por segundo", "megabits per segon"}},
                {"gbps", {"gigabits por segundo", "gigabits per second", "gigabits por segundo", "gigabits per segon"}},
                {"ms", {"milissegundos", "milliseconds", "milisegundos", "mil·lisegons"}}, {NULL, {NULL, NULL, NULL, NULL}}
            };
            for (int i = 0; un[i].u; i++) if (!strcasecmp(p, un[i].u)) { bput(B, c, (size_t)(p - c)); bputs(B, " "); { const char *uv = li >= L_N ? ext_get(li, 'u', un[i].u) : NULL; bputs(B, uv ? uv : un[i].name[un[i].name[li < L_N ? li : L_EN] ? (li < L_N ? li : L_EN) : L_EN]); } return 1; }
        }
    }
    /* caminhos: /etc/ssh/sshd_config, ./run.sh, ~/pasta */
    if ((c[0] == '/' && n > 1) || !strncmp(c, "./", 2) || !strncmp(c, "../", 3) || !strncmp(c, "~/", 2)) {
        int letters = 0; for (size_t i = 0; i < n; i++) if (isalpha((unsigned char)c[i])) letters = 1;
        if (letters) {
            for (size_t i = 0; i < n; i++) {
                const char *w = NULL;
                switch (c[i]) { case '/': w = wtxt(li, W_SLASH); break; case '.': w = wtxt(li, W_DOT); break; case '_': case '-': case '~': w = sym_name(li, c[i]); break; default: break; }
                if (w) { bputs(B, " "); bputs(B, w); bputs(B, " "); } else bput(B, c + i, 1);
            }
            return 1;
        }
    }
    return 0;
}

/* Reescreve um trecho de texto puro (sem SSML): dicionario do usuario, depois dicionario e regras do perfil tecnico. */
static char *rewrite_run(const char *in, int li) {
    if (!g_ndict && !cfg_profile_tech) return xstrdup(in);
    Buf B = {0}; const char *p = in;
    while (*p) {
        if (isspace((unsigned char)*p)) { bput(&B, p, 1); p++; continue; }
        const char *s = p; while (*p && !isspace((unsigned char)*p)) p++;
        const char *a = s, *z = p;                                   /* miolo: sem pontuacao nas pontas */
        while (a < z && strchr("\"'([{<", *a)) a++;
        while (z > a && strchr("\"')]}>.,;:!?", z[-1])) z--;
        bput(&B, s, (size_t)(a - s));
        if (z > a) {
            size_t cl = (size_t)(z - a); char *core = xmalloc(cl + 1); memcpy(core, a, cl); core[cl] = 0;
            const char *rep = dict_find(core);
            if (!rep && cfg_profile_tech && li == L_PT) rep = tech_dict_find(core);
            if (rep) bputs(&B, rep);
            else if (!(cfg_profile_tech && tech_rewrite(&B, core, li))) bput(&B, core, cl);
            free(core);
        }
        bput(&B, z, (size_t)(p - z));
    }
    return B.b ? B.b : xstrdup("");
}

/* ---- SSML: prosodia e enfase ----------------------------------------------------------------------------- */
static int g_txt_rate = 100, g_txt_pitch = 100, g_txt_vol = 80;      /* valores-base do job (unidades do motor) */
static int g_txt_lang = L_PT;
typedef struct { int rate, pitch, vol; } Prosody;
static double parse_factor(const char *v, int *ok_abs, double *abs_val, int kind) {   /* kind: 0 taxa, 1 tom, 2 volume */
    static const struct { const char *w; double r, p, v; } wd[] = {
        {"x-slow", 0.5, 0.7, 0.2}, {"slow", 0.75, 0.85, 0.5}, {"medium", 1, 1, 1}, {"default", 1, 1, 1},
        {"fast", 1.5, 1.2, 1.4}, {"x-fast", 2, 1.4, 1.8}, {"x-low", 0.5, 0.7, 0.2}, {"low", 0.75, 0.85, 0.5},
        {"high", 1.5, 1.2, 1.4}, {"x-high", 2, 1.4, 1.8}, {"silent", 0, 0, 0}, {"x-soft", 0.5, 0.7, 0.2},
        {"soft", 0.75, 0.85, 0.5}, {"loud", 1.5, 1.2, 1.4}, {"x-loud", 2, 1.4, 1.8}, {NULL, 0, 0, 0}
    };
    *ok_abs = 0; *abs_val = 0;
    for (int i = 0; wd[i].w; i++) if (!strcasecmp(v, wd[i].w)) return kind == 0 ? wd[i].r : kind == 1 ? wd[i].p : wd[i].v;
    char *end; double x = strtod(v, &end);
    if (end == v) return 1.0;
    if (!strcmp(end, "%")) return (v[0] == '+' || v[0] == '-') ? 1.0 + x / 100.0 : x / 100.0;
    if (!strcasecmp(end, "st")) return exp_approx(x * 0.057762265);
    if (!strcasecmp(end, "db")) return exp_approx(x * 0.115129255);
    if (*end == 0 && kind == 2 && v[0] != '+' && v[0] != '-') { *ok_abs = 1; *abs_val = x; return 1.0; }   /* volume numerico = absoluto (0-100) */
    if (*end == 0 && kind == 0) return x;                                                                  /* taxa numerica = multiplicador */
    return 1.0;
}
static void emit_prosody(Buf *B, int rate, int pitch, int vol) {
    char esc[96]; snprintf(esc, sizeof esc, "\x1b\\rate=%d\\\x1b\\pitch=%d\\\x1b\\vol=%d\\", clampi(rate, 50, 400), clampi(pitch, 50, 200), clampi(vol, 0, 100));
    bputs(B, esc);
}

/* ---- conversor principal --------------------------------------------------------------------------------
   Devolve o texto do motor e a lista de nomes das marcas (indice+1 = id da marca no motor). */
static void flush_run(Buf *B, Buf *run, int lvl, int li) {
    if (!run->n) return;
    char *rw = rewrite_run(run->b, li);
    for (const char *p = rw; *p;) {
        unsigned char c = (unsigned char)*p;
        if (c == 0x1b) {                                           /* sequencia de controle inserida por nos: passa inteira */
            const char *q = p + 1; if (*q == '\\') { q++; while (*q && *q != '\\') q++; if (*q) q++; }
            bput(B, p, (size_t)(q - p)); p = q; continue;
        }
        if (lvl && c < 0x80) {
            const Punct *pt; int done = 0;
            for (pt = punct_tab; pt->ch; pt++) if (pt->ch[0] == (char)c && pt->lvl <= lvl) {
                bputs(B, " "); bputs(B, punct_name(pt, li)); bputs(B, " ");
                if (pt->lvl == 3) bput(B, (const char *)&c, 1);   /* mantem a pontuacao para a pausa */
                done = 1; break;
            }
            if (done) { p++; continue; }
        }
        bput(B, p, 1); p++;
    }
    free(rw); run->n = 0; if (run->b) run->b[0] = 0;
}

static char *to_engine_text(const char *in, int msgtype, const char *punct, char ***names, int *nnames) {
    Buf B = {0}, R = {0}; *names = NULL; *nnames = 0; int li = g_txt_lang;
    int lvl = !strcmp(punct, "all") ? 3 : !strcmp(punct, "most") ? 2 : !strcmp(punct, "some") ? 1 : 0;
    if (msgtype == SPD_MSGTYPE_CHAR || msgtype == SPD_MSGTYPE_KEY) {
        if (msgtype == SPD_MSGTYPE_CHAR) {
            if (!strcmp(in, " ")) return xstrdup(wtxt(li, W_SPACE));
            if (in[0] && !in[1]) for (const Punct *pt = punct_tab; pt->ch; pt++) if (pt->ch[0] == in[0]) return xstrdup(punct_name(pt, li));   /* simbolo: fala o nome */
            bputs(&B, SPELL_ON); bputs(&B, in); bputs(&B, SPELL_OFF);
            return B.b ? B.b : xstrdup("");
        }
        return translate_key(in, li);
    }
    int spell = 0, skip_sub = 0, sp = 0; Prosody stack[8];
    for (const char *p = in; *p;) {
        if (*p == '<') {
            const char *e = strchr(p, '>'); if (!e) break;
            size_t tl = (size_t)(e - p - 1); char *tag = strndup(p + 1, tl);
            int closing = tag[0] == '/'; const char *tn = tag + closing; char nm[32]; int k = 0;
            while (tn[k] && !isspace((unsigned char)tn[k]) && tn[k] != '/' && k < 31) { nm[k] = tolower((unsigned char)tn[k]); k++; } nm[k] = 0;
            char v[128];
            if (!strcmp(nm, "sub")) {
                if (!closing) {
                    if (attr(tag, "alias", v, sizeof v)) { flush_run(&B, &R, lvl, li); bputs(&R, v); flush_run(&B, &R, lvl, li); skip_sub = 1; }
                } else skip_sub = 0;
                free(tag); p = e + 1; continue;
            }
            flush_run(&B, &R, lvl, li);                                    /* qualquer outra etiqueta fecha o trecho de texto */
            if (!closing && !strcmp(nm, "mark")) {
                if (attr(tag, "name", v, sizeof v)) {
                    *names = xrealloc(*names, (*nnames + 1) * sizeof(char *)); (*names)[(*nnames)++] = xstrdup(v);
                    char esc[40]; snprintf(esc, sizeof esc, "\x1b\\mrk=%d\\", *nnames); bputs(&B, esc);
                }
            } else if (!closing && !strcmp(nm, "break")) {
                int ms = 0;
                if (attr(tag, "time", v, sizeof v)) { double t = atof(v); ms = strstr(v, "ms") ? (int)t : (int)(t * 1000); }
                else if (attr(tag, "strength", v, sizeof v)) {
                    ms = !strcmp(v, "none") ? 0 : !strcmp(v, "x-weak") ? 50 : !strcmp(v, "weak") ? 100 : !strcmp(v, "strong") ? 400 : !strcmp(v, "x-strong") ? 800 : 200;
                }
                if (ms > 0) { if (ms > 65535) ms = 65535; char esc[40]; snprintf(esc, sizeof esc, "\x1b\\pause=%d\\", ms); bputs(&B, esc); }
            } else if (!strcmp(nm, "say-as")) {
                if (!closing) {
                    if (attr(tag, "interpret-as", v, sizeof v) && (!strcmp(v, "characters") || !strcmp(v, "spell-out") || !strcmp(v, "letters")) && !spell) {
                        spell = 1; bputs(&B, SPELL_ON);
                    }
                } else if (spell) { spell = 0; bputs(&B, SPELL_OFF); }
            } else if (!strcmp(nm, "prosody") || !strcmp(nm, "emphasis")) {
                if (!closing) {
                    int cur_r = g_txt_rate, cur_p = g_txt_pitch, cur_v = g_txt_vol;
                    if (sp > 0) { cur_r = stack[sp - 1].rate; cur_p = stack[sp - 1].pitch; cur_v = stack[sp - 1].vol; }
                    int nr = cur_r, np = cur_p, nv = cur_v, ab; double av, f;
                    if (!strcmp(nm, "prosody")) {
                        if (attr(tag, "rate", v, sizeof v)) { f = parse_factor(v, &ab, &av, 0); nr = (int)(cur_r * f + 0.5); }
                        if (attr(tag, "pitch", v, sizeof v)) { f = parse_factor(v, &ab, &av, 1); np = (int)(cur_p * f + 0.5); }
                        if (attr(tag, "volume", v, sizeof v)) { f = parse_factor(v, &ab, &av, 2); nv = ab ? (int)av : (int)(cur_v * f + 0.5); }
                    } else {
                        const char *lv = attr(tag, "level", v, sizeof v) ? v : "moderate";
                        if (!strcmp(lv, "strong")) { np = np * 115 / 100; nv = nv * 110 / 100; nr = nr * 90 / 100; }
                        else if (!strcmp(lv, "reduced")) { nv = nv * 80 / 100; }
                        else if (strcmp(lv, "none")) { np = np * 108 / 100; nr = nr * 95 / 100; }
                    }
                    nr = clampi(nr, 50, 400); np = clampi(np, 50, 200); nv = clampi(nv, 0, 100);
                    if (sp < 8) { stack[sp].rate = nr; stack[sp].pitch = np; stack[sp].vol = nv; sp++; emit_prosody(&B, nr, np, nv); }
                } else if (sp > 0) {
                    sp--; int br = g_txt_rate, bp = g_txt_pitch, bv = g_txt_vol;
                    if (sp > 0) { br = stack[sp - 1].rate; bp = stack[sp - 1].pitch; bv = stack[sp - 1].vol; }
                    emit_prosody(&B, br, bp, bv);
                }
            }
            free(tag); p = e + 1; continue;
        }
        if (skip_sub) { p++; continue; }
        if (*p == '&') {
            const char *e = strchr(p, ';');
            if (e && e - p < 10) {
                char ent[12]; size_t n = (size_t)(e - p - 1); memcpy(ent, p + 1, n); ent[n] = 0;
                int ok = 1;
                if (!strcmp(ent, "amp")) bputs(&R, "&"); else if (!strcmp(ent, "lt")) bputs(&R, "<"); else if (!strcmp(ent, "gt")) bputs(&R, ">");
                else if (!strcmp(ent, "quot")) bputs(&R, "\""); else if (!strcmp(ent, "apos")) bputs(&R, "'");
                else if (ent[0] == '#') put_cp(&R, ent[1] == 'x' ? (uint32_t)strtoul(ent + 2, NULL, 16) : (uint32_t)strtoul(ent + 1, NULL, 10));
                else ok = 0;
                if (ok) { p = e + 1; continue; }
            }
        }
        unsigned char c = (unsigned char)*p;
        if (c < 0x20) { if (c == '\n' || c == '\t' || c == '\r') bputs(&R, " "); p++; continue; }   /* controles do usuario nunca chegam ao motor */
        bput(&R, p, 1); p++;
    }
    flush_run(&B, &R, lvl, li);
    free(R.b);
    return B.b ? B.b : xstrdup("");
}
