# Vocalizer para o Speech Dispatcher (Orca)

Módulo de saída do Speech Dispatcher que usa as vozes **Nuance Vocalizer Expressive 2.x** (DLLs do Windows) direto no Linux, **sem Wine**, com latência muito baixa. Feito para quem usa o leitor de telas Orca.

Idiomas: [Português](docs/LEIA-ME.pt.txt) · [English](docs/README.en.txt) · [Español](docs/LEEME.es.txt)

## Aviso importante

Este repositório **não contém** o driver, as DLLs nem as vozes do Vocalizer. Eles são proprietários da Nuance/Cerence. Você precisa ter os seus arquivos de forma legítima (por exemplo, de uma licença que você já possui) e **não deve redistribuí-los**. Este projeto não tem relação com a Nuance, a Cerence nem com o GNOME/Orca.

## Requisitos

- Linux x86-64 (testado no Ubuntu 26.04) com Speech Dispatcher e ALSA (ou PipeWire/PulseAudio com ALSA).
- Os arquivos do Vocalizer numa pasta, por exemplo `~/vocalizer`.
- `espeak-ng` é recomendado (voz de reserva se o motor cair).

## Instalação (pacote .deb)

Baixe o `.deb` na página de Releases e rode:

    sudo apt install ./vocalizer-sd_1.0_amd64.deb
    vocalizer-sd-setup ~/vocalizer
    pkill -x speech-dispatch; pkill -x sd_vocalizer

Depois reinicie o Orca pela sessão gráfica (Super+Alt+S).

## Instalação a partir do código

    sudo apt install build-essential libasound2-dev python3
    make release
    release/vocalizer-sd-1.0/instalar.sh ~/vocalizer

Para remover: `instalar.sh --desinstalar`. Nada fora da sua pasta pessoal é alterado.

## Latência e tempo real

O módulo foi feito para responder rápido: o texto vai ao motor assim que chega, as falas curtas repetidas saem de um cache e o corte da fala ao apertar uma tecla é quase imediato. Numa medição de referência (Ubuntu 26.04 em máquina virtual, com um DAC USB repassado e tempo real ativo, 159 falas), o módulo levou em mediana **5,3 ms** do pedido de fala até o primeiro áudio entrar na fila, o motor da Nuance **5,0 ms**, o atraso até a placa de som **72 ms** e o corte imediato **9,4 ms**. São números de máquina virtual, não de hardware real, e variam conforme o equipamento. Com a placa de som virtual do VMware o atraso até a placa chega a cerca de 230 ms, por isso o ideal é usar uma placa real.

Para obter essa latência, o módulo precisa de **prioridade de tempo real** e memória travada, que o sistema só concede com permissão. Para ativar:

1. Execute uma vez, como administrador, o script `preparar_tempo_real.sh`, que fica em `/usr/share/doc/vocalizer-sd/` (ou em `scripts/` no código-fonte). Ele coloca o seu usuário no grupo `audio` e libera o limite de tempo real e de memória travada.
2. Saia da sessão gráfica e entre de novo, ou reinicie o computador.

As opções `RtPrio` e `Mlock` já vêm ligadas no `vocalizer.conf`. Se o limite do sistema não estiver liberado, o módulo tenta o RTKit e, se também não for possível, segue funcionando normalmente, só sem a prioridade extra. Para medir no seu equipamento, ative a opção `LogFile` (deixe `LogText` desligado) e use o `analisar_latencia.py`, que mostra mediana, p95 e p99. Os detalhes de cada opção estão no `docs/GUIA-ORCA.pt.txt`.

## Arquitetura

- **módulo (front)**: fala o protocolo do Speech Dispatcher, cuida do áudio, dos eventos e **vigia o motor**. Nunca carrega a DLL.
- **motor (host, `--host`)**: único processo que carrega as DLLs (carregador PE próprio). Isolado por Landlock (só lê as pastas da voz) e seccomp (sem rede, sem exec, sem fork). Conversa com o módulo por um socketpair e devolve PCM e marcas.
- **se o motor cair ou travar**: o módulo grava um relatório em `~/.cache/vocalizer-sd/`, avisa por voz, reinicia e, nesse intervalo, fala com o espeak-ng.

## Código

- `src/vzcommon.h`: includes, relógio, log, configuração.
- `src/vzcore.h`: carregador de DLL PE x64 e funções do Windows.
- `src/vzapi.h`: tipos e funções da API do motor.
- `src/vzwire.h`: protocolo módulo e motor.
- `src/vzhost.h`: processo do motor, relatório de queda, sandbox.
- `src/vztext.h`: conversão de SSML e texto para o motor.
- `src/vzkeynames.h`: nomes de teclas do Orca (gerado por `tools/gen_keynames.py`).
- `src/sd_vocalizer.c`: módulo e `main`.
- `tools/`: junta os arquivos num só (`amalgamate.py`), fuzzing e gerador de nomes de teclas.
- `tests/`: testes de comportamento.
- `docs/`: guia do usuário (`GUIA-ORCA.pt.txt`), leia-me em três idiomas, relatório de segurança e a análise do Orca com um rascunho de proposta para o projeto Orca.
- `scripts/`: diagnóstico, captura de casos, medição de latência e ajuste de tempo real.

## Comandos de desenvolvimento

    make               compila
    make test          testes (precisam de VZ_BASE=pasta com o driver e a voz; sem ela, são pulados)
    make test-asan     testes sob ASan e UBSan
    make test-tsan     testes sob ThreadSanitizer
    make fuzz          300 mil iterações de fuzzing
    make dist          gera o arquivo único para o instalador
    make deb           gera o pacote .deb em build/
    make release       gera a pasta e o .tgz de instalação em release/

## Privacidade

O log fica desligado por padrão. A opção `LogText` grava o texto falado, inclusive o que você digita (senhas também). Use só para depurar e apague depois.

## Licença

MIT para o código deste repositório (arquivo `LICENSE`). A licença não cobre o Vocalizer.
