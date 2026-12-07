#!/usr/bin/env python3
"""Analisa o LogFile do modulo (v5.2+) e imprime percentis das metricas de latencia.
Uso: python3 analisar_latencia.py [~/.cache/vocalizer-sd.log]"""
import os, re, sys, statistics as st

path = sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser("~/.cache/vocalizer-sd.log")
try:
    txt = open(path, errors="replace").read()
except OSError as e:
    sys.exit("nao consegui ler %s: %s" % (path, e))

def pct(v, p):
    v = sorted(v); return v[min(len(v) - 1, int(len(v) * p / 100.0))]
def show(nome, v, unid="ms"):
    if not v: print("%-46s (sem amostras)" % nome); return
    print("%-46s n=%-5d mediana=%6.1f  p95=%6.1f  p99=%6.1f  max=%6.1f %s" % (nome, len(v), st.median(v), pct(v, 95), pct(v, 99), max(v), unid))

lat = re.findall(r"LAT total=([\d.]+) ms \| recv->inicio=([\d.]+) inicio->envio=([\d.]+) envio->1oPCM=([\d.]+) 1oPCM->fila=([\d.]+) \| fila_antes=([\d.]+) ms( \| CACHE)?", txt)
tot = [float(x[0]) for x in lat]; hit = [float(x[0]) for x in lat if x[6]]; miss = [float(x[0]) for x in lat if not x[6]]
print("== Do comando SPEAK ate o primeiro quadro ENFILEIRADO no dispositivo ==")
show("total (todas)", tot); show("total (cache: tecla/letra repetida)", hit); show("total (sintese real)", miss)
show("  recv -> inicio do trabalho", [float(x[1]) for x in lat]); show("  inicio -> envio ao motor (parser)", [float(x[2]) for x in lat])
show("  envio -> 1o PCM (motor)", [float(x[3]) for x in lat if not x[6]]); show("  1o PCM -> fila do dispositivo", [float(x[4]) for x in lat])
show("  fila ja ocupada antes (soma ao atraso real)", [float(x[5]) for x in lat])
dv = re.findall(r"DISPOSITIVO: atraso ate a placa ([\d.]+) ms \(fila nossa ([\d.]+) ms; plugin/placa (-?[\d.]+) ms\)", txt)
print("\n== Atraso do dispositivo de audio (fora do modulo: plugin PipeWire/Pulse, placa, maquina virtual) ==")
show("atraso total ate a placa", [float(x[0]) for x in dv]); show("  so o plugin/placa (sem a nossa fila)", [float(x[2]) for x in dv])
print("\n== Corte (STOP) ==")
# Cortes adiados de proposito (ModHoldMs: nome de modificador termina de falar; MinPlayMs: tecla curta toca o minimo) nao sao lentidao.
imed, adiado, recuo, hold = [], [], [], False
for l in txt.splitlines():
    if "MODIFICADOR: corte adiado" in l or "tecla curta tocou o minimo" in l: hold = True
    m = re.search(r"CORTE: audio parado em ([\d.]+) ms apos o STOP \(recuou ([\d.]+) ms", l)
    if m:
        (adiado if hold else imed).append(float(m.group(1))); recuo.append(float(m.group(2))); hold = False
show("STOP -> silencio, corte imediato (com rewind)", imed)
show("STOP -> silencio, adiado de proposito (protecao)", adiado)
show("  quanto da fila foi recuado", recuo)
sem = re.findall(r"CORTE: sem recuo; a fila do dispositivo ainda tem ([\d.]+) ms", txt)
show("STOP sem rewind: fila ainda a tocar", [float(x) for x in sem])
show("motor confirmou a parada", [float(x) for x in re.findall(r"motor confirmou a parada em ([\d.]+) ms", txt)])
show("  tempo desde o pedido de corte ate o silencio", [float(x) for x in re.findall(r"pedido de corte ha ([\d.]+) ms", txt)])
print("\n== Silencio inserido ==")
show("LACUNA no meio da fala (defeito: faltou dado)", [float(x) for x in re.findall(r"LACUNA: ([\d.]+) ms", txt)])
show("INTERVALO entre falas (inclui suas pausas)", [float(x) for x in re.findall(r"INTERVALO: ([\d.]+) ms", txt)])
print("\n== Candidatas a tecla (falas curtas cortadas cedo; acrescente as que forem teclas ao arquivo de teclas) ==")
from collections import Counter
c = Counter(re.findall(r"TECLA\? '([^']+)' foi cortada cedo", txt))
for k, v in c.most_common(15):
    if v >= 2: print("  %4dx  %s" % (v, k))
if not any(v >= 2 for v in c.values()): print("  (nenhuma repetida)")
print("\n== Estado ==")
for k in ("rewind do dispositivo: FUNCIONA", "rewind do dispositivo: NAO suportado", "tempo real", "mlockall", "memoria travada", "cache de falas curtas"):
    ls = [l for l in txt.splitlines() if k in l]
    print("%-40s %s" % (k, ls[-1].split("] ", 2)[-1] if ls else "(nao aparece)"))
