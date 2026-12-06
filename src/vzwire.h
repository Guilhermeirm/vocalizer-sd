/* vzwire.h - protocolo entre o modulo ("front") e o processo do motor ("host"), sobre um socketpair Unix.
   Cada mensagem tem um cabecalho fixo (tipo, tamanho, id da fala) seguido do conteudo. */
#ifndef VZWIRE_H
#define VZWIRE_H
#include "vzcommon.h"
#include <sys/ioctl.h>

enum {
    W_SPEAK = 1,    /* front -> host: sintetizar um texto (conteudo: WSpeak + texto)      */
    W_STOP,         /* front -> host: abortar a sintese em andamento                       */
    W_PING,         /* front -> host: verificacao de vida (conteudo: WPong com a sequencia) */
    W_QUIT,         /* front -> host: encerrar                                              */
    W_READY = 16,   /* host -> front: motor pronto (ou erro de inicializacao)               */
    W_PCM,          /* host -> front: bloco de audio + marcas                               */
    W_DONE,         /* host -> front: sintese concluida                                     */
    W_PONG          /* host -> front: resposta ao PING                                      */
};

#pragma pack(push, 1)
typedef struct { uint32_t type, len; uint64_t id; } WHdr;
typedef struct { int32_t rate, pitch, vol; uint32_t textlen; int32_t vidx; } WSpeak;              /* + texto (textlen bytes) */
typedef struct { uint32_t nbytes, nmarks; } WPcm;                                    /* + WMark[nmarks] + pcm */
typedef struct { uint64_t pos; uint32_t id, pad; } WMark;
typedef struct { uint32_t status, rc; } WDone;                                       /* status: 0 ok, 1 abortada, 2 erro do motor */
typedef struct { uint64_t seq, progress; uint32_t busy, pad; } WPong;
#define W_MAXVOICES 64
typedef struct { char name[64], lang[16], engine_lang[64]; } WVoice;
typedef struct {
    uint32_t nvoices; WVoice vl[W_MAXVOICES];
    uint32_t ok; char msg[256];
    char voice[128], lang[16], engine_lang[128];
    int32_t d_rate, d_pitch, d_vol; uint8_t ver[4];
} WReady;
#pragma pack(pop)
#define W_MAXLEN (1u << 20)

/* envio: o quadro e enviado inteiro, nunca pela metade; so desiste (timeout_ms >= 0) se nada foi enviado */
static int wire_send(int fd, uint32_t type, uint64_t id, const void *a, size_t na, const void *b, size_t nb, int timeout_ms) {
    WHdr h = { type, (uint32_t)(na + nb), id };
    struct iovec iov[3] = { { &h, sizeof h }, { (void *)a, na }, { (void *)b, nb } };
    size_t total = sizeof h + na + nb, sent = 0; double t0 = now_ms();
    while (sent < total) {
        struct iovec v[3]; int nv = 0; size_t skip = sent;
        for (int i = 0; i < 3; i++) {
            if (skip >= iov[i].iov_len) { skip -= iov[i].iov_len; continue; }
            v[nv].iov_base = (char *)iov[i].iov_base + skip; v[nv].iov_len = iov[i].iov_len - skip; skip = 0; nv++;
        }
        struct msghdr m; memset(&m, 0, sizeof m); m.msg_iov = v; m.msg_iovlen = (size_t)nv;
        ssize_t r = sendmsg(fd, &m, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (r > 0) { sent += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (timeout_ms >= 0 && now_ms() - t0 > timeout_ms && sent == 0) return -2;
            struct pollfd p = { fd, POLLOUT, 0 }; poll(&p, 1, 20); continue;
        }
        return -1;
    }
    return 0;
}

/* leitor incremental: acumula bytes e entrega quadros completos */
typedef struct { uint8_t *buf; size_t cap, len, off; } WReader;
static void wr_free(WReader *r) { free(r->buf); memset(r, 0, sizeof *r); }
/* devolve 1 com o quadro em h e payload (valido ate wr_consume), 0 se incompleto, -1 se invalido */
static int wr_next(WReader *r, WHdr *h, const uint8_t **payload) {
    if (r->len - r->off < sizeof(WHdr)) return 0;
    memcpy(h, r->buf + r->off, sizeof *h);
    if (h->len > W_MAXLEN) return -1;
    if (r->len - r->off < sizeof(WHdr) + h->len) return 0;
    *payload = r->buf + r->off + sizeof(WHdr); return 1;
}
static void wr_consume(WReader *r, const WHdr *h) {
    r->off += sizeof(WHdr) + h->len;
    if (r->off == r->len) r->off = r->len = 0;
}
/* le o que houver (espera ate timeout_ms). >0 bytes lidos, 0 tempo esgotado, -1 EOF/erro */
static int wr_fill(WReader *r, int fd, int timeout_ms) {
    struct pollfd p = { fd, POLLIN, 0 };
    int pr = poll(&p, 1, timeout_ms);
    if (pr < 0) return errno == EINTR ? 0 : -1;
    if (pr == 0) return 0;
    if (r->off && r->off == r->len) r->off = r->len = 0;
    if (r->cap - r->len < 65536) {
        if (r->off) { memmove(r->buf, r->buf + r->off, r->len - r->off); r->len -= r->off; r->off = 0; }
        if (r->cap - r->len < 65536) { r->cap = r->len + 131072; r->buf = xrealloc(r->buf, r->cap); }
    }
    ssize_t n = recv(fd, r->buf + r->len, r->cap - r->len, MSG_DONTWAIT);
    if (n > 0) { r->len += (size_t)n; return (int)n; }
    if (n == 0) return -1;
    if (errno == EAGAIN || errno == EINTR) return 0;
    return -1;
}

/* leitura bloqueante de um quadro inteiro (usada pela thread leitora do host). payload = malloc, quem chama libera */
static int wire_read_blocking(int fd, WHdr *h, uint8_t **payload) {
    size_t got = 0;
    while (got < sizeof *h) { ssize_t n = read(fd, (char *)h + got, sizeof *h - got); if (n > 0) got += (size_t)n; else if (n < 0 && errno == EINTR) continue; else return -1; }
    if (h->len > W_MAXLEN) return -1;
    *payload = xmalloc(h->len + 1); got = 0;
    while (got < h->len) { ssize_t n = read(fd, *payload + got, h->len - got); if (n > 0) got += (size_t)n; else if (n < 0 && errno == EINTR) continue; else { free(*payload); *payload = NULL; return -1; } }
    return 0;
}
#endif
