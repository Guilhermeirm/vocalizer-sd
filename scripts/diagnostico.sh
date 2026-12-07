#!/bin/bash
# Junta as informacoes do Vocalizer num unico arquivo de texto para anexar a um relato de problema.
# Uso: ./diagnostico.sh        (gera ~/vocalizer-diagnostico-DATA.txt)
# Nao envia nada para lugar nenhum e nao inclui senhas. O texto que voce digitou so aparece se o log do modulo estiver ligado (LogText yes).
OUT="$HOME/vocalizer-diagnostico-$(date +%Y%m%d-%H%M%S).txt"
CONF="$HOME/.config/speech-dispatcher/modules/vocalizer.conf"
SDCONF="$HOME/.config/speech-dispatcher/speechd.conf"
CACHE="$HOME/.cache/vocalizer-sd"
sec() { printf '\n==================== %s ====================\n' "$1"; }
run() { printf '$ %s\n' "$*"; "$@" 2>&1 | head -${LINHAS:-60}; }
{
echo "Diagnostico do Vocalizer - $(date)"
sec "Sistema"
run uname -a
run lsb_release -ds
printf 'Sessao: %s | tela: %s\n' "${XDG_SESSION_TYPE:-?}" "${DISPLAY:-sem DISPLAY}"
sec "Versoes"
for c in speech-dispatcher orca espeak-ng gcc; do printf '%s: ' "$c"; command -v "$c" >/dev/null && "$c" --version 2>&1 | grep -v -i "authoriz\|xcb" | head -1 || echo "nao instalado"; done
sec "Configuracao do modulo ($CONF)"
if [ -f "$CONF" ]; then grep -v '^[[:space:]]*#' "$CONF" | grep -v '^[[:space:]]*$'; else echo "NAO EXISTE"; fi
sec "Bloco do Vocalizer no speechd.conf"
if [ -f "$SDCONF" ]; then grep -n -i 'vocalizer\|espeak\|AddModule\|DefaultModule' "$SDCONF"; else echo "NAO EXISTE $SDCONF"; fi
sec "Pastas de voz e de dados"
grep -E '^[[:space:]]*(LibDir|CommonDir|VoiceDir|VoiceRoot)[[:space:]]' "$CONF" 2>/dev/null | sed -E 's/^[[:space:]]*([A-Za-z]+)[[:space:]]+/\1\t/' | while IFS=$'\t' read -r chave d; do
  printf '%s %s -> ' "$chave" "$d"; if [ -d "$d" ]; then echo "ok ($(du -sh "$d" 2>/dev/null | cut -f1))"; else echo "NAO ENCONTRADA"; fi
done
sec "Modulo compilado"
BIN="$HOME/.local/share/vocalizer-sd/sd_vocalizer"
ls -la "$BIN" 2>&1
printf 'recarga automatica do dicionario: '; grep -a -c 'dicionario recarregado' "$BIN" 2>/dev/null || true
printf 'suporte a VoiceRoot: '; grep -a -c 'pasta de voz' "$BIN" 2>/dev/null || true
printf 'suporte a varias vozes: '; grep -a -c 'voz em uso' "$BIN" 2>/dev/null || true
sec "Dicionario do usuario"
DF="$(grep -E '^[[:space:]]*DictFile[[:space:]]' "$CONF" 2>/dev/null | sed -E 's/^[[:space:]]*DictFile[[:space:]]+//' | tail -1)"
if [ -n "$DF" ] && [ -f "$DF" ]; then echo "arquivo: $DF ($(stat -c %y "$DF" | cut -c1-19))"; cat "$DF" | head -60; else echo "sem dicionario ($DF)"; fi
sec "Processos"
pgrep -a 'speech-dispatch|sd_vocalizer|sd_espeak|orca' 2>&1 | head -20
sec "Speech Dispatcher: modulos e vozes"
if command -v spd-say >/dev/null; then run spd-say -O; LINHAS=40 run spd-say -L; fi
sec "Audio"
if command -v pactl >/dev/null; then run pactl info; run pactl list short sinks; fi
sec "Relatorios de queda (mais recente)"
if ls "$CACHE"/crash-* >/dev/null 2>&1; then
  ls -la "$CACHE"; f="$(ls -t "$CACHE"/crash-* | head -1)"; echo "--- $f ---"; LINHAS=200 run cat "$f"
else echo "nenhum relatorio de queda (bom sinal)"; fi
sec "Log do modulo (ultimas 150 linhas)"
LF="$(grep -E '^[[:space:]]*LogFile' "$CONF" 2>/dev/null | awk '{print $2}' | tail -1)"
if [ -n "$LF" ] && [ -f "$LF" ]; then echo "arquivo: $LF ($(du -h "$LF" | cut -f1))"; tail -150 "$LF"; else echo "log do modulo desligado (LogFile comentado). Ligue para investigar problemas de fala."; fi
sec "Linhas importantes do log (versao, dicionario, vozes)"
[ -n "$LF" ] && [ -f "$LF" ] && grep -a 'iniciando modulo\|dicionario\|pasta de voz\|voz disponivel\|motor pronto\|voz em uso\|PROCESSO DO MOTOR' "$LF" | tail -25
sec "Registro do sistema (speech-dispatcher, ultimos avisos)"
command -v journalctl >/dev/null && journalctl --user -b --no-pager 2>/dev/null | grep -i 'speech-dispatch\|sd_vocalizer\|orca' | tail -30
} > "$OUT" 2>&1
echo "Pronto: $OUT"
echo "Tamanho: $(du -h "$OUT" | cut -f1). Anexe esse arquivo ao relato do problema (aba Issues do projeto no GitHub), revisando antes o conteudo."
