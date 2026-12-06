/* text_test.c - testes do conversor de texto (dicionarios, perfil tecnico, SSML/prosodia, teclas). make test-text */
#define main vz_unused_main
#include "sd_vocalizer.c"
#undef main
static int fails = 0, total = 0;
static char *vis(const char *s) {            /* ESC vira <ESC> para ler a saida */
    Buf B = {0};
    for (; *s; s++) { if (*s == 0x1b) bputs(&B, "<ESC>"); else bput(&B, s, 1); }
    return B.b ? B.b : xstrdup("");
}
static void expect_eq(const char *name, int msgtype, const char *lang, const char *punct, const char *in, const char *want) {
    char **nm; int nn; g_txt_lang = lang_index(lang); g_txt_rate = 100; g_txt_pitch = 100; g_txt_vol = 80;
    char *out = to_engine_text(in, msgtype, punct, &nm, &nn); char *v = vis(out); total++;
    if (strcmp(v, want)) { fails++; printf("FALHOU %s\n   entrada: %s\n   obtido : %s\n   esperado: %s\n", name, in, v, want); }
    for (int i = 0; i < nn; i++) free(nm[i]); free(nm); free(out); free(v);
}
static void expect_has(const char *name, const char *lang, const char *punct, const char *in, const char *needle, int want) {
    char **nm; int nn; g_txt_lang = lang_index(lang); g_txt_rate = 100; g_txt_pitch = 100; g_txt_vol = 80;
    char *out = to_engine_text(in, SPD_MSGTYPE_TEXT, punct, &nm, &nn); char *v = vis(out); total++;
    if ((strstr(v, needle) != NULL) != want) { fails++; printf("FALHOU %s\n   entrada: %s\n   obtido : %s\n   %s: %s\n", name, in, v, want ? "faltou" : "nao devia ter", needle); }
    for (int i = 0; i < nn; i++) free(nm[i]); free(nm); free(out); free(v);
}
#define T SPD_MSGTYPE_TEXT
int main(void) {
    cfg_profile_tech_v = 1;
    /* --- perfil tecnico --- */
    expect_eq("ipv4", T, "pt", "none", "<speak>192.168.0.1</speak>", "192 ponto 168 ponto 0 ponto 1");
    expect_eq("ipv4 cidr", T, "pt", "none", "<speak>10.0.0.5/24</speak>", "10 ponto 0 ponto 0 ponto 5 barra 24");
    expect_eq("ipv4 porta", T, "pt", "none", "<speak>10.0.0.5:8080</speak>", "10 ponto 0 ponto 0 ponto 5 porta 8080");
    expect_eq("ipv4 fim de frase", T, "pt", "none", "<speak>Use 8.8.8.8.</speak>", "Use 8 ponto 8 ponto 8 ponto 8.");
    expect_eq("ipv4 em ingles", T, "en", "none", "<speak>10.0.0.1/8</speak>", "10 dot 0 dot 0 dot 1 slash 8");
    expect_eq("nao e ip", T, "pt", "none", "<speak>versao 1.2.3 e 300.1</speak>", "versao 1.2.3 e 300.1");
    expect_eq("mac", T, "pt", "none", "<speak>ff:ff:ff:ff:ff:ff</speak>",
        "<ESC>\\tn=spell\\ff<ESC>\\tn=normal\\, <ESC>\\tn=spell\\ff<ESC>\\tn=normal\\, <ESC>\\tn=spell\\ff<ESC>\\tn=normal\\, <ESC>\\tn=spell\\ff<ESC>\\tn=normal\\, <ESC>\\tn=spell\\ff<ESC>\\tn=normal\\, <ESC>\\tn=spell\\ff<ESC>\\tn=normal\\");
    expect_eq("hex", T, "pt", "none", "<speak>0x1F</speak>", "zero xis <ESC>\\tn=spell\\1F<ESC>\\tn=normal\\");
    expect_eq("ipv6", T, "pt", "none", "<speak>fe80::1/64</speak>",
        "<ESC>\\tn=spell\\fe80<ESC>\\tn=normal\\ dois pontos  dois pontos <ESC>\\tn=spell\\1<ESC>\\tn=normal\\ barra 64");
    expect_eq("horario nao e ipv6", T, "pt", "none", "<speak>10:30:15</speak>", "10:30:15");
    expect_eq("sigla", T, "pt", "none", "<speak>Servidor DNS, ok</speak>", "Servidor <ESC>\\tn=spell\\DNS<ESC>\\tn=normal\\, ok");
    expect_eq("sigla minuscula fica", T, "pt", "none", "<speak>dns</speak>", "dns");
    expect_eq("interface", T, "pt", "none", "<speak>enp3s0</speak>", "<ESC>\\tn=spell\\enp3s0<ESC>\\tn=normal\\");
    expect_eq("unidade", T, "pt", "none", "<speak>100Mbps e 5ms e 10MB</speak>", "100 megabits por segundo e 5 milissegundos e 10 megabytes");
    expect_eq("caminho", T, "pt", "none", "<speak>/etc/ssh/sshd_config</speak>", " barra etc barra ssh barra sshd sublinhado config");
    expect_eq("dicionario interno", T, "pt", "none", "<speak>sudo apt</speak>", "sudô apt");
    cfg_profile_tech_v = 0;
    expect_eq("perfil padrao nao mexe", T, "pt", "none", "<speak>192.168.0.1 DNS sudo</speak>", "192.168.0.1 DNS sudo");
    cfg_profile_tech_v = 1;
    /* --- dicionario do usuario --- */
    { FILE *f = fopen("/tmp/vz_dict_test.txt", "w"); fputs("# teste\nkubectl = cube cétel\n  NVDA  =  ene vê dê a  # comentario\nsemigual\n=sem origem\n", f); fclose(f); }
    dict_load("/tmp/vz_dict_test.txt");
    expect_eq("dicionario usuario", T, "pt", "none", "<speak>Rode kubectl, depois KubeCtl.</speak>", "Rode cube cétel, depois cube cétel.");
    expect_eq("dicionario com espacos", T, "pt", "none", "<speak>NVDA</speak>", "ene vê dê a");
    expect_eq("dicionario vence interno", T, "pt", "none", "<speak>sudo</speak>", "sudô");
    /* --- marcas e pontuacao --- */
    expect_eq("marca antes do ip", T, "pt", "none", "<speak><mark name=\"0:9\"/>1.2.3.4<mark name=\"fim\"/></speak>", "<ESC>\\mrk=1\\1 ponto 2 ponto 3 ponto 4<ESC>\\mrk=2\\");
    expect_has("pontuacao nao ataca sequencias de controle", "pt", "some", "<speak>DNS (ok) 0xAB</speak>", "barra invertida", 0);
    expect_has("pontuacao some ainda funciona", "pt", "some", "<speak>a (b)</speak>", "abre parênteses", 1);
    expect_has("pontuacao em ingles", "en", "some", "<speak>a (b)</speak>", "open paren", 1);
    expect_has("pontuacao em espanhol", "es", "all", "<speak>a, b</speak>", "coma", 1);
    /* --- SSML --- */
    expect_eq("entidades", T, "pt", "none", "<speak>a &amp; b &lt;c&gt; &#233;</speak>", "a & b <c> é");
    expect_eq("controle do usuario removido", T, "pt", "none", "<speak>a\x1b\\rate=400\\b</speak>", "a\\rate=400\\b");
    expect_eq("sub", T, "pt", "none", "<speak>Veja <sub alias=\"quilobyte\">KB</sub> agora</speak>", "Veja quilobyte agora");
    expect_eq("prosody rate fast", T, "pt", "none", "<speak>oi <prosody rate=\"fast\">rapido</prosody> fim</speak>",
        "oi <ESC>\\rate=150\\<ESC>\\pitch=100\\<ESC>\\vol=80\\rapido<ESC>\\rate=100\\<ESC>\\pitch=100\\<ESC>\\vol=80\\ fim");
    expect_eq("prosody percentual", T, "pt", "none", "<speak><prosody rate=\"-20%\" pitch=\"+10%\" volume=\"50\">x</prosody></speak>",
        "<ESC>\\rate=80\\<ESC>\\pitch=110\\<ESC>\\vol=50\\x<ESC>\\rate=100\\<ESC>\\pitch=100\\<ESC>\\vol=80\\");
    expect_has("prosody aninhada restaura o pai", "pt", "none", "<speak><prosody rate=\"x-fast\">a<prosody pitch=\"low\">b</prosody>c</prosody></speak>", "<ESC>\\rate=200\\<ESC>\\pitch=100\\", 1);
    expect_has("emphasis strong", "pt", "none", "<speak><emphasis level=\"strong\">ai</emphasis></speak>", "\\pitch=115\\", 1);
    expect_has("fechamento sem abertura e ignorado", "pt", "none", "<speak>a</prosody>b</emphasis></speak>", "<ESC>", 0);
    expect_has("prosody sem fechar nao quebra", "pt", "none", "<speak><prosody rate=\"fast\">sem fim", "sem fim", 1);
    expect_has("volume limitado", "pt", "none", "<speak><prosody volume=\"500\">x</prosody></speak>", "\\vol=100\\", 1);
    expect_has("taxa limitada", "pt", "none", "<speak><prosody rate=\"1000%\">x</prosody></speak>", "\\rate=400\\", 1);
    /* --- teclas e caracteres por idioma --- */
    expect_eq("tecla pt", SPD_MSGTYPE_KEY, "pt", "none", "Control_A", "control A");
    expect_eq("tecla combinada", SPD_MSGTYPE_KEY, "pt", "none", "alt_f4", "alt F 4");
    expect_eq("tecla seta pt", SPD_MSGTYPE_KEY, "pt", "none", "Up", "seta para cima");
    expect_eq("tecla seta es", SPD_MSGTYPE_KEY, "es", "none", "Up", "flecha arriba");
    expect_eq("tecla seta ca", SPD_MSGTYPE_KEY, "ca", "none", "Up", "fletxa amunt");
    expect_eq("tecla combinada ca", SPD_MSGTYPE_KEY, "ca", "none", "Control_Shift_A", "control majúscules A");
    expect_eq("caractere espaco ca", SPD_MSGTYPE_CHAR, "ca", "none", " ", "espai");
    expect_has("pontuacao em catalao", "ca", "all", "<speak>a, b</speak>", "coma", 1);
    cfg_profile_tech_v = 1;
    expect_eq("unidade em catalao", T, "ca", "none", "<speak>10ms</speak>", "10 mil·lisegons");
    expect_eq("ip em catalao", T, "ca", "none", "<speak>10.0.0.1</speak>", "10 punt 0 punt 0 punt 1");
    cfg_profile_tech_v = 0;
    expect_eq("tecla space en", SPD_MSGTYPE_KEY, "en", "none", "space", "space");
    expect_eq("tecla page_up", SPD_MSGTYPE_KEY, "pt", "none", "shift_Page_Up", "shift page up");
    expect_eq("tecla desconhecida passa", SPD_MSGTYPE_KEY, "pt", "none", "xyzzy", "xyzzy");
    expect_eq("caractere simbolo pt", SPD_MSGTYPE_CHAR, "pt", "none", "@", "arroba");
    expect_eq("caractere simbolo en", SPD_MSGTYPE_CHAR, "en", "none", "@", "at");
    expect_eq("caractere espaco es", SPD_MSGTYPE_CHAR, "es", "none", " ", "espacio");
    expect_eq("caractere letra", SPD_MSGTYPE_CHAR, "pt", "none", "a", "<ESC>\\tn=spell\\a<ESC>\\tn=normal\\");
    /* --- idiomas por arquivo (LangDir) --- */
    snprintf(cfg_langdir, sizeof cfg_langdir, "idiomas");
    expect_eq("tecla seta fr", SPD_MSGTYPE_KEY, "fr", "none", "Up", "flèche haut");
    expect_eq("tecla combinada de", SPD_MSGTYPE_KEY, "de-DE", "none", "Control_A", "Strg A");
    expect_eq("caractere espaco it", SPD_MSGTYPE_CHAR, "it", "none", " ", "spazio");
    expect_has("pontuacao em frances", "fr", "all", "<speak>a, b</speak>", "virgule", 1);
    cfg_profile_tech_v = 1;
    expect_eq("ip em frances", T, "fr", "none", "<speak>10.0.0.1</speak>", "10 point 0 point 0 point 1");
    expect_eq("unidade em alemao", T, "de", "none", "<speak>10ms</speak>", "10 Millisekunden");
    cfg_profile_tech_v = 0;
    expect_eq("idioma sem arquivo cai em ingles", SPD_MSGTYPE_KEY, "nl", "none", "Up", "up");
    expect_eq("codigo malicioso cai em ingles", SPD_MSGTYPE_KEY, "../../etc/passwd", "none", "Up", "up");
    expect_eq("codigo com digitos cai em ingles", SPD_MSGTYPE_KEY, "x1", "none", "Up", "up");
    snprintf(cfg_langdir, sizeof cfg_langdir, "tests");
    expect_has("arquivo hostil nao injeta ESC do motor", "zz", "none", "<speak>(</speak>", "\x1b", 0);
    expect_eq("arquivo hostil sem controles", SPD_MSGTYPE_KEY, "zz", "none", "Up", "cima");
    printf("%d de %d verificacoes passaram\n", total - fails, total);
    return fails ? 1 : 0;
}
