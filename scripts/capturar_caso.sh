#!/bin/bash
# Captura o que o modulo recebeu do Orca num caso especifico (ex.: digitar ls e depois ip a).
LOG="${1:-$HOME/vocalizer-sd.log}"
[ -f "$LOG" ] || { echo "log nao encontrado: $LOG (ligue LogFile e LogText yes no vocalizer.conf)"; exit 1; }
: > "$LOG"
echo "Log limpo. Agora, em outro terminal aberto na sessao grafica com o Orca ativo, digite ls, Enter, espere o Orca falar, depois digite ip a e Enter."
echo "Quando terminar, volte a este terminal e aperte Enter."
read -r _
OUT="$HOME/caso-orca-$(date +%H%M%S).txt"
grep -E "SPEAK recebido|texto:|texto recebido|STOP|CORTE|BEGIN|fala interrompida|carencia|adiad|marca|fim da reproducao|LAT total" "$LOG" | head -400 > "$OUT"
echo "Salvo em $OUT ($(wc -l < "$OUT") linhas). Anexe esse arquivo ao relato do problema (aba Issues do projeto no GitHub), revisando antes o conteudo."
