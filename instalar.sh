#!/bin/bash
# instalar.sh - instala a voz Vocalizer como sintetizador do Speech Dispatcher (para usar com o Orca).
# A instalacao e feita so na sua pasta pessoal: nenhum arquivo do sistema e alterado.
# O unico uso de sudo e para instalar pacotes que faltarem (compilador, ALSA, Speech Dispatcher).
#
# Uso:
#   ./instalar.sh                    procura os arquivos da voz em ~/vocalizer
#   ./instalar.sh /outra/pasta       procura os arquivos da voz nessa pasta
#   ./instalar.sh --desinstalar      remove tudo o que este script instalou

DEST="$HOME/.local/share/vocalizer-sd"
CONFDIR="$HOME/.config/speech-dispatcher"
MODCONF="$CONFDIR/modules/vocalizer.conf"
USERCONF="$CONFDIR/speechd.conf"
MARK_INI="# >>> vocalizer (instalar.sh) >>>"
MARK_FIM="# <<< vocalizer (instalar.sh) <<<"
CRIADO="# arquivo criado pelo instalar.sh do Vocalizer"
SISTEMA_CONF="/etc/speech-dispatcher/speechd.conf"
AQUI="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"

die() { echo ""; echo "ERRO: $*" >&2; exit 1; }
reiniciar_speechd() { pkill -x speech-dispatch 2>/dev/null; pkill -x sd_vocalizer 2>/dev/null; sleep 1; }

# ---------------------------------------------------------------- desinstalar
if [ "${1:-}" = "--desinstalar" ]; then
    echo "Removendo o Vocalizer do Speech Dispatcher..."
    if [ -f "$USERCONF" ]; then
        tmp="$(mktemp)"
        awk -v ini="$MARK_INI" -v fim="$MARK_FIM" '$0==ini{skip=1;next} $0==fim{skip=0;next} !skip' "$USERCONF" > "$tmp"
        restante="$(grep -v '^[[:space:]]*#' "$tmp" | grep -v '^[[:space:]]*$')"
        if grep -qF "$CRIADO" "$USERCONF" && [ "$restante" = "Include \"$SISTEMA_CONF\"" ]; then
            rm -f "$USERCONF"; echo "  removido: $USERCONF (foi criado por este instalador)"
        else
            cp "$tmp" "$USERCONF"; echo "  bloco do Vocalizer removido de: $USERCONF"
        fi
        rm -f "$tmp"
    fi
    rm -f "$MODCONF" && echo "  removido: $MODCONF"
    rm -rf "$DEST" && echo "  removido: $DEST"
    reiniciar_speechd
    echo ""
    echo "Pronto. No Orca, escolha outro sintetizador (por exemplo espeak-ng) se ele ainda estiver apontando para o vocalizer."
    exit 0
fi

# ---------------------------------------------------------------- instalar
echo "== 1/6  Verificando o sistema"
[ "$(uname -m)" = "x86_64" ] || die "este modulo so funciona em computadores x86_64 (o seu e $(uname -m))."

faltam=""
if [ -f "$AQUI/sd_vocalizer.c" ]; then      # so precisa de compilador se for compilar a partir do fonte (no pacote .deb o binario ja vem pronto)
    command -v gcc >/dev/null 2>&1 || faltam="$faltam build-essential"
    [ -f /usr/include/alsa/asoundlib.h ] || faltam="$faltam libasound2-dev"
fi
command -v spd-say >/dev/null 2>&1 || faltam="$faltam speech-dispatcher"
command -v espeak-ng >/dev/null 2>&1 || faltam="$faltam espeak-ng"
if [ -n "$faltam" ]; then
    echo "   Faltam pacotes:$faltam"
    echo "   Vou instalar com sudo (pode pedir a sua senha)."
    sudo apt-get update && sudo apt-get install -y $faltam || die "nao consegui instalar:$faltam"
fi
echo "   ok"

echo "== 2/6  Procurando os arquivos da voz"
BASE="${1:-$HOME/vocalizer}"
[ -d "$BASE" ] || die "a pasta $BASE nao existe. Descompacte la o zip com o driver e a voz, ou passe outra pasta: ./instalar.sh /caminho"
DLL="$(find "$BASE" -type f -iname vplatform.dll -ipath '*AMD64*' -print -quit)"
[ -n "$DLL" ] || die "nao encontrei o vplatform.dll de 64 bits (pasta AMD64) dentro de $BASE"
LIBDIR="$(dirname "$DLL")"
[ -f "$LIBDIR/ve.dll" ] || die "nao encontrei o ve.dll ao lado do vplatform.dll em $LIBDIR"
COMMON="$(find "$BASE" -type d -name common -ipath '*ve2*' -print -quit)"
[ -n "$COMMON" ] || die "nao encontrei a pasta ve2/common dentro de $BASE"
VOICES="$(find "$BASE" -type d -name 'vocalizer-expressive2-voice-*' | sort)"
VOICE="$(printf '%s\n' "$VOICES" | head -1)"
[ -n "$VOICE" ] || die "nao encontrei a pasta da voz (vocalizer-expressive2-voice-...) dentro de $BASE"
echo "   DLLs:   $LIBDIR"
echo "   comum:  $COMMON"
echo "$VOICES" | sed 's/^/   voz:    /'

echo "== 3/6  Preparando o modulo"
mkdir -p "$DEST" || die "nao consegui criar $DEST"
if [ -f "$AQUI/sd_vocalizer.c" ]; then
    gcc -O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE -pie -Wl,-z,relro,-z,now -o "$DEST/sd_vocalizer" "$AQUI/sd_vocalizer.c" -lpthread -lasound || die "a compilacao falhou (veja as mensagens acima)"
    echo "   ok (compilado): $DEST/sd_vocalizer"
elif [ -x "$AQUI/sd_vocalizer" ]; then
    install -m 755 "$AQUI/sd_vocalizer" "$DEST/sd_vocalizer" || die "nao consegui copiar o modulo para $DEST"
    echo "   ok (binario do pacote): $DEST/sd_vocalizer"
else
    die "nao encontrei sd_vocalizer.c nem o binario sd_vocalizer ao lado deste script ($AQUI)"
fi
# arquivos de idioma (teclas, pontuacao, palavras): copia so os que faltam, para nao apagar os seus ajustes
mkdir -p "$DEST/idiomas" || die "nao consegui criar $DEST/idiomas"
if [ -d "$AQUI/idiomas" ]; then
    for f in "$AQUI"/idiomas/*.txt; do [ -f "$f" ] && [ ! -f "$DEST/idiomas/$(basename "$f")" ] && cp "$f" "$DEST/idiomas/"; done
    LISTA_IDIOMAS=""; for f in "$DEST"/idiomas/*.txt; do n="$(basename "$f" .txt)"; [ "$n" != modelo ] && LISTA_IDIOMAS="$LISTA_IDIOMAS$n "; done
    echo "   idiomas: $LISTA_IDIOMAS"
fi

echo "== 4/6  Gravando a configuracao do modulo"
mkdir -p "$CONFDIR/modules" || die "nao consegui criar $CONFDIR/modules"
# Se ja existir uma configuracao, guarda uma copia e mantem os valores que voce ajustou.
valor_antigo() { [ -f "$MODCONF" ] && grep -E "^[[:space:]]*$1[[:space:]]" "$MODCONF" | tail -1 | awk '{print $2}'; }
V_QUEUE="$(valor_antigo QueueMs)";       V_QUEUE="${V_QUEUE:-30}"
V_MINPLAY="$(valor_antigo MinPlayMs)";   V_MINPLAY="${V_MINPLAY:-350}"
V_MODHOLD="$(valor_antigo ModHoldMs)"; V_MODHOLD="${V_MODHOLD:-700}"
V_CHUNKMIN="$(valor_antigo ChunkMin)"; V_CHUNKMIN="${V_CHUNKMIN:-0}"
V_GRACE="$(valor_antigo GraceMs)";       V_GRACE="${V_GRACE:-70}"
V_IDLE="$(valor_antigo IdleMs)";         V_IDLE="${V_IDLE:-8000}"
V_LOGFILE="$(valor_antigo LogFile)"
V_MAXOPEN="$(valor_antigo MaxOpenVoices)"; V_MAXOPEN="${V_MAXOPEN:-4}"
V_PROFILE=default     # perfil tecnico desligado por padrao (ligue com Profile technical)
# voz padrao: a que ja era usada (a primeira VoiceDir antiga), senao a Fernanda, senao a primeira encontrada
V_DEFVOICE="$(valor_antigo DefaultVoice)"
if [ -z "$V_DEFVOICE" ] && [ -f "$MODCONF" ]; then
    V_DEFVOICE="$(grep -E '^[[:space:]]*VoiceDir' "$MODCONF" | head -1 | sed -n 's/.*voice-[a-z]*-\([A-Za-z]*\)-.*/\1/p')"
fi
if [ -z "$V_DEFVOICE" ]; then
    if printf '%s' "$VOICES" | grep -q Fernanda; then V_DEFVOICE=Fernanda; else V_DEFVOICE="$(printf '%s' "$VOICE" | sed -n 's/.*voice-[a-z]*-\([A-Za-z]*\)-.*/\1/p')"; fi
fi
# a voz padrao tem que existir de verdade: se a antiga (ex.: Fernanda) foi apagada, usa a primeira voz que foi encontrada agora
if [ -n "$V_DEFVOICE" ] && ! printf '%s\n' "$VOICES" | grep -qi -- "-$V_DEFVOICE-"; then
    echo "   Aviso: a voz padrao anterior ($V_DEFVOICE) nao esta mais em $BASE; usando outra voz encontrada."
    V_DEFVOICE=""
fi
if [ -z "$V_DEFVOICE" ]; then V_DEFVOICE="$(printf '%s' "$VOICE" | sed -n 's/.*voice-[a-z]*-\([A-Za-z]*\)-.*/\1/p')"; fi
if [ -f "$MODCONF" ] && grep -qE '^[[:space:]]*VoiceTune' "$MODCONF"; then TUNELINES="$(grep -E '^[[:space:]]*VoiceTune' "$MODCONF")"
else TUNELINES="#VoiceTune Felipe rate=110 volume=70
#VoiceTune Marisol pitch=105"; fi
EXTRALINES=""
if [ -f "$MODCONF" ]; then
    EXTRALINES="$(grep -E '^[[:space:]]*LangMap[[:space:]]' "$MODCONF")"
    OUTRAS="$(grep -E '^[[:space:]]*VoiceDir[[:space:]]' "$MODCONF" | awk '{ $1=""; sub(/^ /,""); print }' | grep -v -F "$BASE" )"
    [ -n "$OUTRAS" ] && EXTRALINES="$EXTRALINES
$(printf '%s\n' "$OUTRAS" | sed 's/^/VoiceDir /')"
fi
VOICELINES="VoiceRoot $BASE"
DICT="$CONFDIR/vocalizer-dict.txt"
KEYS="$CONFDIR/vocalizer-teclas.txt"
if [ ! -f "$KEYS" ]; then cat > "$KEYS" <<'KEOF'
# Nomes de tecla que o Orca fala (um por linha; # comeca comentario). O modulo deixa essas falas tocarem um minimo
# (MinPlayMs) antes de cortar, para o "tab" nao virar "ta". Ja vem embutidos: tab, enter, espaco, backspace, delete,
# escape, insert, home, end, page up/down, caps lock, num lock, control, shift, alt, super (e variantes em pt/en/es).
# Para acrescentar, escreva o nome exatamente como o Orca fala. Salvou o arquivo? Vale em ate 1 segundo, sem reiniciar.
# Para descobrir candidatos: python3 analisar_latencia.py (secao "Candidatas a tecla").
KEOF
fi
if [ ! -f "$DICT" ]; then cat > "$DICT" <<'DEOF'
# Dicionario de pronuncia do Vocalizer. Uma entrada por linha:  palavra = como falar
# (# comeca comentario). Vale para toda fala; o seu dicionario vence o interno do perfil tecnico.
# Exemplos (tire o # para usar):
#kubectl = cube cétel
#NVDA = ene vê dê a
DEOF
fi
if [ -f "$MODCONF" ]; then
    cp "$MODCONF" "$MODCONF.bak.$(date +%Y%m%d-%H%M%S)"
    echo "   (copia da configuracao antiga ao lado dela; mantidos: QueueMs=$V_QUEUE MinPlayMs=$V_MINPLAY GraceMs=$V_GRACE IdleMs=$V_IDLE)"
fi
if [ -n "$V_LOGFILE" ]; then LOGLINES="LogFile $V_LOGFILE
LogText yes"; else LOGLINES="#LogFile $HOME/.cache/vocalizer-sd.log
#LogText yes   (AVISO: grava o que voce digita, inclusive senhas; use so para diagnostico e apague o log depois)"; fi
cat > "$MODCONF" <<EOF
# Configuracao do modulo Vocalizer (gerada por instalar.sh)
LibDir $LIBDIR
CommonDir $COMMON
# Pastas onde procurar vozes: o modulo acha sozinho toda pasta vocalizer-expressive2-voice-* abaixo delas.
# Para adicionar uma voz, basta copiar a pasta dela para dentro de VoiceRoot e reiniciar o speechd (sem rodar o instalador).
# Pastas avulsas tambem podem entrar com linhas VoiceDir.
$VOICELINES
# Quantas vozes ficam carregadas na memoria ao mesmo tempo (as menos usadas sao fechadas). Minimo 2.
MaxOpenVoices $V_MAXOPEN
# Arquivos de idioma para teclas, pontuacao e palavras (fr.txt, de.txt, it.txt...). Veja idiomas/modelo.txt para criar outro.
LangDir $DEST/idiomas
# Se uma voz aparecer sem idioma no Speech Dispatcher, associe o codigo dela: LangMap CODIGO pt-BR
$EXTRALINES
DefaultVoice $V_DEFVOICE
# Ajuste por voz (opcional): VoiceTune NOME rate=VELOCIDADE pitch=TOM volume=VOLUME. Valores do motor: velocidade e tom 100 = normal
# (200 = o dobro da velocidade), volume 0 a 100 (padrao 80). Uma linha por voz; so vale para a voz citada.
$TUNELINES
# Dispositivo de audio do ALSA. "default" segue o dispositivo padrao do sistema.
AudioDevice default
# Tamanho do buffer do dispositivo em milissegundos.
BufferMs 120
# Modo de audio. "stream" mantem o fluxo de audio sempre aberto (sem estalos de partida e de parada,
# e com parada suave). "legacy" e o modo antigo, que abre e fecha o fluxo a cada fala.
AudioMode stream
# Quanto audio fica na fila do dispositivo, em ms. Menor para a fala mais depressa depois de cancelar;
# maior tolera melhor travadas do sistema. 30 foi medido como bom compromisso; se houver chiado ou picote, aumente para 40 ou 60.
QueueMs $V_QUEUE
# Fecha o fluxo de audio depois de tantos ms sem fala (poupa energia).
IdleMs $V_IDLE
# Repeticao de falas curtas. O Orca manda mensagens como "enter", "espaço" e "backspace" duas vezes, com um
# cancelamento no meio. Quando o cancelamento de uma fala curta e seguido pela MESMA mensagem dentro deste
# prazo (em ms), a fala que ja esta tocando continua em vez de recomecar: sai um "enter" so, sem pedaco.
# O aviso de parada ao servidor sai na hora; so o corte do audio espera. Use 0 para desligar.
GraceMs $V_GRACE
# Tempo minimo (ms) que uma tecla curta, como "tab", toca antes de ser cortada por um texto novo mais longo
# (o nome do campo). O Orca fala a tecla e cancela uns 40 a 80 ms depois, o que deixava so o comeco ("ta").
# Aumente se ainda cortar (ex.: 450); diminua para a fala do campo vir mais cedo; 0 desliga.
MinPlayMs $V_MINPLAY
# Quando o Orca corta o nome de um modificador (shift, control, alt...) sem falar mais nada (ex.: shift+tab, ctrl+shift+c),
# o nome continua tocando ate este tempo (ms). 0 desliga.
ModHoldMs $V_MODHOLD
# Fala longa: o primeiro trecho vai sozinho ao motor e o resto em seguida (audio comeca mais cedo). 0 = desligado;
# 100 = divide falas com 100 bytes ou mais. Pode alterar um pouco a entonacao no ponto da divisao.
ChunkMin $V_CHUNKMIN
# --- Latencia (v5.2) ---------------------------------------------------------------------------
# Rewind: ao cortar a fala (STOP) ou quando uma fala chega sobre silencio ja enfileirado, o modulo recua o fim da
# fila do dispositivo (snd_pcm_rewind). O corte fica em ~3 ms + descida de 6 ms e a fala nova comeca sem esperar a fila.
# O modulo detecta sozinho se o seu plugin de audio suporta; se nao, usa o modo classico. "Rewind off" desliga.
Rewind auto
# EndLeadMs: avisa o fim da fala ao servidor alguns ms antes do ultimo quadro tocar (a proxima fala sai mais cedo).
EndLeadMs 15
# RtPrio: prioridade tempo real (SCHED_FIFO) da thread de audio. Precisa de permissao (veja o LEIA-ME); sem ela, segue normal.
RtPrio 5
# Mlock: trava a memoria do modulo para nao haver page fault no caminho critico (se o sistema nao permitir, so registra no log).
Mlock yes
# PcmCache: quantas falas curtas (teclas, letras, ate 48 bytes) ficam guardadas prontas. A repeticao toca sem sintetizar. 0 desliga.
PcmCache 128
# --- Texto (Fase 2) ---------------------------------------------------------------------------
# Profile technical: le IP, MAC, hexadecimal, siglas (DNS, SSH...), interfaces (eth0, wlan0), unidades e caminhos
# de forma falada. Profile default: deixa o texto como o motor entende. DictFile: dicionario do usuario.
Profile $V_PROFILE
DictFile $DICT
KeyFile $KEYS
# Vale para mensagens de ate este numero de caracteres (e sempre para caractere e tecla).
AdoptMaxChars 24
# Espera, em ms, antes de comecar a falar mensagens curtas. Normalmente 0: a regra acima ja resolve a
# repeticao sem atrasar a fala. So aumente se ainda ouvir pedacos de fala cortada.
StartHoldMs 0
HoldMaxChars 10
# Pede ao sistema para carregar os dados da voz na memoria ao iniciar (yes ou no).
Prewarm yes
# --- Protecao contra falhas -------------------------------------------------------------------
# O motor da voz roda num processo separado e isolado. Se ele cair ou travar, o modulo avisa por voz,
# reinicia o motor e, enquanto isso, fala com a voz de reserva (espeak-ng); nunca fica mudo.
Fallback yes
#FallbackVoice pt-br
Announce yes
# Quanto tempo (ms) o motor pode ficar sem responder durante uma fala antes de ser considerado travado.
HostStallMs 3000
# Depois de RestartMax falhas em RestartWindowS segundos, o motor deixa de ser reiniciado (so a voz de reserva).
RestartMax 3
RestartWindowS 120
# Isolamento do motor (Landlock + seccomp). Se algo nao funcionar no seu kernel, teste com "off".
Sandbox on
# Relatorios de queda ficam aqui (os 5 mais recentes).
CrashDir $HOME/.cache/vocalizer-sd
# Para diagnosticar problemas, tire o # das linhas abaixo e leia o arquivo de log.
$LOGLINES
EOF
echo "   ok: $MODCONF"

echo "== 5/6  Registrando o modulo no Speech Dispatcher (so para o seu usuario)"
if [ -f "$USERCONF" ]; then
    cp "$USERCONF" "$USERCONF.bak.$(date +%Y%m%d-%H%M%S)"
    tmp="$(mktemp)"
    awk -v ini="$MARK_INI" -v fim="$MARK_FIM" '$0==ini{skip=1;next} $0==fim{skip=0;next} !skip' "$USERCONF" > "$tmp"
    cp "$tmp" "$USERCONF"; rm -f "$tmp"
    echo "   (ja existia $USERCONF; fiz uma copia de seguranca ao lado dele)"
else
    {
        echo "$CRIADO"
        echo "Include \"$SISTEMA_CONF\""
    } > "$USERCONF"
fi
{
    echo "$MARK_INI"
    echo "AddModule \"vocalizer\" \"$DEST/sd_vocalizer\" \"$MODCONF\""
    # Como este arquivo do usuario substitui o do sistema, as outras vozes precisam ser registradas aqui tambem.
    [ -x /usr/lib/speech-dispatcher-modules/sd_espeak-ng ] && echo "AddModule \"espeak-ng\" \"sd_espeak-ng\" \"espeak-ng.conf\""
    echo "$MARK_FIM"
} >> "$USERCONF"
echo "   ok: $USERCONF"

echo "== 6/6  Reiniciando o Speech Dispatcher e testando"
reiniciar_speechd
echo "   Sintetizadores que o Speech Dispatcher enxerga agora:"
LISTA_SINT="$(timeout 20 spd-say -O 2>&1)"
printf '%s\n' "$LISTA_SINT" | sed 's/^/     /'
if ! printf '%s\n' "$LISTA_SINT" | grep -qx 'vocalizer'; then
    echo "" >&2
    echo "O Speech Dispatcher nao carregou o modulo vocalizer (so aparecem os de cima)." >&2
    echo "Causas comuns: sem dispositivo de audio utilizavel, ou o motor nao iniciou. Veja os motivos em:" >&2
    echo "  ~/.cache/speech-dispatcher/log/speech-dispatcher.log   (procure por vocalizer)" >&2
    echo "  ~/.cache/speech-dispatcher/log/vocalizer.log" >&2
    echo "  ~/.cache/vocalizer-sd/   (relatorios de queda, se houver)" >&2
    echo "Para diagnostico completo: /usr/share/doc/vocalizer-sd/diagnostico.sh (ou scripts/diagnostico.sh no codigo-fonte)." >&2
    exit 1
fi
echo "   Falando uma frase com o Vocalizer..."
if [ -n "$V_DEFVOICE" ]; then FRASE_TESTE="Instalação concluída. Esta é a voz $V_DEFVOICE do Vocalizer, rodando direto no Linux."; VOZ_TESTE=(-y "$V_DEFVOICE")
else FRASE_TESTE="Instalação concluída. Esta é uma voz do Vocalizer, rodando direto no Linux."; VOZ_TESTE=(-l pt-BR); fi
if timeout 60 spd-say -o vocalizer "${VOZ_TESTE[@]}" -w "$FRASE_TESTE"; then
    echo ""
    echo "Se você ouviu a frase, está tudo certo. Agora configure o Orca (veja o GUIA-ORCA.pt.txt)."
    echo "Se a voz cair, o relatório fica em ~/.cache/vocalizer-sd (arquivos crash-*). Anexe o mais recente ao relato do problema, no GitHub."
else
    echo ""
    echo "O teste de fala falhou. Tire o # da linha LogFile em $MODCONF, rode o teste de novo e leia o log." >&2
    echo "  Teste manual:  spd-say -o vocalizer -l pt-BR -w \"teste\"" >&2
    exit 1
fi
