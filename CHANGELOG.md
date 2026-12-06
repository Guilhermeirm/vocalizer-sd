# Histórico de versões

## 1.0 (primeira versão pública)

Reúne tudo o que foi desenvolvido e testado nas versões internas 3.x a 6.x:

- Dois processos: módulo (protocolo do Speech Dispatcher, áudio, eventos, supervisor) e motor (`--host`), este último isolado por Landlock e seccomp.
- Se o motor cair ou travar: relatório, aviso por voz, reinício automático e voz de reserva (espeak-ng) nesse intervalo.
- Latência baixa: anel de áudio, fluxo ALSA sempre aberto, corte com descida suave, cache de PCM para falas curtas, SCHED_FIFO/RTKit, mlock.
- Proteção de falas curtas do Orca (teclas, nomes de teclas): GraceMs, MinPlayMs, ModHoldMs. Nomes de teclas gerados a partir do próprio Orca (`tools/gen_keynames.py`).
- PAUSE de verdade (para na próxima marca de índice e avisa 704), como RHVoice e ibmtts.
- Divisão opcional de textos longos (ChunkMin, desligada por padrão).
- Padrões seguros: log desligado, arquivos privados (0600), nada de texto digitado no log (LogText desligado).
- Pacote `.deb`, instalador por usuário (`instalar.sh`), documentação em português, inglês e espanhol.
- 65 testes de comportamento, testes sob ASan/UBSan/TSan e fuzzing do parser de SSML.
