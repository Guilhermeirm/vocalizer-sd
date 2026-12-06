#!/usr/bin/env python3
"""Junta src/*.h e src/sd_vocalizer.c num unico arquivo (dist/sd_vocalizer.c), que o instalador compila.
Uso: python3 tools/amalgamate.py > dist/sd_vocalizer.c"""
import os, re, sys
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")
seen = set()
inc = re.compile(r'^\s*#\s*include\s+"([^"]+)"')

def expand(name, out):
    path = os.path.join(SRC, name)
    if name in seen:
        return
    seen.add(name)
    out.append("/* ===== %s ===== */\n" % name)
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = inc.match(line)
            if m and os.path.exists(os.path.join(SRC, m.group(1))):
                expand(m.group(1), out)
            else:
                out.append(line)
    if not out[-1].endswith("\n"):
        out.append("\n")

out = ["/* sd_vocalizer.c - ARQUIVO GERADO por tools/amalgamate.py a partir de src/. Nao edite aqui. */\n"]
expand("sd_vocalizer.c", out)
sys.stdout.write("".join(out))
