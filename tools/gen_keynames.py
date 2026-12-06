#!/usr/bin/env python3
"""Gera src/vzkeynames.h a partir do codigo e das traducoes REAIS do Orca (keynames.py + po/*.po).
Uso: gen_keynames.py <pasta-do-orca> <saida.h>"""
import re, sys
orca, out = sys.argv[1], sys.argv[2]
src = open(f"{orca}/src/orca/keynames.py", encoding="utf-8").read()
ents = re.findall(r'_keynames\["([^"]+)"\]\s*=\s*(?:C_\("keyboard",\s*"([^"]*)"\)|_\("([^"]*)"\))', src)
keys = [(k, a or b, bool(a)) for k, a, b in ents]
MOD = re.compile(r"^(Orca|Shift|Alt|Control|Super|Meta|ISO_Level3_Shift|Mode_switch)(_[LR])?$")

def parse_po(path):
    d, buf, last = {}, {"c": None, "i": "", "s": ""}, None
    def flush():
        if buf["i"]: d[(buf["c"], buf["i"])] = buf["s"]
    for line in open(path, encoding="utf-8"):
        line = line.rstrip("\n"); m = re.match(r'(msgctxt|msgid|msgstr)\s+"(.*)"$', line)
        if m:
            t, v = m.groups()
            if t == "msgctxt": flush(); buf.update(c=v, i="", s=""); last = "c"
            elif t == "msgid":
                if last != "c": flush(); buf.update(c=None, i="", s="")
                buf["i"] = v; last = "i"
            else: buf["s"] = v; last = "s"
        elif line.startswith('"') and last: buf[last] += line[1:-1]
    flush(); return d

allnames, modnames = set(), set()
def add(k, name):
    n = name.strip().lower()
    if not n: return
    allnames.add(n)
    if MOD.match(k): modnames.add(n)
for k, mid, ctx in keys: add(k, mid)              # ingles (msgid)
for lang in ("pt_BR", "pt", "es", "ca"):
    d = parse_po(f"{orca}/po/{lang}.po")
    for k, mid, ctx in keys:
        add(k, d.get(("keyboard" if ctx else None, mid)) or d.get((None, mid)) or mid)
def carr(name, items):
    s = "static const char *const %s[] = {\n" % name
    for i in sorted(items): s += '    "%s",\n' % i.replace("\\", "\\\\").replace('"', '\\"')
    return s + "    NULL };\n"
open(out, "w", encoding="utf-8").write(
    "/* GERADO por tools/gen_keynames.py a partir do Orca (keynames.py e po/{pt_BR,pt,es,ca}.po). Nao edite. */\n"
    + carr("orca_key_names", allnames) + carr("orca_modifier_names", modnames))
print(len(allnames), "nomes de teclas;", len(modnames), "de modificadores")
