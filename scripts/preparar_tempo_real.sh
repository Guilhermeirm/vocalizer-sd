#!/bin/bash
# Libera prioridade de tempo real e travamento de memoria para o Vocalizer. Roda uma vez; precisa de sudo.
# Depois: sair da sessao grafica e entrar de novo (ou reiniciar o computador).
set -e
U="${SUDO_USER:-$USER}"
echo "Usuario: $U"
if id -nG "$U" | tr ' ' '\n' | grep -qx audio; then echo "ok: $U ja esta no grupo audio"; else sudo usermod -aG audio "$U"; echo "feito: $U adicionado ao grupo audio"; fi
printf '%s\n' '@audio - rtprio 20' '@audio - memlock 65536' | sudo tee /etc/security/limits.d/90-vocalizer.conf >/dev/null
echo "feito: /etc/security/limits.d/90-vocalizer.conf"
if command -v busctl >/dev/null && busctl --system list 2>/dev/null | grep -q RealtimeKit1; then echo "ok: RTKit esta ativo (o modulo tambem consegue tempo real por ele, sem o limite acima)"; else echo "aviso: RTKit nao encontrado; vale o limite do arquivo acima"; fi
echo
echo "AGORA: saia da sessao grafica e entre de novo (ou reinicie). Depois confira com:"
echo "  grep -E 'tempo real|memoria|mlockall' ~/vocalizer-sd.log | tail -4"
